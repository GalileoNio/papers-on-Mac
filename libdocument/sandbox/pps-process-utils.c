/* SPDX-License-Identifier: GPL-2.0-or-later */
/* pps-process-utils.c - Common utilities for document processes
 *
 * Copyright (C) 2025 The Papers Developers
 */

#include "pps-process-utils.h"
#include <pps-document-factory.h>
#include <pps-init.h>
#include <unistd.h>

/**
 * process_utils_parse_args:
 * @argc: argument count
 * @argv: argument vector
 *
 * Parse command line arguments for document processes using GOptionContext.
 * Supports both new format (process_id document_path) and legacy formats.
 *
 * Returns: (transfer full): parsed arguments, or %NULL on error
 */
ProcessArgs *
process_utils_parse_args (int argc, char *argv[])
{
	ProcessArgs *args = g_new0 (ProcessArgs, 1);
	GError *error = NULL;
	gchar *dbus_path = NULL;
	gchar **remaining_files = NULL;

	if (argc == 3) {
		guint process_id = g_ascii_strtoull (argv[1], NULL, 10);
		if (process_id > 0) {
			args->process_id = process_id;
			args->document_path = g_strdup (argv[2]);
			args->dbus_path = process_utils_generate_dbus_path (process_id);
			g_debug ("Parsed new format: process_id=%u, document_path=%s",
			         args->process_id, args->document_path);
			return args;
		}
	}

	GOptionEntry entries[] = {
		{ "dbus-path", 'd', 0, G_OPTION_ARG_STRING, &dbus_path,
		  "D-Bus object path for this document process", "PATH" },
		{ "process-id", 'p', 0, G_OPTION_ARG_INT, &args->process_id,
		  "Process identifier for generating D-Bus paths", "ID" },
		{ G_OPTION_REMAINING, 0, 0, G_OPTION_ARG_FILENAME_ARRAY, &remaining_files,
		  "Document files to process", "[FILE...]" },
		G_OPTION_ENTRY_NULL
	};

	GOptionContext *context = g_option_context_new ("- Papers document backend process");
	g_option_context_set_description (context,
	                                  "This process handles document operations for the Papers application "
	                                  "in an isolated environment for security and stability.");
	g_option_context_add_main_entries (context, entries, NULL);
	g_option_context_set_help_enabled (context, TRUE);

	if (!g_option_context_parse (context, &argc, &argv, &error)) {
		g_debug ("ERROR: Failed to parse command line options: %s", error->message);
		g_error_free (error);
		g_option_context_free (context);
		process_args_free (args);
		return NULL;
	}

	g_option_context_free (context);

	if (remaining_files && remaining_files[0]) {
		args->document_path = g_strdup (remaining_files[0]);
		if (remaining_files[1]) {
			g_debug ("WARNING: Multiple document files provided, using first: %s",
			         args->document_path);
		}
	}

	if (dbus_path) {
		args->dbus_path = g_strdup (dbus_path);
	} else {
		args->dbus_path = process_utils_generate_dbus_path (args->process_id);
	}

	g_debug ("Parsed using GOptionContext: process_id=%u, document_path=%s, dbus_path=%s",
	         args->process_id, args->document_path, args->dbus_path);

	g_free (dbus_path);
	g_strfreev (remaining_files);

	if (!args->document_path) {
		g_debug ("ERROR: No document path provided");
		process_args_free (args);
		return NULL;
	}

	return args;
}

/**
 * process_args_free:
 * @args: arguments to free
 *
 * Free ProcessArgs structure and its contents.
 */
void
process_args_free (ProcessArgs *args)
{
	if (!args)
		return;

	g_free (args->document_path);
	g_free (args->dbus_path);
	g_free (args);
}

/**
 * process_utils_generate_dbus_path:
 * @process_id: process identifier
 *
 * Generate a D-Bus object path for the given process ID.
 *
 * Returns: (transfer full): D-Bus path string
 */
gchar *
process_utils_generate_dbus_path (guint process_id)
{
	if (process_id == 0) {
		/* Default path for legacy processes */
		return g_strdup ("/org/gnome/Papers/DocumentProcessor");
	}
	return g_strdup_printf ("/org/gnome/Papers/Doc%u", process_id);
}

/**
 * process_utils_extract_dbus_path_from_args:
 * @argc: argument count
 * @argv: argument vector
 *
 * Extract D-Bus path from legacy command line arguments.
 *
 * Returns: (transfer full): D-Bus path or %NULL if not found
 */
gchar *
process_utils_extract_dbus_path_from_args (int argc, char *argv[])
{
	for (int i = 1; i < argc - 1; i++) {
		if (g_strcmp0 (argv[i], "--dbus-path") == 0) {
			return g_strdup (argv[i + 1]);
		}
	}
	return NULL;
}

/**
 * process_utils_log_process_info:
 * @process_type: type of process (e.g., "document-process", "client")
 * @process_id: process identifier
 * @document_path: path to document being processed
 *
 * Log process startup information.
 */
void
process_utils_log_process_info (const gchar *process_type, guint process_id, const gchar *document_path)
{
	g_debug ("=== %s STARTED ===", process_type ? process_type : "PROCESS");
	g_debug ("  Process ID: %u", process_id);
	g_debug ("  PID: %d", getpid ());
	if (document_path) {
		g_debug ("  Document: %s", document_path);
	}
	g_debug ("  D-Bus path: %s", process_utils_generate_dbus_path (process_id));
}
