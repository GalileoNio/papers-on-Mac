#include "sandbox/pps-process-utils.h"
#include "sandbox/pps-sandboxed-document-factory.h"
#include "sandbox/pps-shared-memory.h"
#include <cairo.h>
#include <gio/gio.h>
#include <glib.h>
#include <pps-init.h>
#include <string.h>
#include <unistd.h>

static void
test_process_utils (void)
{
	int argc = 3;
	char *argv[] = { "test-program", "--process-id=123", "/path/to/document.pdf" };

	ProcessArgs *args = process_utils_parse_args (argc, argv);

	g_assert_nonnull (args);
	g_assert (args->process_id == 123);
	g_assert_cmpstr (args->document_path, ==, "/path/to/document.pdf");

	process_args_free (args);
}

static void
test_dbus_path_utils (void)
{
	guint process_id = 42;
	gchar *dbus_path = process_utils_generate_dbus_path (process_id);

	g_assert_nonnull (dbus_path);
	g_assert (g_str_has_prefix (dbus_path, "/org/gnome/Papers/"));

	g_free (dbus_path);
}

static void
test_shared_memory (void)
{
	int out_memfd = -1;
	int out_stride = 0;
	guint64 out_data_size = 0;

	cairo_surface_t *surface = create_surface_from_shared_memory (-1, 100, 100,
	                                                              CAIRO_FORMAT_ARGB32,
	                                                              &out_memfd,
	                                                              &out_stride,
	                                                              &out_data_size);
	if (surface == NULL) {
		g_test_skip ("Shared memory not available for testing");
		return;
	}

	g_assert_nonnull (surface);
	g_assert (out_memfd >= 0);
	g_assert (out_stride > 0);
	g_assert (out_data_size > 0);

	g_assert (cairo_image_surface_get_width (surface) == 100);
	g_assert (cairo_image_surface_get_height (surface) == 100);
	g_assert (cairo_image_surface_get_format (surface) == CAIRO_FORMAT_ARGB32);

	cairo_surface_destroy (surface);
	close (out_memfd);
}

static void
test_library_init (void)
{
	gboolean has_backend;

	has_backend = pps_init ();
	g_assert_true (has_backend);
}

int
main (int argc, char *argv[])
{
	g_test_init (&argc, &argv, NULL);

	g_test_add_func ("/libdocument-sandbox/process_utils", test_process_utils);
	g_test_add_func ("/libdocument-sandbox/dbus_path_utils", test_dbus_path_utils);
	g_test_add_func ("/libdocument-sandbox/shared_memory", test_shared_memory);
	g_test_add_func ("/libdocument-sandbox/library_init", test_library_init);

	return g_test_run ();
}
