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

/* Debug utilities */
PPS_PUBLIC
void process_utils_log_process_info (const gchar *process_type, guint process_id, const gchar *document_path);

G_END_DECLS
