/* SPDX-License-Identifier: GPL-2.0-or-later */
/* process-utils.h - Common utilities for document processes
 *
 * Copyright (C) 2024 The Papers Developers
 */

#ifndef PROCESS_UTILS_H
#define PROCESS_UTILS_H

#include <gio/gio.h>
#include <glib.h>
#include <pps-document.h>

G_BEGIN_DECLS

/* Common initialization */
gboolean process_utils_init_papers (void);

/* Argument parsing utilities */
typedef struct {
	guint process_id;
	gchar *document_path;
	gchar *dbus_path;
} ProcessArgs;

ProcessArgs *process_utils_parse_args (int argc, char *argv[]);
void process_args_free (ProcessArgs *args);

/* D-Bus path utilities */
gchar *process_utils_generate_dbus_path (guint process_id);
gchar *process_utils_extract_dbus_path_from_args (int argc, char *argv[]);

/* Document loading utilities */
PpsDocument *process_utils_load_document (const gchar *document_path);

/* Main loop utilities */
GMainLoop *process_utils_create_main_loop (void);
void process_utils_cleanup_main_loop (GMainLoop *loop);

/* Common signal handlers */
void process_utils_setup_signal_handlers (GMainLoop *loop);

/* Debug utilities */
void process_utils_log_process_info (const gchar *process_type, guint process_id, const gchar *document_path);

G_END_DECLS

#endif /* PROCESS_UTILS_H */
