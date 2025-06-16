#include "papers-test-dbus.h"
#include <gio/gio.h>
#include <glib.h>
#include <pps-backend-info.h>
#include <pps-document-annotations.h>
#include <pps-document-factory.h>
#include <pps-document.h>
#include <pps-init.h>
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
                    gint page_num)
{
	g_debug ("=== RENDER PAGE HANDLER (Generated) ===");

	g_debug ("  Page number: %d", page_num);
	g_debug ("  Global document: %p", global_document);

	if (!global_document) {
		g_debug ("  No document loaded, returning test render result");
		gchar *result = g_strdup_printf ("Page %d rendered (test mode using skeleton): 612x792 points",
		                                 page_num);
		papers_test_test_complete_render_page (interface, invocation, result);
		g_debug ("  Returned test render result: %s", result);
		g_free (result);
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

	/* Get page information instead of actual rendering */
	PpsPage *page = pps_document_get_page (global_document, page_num);
	if (!page) {
		g_debug ("  Failed to get page %d", page_num);
		g_dbus_method_invocation_return_error (invocation,
		                                       G_DBUS_ERROR,
		                                       G_DBUS_ERROR_FAILED,
		                                       "Failed to get page");
		return TRUE;
	}

	/* Get page size */
	gdouble width, height;
	pps_document_get_page_size (global_document, page_num, &width, &height);

	g_debug ("  Page %d size: %.2f x %.2f", page_num, width, height);

	/* Create result with page information */
	gchar *result = g_strdup_printf ("Page %d rendered with skeleton: %.2fx%.2f points",
	                                 page_num, width, height);

	g_debug ("  Returning result: %s", result);

	papers_test_test_complete_render_page (interface, invocation, result);

	/* Cleanup */
	g_free (result);
	g_object_unref (page);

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
		/* Skip --daemon argument if present */
		if (g_strcmp0 (argv[1], "--daemon") == 0) {
			if (argc > 2) {
				file_path = argv[2];
			} else {
				file_path = "/run/build/papers/libview/tests/utf16le-annot.pdf";
			}
		} else {
			file_path = argv[1];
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

	/* Now test RenderPage */
	g_debug ("--- Testing RenderPage ---");
	g_dbus_connection_call (
	    test_connection,
	    g_dbus_connection_get_unique_name (test_connection),
	    "/org/gnome/Papers/Test",
	    "org.gnome.Papers.Test",
	    "RenderPage",
	    g_variant_new ("(i)", 0),
	    G_VARIANT_TYPE ("(s)"),
	    G_DBUS_CALL_FLAGS_NONE,
	    5000,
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
	GVariant *variant = g_dbus_connection_call_finish (connection, result, &error);

	if (error) {
		g_debug ("RenderPage failed: %s", error->message);
		g_debug ("Error domain: %s", g_quark_to_string (error->domain));
		g_debug ("Error code: %d", error->code);
		g_error_free (error);
	} else {
		g_debug ("RenderPage succeeded!");
		gchar *render_result;
		g_variant_get (variant, "(s)", &render_result);
		g_debug ("RenderPage result: %s", render_result);
		g_free (render_result);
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

	/* Check for daemon mode */
	if (argc > 1 && g_strcmp0 (argv[1], "--daemon") == 0) {
		daemon_mode = TRUE;
		g_debug ("Running in daemon mode");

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

	/* Load the document */
	g_debug ("Loading document...");
	if (!load_document (argc, argv)) {
		g_debug ("ERROR: Failed to load document");
		if (!daemon_mode) {
			return 1;
		}
		/* In daemon mode, continue even without a document */
		g_debug ("Continuing in daemon mode without document");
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

	/* Store connection for testing */
	test_connection = g_object_ref (connection);
	g_debug ("Test connection stored: %p", test_connection);

	/* Create skeleton and connect signal handlers */
	g_debug ("Creating D-Bus skeleton...");
	skeleton = papers_test_test_skeleton_new ();

	g_signal_connect (skeleton, "handle-get-annotations",
	                  G_CALLBACK (handle_get_annotations), NULL);
	g_signal_connect (skeleton, "handle-render-page",
	                  G_CALLBACK (handle_render_page), NULL);

	/* Export the interface */
	if (!g_dbus_interface_skeleton_export (G_DBUS_INTERFACE_SKELETON (skeleton),
	                                       connection,
	                                       "/org/gnome/Papers/Test",
	                                       &error)) {
		g_debug ("ERROR: Failed to export interface: %s", error->message);
		g_error_free (error);
		return 1;
	}

	g_debug ("Interface exported successfully on /org/gnome/Papers/Test");

	/* Schedule D-Bus tests to run after main loop starts (only in non-daemon mode) */
	if (!daemon_mode) {
		g_debug ("Scheduling D-Bus method tests...");
		g_timeout_add (1000, (GSourceFunc) test_dbus_calls_timeout, loop);
	} else {
		g_debug ("Running in daemon mode - no self-tests scheduled");
	}

	/* Run main loop to handle D-Bus registration and method calls */
	g_debug ("Starting main loop...");
	if (daemon_mode) {
		g_debug ("Running in daemon mode - will run indefinitely");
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
	g_main_loop_unref (loop);

	g_debug ("=== D-BUS TEST COMPLETED ===");
	return 0;
}
