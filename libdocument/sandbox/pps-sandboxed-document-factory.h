/* SPDX-License-Identifier: GPL-2.0-or-later */
/* pps-sandboxed-document-factory.h - Factory for sandboxed document proxies
 *
 * Copyright (C) 2025 The Papers Developers
 */

#pragma once

#if !defined(__PPS_PAPERS_DOCUMENT_H_INSIDE__) && !defined(PAPERS_COMPILATION)
#error "Only <papers-document.h> can be included directly."
#endif

#include <gio/gio.h>
#include <pps-macros.h>

G_BEGIN_DECLS

/* Forward declarations */
typedef struct _PpsSandboxedDocument PpsSandboxedDocument;
typedef struct _PpsSandboxedPage PpsSandboxedPage;

/* Type checking macros */
#define PPS_IS_SANDBOXED_DOCUMENT(obj) (G_TYPE_CHECK_INSTANCE_TYPE ((obj), G_TYPE_OBJECT))
#define PPS_IS_SANDBOXED_PAGE(obj) (G_TYPE_CHECK_INSTANCE_TYPE ((obj), G_TYPE_OBJECT))

/**
 * pps_sandboxed_document_factory_get_document_async:
 * @uri: Document URI to load
 * @cancellable: (nullable): Optional cancellable object
 * @callback: Callback to call when operation completes
 * @user_data: User data to pass to callback
 *
 * Asynchronously creates a sandboxed document proxy for the given URI.
 * This function spawns a sidecar process, waits for it to be ready,
 * and creates a PpsSandboxedDocument proxy.
 *
 * The callback will be called when the operation completes, either
 * successfully or with an error.
 */
PPS_PUBLIC
void pps_sandboxed_document_factory_get_document_async (const gchar *uri,
                                                        GCancellable *cancellable,
                                                        GAsyncReadyCallback callback,
                                                        gpointer user_data);

/**
 * pps_sandboxed_document_factory_get_document_finish:
 * @result: Result object from the async operation
 * @error: (out) (optional): Location to store error, or %NULL
 *
 * Finishes an async operation started with pps_sandboxed_document_factory_get_document_async().
 *
 * Returns: (transfer full): A PpsSandboxedDocument proxy, or %NULL on error
 */
PPS_PUBLIC
PpsSandboxedDocument *pps_sandboxed_document_factory_get_document_finish (GAsyncResult *result,
                                                                          GError **error);

/**
 * pps_sandboxed_document_get_page_async:
 * @document: A PpsSandboxedDocument proxy
 * @page_num: Page number to get (0-based)
 * @cancellable: (nullable): Optional cancellable object
 * @callback: Callback to call when operation completes
 * @user_data: User data to pass to callback
 *
 * Asynchronously gets a page proxy for the specified page number.
 * This function handles the D-Bus GetPage call and page proxy creation.
 */
PPS_PUBLIC
void pps_sandboxed_document_get_page_async (PpsSandboxedDocument *document,
                                            gint page_num,
                                            GCancellable *cancellable,
                                            GAsyncReadyCallback callback,
                                            gpointer user_data);

/**
 * pps_sandboxed_document_get_page_finish:
 * @result: Result object from the async operation
 * @error: (out) (optional): Location to store error, or %NULL
 *
 * Finishes an async operation started with pps_sandboxed_document_get_page_async().
 *
 * Returns: (transfer full): A PpsSandboxedPage proxy, or %NULL on error
 */
PPS_PUBLIC
PpsSandboxedPage *pps_sandboxed_document_get_page_finish (GAsyncResult *result,
                                                          GError **error);

/**
 * pps_sandboxed_document_get_n_pages_async:
 * @document: A PpsSandboxedDocument proxy
 * @cancellable: (nullable): Optional cancellable object
 * @callback: Callback to call when operation completes
 * @user_data: User data to pass to callback
 *
 * Asynchronously gets the number of pages in the document.
 */
PPS_PUBLIC
void pps_sandboxed_document_get_n_pages_async (PpsSandboxedDocument *document,
                                               GCancellable *cancellable,
                                               GAsyncReadyCallback callback,
                                               gpointer user_data);

/**
 * pps_sandboxed_document_get_n_pages_finish:
 * @result: Result object from the async operation
 * @n_pages: (out): Location to store the number of pages
 * @error: (out) (optional): Location to store error, or %NULL
 *
 * Finishes an async operation started with pps_sandboxed_document_get_n_pages_async().
 *
 * Returns: %TRUE on success, %FALSE on error
 */
PPS_PUBLIC
gboolean pps_sandboxed_document_get_n_pages_finish (GAsyncResult *result,
                                                    gint *n_pages,
                                                    GError **error);

G_END_DECLS
