#include "papers-document-processor-dbus.h"
#include "process-utils.h"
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
static GDBusConnection *test_connection = NULL;
static GMainLoop *loop = NULL;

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
	    "/org/gnome/Papers/DocumentProcessor",
	    "org.gnome.Papers.DocumentProcessor",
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
	    "/org/gnome/Papers/DocumentProcessor",
	    "org.gnome.Papers.DocumentProcessor",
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

	/* Parse arguments and log process info */
	ProcessArgs *args = process_utils_parse_args (argc, argv);
	guint process_id = args ? args->process_id : 0;
	gchar *document_path = args ? g_strdup (args->document_path) : NULL;

	process_utils_log_process_info ("DOCUMENT-CLIENT", process_id, document_path);

	if (args) {
		process_args_free (args);
	}

	/* Initialize main loop and signal handlers */
	loop = process_utils_create_main_loop ();
	process_utils_setup_signal_handlers (loop);

	/* Get session bus */
	g_debug ("Getting session bus...");
	connection = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
	if (error) {
		g_debug ("ERROR: Failed to get session bus: %s", error->message);
		g_error_free (error);
		g_free (document_path);
		return 1;
	}
	g_debug ("Session bus connection: %p", connection);
	g_debug ("Connection unique name: %s",
	         g_dbus_connection_get_unique_name (connection));

	/* Store connection for testing */
	test_connection = g_object_ref (connection);
	g_debug ("Test connection stored: %p", test_connection);

	g_debug ("Running in client test mode - will run tests and exit");

	/* Schedule D-Bus tests to run after main loop starts */
	g_debug ("Scheduling D-Bus method tests...");
	g_timeout_add (1000, (GSourceFunc) test_dbus_calls_timeout, loop);

	/* Run main loop to handle D-Bus tests */
	g_debug ("Starting main loop...");
	g_main_loop_run (loop);

	g_debug ("Main loop ended. Client tests completed.");

	/* Cleanup */
	g_debug ("Cleaning up...");
	g_object_unref (connection);
	if (test_connection)
		g_object_unref (test_connection);
	g_free (document_path);
	process_utils_cleanup_main_loop (loop);

	g_debug ("=== DOCUMENT CLIENT TEST COMPLETED ===");
	return 0;
}
