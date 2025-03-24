// SPDX-License-Identifier: GPL-2.0-or-later
/* pps-document-print.c
 *  this file is part of papers, a gnome document_links viewer
 *
 * Copyright (C) 2009 Carlos Garcia Campos  <carlosgc@gnome.org>
 */

#include "config.h"

#include "pps-document-print.h"
#include "pps-document.h"

G_DEFINE_INTERFACE (PpsDocumentPrint, pps_document_print, 0)

static void
pps_document_print_default_init (PpsDocumentPrintInterface *klass)
{
}

static void
pps_document_print_from_renderer (PpsDocumentPrint *document_print,
                                  PpsPage *page,
                                  cairo_t *cr)
{
	PpsDocument *document = PPS_DOCUMENT (document_print);
	g_autoptr (PpsRenderContext) rc = NULL;
	cairo_surface_t *surface;
	double width, height;

	pps_document_get_page_size (document, page->index, &width, &height);

	rc = pps_render_context_new (page, 0, 1.0, PPS_RENDER_ANNOTS_PRINT_ALL);

	pps_render_context_set_target_size (rc, width, height);

	surface = pps_document_render (PPS_DOCUMENT (document_print), rc);

	cairo_set_source_surface (cr, surface, 0, 0);
	cairo_paint (cr);

	cairo_surface_destroy (surface);
}

void
pps_document_print_print_page (PpsDocumentPrint *document_print,
                               PpsPage *page,
                               cairo_t *cr)
{
	PpsDocumentPrintInterface *iface = PPS_DOCUMENT_PRINT_GET_IFACE (document_print);

	if (iface->print_page) {
		iface->print_page (document_print, page, cr);
		return;
	}

	pps_document_print_from_renderer (document_print, page, cr);
}
