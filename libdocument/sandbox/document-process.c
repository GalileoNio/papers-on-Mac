#include "config.h"
#include "papers-document-dbus.h"
#include "papers-page-dbus.h"
#include "pps-process-utils.h"
#include "pps-shared-memory.h"
#include <cairo.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <glib.h>
#include <pps-backend-info.h>
#include <pps-document-annotations.h>
#include <pps-document-factory.h>
#include <pps-document.h>
#include <pps-init.h>
#include <pps-render-context.h>
#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

/* Forward declarations */
static gboolean load_document (int argc, char *argv[]);

/* Forward declarations for D-Bus handlers */
static gboolean handle_get_annotations (PpsSandboxedDocument *interface,
                                        GDBusMethodInvocation *invocation,
                                        gint page_num);
static gboolean handle_get_page (PpsSandboxedDocument *interface,
                                 GDBusMethodInvocation *invocation,
                                 gint page_num);
static gboolean handle_get_npages (PpsSandboxedDocument *interface,
                                   GDBusMethodInvocation *invocation);

/* Forward declarations for new page handlers */
static gboolean handle_page_render (PpsSandboxedPage *interface,
                                    GDBusMethodInvocation *invocation,
                                    gint target_width,
                                    gint target_height,
                                    gpointer user_data);
static gboolean handle_page_get_size (PpsSandboxedPage *interface,
                                      GDBusMethodInvocation *invocation,
                                      gpointer user_data);

/* Forward declarations for page management functions */
static gchar *create_page_path (gint page_num);
static PpsSandboxedPage *create_page_skeleton (gint page_num);
static void initialize_page_objects (GDBusConnection *connection);

/* Global variables */
static PpsDocument *global_document = NULL;
static GMainLoop *loop = NULL;
static PpsSandboxedDocument *skeleton = NULL;
static gchar *custom_dbus_path = NULL; /* For sidecar processes */

static gboolean
signal_handler (gpointer user_data)
{
	GMainLoop *main_loop = (GMainLoop *) user_data;
	g_debug ("Received signal, shutting down cleanly...");
	if (main_loop && g_main_loop_is_running (main_loop)) {
		g_main_loop_quit (main_loop);
	}
	return G_SOURCE_REMOVE;
}

/* New globals for page objects */
static GHashTable *page_skeletons = NULL; /* gchar *path -> PpsSandboxedPage *skeleton */
static gchar *document_dbus_path = NULL;  /* Base document path */

/* D-Bus name ownership globals */
static guint bus_owner_id = 0;
static gchar *bus_name = NULL;
static GDBusConnection *global_connection = NULL;

/* D-Bus name ownership callback functions */
static void
on_bus_acquired (GDBusConnection *connection,
                 const gchar *name,
                 gpointer user_data)
{
	g_debug ("=== BUS ACQUIRED ===");
	g_debug ("  Bus name: %s", name);
	g_debug ("  Connection: %p", connection);
	g_debug ("  Connection unique name: %s", g_dbus_connection_get_unique_name (connection));

	/* Store the connection globally */
	global_connection = g_object_ref (connection);

	/* Create skeleton and connect signal handlers */
	g_debug ("Creating D-Bus skeleton...");
	skeleton = pps_sandboxed_document_skeleton_new ();

	/* Connect D-Bus method handlers */
	g_signal_connect (skeleton, "handle-get-annotations",
	                  G_CALLBACK (handle_get_annotations), NULL);
	g_signal_connect (skeleton, "handle-get-page",
	                  G_CALLBACK (handle_get_page), NULL);
	g_signal_connect (skeleton, "handle-get-npages",
	                  G_CALLBACK (handle_get_npages), NULL);

	/* Export the interface */
	const gchar *export_path = custom_dbus_path ? custom_dbus_path : document_dbus_path;
	g_debug ("Exporting D-Bus interface on path: %s", export_path);

	GError *error = NULL;
	if (!g_dbus_interface_skeleton_export (G_DBUS_INTERFACE_SKELETON (skeleton),
	                                       connection,
	                                       export_path,
	                                       &error)) {
		g_debug ("ERROR: Failed to export interface on %s: %s", export_path, error->message);
		g_error_free (error);
		g_main_loop_quit (loop);
		return;
	}

	g_debug ("Interface exported successfully on %s", export_path);

	/* Initialize page objects after successful document export */
	g_debug ("Initializing page objects...");
	initialize_page_objects (connection);

	g_debug ("Document process ready on path: %s", export_path);
}

static void
on_name_acquired (GDBusConnection *connection,
                  const gchar *name,
                  gpointer user_data)
{
	g_debug ("=== NAME ACQUIRED ===");
	g_debug ("  Bus name: %s", name);
	g_debug ("  Connection: %p", connection);

	/* Print D-Bus connection info for easy testing */
	const gchar *object_path = custom_dbus_path ? custom_dbus_path : document_dbus_path;

	/* Construct interface name dynamically based on build profile */
	gchar *interface_name;
#ifdef PROFILE
	g_debug ("PROFILE is defined as: %s", PROFILE);
	if (g_str_equal (PROFILE, ".Devel")) {
		interface_name = g_strdup ("org.gnome.Papers.Devel.Document");
	} else {
		interface_name = g_strdup ("org.gnome.Papers.Document");
	}
#else
	g_debug ("PROFILE is not defined");
	interface_name = g_strdup ("org.gnome.Papers.Document");
#endif

	g_print ("=== DOCUMENT PROCESS D-BUS INFO ===\n");
	g_print ("Bus name: %s\n", name);
	g_print ("Object path: %s\n", object_path);
	g_print ("Interface: %s\n", interface_name);
	g_print ("Test annotations: gdbus call --session --dest %s --object-path %s --method %s.GetAnnotations 0\n", name, object_path, interface_name);
	g_print ("Test get pages: gdbus call --session --dest %s --object-path %s --method %s.GetNPages\n", name, object_path, interface_name);
	g_print ("Test get page: gdbus call --session --dest %s --object-path %s --method %s.GetPage 0\n", name, object_path, interface_name);
	g_print ("===================================\n");

	g_free (interface_name);

	g_debug ("Document process is ready and available via well-known name: %s", name);
}

static void
on_name_lost (GDBusConnection *connection,
              const gchar *name,
              gpointer user_data)
{
	g_debug ("=== NAME LOST ===");
	g_debug ("  Bus name: %s", name);
	g_debug ("  Connection: %p", connection);

	if (connection == NULL) {
		g_debug ("ERROR: Failed to connect to D-Bus");
	} else {
		g_debug ("WARNING: Lost ownership of bus name: %s", name);
	}

	/* Quit the main loop */
	if (loop) {
		g_debug ("Quitting main loop due to name loss");
		g_main_loop_quit (loop);
	}
}

/* Generate a well-known bus name for the document process */
static gchar *
generate_bus_name (guint process_id)
{
	gchar *name;
	pid_t pid = getpid (); /* Use getpid() as fallback if process_id is 0 */
	if (process_id == 0) {
		process_id = pid;
		g_debug ("Using fallback process ID: %u", process_id);
	} /* Generate bus name to match factory's expectation */
#ifdef PROFILE
	g_debug ("PROFILE is defined as: %s", PROFILE);
	if (g_str_equal (PROFILE, ".Devel")) {
		name = g_strdup_printf ("org.gnome.Papers.Devel.Doc%u", process_id);
	} else {
		name = g_strdup_printf ("org.gnome.Papers.Doc%u", process_id);
	}
#else
	g_debug ("PROFILE is not defined");
	name = g_strdup_printf ("org.gnome.Papers.Doc%u_%d_%" G_GINT64_FORMAT, process_id, pid, timestamp);
#endif
	g_debug ("Generated unique bus name: %s", name);
	return name;
}

/* D-Bus method handlers using generated skeleton */
static gboolean
handle_get_annotations (PpsSandboxedDocument *interface,
                        GDBusMethodInvocation *invocation,
                        gint page_num)
{
	g_debug ("=== GET ANNOTATIONS HANDLER ===");

	g_debug ("  Page number: %d", page_num);
	g_debug ("  Global document: %p", global_document);

	if (!global_document) {
		g_debug ("  No document loaded, returning test annotations");
		const gchar *test_annotations[] = {
			"Test annotation 1: Using generated D-Bus skeleton",
			"Test annotation 2: Type-safe method handling",
			"Test annotation 3: gdbus_codegen working correctly",
			NULL
		};
		pps_sandboxed_document_complete_get_annotations (interface, invocation, test_annotations);
		g_debug ("  Returned 3 test annotations for page %d", page_num);
		return TRUE;
	}

	gint n_pages = pps_document_get_n_pages (global_document);
	g_debug ("  Document has %d pages", n_pages);

	if (page_num >= n_pages || page_num < 0) {
		g_debug ("  Invalid page number, returning error");
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_INVALID_ARGS,
		                                       "Invalid page number");
		return TRUE;
	}

	/* Get real annotations from the document */
	if (!PPS_IS_DOCUMENT_ANNOTATIONS (global_document)) {
		g_debug ("  Document doesn't support annotations, returning empty list");
		const gchar *empty_annotations[] = { NULL };
		pps_sandboxed_document_complete_get_annotations (interface, invocation, empty_annotations);
		return TRUE;
	}

	PpsPage *page = pps_document_get_page (global_document, page_num);
	if (!page) {
		g_debug ("  Failed to get page %d", page_num);
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_FAILED,
		                                       "Failed to get page");
		return TRUE;
	}

	g_debug ("  Getting annotations from page %d", page_num);
	GList *annots = pps_document_annotations_get_annotations (
	    PPS_DOCUMENT_ANNOTATIONS (global_document), page);

	guint n_annotations = g_list_length (annots);
	g_debug ("  Found %u annotations", n_annotations);

	/* Convert annotations to string array */
	gchar **annotation_strings = g_new0 (gchar *, n_annotations + 1);
	GList *l;
	gint i = 0;

	for (l = annots; l != NULL; l = l->next) {
		PpsAnnotation *annotation = PPS_ANNOTATION (l->data);
		const gchar *content = pps_annotation_get_contents (annotation);
		PpsAnnotationType type = pps_annotation_get_annotation_type (annotation);

		/* Create a descriptive string for the annotation */
		annotation_strings[i] = g_strdup_printf ("Type: %d, Content: %s",
		                                         type, content ? content : "(no content)");
		g_debug ("    Annotation %d: %s", i, annotation_strings[i]);
		i++;
	}

	g_debug ("  Returning %d real annotations for page %d", i, page_num);

	pps_sandboxed_document_complete_get_annotations (interface, invocation,
	                                                 (const gchar *const *) annotation_strings);

	/* Cleanup */
	g_strfreev (annotation_strings);
	g_object_unref (page);
	g_list_free (annots);

	g_debug ("=== END GET ANNOTATIONS HANDLER ===");
	return TRUE;
}

/* D-Bus handler for GetPage method */
static gboolean
handle_get_page (PpsSandboxedDocument *interface,
                 GDBusMethodInvocation *invocation,
                 gint page_num)
{
	g_debug ("=== GET PAGE HANDLER ===");
	g_debug ("  Page number: %d", page_num);

	if (!global_document) {
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_FAILED,
		                                       "No document loaded");
		return TRUE;
	}

	gint n_pages = pps_document_get_n_pages (global_document);
	if (page_num >= n_pages || page_num < 0) {
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_INVALID_ARGS,
		                                       "Invalid page number: %d (document has %d pages)",
		                                       page_num, n_pages);
		return TRUE;
	}

	gchar *page_path = create_page_path (page_num);
	g_debug ("  Returning page path: %s", page_path);

	pps_sandboxed_document_complete_get_page (interface, invocation, page_path);

	g_free (page_path);
	return TRUE;
}

/* D-Bus handler for GetNPages method */
static gboolean
handle_get_npages (PpsSandboxedDocument *interface,
                   GDBusMethodInvocation *invocation)
{
	g_debug ("=== GET N PAGES HANDLER ===");

	if (!global_document) {
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_FAILED,
		                                       "No document loaded");
		return TRUE;
	}

	gint n_pages = pps_document_get_n_pages (global_document);
	g_debug ("  Document has %d pages", n_pages);

	pps_sandboxed_document_complete_get_npages (interface, invocation, n_pages);

	return TRUE;
}

/* Load a hardcoded document */
static gboolean
load_document (int argc, char *argv[])
{
	g_debug ("=== LOADING DOCUMENT ===");

	/* Initialize the papers document library */
	g_debug ("Initializing Papers document library...");
	if (!pps_init ()) {
		g_debug ("ERROR: Failed to initialize Papers document library");
		return FALSE;
	}
	g_debug ("Papers document library initialized successfully");

	/* Parse arguments to get document path */
	ProcessArgs *args = process_utils_parse_args (argc, argv);
	if (!args || !args->document_path) {
		g_debug ("WARN: No document path provided, using fallback");
		if (args) {
			process_args_free (args);
		}
		/* Fallback to test document */
		const gchar *fallback_path = "/run/build/papers/libview/tests/utf16le-annot.pdf";
		GError *error = NULL;

		g_debug ("Loading document from: %s", fallback_path);

		GFile *file = g_file_new_for_path (fallback_path);
		gchar *uri = g_file_get_uri (file);
		g_object_unref (file);

		global_document = pps_document_factory_get_document (uri, &error);
		if (global_document && pps_document_load (global_document, uri, &error)) {
			g_debug ("Fallback document loaded successfully: %d pages", pps_document_get_n_pages (global_document));
		} else {
			g_debug ("ERROR: Failed to load fallback document: %s",
			         error ? error->message : "unknown error");
			g_clear_error (&error);
			if (global_document) {
				g_object_unref (global_document);
				global_document = NULL;
			}
		}
		g_free (uri);
	} else {
		/* Load the specified document */
		GError *error = NULL;

		if (!args->document_path) {
			g_debug ("No document path provided");
		} else {
			g_debug ("Loading document from: %s", args->document_path);

			gchar *uri;
			if (g_path_is_absolute (args->document_path)) {
				GFile *file = g_file_new_for_path (args->document_path);
				uri = g_file_get_uri (file);
				g_object_unref (file);
			} else {
				uri = g_strdup (args->document_path);
			}

			global_document = pps_document_factory_get_document (uri, &error);
			if (global_document && pps_document_load (global_document, uri, &error)) {
				g_debug ("Document loaded successfully: %d pages", pps_document_get_n_pages (global_document));
			} else {
				g_debug ("ERROR: Failed to load document: %s",
				         error ? error->message : "unknown error");
				g_clear_error (&error);
				if (global_document) {
					g_object_unref (global_document);
					global_document = NULL;
				}
			}
			g_free (uri);
		}

		/* Update custom D-Bus path if provided */
		if (args->dbus_path) {
			g_free (custom_dbus_path);
			custom_dbus_path = g_strdup (args->dbus_path);
		}

		process_args_free (args);
	}

	if (global_document) {
		gint n_pages = pps_document_get_n_pages (global_document);
		g_debug ("Document loaded successfully with %d pages", n_pages);

		/* Setup document cache for proper rendering */
		pps_document_setup_cache (global_document);

		/* Check if document supports annotations */
		if (PPS_IS_DOCUMENT_ANNOTATIONS (global_document)) {
			g_debug ("Document supports annotations interface");
		} else {
			g_debug ("Document does NOT support annotations interface");
		}
	}

	g_debug ("Global document set to %p", global_document);
	g_debug ("=== DOCUMENT LOADING COMPLETED ===");
	return TRUE;
}

/* Create D-Bus path for a page */
static gchar *
create_page_path (gint page_num)
{
	return g_strdup_printf ("%s/Page%d", document_dbus_path, page_num);
}

/* Create page skeleton for given page number */
static PpsSandboxedPage *
create_page_skeleton (gint page_num)
{
	PpsSandboxedPage *page_skeleton = pps_sandboxed_page_skeleton_new ();

	/* Connect the Render method handler */
	g_signal_connect (page_skeleton, "handle-render",
	                  G_CALLBACK (handle_page_render),
	                  GINT_TO_POINTER (page_num));

	/* Connect the GetPageSize method handler */
	g_signal_connect (page_skeleton, "handle-get-page-size",
	                  G_CALLBACK (handle_page_get_size),
	                  GINT_TO_POINTER (page_num));

	return page_skeleton;
}

/* Initialize all page objects for the document */
static void
initialize_page_objects (GDBusConnection *connection)
{
	if (!global_document) {
		g_debug ("No document loaded, cannot create page objects");
		return;
	}

	gint n_pages = pps_document_get_n_pages (global_document);
	g_debug ("Creating %d page objects", n_pages);

	page_skeletons = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_object_unref);

	for (gint i = 0; i < n_pages; i++) {
		gchar *page_path = create_page_path (i);
		PpsSandboxedPage *page_skeleton = create_page_skeleton (i);

		/* Export the page object on D-Bus */
		GError *error = NULL;
		if (!g_dbus_interface_skeleton_export (G_DBUS_INTERFACE_SKELETON (page_skeleton),
		                                       connection, page_path, &error)) {
			g_debug ("Failed to export page %d at path %s: %s", i, page_path, error->message);
			g_error_free (error);
			g_object_unref (page_skeleton);
		} else {
			g_debug ("Exported page %d at path %s", i, page_path);
			g_hash_table_insert (page_skeletons, g_strdup (page_path), page_skeleton);
		}

		g_free (page_path);
	}
}

int
main (int argc, char *argv[])
{
	/* Parse arguments and log process info */
	ProcessArgs *args = process_utils_parse_args (argc, argv);
	guint process_id = args ? args->process_id : 0;
	gchar *document_path = args ? g_strdup (args->document_path) : NULL;

	process_utils_log_process_info ("DOCUMENT-PROCESS", process_id, document_path);

	/* Set up custom D-Bus path if provided */
	if (args && args->dbus_path) {
		custom_dbus_path = g_strdup (args->dbus_path);
		document_dbus_path = g_strdup (args->dbus_path);
	} else {
		/* Generate document D-Bus path from process ID */
		document_dbus_path = g_strdup_printf ("/org/gnome/Papers/Doc%u", process_id);
		g_debug ("Generated document D-Bus path: %s", document_dbus_path);
	}

	process_args_free (args);

	/* Initialize main loop and signal handlers */
	loop = g_main_loop_new (NULL, FALSE);
	g_unix_signal_add (SIGTERM, signal_handler, loop);
	g_unix_signal_add (SIGINT, signal_handler, loop);
	g_debug ("Signal handlers configured for clean shutdown");

	/* Load the document */
	g_debug ("Loading document...");
	if (!load_document (argc, argv)) {
		g_debug ("ERROR: Failed to load document");
		g_free (document_path);
		return 1;
	}
	g_debug ("Document loading completed");

	/* Generate bus name for this document process */
	g_debug ("Generating bus name for process ID: %u", process_id);
	bus_name = generate_bus_name (process_id);

	/* Own the bus name */
	g_debug ("Owning bus name: %s", bus_name);
	bus_owner_id = g_bus_own_name (G_BUS_TYPE_SESSION,
	                               bus_name,
	                               G_BUS_NAME_OWNER_FLAGS_NONE,
	                               on_bus_acquired,
	                               on_name_acquired,
	                               on_name_lost,
	                               NULL,
	                               NULL);

	g_debug ("Bus owner ID: %u", bus_owner_id);
	g_debug ("Running as document process with bus name: %s", bus_name);
	g_debug ("Document process will handle operations and wait for requests");

	/* Run main loop to handle D-Bus method calls */
	g_debug ("Starting main loop...");
	g_debug ("Running as document process - will run indefinitely");
	g_main_loop_run (loop);

	g_debug ("Main loop ended. Document process completed.");

	/* Cleanup */
	g_debug ("Cleaning up...");
	if (bus_owner_id > 0) {
		g_debug ("Releasing bus name ownership");
		g_bus_unown_name (bus_owner_id);
	}
	if (skeleton)
		g_object_unref (skeleton);
	if (page_skeletons)
		g_hash_table_unref (page_skeletons);
	if (global_connection)
		g_object_unref (global_connection);
	if (global_document)
		g_object_unref (global_document);
	if (custom_dbus_path)
		g_free (custom_dbus_path);
	if (document_dbus_path)
		g_free (document_dbus_path);
	if (bus_name)
		g_free (bus_name);
	g_free (document_path);
	if (loop) {
		g_main_loop_unref (loop);
	}

	g_debug ("=== DOCUMENT PROCESS COMPLETED ===");
	return 0;
}

/* D-Bus handler for Page Render method */
static gboolean
handle_page_render (PpsSandboxedPage *interface,
                    GDBusMethodInvocation *invocation,
                    gint target_width,
                    gint target_height,
                    gpointer user_data)
{
	gint page_num = GPOINTER_TO_INT (user_data);

	g_debug ("=== PAGE RENDER HANDLER ===");
	g_debug ("  Page number: %d", page_num);
	g_debug ("  Target size: %dx%d", target_width, target_height);

	if (!global_document) {
		g_debug ("  No document loaded, creating test surface");

		/* Create a test surface backed by shared memory */
		gint memfd, stride;
		guint64 data_size;
		cairo_surface_t *test_surface = create_surface_from_shared_memory (
		    -1, /* Create new memfd */
		    target_width, target_height, CAIRO_FORMAT_ARGB32,
		    &memfd, &stride, &data_size);

		if (!test_surface) {
			g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "Failed to create shared memory surface");
			return TRUE;
		}

		cairo_t *cr = cairo_create (test_surface);

		/* Fill with gradient */
		cairo_pattern_t *pattern = cairo_pattern_create_linear (0, 0, target_width, target_height);
		cairo_pattern_add_color_stop_rgb (pattern, 0, 0.2, 0.4, 0.8);
		cairo_pattern_add_color_stop_rgb (pattern, 1, 0.8, 0.4, 0.2);
		cairo_set_source (cr, pattern);
		cairo_paint (cr);
		cairo_pattern_destroy (pattern);

		/* Add some text */
		cairo_set_source_rgb (cr, 1, 1, 1);
		cairo_select_font_face (cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
		cairo_set_font_size (cr, 24);
		gchar *text = g_strdup_printf ("Test Page %d\n%dx%d", page_num, target_width, target_height);
		cairo_move_to (cr, 50, 50);
		cairo_show_text (cr, text);
		g_free (text);

		cairo_destroy (cr);

		/* Flush the surface to ensure all drawing is complete */
		cairo_surface_flush (test_surface);

		/* Get surface properties for return values */
		gint width = cairo_image_surface_get_width (test_surface);
		gint height = cairo_image_surface_get_height (test_surface);
		gint format = cairo_image_surface_get_format (test_surface);

		/* Destroy the surface - this will not destroy the shared memory since it's owned by the fd */
		cairo_surface_destroy (test_surface);

		/* Create UnixFDList and add our fd */
		GUnixFDList *fd_list = g_unix_fd_list_new ();
		GError *error = NULL;
		gint fd_index = g_unix_fd_list_append (fd_list, memfd, &error);
		close (memfd); /* Close our copy after adding to fd_list */

		if (error) {
			g_debug ("Failed to add fd to list: %s", error->message);
			g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "Failed to add fd to list: %s", error->message);
			g_error_free (error);
			g_object_unref (fd_list);
			return TRUE;
		}

		/* Complete the method call with fd list */
		GVariant *result = g_variant_new ("(hiiiit)", fd_index, width, height, stride, format, data_size);
		g_dbus_method_invocation_return_value_with_unix_fd_list (invocation, result, fd_list);
		g_object_unref (fd_list);

		g_debug ("  Returned test render result via shared memory");
		return TRUE;
	}

	gint n_pages = pps_document_get_n_pages (global_document);
	if (page_num >= n_pages || page_num < 0) {
		g_debug ("  Invalid page number, returning error");
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_INVALID_ARGS,
		                                       "Invalid page number");
		return TRUE;
	}

	/* Get the page */
	PpsPage *page = pps_document_get_page (global_document, page_num);
	if (!page) {
		g_debug ("  Failed to get page %d", page_num);
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_FAILED,
		                                       "Failed to get page");
		return TRUE;
	}

	/* Get natural page size */
	gdouble page_width, page_height;
	pps_document_get_page_size (global_document, page_num, &page_width, &page_height);
	g_debug ("  Page %d natural size: %.2f x %.2f points", page_num, page_width, page_height);

	/* Calculate scale to fit target size */
	gdouble scale_x = (gdouble) target_width / page_width;
	gdouble scale_y = (gdouble) target_height / page_height;
	gdouble scale = MIN (scale_x, scale_y); /* Use smaller scale to maintain aspect ratio */

	g_debug ("  Calculated scale: %.4f (scale_x=%.4f, scale_y=%.4f)", scale, scale_x, scale_y);

	/* Calculate actual rendered size */
	gint rendered_width = (gint) (page_width * scale);
	gint rendered_height = (gint) (page_height * scale);

	g_debug ("  Rendered size will be: %dx%d", rendered_width, rendered_height);

	/* Create our shared memory surface with target dimensions */
	gint memfd, stride;
	guint64 data_size;
	cairo_surface_t *target_surface = create_surface_from_shared_memory (
	    -1, /* Create new memfd */
	    target_width, target_height, CAIRO_FORMAT_ARGB32,
	    &memfd, &stride, &data_size);

	if (!target_surface) {
		g_debug ("  Failed to create shared memory surface");
		g_object_unref (page);
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_FAILED,
		                                       "Failed to create shared memory surface");
		return TRUE;
	}

	/* Create render context */
	PpsRenderContext *rc = pps_render_context_new (page, 0, scale, PPS_RENDER_ANNOTS_ALL);
	if (!rc) {
		g_debug ("  Failed to create render context");
		g_object_unref (page);
		cairo_surface_destroy (target_surface);
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_FAILED,
		                                       "Failed to create render context");
		return TRUE;
	}

	/* Render the page to a temporary surface */
	g_debug ("  Rendering page using pps_document_render...");
	cairo_surface_t *rendered_surface = pps_document_render (global_document, rc);

	if (!rendered_surface) {
		g_debug ("  Failed to render page %d", page_num);
		g_object_unref (rc);
		g_object_unref (page);
		cairo_surface_destroy (target_surface);
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_FAILED,
		                                       "Failed to render page");
		return TRUE;
	}

	/* Clear the target surface and copy the rendered content to it */
	cairo_t *cr = cairo_create (target_surface);

	/* Clear with white background */
	cairo_set_source_rgb (cr, 1.0, 1.0, 1.0);
	cairo_paint (cr);

	/* Center the rendered page on the target surface */
	gdouble x_offset = (target_width - rendered_width) / 2.0;
	gdouble y_offset = (target_height - rendered_height) / 2.0;

	cairo_set_source_surface (cr, rendered_surface, x_offset, y_offset);
	cairo_paint (cr);

	cairo_destroy (cr);

	/* Flush the surface to ensure all drawing is complete */
	cairo_surface_flush (target_surface);

	/* Export to PNG for testing/debugging */
	static gint render_counter = 0;
	const gchar *home = g_getenv ("HOME");
	gchar *png_filename = g_strdup_printf ("%s/papers-render-%d.png", home ? home : "/tmp", render_counter++);
	g_debug ("  Attempting to export PNG to: %s", png_filename);

	if (target_surface) {
		cairo_status_t status = cairo_surface_write_to_png (target_surface, png_filename);
		if (status == CAIRO_STATUS_SUCCESS) {
			g_debug ("  Exported rendered page to: %s", png_filename);
		} else {
			g_debug ("  Failed to export PNG to: %s - %s", png_filename, cairo_status_to_string (status));
		}
	} else {
		g_debug ("  Failed to export PNG to: %s", png_filename);
	}
	g_free (png_filename);

	/* Clean up temporary surface and render context */
	cairo_surface_destroy (rendered_surface);
	g_object_unref (rc);
	g_object_unref (page);

	/* Get surface properties for return values */
	gint width = cairo_image_surface_get_width (target_surface);
	gint height = cairo_image_surface_get_height (target_surface);
	gint format = cairo_image_surface_get_format (target_surface);

	/* Destroy the target surface - shared memory remains accessible via fd */
	cairo_surface_destroy (target_surface);

	/* Create UnixFDList and add our fd */
	GUnixFDList *fd_list = g_unix_fd_list_new ();
	GError *error = NULL;
	gint fd_index = g_unix_fd_list_append (fd_list, memfd, &error);
	close (memfd); /* Close our copy after adding to fd_list */

	if (error) {
		g_debug ("  Failed to add fd to list: %s", error->message);
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_FAILED,
		                                       "Failed to add fd to list: %s", error->message);
		g_error_free (error);
		g_object_unref (fd_list);
		return TRUE;
	}

	/* Complete the method call with fd list */
	GVariant *result = g_variant_new ("(hiiiit)", fd_index, width, height, stride, format, data_size);
	g_dbus_method_invocation_return_value_with_unix_fd_list (invocation, result, fd_list);
	g_object_unref (fd_list);

	g_debug ("  Successfully returned rendered page via shared memory: %dx%d, stride=%d, format=%d, size=%lu",
	         width, height, stride, format, data_size);
	g_debug ("=== END PAGE RENDER HANDLER ===");
	return TRUE;
}

/* D-Bus handler for Page GetPageSize method */
static gboolean
handle_page_get_size (PpsSandboxedPage *interface,
                      GDBusMethodInvocation *invocation,
                      gpointer user_data)
{
	gint page_num = GPOINTER_TO_INT (user_data);

	g_debug ("=== PAGE GET SIZE HANDLER ===");
	g_debug ("  Page number: %d", page_num);

	if (!global_document) {
		g_debug ("  No document loaded, returning error");
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_FAILED,
		                                       "No document loaded");
		return TRUE;
	}

	gint n_pages = pps_document_get_n_pages (global_document);
	if (page_num >= n_pages || page_num < 0) {
		g_debug ("  Invalid page number, returning error");
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_INVALID_ARGS,
		                                       "Invalid page number: %d (document has %d pages)",
		                                       page_num, n_pages);
		return TRUE;
	}

	/* Get page size using the Papers document API */
	gdouble width, height;
	pps_document_get_page_size (global_document, page_num, &width, &height);

	g_debug ("  Page %d size: %.2f x %.2f points", page_num, width, height);

	/* Complete the D-Bus method call with the page dimensions */
	pps_sandboxed_page_complete_get_page_size (interface, invocation, width, height);

	g_debug ("=== END PAGE GET SIZE HANDLER ===");
	return TRUE;
}
