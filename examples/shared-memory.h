#pragma once

#include <cairo.h>
#include <gio/gio.h>
#include <glib.h>

G_BEGIN_DECLS

typedef struct {
	gint width;
	gint height;
	gint stride;
	gint format; /* Cairo format */
	guint64 data_size;
	gchar reserved[40]; /* For future use */
} SharedMemoryHeader;

/* Create shared memory from Cairo surface */
gint create_shared_memory_from_surface (cairo_surface_t *surface,
                                        gint *width,
                                        gint *height,
                                        gint *stride,
                                        gint *format,
                                        guint64 *data_size);

/* Read Cairo surface data from shared memory */
cairo_surface_t *read_surface_from_shared_memory (gint memfd,
                                                  gint width,
                                                  gint height,
                                                  gint stride,
                                                  gint format,
                                                  guint64 data_size);

G_END_DECLS
