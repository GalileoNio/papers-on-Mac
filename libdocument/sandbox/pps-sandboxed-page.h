/* SPDX-License-Identifier: GPL-2.0-or-later */
/* pps-sandboxed-page.h - High-level API for sandboxed page operations
 *
 * Copyright (C) 2025 The Papers Developers
 */

#pragma once

#if !defined(__PPS_PAPERS_DOCUMENT_H_INSIDE__) && !defined(PAPERS_COMPILATION)
#error "Only <papers-document.h> can be included directly."
#endif

#include <cairo.h>
#include <gio/gio.h>
#include <pps-macros.h>

G_BEGIN_DECLS

/* Forward declarations */
typedef struct _PpsSandboxedPage PpsSandboxedPage;

/* Type checking macros */
#define PPS_IS_SANDBOXED_PAGE(obj) (G_TYPE_CHECK_INSTANCE_TYPE ((obj), G_TYPE_OBJECT))

/**
 * pps_sandboxed_page_render_async:
 * @page: A PpsSandboxedPage proxy
 * @target_width: Target width for rendering
 * @target_height: Target height for rendering
 * @cancellable: (nullable): Optional cancellable object
 * @callback: Callback to call when operation completes
 * @user_data: User data to pass to callback
 *
 * Asynchronously renders the page to the specified target dimensions.
 * The result will be a Cairo surface created from shared memory.
 */
PPS_PUBLIC
void pps_sandboxed_page_render_async (PpsSandboxedPage *page,
                                      gint target_width,
                                      gint target_height,
                                      GCancellable *cancellable,
                                      GAsyncReadyCallback callback,
                                      gpointer user_data);

/**
 * pps_sandboxed_page_render_finish:
 * @result: Result object from the async operation
 * @error: (out) (optional): Location to store error, or %NULL
 *
 * Finishes an async operation started with pps_sandboxed_page_render_async().
 *
 * Returns: (transfer full): A Cairo surface with the rendered page, or %NULL on error
 */
PPS_PUBLIC
cairo_surface_t *pps_sandboxed_page_render_finish (GAsyncResult *result,
                                                   GError **error);

/**
 * pps_sandboxed_page_get_size_async:
 * @page: A PpsSandboxedPage proxy
 * @cancellable: (nullable): Optional cancellable object
 * @callback: Callback to call when operation completes
 * @user_data: User data to pass to callback
 *
 * Asynchronously gets the natural size of the page in points.
 */
PPS_PUBLIC
void pps_sandboxed_page_get_size_async (PpsSandboxedPage *page,
                                        GCancellable *cancellable,
                                        GAsyncReadyCallback callback,
                                        gpointer user_data);

/**
 * pps_sandboxed_page_get_size_finish:
 * @result: Result object from the async operation
 * @width: (out): Location to store the page width in points
 * @height: (out): Location to store the page height in points
 * @error: (out) (optional): Location to store error, or %NULL
 *
 * Finishes an async operation started with pps_sandboxed_page_get_size_async().
 *
 * Returns: %TRUE on success, %FALSE on error
 */
PPS_PUBLIC
gboolean pps_sandboxed_page_get_size_finish (GAsyncResult *result,
                                             gdouble *width,
                                             gdouble *height,
                                             GError **error);

G_END_DECLS
