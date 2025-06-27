#include "papers-test-dbus.h"
#include "shared-memory.h"
#include <cairo.h>
#include <gio/gio.h>
#include <glib.h>
#include <pps-backend-info.h>
#include <pps-document-annotations.h>
#include <pps-document-factory.h>
#include <pps-document.h>
#include <pps-init.h>
#include <pps-render-context.h>
#include <unistd.h>

/* Forward declarations */
static gboolean quit_main_loop_timeout (gpointer user_data);
static gboolean test_dbus_calls_timeout (gpointer user_data);
static void test_dbus_calls (gpointer user_data);
static void get_annotations_callback (GObject *source_object,
                                      GAsyncResult *result,
                                      gpointer user_data);
static void render_page_callback (GObject *source_object,
                                  GAsyncResult *result,
                                  gpointer user_data);

/* Global variables */
static PpsDocument *global_document = NULL;
static GDBusConnection *test_connection = NULL;
static GMainLoop *loop = NULL;
static PapersTestTest *skeleton = NULL;
static gchar *custom_dbus_path = NULL; /* For sidecar processes */

/* D-Bus method handlers using generated skeleton */
static gboolean
handle_get_annotations (PapersTestTest *interface,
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
		papers_test_test_complete_get_annotations (interface, invocation, test_annotations);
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
		papers_test_test_complete_get_annotations (interface, invocation, empty_annotations);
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

	papers_test_test_complete_get_annotations (interface, invocation,
	                                           (const gchar *const *) annotation_strings);

	/* Cleanup */
	g_strfreev (annotation_strings);
	g_object_unref (page);
	g_list_free (annots);

	g_debug ("=== END GET ANNOTATIONS HANDLER ===");
	return TRUE;
}

static gboolean
handle_render_page (PapersTestTest *interface,
                    GDBusMethodInvocation *invocation,
                    gint page_num,
                    gint target_width,
                    gint target_height)
{
	g_debug ("=== RENDER PAGE HANDLER (Shared Memory) ===");
	g_debug ("  Page number: %d", page_num);
	g_debug ("  Target size: %dx%d", target_width, target_height);
	g_debug ("  Global document: %p", global_document);

	if (!global_document) {
		g_debug ("  No document loaded, creating test surface");

		/* Create a test surface with a simple pattern */
		cairo_surface_t *test_surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, target_width, target_height);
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

		/* Create shared memory from surface */
		gint width, height, stride, format;
		guint64 data_size;
		gint memfd = create_shared_memory_from_surface (test_surface, &width, &height, &stride, &format, &data_size);

		cairo_surface_destroy (test_surface);

		if (memfd < 0) {
			g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "Failed to create shared memory");
			return TRUE;
		}

		/* Create UnixFDList and add our fd */
		GUnixFDList *fd_list = g_unix_fd_list_new ();
		GError *error = NULL;
		gint fd_index = g_unix_fd_list_append (fd_list, memfd, &error);
		close (memfd); /* Close our copy */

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
	g_debug ("  Document has %d pages", n_pages);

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

	/* Create render context */
	PpsRenderContext *rc = pps_render_context_new (page, 0, scale, PPS_RENDER_ANNOTS_ALL);
	if (!rc) {
		g_debug ("  Failed to create render context");
		g_object_unref (page);
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_FAILED,
		                                       "Failed to create render context");
		return TRUE;
	}

	/* Render the page */
	g_debug ("  Rendering page using pps_document_render...");
	cairo_surface_t *surface = pps_document_render (global_document, rc);

	if (!surface) {
		g_debug ("  Failed to render page %d", page_num);
		g_object_unref (rc);
		g_object_unref (page);
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_FAILED,
		                                       "Failed to render page");
		return TRUE;
	}

	/* Create shared memory from rendered surface */
	gint width, height, stride, format;
	guint64 data_size;
	gint memfd = create_shared_memory_from_surface (surface, &width, &height, &stride, &format, &data_size);

	cairo_surface_destroy (surface);
	g_object_unref (rc);
	g_object_unref (page);

	if (memfd < 0) {
		g_debug ("  Failed to create shared memory");
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_FAILED,
		                                       "Failed to create shared memory");
		return TRUE;
	}

	/* Create UnixFDList and add our fd */
	GUnixFDList *fd_list = g_unix_fd_list_new ();
	GError *error = NULL;
	gint fd_index = g_unix_fd_list_append (fd_list, memfd, &error);
	close (memfd); /* Close our copy, the fd_list now owns it */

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
	g_debug ("=== END RENDER PAGE HANDLER ===");
	return TRUE;
}

/* Load a hardcoded document */
static gboolean
load_document (int argc, char *argv[])
{
	char *file_path;
	g_debug ("=== LOADING DOCUMENT ===");

	/* Initialize the papers document library */
	g_debug ("Initializing Papers document library...");
	if (!pps_init ()) {
		g_debug ("ERROR: Failed to initialize Papers document library");
		return FALSE;
	}

	g_debug ("Papers document library initialized successfully");

	if (argc > 1) {
		/* Find the document path, considering new format: dbus-test <process_id> <document_path> */
		char *document_arg = NULL;
		if (argc >= 3) {
			/* New format: process_id is first arg, document is second */
			guint process_id = g_ascii_strtoull (argv[1], NULL, 10);
			if (process_id > 0) {
				document_arg = argv[2];
			} else {
				/* Fallback: check for old --dbus-path format */
				for (int i = 1; i < argc; i++) {
					if (g_strcmp0 (argv[i], "--dbus-path") == 0) {
						i++; /* Skip both --dbus-path and its value */
						continue;
					} else {
						/* This should be the document path */
						document_arg = argv[i];
						break;
					}
				}
			}
		} else {
			/* Single argument - should be document path */
			document_arg = argv[1];
		}

		if (document_arg) {
			file_path = document_arg;
		} else {
			file_path = "/run/build/papers/libview/tests/utf16le-annot.pdf";
		}
	} else {
		file_path = "/run/build/papers/libview/tests/utf16le-annot.pdf";
	}
	/* Load a real PDF document with annotations */
	GFile *file = g_file_new_for_path (file_path);
	gchar *uri = g_file_get_uri (file);
	GError *error = NULL;

	g_debug ("Loading document from: %s", file_path);
	g_debug ("URI: %s", uri);

	/* Load document using factory */
	global_document = pps_document_factory_get_document (uri, &error);

	pps_document_load (global_document, uri, &error);

	if (error) {
		g_debug ("WARN: Failed to load test document: %s", error->message);
		g_debug ("Continuing with NULL document for D-Bus testing only");
		g_error_free (error);
		global_document = NULL;
	} else if (!global_document) {
		g_debug ("WARN: Document is NULL but no error was set");
		g_debug ("Continuing with NULL document for D-Bus testing only");
	} else {
		pps_document_load (global_document, uri, NULL);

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

	/* Cleanup */
	g_free (uri);
	g_object_unref (file);

	g_debug ("Global document set to %p", global_document);
	g_debug ("=== DOCUMENT LOADING COMPLETED ===");
	return TRUE;
}

/* Callback for GetAnnotations async call */
static void
get_annotations_callback (GObject *source_object,
                          GAsyncResult *result,
                          gpointer user_data)
{
	GError *error = NULL;
	GDBusConnection *connection = G_DBUS_CONNECTION (source_object);
	GVariant *variant = g_dbus_connection_call_finish (connection, result, &error);

	if (error) {
		g_debug ("GetAnnotations failed: %s", error->message);
		g_debug ("Error domain: %s", g_quark_to_string (error->domain));
		g_debug ("Error code: %d", error->code);
		g_error_free (error);
	} else {
		g_debug ("GetAnnotations succeeded!");
		gchar **annotations;
		g_variant_get (variant, "(^as)", &annotations);
		g_debug ("GetAnnotations result: %d annotations",
		         g_strv_length (annotations));
		for (gint i = 0; annotations[i] != NULL; i++) {
			g_debug ("  - %s", annotations[i]);
		}
		g_strfreev (annotations);
		g_variant_unref (variant);
	}

	/* Now test RenderPage with shared memory */
	g_debug ("--- Testing RenderPage (shared memory) ---");
	g_dbus_connection_call_with_unix_fd_list (
	    test_connection,
	    g_dbus_connection_get_unique_name (test_connection),
	    "/org/gnome/Papers/Test",
	    "org.gnome.Papers.Test",
	    "RenderPage",
	    g_variant_new ("(iii)", 0, 800, 600), /* page_num, target_width, target_height */
	    G_VARIANT_TYPE ("(hiiit)"),
	    G_DBUS_CALL_FLAGS_NONE,
	    5000,
	    NULL, /* No input fd_list */
	    NULL,
	    (GAsyncReadyCallback) render_page_callback,
	    user_data);
}

/* Callback for RenderPage async call */
static void
render_page_callback (GObject *source_object,
                      GAsyncResult *result,
                      gpointer user_data)
{
	GError *error = NULL;
	GDBusConnection *connection = G_DBUS_CONNECTION (source_object);
	GUnixFDList *fd_list = NULL;
	GVariant *variant = g_dbus_connection_call_with_unix_fd_list_finish (connection, &fd_list, result, &error);

	if (error) {
		g_debug ("RenderPage failed: %s", error->message);
		g_debug ("Error domain: %s", g_quark_to_string (error->domain));
		g_debug ("Error code: %d", error->code);
		g_error_free (error);
	} else {
		g_debug ("RenderPage succeeded!");
		gint fd_index, width, height, stride, format;
		guint64 data_size;
		g_variant_get (variant, "(hiiit)", &fd_index, &width, &height, &stride, &format, &data_size);
		g_debug ("RenderPage result: fd_index=%d, %dx%d, stride=%d, format=%d, size=%lu",
		         fd_index, width, height, stride, format, data_size);

		if (fd_list) {
			g_debug ("Received FD list with %d file descriptors", g_unix_fd_list_get_length (fd_list));

			/* Get the actual file descriptor */
			GError *fd_error = NULL;
			gint memfd = g_unix_fd_list_get (fd_list, fd_index, &fd_error);
			if (fd_error) {
				g_debug ("Failed to get file descriptor: %s", fd_error->message);
				g_error_free (fd_error);
			} else {
				g_debug ("Successfully received memfd: %d", memfd);

				/* Test reading the surface from shared memory */
				cairo_surface_t *surface = read_surface_from_shared_memory (memfd, width, height, stride, format, data_size);
				if (surface) {
					g_debug ("Successfully created Cairo surface from shared memory!");
					g_debug ("Surface size: %dx%d",
					         cairo_image_surface_get_width (surface),
					         cairo_image_surface_get_height (surface));
					cairo_surface_destroy (surface);
				} else {
					g_debug ("Failed to create Cairo surface from shared memory");
				}

				/* Close the file descriptor */
				close (memfd);
			}

			g_object_unref (fd_list);
		} else {
			g_debug ("No FD list received");
		}

		g_variant_unref (variant);
	}

	g_debug ("=== END TESTING D-BUS CALLS ===");

	g_timeout_add (500, (GSourceFunc) quit_main_loop_timeout, loop);
}

/* Test function to call our own D-Bus methods asynchronously */
static void
test_dbus_calls (gpointer user_data)
{
	g_debug ("=== TESTING D-BUS CALLS ===");

	if (!test_connection) {
		g_debug ("ERROR: No test connection available");
		return;
	}

	g_debug ("Using connection: %p", test_connection);
	g_debug ("Connection is closed: %s",
	         g_dbus_connection_is_closed (test_connection) ? "YES" : "NO");

	g_debug ("--- Testing GetAnnotations (async) ---");

	/* Test GetAnnotations asynchronously */
	g_dbus_connection_call (
	    test_connection,
	    g_dbus_connection_get_unique_name (test_connection),
	    "/org/gnome/Papers/Test",
	    "org.gnome.Papers.Test",
	    "GetAnnotations",
	    g_variant_new ("(i)", 0),
	    G_VARIANT_TYPE ("(as)"),
	    G_DBUS_CALL_FLAGS_NONE,
	    5000,
	    NULL,
	    (GAsyncReadyCallback) get_annotations_callback,
	    user_data);
}

/* Timer callback to run D-Bus tests after main loop starts */
static gboolean
test_dbus_calls_timeout (gpointer user_data)
{
	g_debug ("Timer: Running D-Bus method tests...");
	test_dbus_calls (user_data);

	return G_SOURCE_REMOVE;
}

/* Timeout function to quit the main loop */
static gboolean
quit_main_loop_timeout (gpointer user_data)
{
	GMainLoop *loop = (GMainLoop *) user_data;
	g_debug ("Timer: Quitting main loop...");
	if (g_main_loop_is_running (loop)) {
		g_main_loop_quit (loop);
	}
	return G_SOURCE_REMOVE;
}

int
main (int argc, char *argv[])
{
	GDBusConnection *connection;
	GError *error = NULL;

	g_debug ("=== STARTING D-BUS TEST ===");
	g_debug ("Arguments: %d", argc);
	for (int i = 0; i < argc; i++) {
		g_debug ("  argv[%d]: %s", i, argv[i]);
	}

	/* Parse command line arguments for sidecar mode */
	/* Expected format: dbus-test <process_id> <document_path> */
	if (argc >= 3) {
		/* Parse process ID from first argument */
		guint process_id = g_ascii_strtoull (argv[1], NULL, 10);
		if (process_id > 0) {
			/* Generate D-Bus path from process ID */
			custom_dbus_path = g_strdup_printf ("/org/gnome/Papers/Doc%u", process_id);
			g_debug ("Running as sidecar with process ID %u", process_id);
			g_debug ("Generated D-Bus path: %s", custom_dbus_path);
		} else {
			g_debug ("Invalid process ID: %s", argv[1]);
		}
	} else {
		/* Parse command line arguments - look for sidecar mode (--dbus-path) */
		for (int i = 1; i < argc; i++) {
			if (g_strcmp0 (argv[i], "--dbus-path") == 0 && i + 1 < argc) {
				custom_dbus_path = g_strdup (argv[i + 1]);
				g_debug ("Custom D-Bus path set to: %s", custom_dbus_path);
				i++; /* Skip the path argument */
			}
		}
	}

	/* Initialize */
	loop = g_main_loop_new (NULL, FALSE);
	g_debug ("Main loop created: %p", loop);

	/* Load the document */
	g_debug ("Loading document...");
	if (!load_document (argc, argv)) {
		g_debug ("ERROR: Failed to load document");
		return 1;
	}
	g_debug ("Document loading completed");

	/* Get session bus */
	g_debug ("Getting session bus...");
	connection = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
	if (error) {
		g_debug ("ERROR: Failed to get session bus: %s", error->message);
		g_error_free (error);
		return 1;
	}
	g_debug ("Session bus connection: %p", connection);
	g_debug ("Connection unique name: %s",
	         g_dbus_connection_get_unique_name (connection));

	/* Print D-Bus connection info for easy testing */
	if (custom_dbus_path) {
		const gchar *bus_name = g_dbus_connection_get_unique_name (connection);
		const gchar *object_path = custom_dbus_path;

		g_print ("=== SIDECAR D-BUS INFO ===\n");
		g_print ("Bus name: %s\n", bus_name);
		g_print ("Object path: %s\n", object_path);
		g_print ("Interface: org.gnome.Papers.Test\n");
		g_print ("Test annotations: gdbus call --session --dest %s --object-path %s --method org.gnome.Papers.Test.GetAnnotations 0\n", bus_name, object_path);
	}

	if (custom_dbus_path) {
		g_print ("========================\n");
	}

	/* Store connection for testing */
	test_connection = g_object_ref (connection);
	g_debug ("Test connection stored: %p", test_connection);

	/* Create skeleton and connect signal handlers */
	g_debug ("Creating D-Bus skeleton...");
	skeleton = papers_test_test_skeleton_new ();

	/* Connect D-Bus method handlers */
	g_signal_connect (skeleton, "handle-get-annotations",
	                  G_CALLBACK (handle_get_annotations), NULL);
	g_signal_connect (skeleton, "handle-render-page",
	                  G_CALLBACK (handle_render_page), NULL);

	/* Export the interface */
	const gchar *export_path = custom_dbus_path ? custom_dbus_path : "/org/gnome/Papers/Test";
	g_debug ("Exporting D-Bus interface on path: %s", export_path);

	if (!g_dbus_interface_skeleton_export (G_DBUS_INTERFACE_SKELETON (skeleton),
	                                       connection,
	                                       export_path,
	                                       &error)) {
		g_debug ("ERROR: Failed to export interface on %s: %s", export_path, error->message);
		g_error_free (error);
		return 1;
	}

	g_debug ("Interface exported successfully on %s", export_path);

	/* Schedule D-Bus tests to run after main loop starts (only in normal mode) */
	if (!custom_dbus_path) {
		g_debug ("Scheduling D-Bus method tests...");
		g_timeout_add (1000, (GSourceFunc) test_dbus_calls_timeout, loop);
	} else {
		g_debug ("Running as sidecar process on path: %s", custom_dbus_path);
		g_debug ("Sidecar will handle document operations and wait for requests");
	}

	/* Run main loop to handle D-Bus registration and method calls */
	g_debug ("Starting main loop...");
	if (custom_dbus_path) {
		g_debug ("Running as sidecar process - will run indefinitely");
	} else {
		g_debug ("Running in test mode - will exit after tests complete");
	}
	g_main_loop_run (loop);

	g_debug ("Main loop ended. D-Bus test completed.");

	/* Cleanup */
	g_debug ("Cleaning up...");
	if (skeleton)
		g_object_unref (skeleton);
	g_object_unref (connection);
	if (test_connection)
		g_object_unref (test_connection);
	if (global_document)
		g_object_unref (global_document);
	if (custom_dbus_path)
		g_free (custom_dbus_path);
	g_main_loop_unref (loop);

	g_debug ("=== D-BUS TEST COMPLETED ===");
	return 0;
}
