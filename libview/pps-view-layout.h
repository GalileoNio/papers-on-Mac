// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2025 Qiu Wenbo <qiuwenbo@gnome.org>

#pragma once

#include <papers-document.h>
#if !defined(__PPS_PAPERS_VIEW_H_INSIDE__) && !defined(PAPERS_COMPILATION)
#error "Only <papers-view.h> can be included directly."
#endif

#include <gtk/gtk.h>

#include "context/pps-document-model.h"
#include "context/pps-search-context.h"

G_BEGIN_DECLS

#define PPS_TYPE_VIEW_LAYOUT (pps_view_layout_get_type ())

G_DECLARE_FINAL_TYPE (PpsViewLayout, pps_view_layout, PPS, VIEW_LAYOUT, GtkLayoutManager)

struct _PpsViewLayout {
	GtkLayoutManager parent_instance;
};

void
pps_view_layout_get_page_extents (PpsViewLayout *layout,
                                  gint page,
                                  GdkRectangle *page_area);

void
pps_view_layout_set_model (PpsViewLayout *layout,
                           PpsDocumentModel *model);

void
pps_view_layout_size_request (PpsViewLayout *layout);

void
pps_view_layout_get_requisition (PpsViewLayout *layout,
                                 GtkRequisition *requisition);

typedef struct _PpsHeightToPageCache {
	gint rotation;
	gboolean dual_even_left;
	gdouble *height_to_page;
	gdouble *dual_height_to_page;
} PpsHeightToPageCache;

G_END_DECLS
