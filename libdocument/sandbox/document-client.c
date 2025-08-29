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
#include <unistd.h>

/* Forward declarations */
static gboolean quit_main_loop_timeout (gpointer user_data);
static gboolean test_proxy_calls_timeout (gpointer user_data);
static void test_proxy_calls (gpointer user_data);
static void get_npages_callback (GObject *source_object,
                                 GAsyncResult *result,
                                 gpointer user_data);
static void get_page_callback (GObject *source_object,
                               GAsyncResult *result,
                               gpointer user_data);
static void page_render_callback (GObject *source_object,
                                  GAsyncResult *result,
                                  gpointer user_data);

/* Global variables */
static GDBusConnection *test_connection = NULL;
static GMainLoop *loop = NULL;
static PpsSandboxedDocument *document_proxy = NULL;
static const gchar *target_bus_name = NULL;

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

/* Callback for GetNPages async call */
static void
get_npages_callback (GObject *source_object,
                     GAsyncResult *result,
                     gpointer user_data)
{
	GError *error = NULL;
	PpsSandboxedDocument *proxy = PPS_SANDBOXED_DOCUMENT (source_object);
	gint npages;

	if (!pps_sandboxed_document_call_get_npages_finish (
		proxy, &npages, result, &error)) {
		g_debug ("GetNPages failed: %s", error->message);
		g_error_free (error);
		g_timeout_add (500, (GSourceFunc) quit_main_loop_timeout, loop);
		return;
	}

	if (error) {
		g_debug ("GetNPages failed: %s", error->message);
		g_error_free (error);
		g_timeout_add (500, (GSourceFunc) quit_main_loop_timeout, loop);
		return;
	}

	g_debug ("GetNPages succeeded! Document has %d pages", npages);

	/* Now test GetPage for page 0 */
	g_debug ("--- Testing GetPage(0) ---");
	pps_sandboxed_document_call_get_page (
	    proxy, 0, NULL, (GAsyncReadyCallback) get_page_callback, user_data);
}

/* Callback for GetPage async call */
static void
get_page_callback (GObject *source_object,
                   GAsyncResult *result,
                   gpointer user_data)
{
	GError *error = NULL;
	PpsSandboxedDocument *proxy = PPS_SANDBOXED_DOCUMENT (source_object);
	gchar *page_path = NULL;

	if (!pps_sandboxed_document_call_get_page_finish (
		proxy, &page_path, result, &error)) {
		g_debug ("GetPage failed: %s", error->message);
		g_error_free (error);
		g_timeout_add (500, (GSourceFunc) quit_main_loop_timeout, loop);
		return;
	}

	if (error) {
		g_debug ("GetPage failed: %s", error->message);
		g_error_free (error);
		g_timeout_add (500, (GSourceFunc) quit_main_loop_timeout, loop);
		return;
	}

	g_debug ("GetPage succeeded! Page path: %s", page_path);

	/* Now create a page proxy and test Render */
	g_debug ("--- Testing Page.Render ---");
	PpsSandboxedPage *page_proxy = pps_sandboxed_page_proxy_new_sync (
	    test_connection,
	    G_DBUS_PROXY_FLAGS_NONE,
	    target_bus_name,
	    page_path,
	    NULL,
	    &error);

	if (error) {
		g_debug ("Failed to create page proxy: %s", error->message);
		g_error_free (error);
		g_free (page_path);
		g_timeout_add (500, (GSourceFunc) quit_main_loop_timeout, loop);
		return;
	}

	g_debug ("Created page proxy successfully");

	/* Call Render method on the page */
	pps_sandboxed_page_call_render (
	    page_proxy, 800, 600, NULL, (GAsyncReadyCallback) page_render_callback, page_proxy);

	g_free (page_path);
}

/* Callback for Page.Render async call */
static void
page_render_callback (GObject *source_object,
                      GAsyncResult *result,
                      gpointer user_data)
{
	GError *error = NULL;
	PpsSandboxedPage *page_proxy = PPS_SANDBOXED_PAGE (source_object);
	GVariant *memfd_variant = NULL;
	gint width, height, stride, format;
	guint64 data_size;

	if (!pps_sandboxed_page_call_render_finish (
		page_proxy, &memfd_variant, &width, &height, &stride, &format, &data_size, result, &error)) {
		g_debug ("Page.Render failed: %s", error->message);
		g_error_free (error);
	} else {
		g_debug ("Page.Render succeeded!");
		g_debug ("Render result: %dx%d, stride=%d, format=%d, size=%lu",
		         width, height, stride, format, data_size);

		if (memfd_variant) {
			/* The GVariant contains the file descriptor handle index */
			gint32 fd_index = g_variant_get_handle (memfd_variant);
			g_debug ("Received memfd handle index: %d", fd_index);
			g_debug ("NOTE: File descriptor extraction from proxy requires more complex GDBus message handling");
			g_debug ("      In production code, consider using raw GDBus calls with g_dbus_connection_call_with_unix_fd_list");
			g_variant_unref (memfd_variant);
		} else {
			g_debug ("No memfd variant received");
		}
	}

	g_debug ("=== END TESTING PROXY CALLS ===");

	/* Clean up page proxy */
	if (page_proxy)
		g_object_unref (page_proxy);

	g_timeout_add (500, (GSourceFunc) quit_main_loop_timeout, loop);
}

/* Test function to call our proxy methods asynchronously */
static void
test_proxy_calls (gpointer user_data)
{
	g_debug ("=== TESTING PROXY CALLS ===");

	if (!test_connection) {
		g_debug ("ERROR: No test connection available");
		return;
	}

	if (!document_proxy) {
		g_debug ("ERROR: No document proxy available");
		return;
	}

	g_debug ("Using document proxy: %p", document_proxy);

	g_debug ("--- Testing GetNPages ---");

	/* Test GetNPages asynchronously using the proxy */
	pps_sandboxed_document_call_get_npages (
	    document_proxy, NULL, (GAsyncReadyCallback) get_npages_callback, user_data);
}

/* Timer callback to run proxy tests after main loop starts */
static gboolean
test_proxy_calls_timeout (gpointer user_data)
{
	g_debug ("Timer: Running proxy method tests...");
	test_proxy_calls (user_data);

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
	loop = g_main_loop_new (NULL, FALSE);
	g_unix_signal_add (SIGTERM, signal_handler, loop);
	g_unix_signal_add (SIGINT, signal_handler, loop);
	g_debug ("Signal handlers configured for clean shutdown");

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

	/* Create document proxy */
	g_debug ("Creating document proxy...");
	gchar *document_object_path = g_strdup_printf ("/org/gnome/Papers/Doc%u", process_id);

	/* For testing, we need to connect to the actual document process bus name */
	/* In a real implementation, this would be discovered or passed as parameter */
	target_bus_name = g_getenv ("PAPERS_TARGET_BUS_NAME");
	if (!target_bus_name) {
		g_debug ("ERROR: PAPERS_TARGET_BUS_NAME environment variable not set");
		g_debug ("       Please set it to the bus name of the document process (e.g., :1.140)");
		g_free (document_path);
		g_free (document_object_path);
		g_object_unref (connection);
		return 1;
	}

	g_debug ("Connecting to target bus name: %s", target_bus_name);
	document_proxy = pps_sandboxed_document_proxy_new_sync (
	    connection,
	    G_DBUS_PROXY_FLAGS_NONE,
	    target_bus_name,
	    document_object_path,
	    NULL,
	    &error);

	if (error) {
		g_debug ("ERROR: Failed to create document proxy: %s", error->message);
		g_error_free (error);
		g_free (document_path);
		g_free (document_object_path);
		g_object_unref (connection);
		return 1;
	}

	g_debug ("Document proxy created successfully: %p", document_proxy);
	g_debug ("Document object path: %s", document_object_path);
	g_free (document_object_path);

	g_debug ("Running in client test mode - will run tests and exit");

	/* Schedule proxy tests to run after main loop starts */
	g_debug ("Scheduling proxy method tests...");
	g_timeout_add (1000, (GSourceFunc) test_proxy_calls_timeout, loop);

	/* Run main loop to handle D-Bus tests */
	g_debug ("Starting main loop...");
	g_main_loop_run (loop);

	g_debug ("Main loop ended. Client tests completed.");

	/* Cleanup */
	g_debug ("Cleaning up...");
	g_object_unref (connection);
	if (test_connection)
		g_object_unref (test_connection);
	if (document_proxy)
		g_object_unref (document_proxy);
	g_free (document_path);
	if (loop) {
		g_main_loop_unref (loop);
	}

	g_debug ("=== DOCUMENT CLIENT TEST COMPLETED ===");
	return 0;
}
