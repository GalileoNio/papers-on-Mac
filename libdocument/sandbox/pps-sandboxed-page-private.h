/* SPDX-License-Identifier: GPL-2.0-or-later */
/* pps-sandboxed-page-private.h - Private declarations for sandboxed page implementation
 *
 * Copyright (C) 2025 The Papers Developers
 */

#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

/**
 * PpsSandboxedPage:
 *
 * Private structure for sandboxed page proxy objects.
 * This contains the internal implementation details and should not
 * be accessed directly by client code.
 */
struct _PpsSandboxedPage {
	GDBusProxy *proxy;
	gchar *object_path;
	gint page_number;
};

G_END_DECLS
