/* SPDX-License-Identifier: GPL-2.0-or-later */
/* pps-sandboxed-page.c - High-level API for sandboxed page operations
 *
 * Copyright (C) 2025 The Papers Developers
 */

#include "pps-sandboxed-page.h"
#include "config.h"
#include "papers-page-dbus.h"
#include "shared-memory.h"
#include <gio/gio.h>
#include <glib.h>

struct _PpsSandboxedPage {
	GDBusProxy *proxy;
	gchar *object_path;
	gint page_number;
};

typedef struct {
	PpsSandboxedPage *page;
	gint target_width;
	gint target_height;
	cairo_surface_t *surface;
} PageRenderTaskData;

static void page_render_task_data_free (PageRenderTaskData *data);
static void on_page_render_dbus_ready (GObject *source, GAsyncResult *result, gpointer user_data);

static void
page_render_task_data_free (PageRenderTaskData *data)
{
	if (!data)
		return;

	if (data->page)
		g_object_unref (data->page);
	if (data->surface)
		cairo_surface_destroy (data->surface);
	g_free (data);
}

void
pps_sandboxed_page_render_async (PpsSandboxedPage *page,
                                 gint target_width,
                                 gint target_height,
                                 GCancellable *cancellable,
                                 GAsyncReadyCallback callback,
                                 gpointer user_data)
{
	g_return_if_fail (PPS_IS_SANDBOXED_PAGE (page));
	g_return_if_fail (target_width > 0);
	g_return_if_fail (target_height > 0);
	g_return_if_fail (callback != NULL);

	GTask *task = g_task_new (page, cancellable, callback, user_data);
	g_task_set_source_tag (task, pps_sandboxed_page_render_async);

	PageRenderTaskData *data = g_new0 (PageRenderTaskData, 1);
	data->page = g_object_ref (page);
	data->target_width = target_width;
	data->target_height = target_height;

	g_task_set_task_data (task, data, (GDestroyNotify) page_render_task_data_free);

	GVariant *parameters = g_variant_new ("(ii)", target_width, target_height);
	g_dbus_proxy_call_with_unix_fd_list (
	    G_DBUS_PROXY (page),
	    "Render",
	    parameters,
	    G_DBUS_CALL_FLAGS_NONE,
	    -1,
	    NULL, /* out_fd_list */
	    cancellable,
	    on_page_render_dbus_ready,
	    task);
}

cairo_surface_t *
pps_sandboxed_page_render_finish (GAsyncResult *result,
                                  GError **error)
{
	g_return_val_if_fail (G_IS_TASK (result), NULL);

	return g_task_propagate_pointer (G_TASK (result), error);
}

static void
on_page_render_dbus_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
	GTask *task = G_TASK (user_data);
	GDBusProxy *page_proxy = G_DBUS_PROXY (source);
	g_autoptr (GError) error = NULL;
	g_autoptr (GUnixFDList) fd_list = NULL;
	g_autoptr (GVariant) reply = NULL;

	reply = g_dbus_proxy_call_with_unix_fd_list_finish (
	    page_proxy, &fd_list, result, &error);

	if (error) {
		g_task_return_error (task, g_steal_pointer (&error));
		g_object_unref (task);
		return;
	}

	gint32 fd_index;
	gint width, height, stride, format;
	guint64 data_size;

	g_variant_get (reply, "(hiiiit)", &fd_index, &width, &height, &stride, &format, &data_size);

	gint memfd = -1;
	if (fd_list && fd_index >= 0) {
		g_autoptr (GError) fd_error = NULL;
		memfd = g_unix_fd_list_get (fd_list, fd_index, &fd_error);
		if (fd_error) {
			g_task_return_error (task, g_steal_pointer (&fd_error));
			g_object_unref (task);
			return;
		}
	}

	cairo_surface_t *surface = NULL;

	if (memfd >= 0) {
		surface = create_surface_from_shared_memory (
		    memfd, width, height, (cairo_format_t) format, NULL, NULL, NULL);
	}

	if (!surface) {
		g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED,
		                         "Failed to create surface from shared memory");
		g_object_unref (task);
		return;
	}

	g_task_return_pointer (task, surface, (GDestroyNotify) cairo_surface_destroy);
	g_object_unref (task);
}

void
pps_sandboxed_page_get_size_async (PpsSandboxedPage *page,
                                   GCancellable *cancellable,
                                   GAsyncReadyCallback callback,
                                   gpointer user_data)
{
	g_return_if_fail (PPS_IS_SANDBOXED_PAGE (page));
	g_return_if_fail (callback != NULL);

	pps_sandboxed_page_call_get_page_size (page, cancellable, callback, user_data);
}

gboolean
pps_sandboxed_page_get_size_finish (GAsyncResult *result,
                                    gdouble *width,
                                    gdouble *height,
                                    GError **error)
{
	return pps_sandboxed_page_call_get_page_size_finish (
	    PPS_SANDBOXED_PAGE (g_async_result_get_source_object (result)),
	    width, height, result, error);
}
