/* SPDX-License-Identifier: GPL-2.0-or-later */
/* pps-sandboxed-document-factory.c - Factory for sandboxed document proxies
 *
 * Copyright (C) 2025 The Papers Developers
 */

#include "pps-sandboxed-document-factory.h"
#include "config.h"
#include "papers-document-dbus.h"
#include "papers-page-dbus.h"
#include "pps-sandboxed-page.h"
#include "process-utils.h"
#include <gio/gio.h>
#include <glib.h>
#include <signal.h>
#include <unistd.h>

struct _PpsSandboxedDocument {
	GDBusProxy *proxy;
	gchar *object_path;
	gint n_pages; /* Cached page count */
	GPid sidecar_pid;
};

struct _PpsSandboxedPage {
	GDBusProxy *proxy;
	gchar *object_path;
	gint page_number;
};

static guint document_process_id = 0;

typedef struct {
	gchar *uri;
	gchar *file_path;
	gchar *bus_name;
	gchar *object_path;
	guint process_id;
	pid_t sidecar_pid;
	GDBusConnection *connection;
	PpsSandboxedDocument *document_proxy;
	guint connection_timeout_id;
	guint max_retries;
	guint current_retry;
} SandboxedDocumentTaskData;

static void sandboxed_document_task_data_free (SandboxedDocumentTaskData *data);
static void spawn_sidecar_process (GTask *task);
static gboolean try_connect_to_sidecar (gpointer user_data);
static void on_document_proxy_ready (GObject *source, GAsyncResult *result, gpointer user_data);
static void on_get_npages_test (GObject *source, GAsyncResult *result, gpointer user_data);
static gchar *uri_to_file_path (const gchar *uri);
static gchar *generate_bus_name (guint process_id);
static gchar *generate_object_path (guint process_id);

static void
sandboxed_document_task_data_free (SandboxedDocumentTaskData *data)
{
	if (!data)
		return;

	g_free (data->uri);
	g_free (data->file_path);
	g_free (data->bus_name);
	g_free (data->object_path);

	if (data->connection_timeout_id > 0) {
		g_source_remove (data->connection_timeout_id);
	}

	if (data->connection) {
		g_object_unref (data->connection);
	}

	if (data->document_proxy) {
		g_object_unref (data->document_proxy);
	}

	g_free (data);
}

void
pps_sandboxed_document_factory_get_document_async (const gchar *uri,
                                                   GCancellable *cancellable,
                                                   GAsyncReadyCallback callback,
                                                   gpointer user_data)
{
	g_return_if_fail (uri != NULL);
	g_return_if_fail (callback != NULL);

	GTask *task = g_task_new (NULL, cancellable, callback, user_data);
	g_task_set_source_tag (task, pps_sandboxed_document_factory_get_document_async);

	gchar *file_path = uri_to_file_path (uri);
	if (!file_path) {
		g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
		                         "URI is not a local file: %s", uri);
		g_object_unref (task);
		return;
	}

	if (!g_file_test (file_path, G_FILE_TEST_EXISTS)) {
		g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
		                         "File does not exist: %s", file_path);
		g_free (file_path);
		g_object_unref (task);
		return;
	}

	SandboxedDocumentTaskData *data = g_new0 (SandboxedDocumentTaskData, 1);
	data->uri = g_strdup (uri);
	data->file_path = file_path;
	data->max_retries = 10; /* Retry connection up to 10 times */
	data->current_retry = 0;

	document_process_id++;
	data->process_id = document_process_id;
	data->bus_name = generate_bus_name (data->process_id);
	data->object_path = generate_object_path (data->process_id);

	g_task_set_task_data (task, data, (GDestroyNotify) sandboxed_document_task_data_free);

	g_debug ("Starting sandboxed document creation for: %s", uri);
	g_debug ("Process ID: %u, Bus name: %s, Object path: %s",
	         data->process_id, data->bus_name, data->object_path);

	spawn_sidecar_process (task);
}

PpsSandboxedDocument *
pps_sandboxed_document_factory_get_document_finish (GAsyncResult *result,
                                                    GError **error)
{
	g_return_val_if_fail (G_IS_TASK (result), NULL);

	GTask *task = G_TASK (result);

	/* Check if task completed with error */
	if (g_task_had_error (task)) {
		return NULL; /* Error will be set by g_task_propagate_pointer */
	}

	PpsSandboxedDocument *document = g_task_propagate_pointer (task, error);
	return document;
}

static void
spawn_sidecar_process (GTask *task)
{
	SandboxedDocumentTaskData *data = g_task_get_task_data (task);

	g_debug ("Spawning sidecar process for: %s", data->file_path);

	g_autofree gchar *document_process_path = g_build_filename (PPS_LIBEXECDIR, "document-process", NULL);

	if (!g_file_test (document_process_path, G_FILE_TEST_IS_EXECUTABLE)) {
		g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
		                         "document-process executable not found at: %s", document_process_path);
		g_object_unref (task);
		return;
	}

	g_autofree gchar *process_id_str = g_strdup_printf ("%u", data->process_id);
	gchar *argv[] = {
		document_process_path,
		process_id_str,
		data->file_path,
		NULL
	};

	GError *spawn_error = NULL;
	gboolean success = g_spawn_async (
	    NULL, argv, NULL,
	    G_SPAWN_DO_NOT_REAP_CHILD,
	    NULL, NULL, &data->sidecar_pid, &spawn_error);

	if (!success) {
		g_task_return_error (task, spawn_error);
		g_object_unref (task);
		return;
	}

	g_debug ("Spawned sidecar process with PID: %d", data->sidecar_pid);

	data->connection_timeout_id = g_timeout_add (500, try_connect_to_sidecar, task);
}

static gboolean
try_connect_to_sidecar (gpointer user_data)
{
	GTask *task = G_TASK (user_data);
	SandboxedDocumentTaskData *data = g_task_get_task_data (task);

	data->current_retry++;
	g_debug ("Attempting to connect to sidecar (attempt %u/%u)", data->current_retry, data->max_retries);

	if (data->current_retry > data->max_retries) {
		g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_TIMED_OUT,
		                         "Failed to connect to sidecar process after %u attempts", data->max_retries);
		g_object_unref (task);
		return G_SOURCE_REMOVE;
	}

	GError *error = NULL;
	data->connection = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
	if (!data->connection) {
		g_debug ("Failed to get session bus: %s", error->message);
		g_error_free (error);
		return G_SOURCE_CONTINUE;
	}

	pps_sandboxed_document_proxy_new (
	    data->connection,
	    G_DBUS_PROXY_FLAGS_NONE,
	    data->bus_name,
	    data->object_path,
	    g_task_get_cancellable (task),
	    on_document_proxy_ready,
	    task);

	data->connection_timeout_id = 0;
	return G_SOURCE_REMOVE;
}

static void
on_document_proxy_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
	GTask *task = G_TASK (user_data);
	SandboxedDocumentTaskData *data = g_task_get_task_data (task);
	GError *error = NULL;

	data->document_proxy = pps_sandboxed_document_proxy_new_finish (result, &error);

	if (error) {
		g_debug ("Failed to create document proxy (attempt %u): %s", data->current_retry, error->message);

		if (data->current_retry < data->max_retries) {
			g_error_free (error);
			data->connection_timeout_id = g_timeout_add (500, try_connect_to_sidecar, task);
			return;
		}

		g_task_return_error (task, error);
		g_object_unref (task);
		return;
	}

	g_debug ("Document proxy created successfully");

	pps_sandboxed_document_call_get_npages (
	    data->document_proxy,
	    g_task_get_cancellable (task),
	    on_get_npages_test,
	    task);
}

static void
on_get_npages_test (GObject *source, GAsyncResult *result, gpointer user_data)
{
	GTask *task = G_TASK (user_data);
	SandboxedDocumentTaskData *data = g_task_get_task_data (task);
	GError *error = NULL;
	gint npages;

	gboolean success = pps_sandboxed_document_call_get_npages_finish (
	    data->document_proxy, &npages, result, &error);

	if (!success || error) {
		g_debug ("GetNPages test failed: %s", error ? error->message : "Unknown error");
		g_task_return_error (task, error ? error : g_error_new (G_IO_ERROR, G_IO_ERROR_FAILED, "GetNPages test failed"));
		g_object_unref (task);
		return;
	}

	g_debug ("GetNPages test successful: document has %d pages", npages);

	PpsSandboxedDocument *proxy = g_steal_pointer (&data->document_proxy);
	g_task_return_pointer (task, proxy, g_object_unref);
	g_object_unref (task);
}

static gchar *
uri_to_file_path (const gchar *uri)
{
	if (g_str_has_prefix (uri, "file://")) {
		GFile *file = g_file_new_for_uri (uri);
		gchar *path = g_file_get_path (file);
		g_object_unref (file);
		return path;
	}

	/* If it's already a file path, return a copy */
	if (g_path_is_absolute (uri)) {
		return g_strdup (uri);
	}

	return NULL;
}

static gchar *
generate_bus_name (guint process_id)
{
#ifdef PROFILE
	if (g_str_equal (PROFILE, ".Devel")) {
		return g_strdup_printf ("org.gnome.Papers.Devel.Doc%u", process_id);
	}
#endif
	return g_strdup_printf ("org.gnome.Papers.Doc%u", process_id);
}

static gchar *
generate_object_path (guint process_id)
{
	return g_strdup_printf ("/org/gnome/Papers/Doc%u", process_id);
}

typedef struct {
	PpsSandboxedDocument *document;
	gint page_num;
	gchar *page_path;
	PpsSandboxedPage *page_proxy;
} DocumentGetPageTaskData;

static void document_get_page_task_data_free (DocumentGetPageTaskData *data);
static void on_document_get_page_dbus_ready (GObject *source, GAsyncResult *result, gpointer user_data);
static void on_page_proxy_created (GObject *source, GAsyncResult *result, gpointer user_data);

static void
document_get_page_task_data_free (DocumentGetPageTaskData *data)
{
	if (!data)
		return;

	if (data->document)
		g_object_unref (data->document);
	if (data->page_proxy)
		g_object_unref (data->page_proxy);
	g_free (data->page_path);
	g_free (data);
}

void
pps_sandboxed_document_get_page_async (PpsSandboxedDocument *document,
                                       gint page_num,
                                       GCancellable *cancellable,
                                       GAsyncReadyCallback callback,
                                       gpointer user_data)
{
	g_return_if_fail (PPS_IS_SANDBOXED_DOCUMENT (document));
	g_return_if_fail (callback != NULL);

	g_debug ("Starting GetPage async for page %d", page_num);

	GTask *task = g_task_new (document, cancellable, callback, user_data);
	g_task_set_source_tag (task, pps_sandboxed_document_get_page_async);

	DocumentGetPageTaskData *data = g_new0 (DocumentGetPageTaskData, 1);
	data->document = g_object_ref (document);
	data->page_num = page_num;

	g_task_set_task_data (task, data, (GDestroyNotify) document_get_page_task_data_free);

	g_debug ("Calling D-Bus GetPage method for page %d", page_num);

	pps_sandboxed_document_call_get_page (
	    document, page_num, cancellable, on_document_get_page_dbus_ready, task);
}

PpsSandboxedPage *
pps_sandboxed_document_get_page_finish (GAsyncResult *result,
                                        GError **error)
{
	g_debug ("GetPage finish called with result: %p (type: %s)",
	         result, result ? G_OBJECT_TYPE_NAME (result) : "NULL");

	g_return_val_if_fail (G_IS_TASK (result), NULL);

	return g_task_propagate_pointer (G_TASK (result), error);
}

static void
on_document_get_page_dbus_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
	GTask *task = G_TASK (user_data);
	DocumentGetPageTaskData *data = g_task_get_task_data (task);
	PpsSandboxedDocument *document = PPS_SANDBOXED_DOCUMENT (source);
	GError *error = NULL;

	g_debug ("GetPage D-Bus call completed, processing result...");

	if (!pps_sandboxed_document_call_get_page_finish (document, &data->page_path, result, &error)) {
		g_debug ("GetPage D-Bus call failed: %s", error ? error->message : "Unknown error");
		g_task_return_error (task, error);
		g_object_unref (task);
		return;
	}

	g_debug ("GetPage successful, page path: %s", data->page_path);

	GDBusConnection *connection = g_dbus_proxy_get_connection (G_DBUS_PROXY (document));
	const gchar *bus_name = g_dbus_proxy_get_name (G_DBUS_PROXY (document));

	g_debug ("Creating page proxy for bus: %s, path: %s", bus_name, data->page_path);

	pps_sandboxed_page_proxy_new (
	    connection,
	    G_DBUS_PROXY_FLAGS_NONE,
	    bus_name,
	    data->page_path,
	    g_task_get_cancellable (task),
	    on_page_proxy_created,
	    task);
}

static void
on_page_proxy_created (GObject *source, GAsyncResult *result, gpointer user_data)
{
	GTask *task = G_TASK (user_data);
	DocumentGetPageTaskData *data = g_task_get_task_data (task);
	GError *error = NULL;

	g_debug ("Page proxy creation completed, processing result...");

	data->page_proxy = pps_sandboxed_page_proxy_new_finish (result, &error);

	if (error) {
		g_debug ("Page proxy creation failed: %s", error ? error->message : "Unknown error");
		g_task_return_error (task, error);
		g_object_unref (task);
		return;
	}

	g_debug ("Page proxy created successfully");

	PpsSandboxedPage *proxy = g_steal_pointer (&data->page_proxy);
	g_task_return_pointer (task, proxy, g_object_unref);
	g_object_unref (task);
}

void
pps_sandboxed_document_get_n_pages_async (PpsSandboxedDocument *document,
                                          GCancellable *cancellable,
                                          GAsyncReadyCallback callback,
                                          gpointer user_data)
{
	g_return_if_fail (PPS_IS_SANDBOXED_DOCUMENT (document));
	g_return_if_fail (callback != NULL);

	pps_sandboxed_document_call_get_npages (document, cancellable, callback, user_data);
}

gboolean
pps_sandboxed_document_get_n_pages_finish (GAsyncResult *result,
                                           gint *n_pages,
                                           GError **error)
{
	return pps_sandboxed_document_call_get_npages_finish (
	    PPS_SANDBOXED_DOCUMENT (g_async_result_get_source_object (result)),
	    n_pages, result, error);
}
