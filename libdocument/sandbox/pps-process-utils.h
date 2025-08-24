/* SPDX-License-Identifier: GPL-2.0-or-later */
/* pps-process-utils.h - Common utilities for document processes
 *
 * Copyright (C) 2025 The Papers Developers
 */

#pragma once

#if !defined(__PPS_PAPERS_DOCUMENT_H_INSIDE__) && !defined(PAPERS_COMPILATION)
#error "Only <papers-document.h> can be included directly."
#endif

#include <gio/gio.h>
#include <glib.h>
#include <pps-document.h>
#include <pps-macros.h>

G_BEGIN_DECLS

/* Common initialization */
PPS_PUBLIC
gboolean process_utils_init_papers (void);

/* Argument parsing utilities */
typedef struct {
	guint process_id;
	gchar *document_path;
	gchar *dbus_path;
} ProcessArgs;

PPS_PUBLIC
ProcessArgs *process_utils_parse_args (int argc, char *argv[]);
PPS_PUBLIC
void process_args_free (ProcessArgs *args);

/* D-Bus path utilities */
PPS_PUBLIC
gchar *process_utils_generate_dbus_path (guint process_id);
PPS_PUBLIC
gchar *process_utils_extract_dbus_path_from_args (int argc, char *argv[]);

/* Document loading utilities */
PPS_PUBLIC
PpsDocument *process_utils_load_document (const gchar *document_path);

/* Main loop utilities */
PPS_PUBLIC
GMainLoop *process_utils_create_main_loop (void);
PPS_PUBLIC
void process_utils_cleanup_main_loop (GMainLoop *loop);

/* Common signal handlers */
PPS_PUBLIC
void process_utils_setup_signal_handlers (GMainLoop *loop);

/* Debug utilities */
PPS_PUBLIC
void process_utils_log_process_info (const gchar *process_type, guint process_id, const gchar *document_path);

G_END_DECLS
