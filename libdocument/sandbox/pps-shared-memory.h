#pragma once

#if !defined(__PPS_PAPERS_DOCUMENT_H_INSIDE__) && !defined(PAPERS_COMPILATION)
#error "Only <papers-document.h> can be included directly."
#endif

#include <cairo.h>
#include <gio/gio.h>
#include <glib.h>
#include <pps-macros.h>

G_BEGIN_DECLS

typedef struct {
	gint width;
	gint height;
	gint stride;
	gint format; /* Cairo format */
	guint64 data_size;
	gchar reserved[40]; /* For future use */
} SharedMemoryHeader;

/* Create Cairo surface with shared memory backing - unified function for both cases */
PPS_PUBLIC
cairo_surface_t *create_surface_from_shared_memory (gint memfd, /* -1 to create new, >=0 to use existing */
                                                    gint width,
                                                    gint height,
                                                    cairo_format_t format,
                                                    gint *out_memfd, /* receives new fd if memfd was -1 */
                                                    gint *out_stride,
                                                    guint64 *out_data_size);

/* Export Cairo surface to PNG file for testing/debugging */
PPS_PUBLIC
gboolean write_surface_to_png (cairo_surface_t *surface, const gchar *filename);

G_END_DECLS
