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
static gboolean daemon_mode = FALSE;
static gchar *custom_dbus_path = NULL; /* For sidecar processes */

typedef struct {
	gchar *document_uri;
	gchar *dbus_path;
	pid_t sidecar_pid;
	gboolean service_available;
	GDBusProxy *proxy;
	gint64 spawn_time;
	guint watch_timeout_id;
} DocumentProcessInfo;

static GHashTable *document_processes = NULL;
static GHashTable *uri_to_path = NULL;
static gint doc_path_counter = 0;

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
		/* Find the document path, skipping flags */
		char *document_arg = NULL;
		for (int i = 1; i < argc; i++) {
			if (g_strcmp0 (argv[i], "--daemon") == 0) {
				continue; /* Skip daemon flag */
			} else if (g_strcmp0 (argv[i], "--dbus-path") == 0) {
				i++; /* Skip both --dbus-path and its value */
				continue;
			} else {
				/* This should be the document path */
				document_arg = argv[i];
				break;
			}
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

/* Helper functions for DocumentProcessInfo management */
static void
free_document_process_info (gpointer data)
{
	DocumentProcessInfo *info = (DocumentProcessInfo *) data;
	if (!info)
		return;

	g_free (info->document_uri);
	g_free (info->dbus_path);

	if (info->proxy)
		g_object_unref (info->proxy);

	if (info->watch_timeout_id > 0)
		g_source_remove (info->watch_timeout_id);

	g_free (info);
}

static gchar *
generate_document_dbus_path (void)
{
	return g_strdup_printf ("/org/gnome/Papers/Doc%d", ++doc_path_counter);
}

static gboolean
check_service_availability (gpointer user_data)
{
	DocumentProcessInfo *info = (DocumentProcessInfo *) user_data;
	GError *error = NULL;

	g_debug ("Checking service availability for path: %s", info->dbus_path);

	/* Try to find which bus name exports this path by checking all names on the bus */
	GVariant *result = g_dbus_connection_call_sync (
	    test_connection,
	    "org.freedesktop.DBus",
	    "/org/freedesktop/DBus",
	    "org.freedesktop.DBus",
	    "ListNames",
	    NULL,
	    G_VARIANT_TYPE ("(as)"),
	    G_DBUS_CALL_FLAGS_NONE,
	    1000,
	    NULL,
	    &error);

	if (!result || error) {
		if (error) {
			g_debug ("Failed to list D-Bus names: %s", error->message);
			g_error_free (error);
		}
		return G_SOURCE_CONTINUE;
	}

	gchar **names;
	g_variant_get (result, "(^as)", &names);

	gchar *found_bus_name = NULL;

	/* Check each bus name to see if it exports our desired object path */
	for (int i = 0; names[i] != NULL; i++) {
		const gchar *bus_name = names[i];

		/* Skip the daemon itself and system names */
		if (g_str_has_prefix (bus_name, ":") && g_strcmp0 (bus_name, g_dbus_connection_get_unique_name (test_connection)) != 0) {
			/* Try to create a proxy to this bus name at our path */
			GDBusProxy *test_proxy = g_dbus_proxy_new_sync (
			    test_connection,
			    G_DBUS_PROXY_FLAGS_NONE,
			    NULL,
			    bus_name,
			    info->dbus_path,
			    "org.gnome.Papers.Test",
			    NULL,
			    NULL);

			if (test_proxy) {
				found_bus_name = g_strdup (bus_name);
				g_object_unref (test_proxy);
				break;
			}
		}
	}

	g_strfreev (names);
	g_variant_unref (result);

	if (found_bus_name) {
		g_debug ("Found service at bus name %s for path %s", found_bus_name, info->dbus_path);

		/* Create the actual proxy for communication */
		GDBusProxy *proxy = g_dbus_proxy_new_sync (
		    test_connection,
		    G_DBUS_PROXY_FLAGS_NONE,
		    NULL,
		    found_bus_name,
		    info->dbus_path,
		    "org.gnome.Papers.Test",
		    NULL,
		    &error);

		if (proxy && !error) {
			g_debug ("Service became available at %s (bus: %s)", info->dbus_path, found_bus_name);
			info->proxy = proxy;
			info->service_available = TRUE;
			info->watch_timeout_id = 0; /* Clear timeout ID */

			/* Test the service by calling a simple method */
			g_dbus_proxy_call (proxy,
			                   "RenderPage",
			                   g_variant_new ("(i)", 999), /* Use 999 as a test page number */
			                   G_DBUS_CALL_FLAGS_NONE,
			                   1000, /* 1 second timeout */
			                   NULL,
			                   NULL,
			                   NULL);
			g_debug ("Sent test call to newly available service at %s", info->dbus_path);

			g_free (found_bus_name);
			return G_SOURCE_REMOVE; /* Stop polling */
		} else {
			if (error) {
				g_debug ("Failed to create proxy for %s: %s", found_bus_name, error->message);
				g_error_free (error);
			}
			g_free (found_bus_name);
		}
	} else {
		g_debug ("No service found for path %s", info->dbus_path);

		/* Check if we've been waiting too long (30 seconds timeout) */
		gint64 current_time = g_get_monotonic_time ();
		if (current_time - info->spawn_time > 30 * G_USEC_PER_SEC) {
			g_debug ("Timeout waiting for service at %s", info->dbus_path);
			info->watch_timeout_id = 0;
			return G_SOURCE_REMOVE; /* Stop polling */
		}

		return G_SOURCE_CONTINUE; /* Keep polling */
	}

	/* Fallback - continue polling if we reach here */
	return G_SOURCE_CONTINUE;
}

static void
start_monitoring_service (DocumentProcessInfo *info)
{
	g_debug ("Starting to monitor service availability for %s", info->dbus_path);
	info->watch_timeout_id = g_timeout_add (500, check_service_availability, info);
}

static void
init_process_tracking (void)
{
	if (document_processes == NULL) {
		g_debug ("Initializing process tracking hashmaps");
		document_processes = g_hash_table_new_full (g_str_hash, g_str_equal,
		                                            g_free, free_document_process_info);
		uri_to_path = g_hash_table_new_full (g_str_hash, g_str_equal,
		                                     g_free, g_free);
	}
}

static void
cleanup_process_tracking (void)
{
	if (document_processes) {
		g_debug ("Cleaning up process tracking hashmaps");
		g_hash_table_destroy (document_processes);
		document_processes = NULL;
	}

	if (uri_to_path) {
		g_hash_table_destroy (uri_to_path);
		uri_to_path = NULL;
	}
}

/* Function to print daemon status periodically for debugging */
static gboolean
print_daemon_status (gpointer user_data)
{
	if (!daemon_mode) {
		return G_SOURCE_REMOVE;
	}

	guint num_processes = document_processes ? g_hash_table_size (document_processes) : 0;
	guint num_available = 0;

	if (document_processes) {
		GHashTableIter iter;
		gpointer key, value;
		g_hash_table_iter_init (&iter, document_processes);

		while (g_hash_table_iter_next (&iter, &key, &value)) {
			DocumentProcessInfo *info = (DocumentProcessInfo *) value;
			if (info->service_available) {
				num_available++;
			}
		}
	}

	g_print ("DAEMON STATUS: %u processes tracked, %u services available, next path counter: %d\n",
	         num_processes, num_available, doc_path_counter + 1);

	/* Also print details of each tracked document */
	if (document_processes && num_processes > 0) {
		g_print ("TRACKED DOCUMENTS:\n");
		GHashTableIter iter;
		gpointer key, value;
		g_hash_table_iter_init (&iter, document_processes);
		gint i = 1;

		while (g_hash_table_iter_next (&iter, &key, &value)) {
			DocumentProcessInfo *info = (DocumentProcessInfo *) value;
			g_print ("  %d. URI: %s\n", i, info->document_uri);
			g_print ("     Path: %s, PID: %d, Available: %s\n",
			         info->dbus_path, info->sidecar_pid,
			         info->service_available ? "YES" : "NO");
			i++;
		}
	}

	return G_SOURCE_CONTINUE; /* Keep printing status */
}

/* Function to register a document process in daemon's tracking */
static gboolean
register_document_process (const gchar *document_uri, const gchar *dbus_path, pid_t sidecar_pid)
{
	g_debug ("Registering document process: URI=%s, Path=%s, PID=%d",
	         document_uri, dbus_path, sidecar_pid);

	if (!document_processes || !uri_to_path) {
		g_debug ("ERROR: Process tracking not initialized");
		return FALSE;
	}

	/* Check if we already have this path registered */
	DocumentProcessInfo *existing_info = g_hash_table_lookup (document_processes, dbus_path);
	if (existing_info) {
		g_debug ("Updating existing process info for path %s", dbus_path);
		existing_info->sidecar_pid = sidecar_pid;
		existing_info->spawn_time = g_get_monotonic_time ();
		/* Don't start monitoring again if already monitoring */
		if (existing_info->watch_timeout_id == 0 && !existing_info->service_available) {
			start_monitoring_service (existing_info);
		}
		return TRUE;
	}

	/* Create DocumentProcessInfo */
	DocumentProcessInfo *info = g_new0 (DocumentProcessInfo, 1);
	info->document_uri = g_strdup (document_uri);
	info->dbus_path = g_strdup (dbus_path);
	info->sidecar_pid = sidecar_pid;
	info->service_available = FALSE;
	info->spawn_time = g_get_monotonic_time ();
	info->proxy = NULL;
	info->watch_timeout_id = 0;

	/* Store in hashmaps */
	g_hash_table_insert (document_processes, g_strdup (dbus_path), info);
	g_hash_table_insert (uri_to_path, g_strdup (document_uri), g_strdup (dbus_path));

	/* Start monitoring for service availability if PID is set (process actually spawned) */
	if (sidecar_pid > 0) {
		start_monitoring_service (info);
	}

	g_debug ("Document process registered successfully");
	return TRUE;
}

/* Daemon function to handle path assignment requests */
static gboolean
handle_path_assignment_requests (gpointer user_data)
{
	if (!daemon_mode) {
		return G_SOURCE_REMOVE;
	}

	gchar *runtime_dir = g_strdup (g_get_user_runtime_dir ());
	gchar *request_file = g_build_filename (runtime_dir, "papers-daemon-request", NULL);
	gchar *response_file = g_build_filename (runtime_dir, "papers-daemon-response", NULL);

	if (g_file_test (request_file, G_FILE_TEST_EXISTS)) {
		gchar *request_content = NULL;
		GError *error = NULL;

		if (g_file_get_contents (request_file, &request_content, NULL, &error)) {
			g_strstrip (request_content);

			/* Parse request: URI|PID */
			gchar **parts = g_strsplit (request_content, "|", 2);
			if (g_strv_length (parts) == 2) {
				const gchar *document_uri = parts[0];
				pid_t requesting_pid = (pid_t) g_ascii_strtoll (parts[1], NULL, 10);

				/* Generate new D-Bus path */
				gchar *assigned_path = generate_document_dbus_path ();
				g_debug ("Assigning path %s to URI %s (PID %d)", assigned_path, document_uri, requesting_pid);

				/* Pre-register the process info with PID 0 (not yet spawned) */
				register_document_process (document_uri, assigned_path, 0);

				/* Write response */
				if (!g_file_set_contents (response_file, assigned_path, -1, &error)) {
					g_debug ("Failed to write daemon response: %s", error->message);
					g_error_free (error);
				}

				g_free (assigned_path);
			}

			g_strfreev (parts);
			g_free (request_content);
		}

		/* Clean up request file */
		unlink (request_file);
	}

	g_free (runtime_dir);
	g_free (request_file);
	g_free (response_file);

	return G_SOURCE_CONTINUE; /* Keep polling */
}

/* Daemon function to handle sidecar spawn notifications */
static gboolean
handle_sidecar_spawn_notifications (gpointer user_data)
{
	if (!daemon_mode) {
		return G_SOURCE_REMOVE;
	}

	gchar *runtime_dir = g_strdup (g_get_user_runtime_dir ());
	gchar *spawn_file = g_build_filename (runtime_dir, "papers-sidecar-spawn", NULL);

	if (g_file_test (spawn_file, G_FILE_TEST_EXISTS)) {
		gchar *spawn_content = NULL;
		GError *error = NULL;

		if (g_file_get_contents (spawn_file, &spawn_content, NULL, &error)) {
			g_strstrip (spawn_content);

			/* Parse notification: URI|DBUS_PATH|PID */
			gchar **parts = g_strsplit (spawn_content, "|", 3);
			if (g_strv_length (parts) == 3) {
				const gchar *document_uri = parts[0];
				const gchar *dbus_path = parts[1];
				pid_t sidecar_pid = (pid_t) g_ascii_strtoll (parts[2], NULL, 10);

				g_debug ("Received sidecar spawn notification: URI=%s, Path=%s, PID=%d",
				         document_uri, dbus_path, sidecar_pid);

				/* Update the existing process info with the actual PID */
				DocumentProcessInfo *info = g_hash_table_lookup (document_processes, dbus_path);
				if (info) {
					info->sidecar_pid = sidecar_pid;
					info->spawn_time = g_get_monotonic_time ();

					/* Start monitoring if not already started */
					if (info->watch_timeout_id == 0 && !info->service_available) {
						start_monitoring_service (info);
					}

					g_debug ("Updated process info for %s with PID %d", dbus_path, sidecar_pid);
				} else {
					g_debug ("No existing process info found for %s, creating new entry", dbus_path);
					register_document_process (document_uri, dbus_path, sidecar_pid);
				}
			}

			g_strfreev (parts);
			g_free (spawn_content);
		}

		/* Clean up spawn file */
		unlink (spawn_file);
	}

	g_free (runtime_dir);
	g_free (spawn_file);

	return G_SOURCE_CONTINUE; /* Keep polling */
}

/* Function to manually test process registration - useful for testing */
static gboolean
test_register_dummy_process (gpointer user_data)
{
	if (!daemon_mode) {
		g_debug ("Not in daemon mode, skipping dummy process registration");
		return G_SOURCE_REMOVE;
	}

	/* Register a dummy process for testing */
	const gchar *test_uri = "file:///tmp/test-document.pdf";
	gchar *test_path = generate_document_dbus_path ();
	pid_t test_pid = 12345; /* Dummy PID */

	g_debug ("Testing process registration with dummy data");
	if (register_document_process (test_uri, test_path, test_pid)) {
		g_debug ("Successfully registered dummy process");
	} else {
		g_debug ("Failed to register dummy process");
	}

	g_free (test_path);
	return G_SOURCE_REMOVE; /* Run only once */
}

/* Function to discover sidecar processes by checking D-Bus service registration */
static gboolean
discover_sidecar_processes (gpointer user_data)
{
	if (!daemon_mode) {
		return G_SOURCE_REMOVE;
	}

	g_debug ("Scanning for new sidecar processes...");

	if (!document_processes) {
		return G_SOURCE_CONTINUE;
	}

	/* Check all registered processes to see if any have become available */
	GHashTableIter iter;
	gpointer key, value;
	g_hash_table_iter_init (&iter, document_processes);

	while (g_hash_table_iter_next (&iter, &key, &value)) {
		DocumentProcessInfo *info = (DocumentProcessInfo *) value;

		if (!info->service_available && info->watch_timeout_id == 0) {
			/* This process hasn't been marked as available and isn't being watched */
			g_debug ("Discovered potentially available service at %s, starting to monitor", info->dbus_path);
			start_monitoring_service (info);
		}
	}

	g_debug ("Discovery scan completed");
	return G_SOURCE_CONTINUE; /* Keep scanning */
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

	/* Parse command line arguments - sidecar mode takes precedence over daemon mode */
	for (int i = 1; i < argc; i++) {
		if (g_strcmp0 (argv[i], "--daemon") == 0) {
			daemon_mode = TRUE;
			g_debug ("Daemon mode enabled");
		} else if (g_strcmp0 (argv[i], "--dbus-path") == 0 && i + 1 < argc) {
			custom_dbus_path = g_strdup (argv[i + 1]);
			g_debug ("Custom D-Bus path set to: %s", custom_dbus_path);
			daemon_mode = FALSE; /* Sidecar mode overrides daemon mode */
			g_debug ("Switching to sidecar mode due to --dbus-path");
			i++; /* Skip the path argument */
		}
	}

	/* Check for daemon mode */
	if (daemon_mode) {
		g_debug ("Running in daemon mode");

		/* Initialize process tracking for daemon mode */
		init_process_tracking ();

		/* Become a daemon process
		 * When G_MESSAGES_DEBUG is set, keep file descriptors open for debugging
		 * This prevents "Connection reset by peer" errors when debugging
		 */
		const char *debug_env = g_getenv ("G_MESSAGES_DEBUG");
		gboolean keep_fds_open = (debug_env != NULL);

		if (daemon (1, keep_fds_open ? 1 : 0) != 0) {
			g_debug ("ERROR: Failed to daemonize");
			return 1;
		}
		g_debug ("Successfully daemonized (keep_fds_open=%s)", keep_fds_open ? "true" : "false");
	}

	/* Initialize */
	loop = g_main_loop_new (NULL, FALSE);
	g_debug ("Main loop created: %p", loop);

	/* Load the document (skip in daemon mode) */
	if (!daemon_mode) {
		g_debug ("Loading document...");
		if (!load_document (argc, argv)) {
			g_debug ("ERROR: Failed to load document");
			return 1;
		}
		g_debug ("Document loading completed");
	} else {
		g_debug ("Skipping document loading in daemon mode");
	}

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
	if (daemon_mode || custom_dbus_path) {
		const gchar *bus_name = g_dbus_connection_get_unique_name (connection);
		const gchar *object_path = custom_dbus_path ? custom_dbus_path : "/org/gnome/Papers/Test";

		if (daemon_mode) {
			g_print ("=== DAEMON INFO ===\n");
			g_print ("Mode: Daemon (no D-Bus interface exposed)\n");
			g_print ("Function: Manages sidecar processes and D-Bus path assignment\n");
		} else {
			g_print ("=== SIDECAR D-BUS INFO ===\n");
			g_print ("Bus name: %s\n", bus_name);
			g_print ("Object path: %s\n", object_path);
			g_print ("Interface: org.gnome.Papers.Test\n");
			g_print ("Test annotations: gdbus call --session --dest %s --object-path %s --method org.gnome.Papers.Test.GetAnnotations 0\n", bus_name, object_path);
			g_print ("Test render: gdbus call --session --dest %s --object-path %s --method org.gnome.Papers.Test.RenderPage 0\n", bus_name, object_path);
		}
		g_print ("========================\n");
	}

	/* Store connection for testing */
	test_connection = g_object_ref (connection);
	g_debug ("Test connection stored: %p", test_connection);

	/* In daemon mode, don't create D-Bus skeleton - daemon only manages sidecars */
	if (!daemon_mode) {
		/* Create skeleton and connect signal handlers */
		g_debug ("Creating D-Bus skeleton...");
		skeleton = papers_test_test_skeleton_new ();

		/* Normal mode handlers */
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
	} else {
		g_debug ("Daemon mode: Not creating D-Bus skeleton - daemon only manages sidecars");
	}

	/* Schedule D-Bus tests to run after main loop starts (only in non-daemon mode) */
	if (!daemon_mode && !custom_dbus_path) {
		g_debug ("Scheduling D-Bus method tests...");
		g_timeout_add (1000, (GSourceFunc) test_dbus_calls_timeout, loop);
	} else if (daemon_mode) {
		g_debug ("Running in daemon mode - no self-tests scheduled");
		g_debug ("Daemon will track document processes and manage D-Bus paths");

		/* Test process registration with dummy data */
		g_timeout_add (2000, test_register_dummy_process, NULL);

		/* Start periodic discovery of sidecar processes */
		g_timeout_add (5000, discover_sidecar_processes, NULL);

		/* Start handling path assignment requests from other processes */
		g_timeout_add (200, handle_path_assignment_requests, NULL); /* Check every 200ms */

		/* Start handling sidecar spawn notifications */
		g_timeout_add (300, handle_sidecar_spawn_notifications, NULL); /* Check every 300ms */

		/* Print daemon status periodically for debugging (every 10 seconds) */
		g_timeout_add (10000, print_daemon_status, NULL);
	} else if (custom_dbus_path) {
		g_debug ("Running as sidecar process on path: %s", custom_dbus_path);
		g_debug ("Sidecar will handle document operations and wait for requests");
	}

	/* Run main loop to handle D-Bus registration and method calls */
	g_debug ("Starting main loop...");
	if (daemon_mode) {
		g_debug ("Running in daemon mode - will run indefinitely");
	} else if (custom_dbus_path) {
		g_debug ("Running as sidecar process - will run indefinitely");
	} else {
		g_debug ("Running in test mode - will exit after tests complete");
	}
	g_main_loop_run (loop);

	g_debug ("Main loop ended. D-Bus test completed.");

	/* Cleanup */
	g_debug ("Cleaning up...");
	cleanup_process_tracking ();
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
