#define _GNU_SOURCE /* for memfd_create */
#include "shared-memory.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

gint
create_shared_memory_from_surface (cairo_surface_t *surface,
                                   gint *width,
                                   gint *height,
                                   gint *stride,
                                   gint *format,
                                   guint64 *data_size)
{
	g_return_val_if_fail (surface != NULL, -1);
	g_return_val_if_fail (width != NULL, -1);
	g_return_val_if_fail (height != NULL, -1);
	g_return_val_if_fail (stride != NULL, -1);
	g_return_val_if_fail (format != NULL, -1);
	g_return_val_if_fail (data_size != NULL, -1);

	/* Get surface properties */
	*width = cairo_image_surface_get_width (surface);
	*height = cairo_image_surface_get_height (surface);
	*stride = cairo_image_surface_get_stride (surface);
	*format = cairo_image_surface_get_format (surface);

	/* Calculate total size needed */
	guint64 image_data_size = *stride * *height;
	*data_size = sizeof (SharedMemoryHeader) + image_data_size;

	g_debug ("Creating shared memory: %dx%d, stride=%d, format=%d, total_size=%lu",
	         *width, *height, *stride, *format, *data_size);

	/* Create anonymous file descriptor */
	gint memfd = memfd_create ("papers-render", MFD_CLOEXEC);
	if (memfd == -1) {
		g_warning ("Failed to create memfd: %s", strerror (errno));
		return -1;
	}

	/* Set file size */
	if (ftruncate (memfd, *data_size) == -1) {
		g_warning ("Failed to set memfd size: %s", strerror (errno));
		close (memfd);
		return -1;
	}

	/* Map memory */
	gpointer mapped = mmap (NULL, *data_size, PROT_READ | PROT_WRITE, MAP_SHARED, memfd, 0);
	if (mapped == MAP_FAILED) {
		g_warning ("Failed to map memfd: %s", strerror (errno));
		close (memfd);
		return -1;
	}

	/* Write header */
	SharedMemoryHeader *header = (SharedMemoryHeader *) mapped;
	header->width = *width;
	header->height = *height;
	header->stride = *stride;
	header->format = *format;
	header->data_size = *data_size;
	memset (header->reserved, 0, sizeof (header->reserved));

	/* Copy surface data */
	const guchar *surface_data = cairo_image_surface_get_data (surface);
	if (surface_data) {
		memcpy ((guchar *) mapped + sizeof (SharedMemoryHeader), surface_data, image_data_size);
		g_debug ("Copied %lu bytes of surface data to shared memory", image_data_size);

		/* DEBUG: Write the surface to a PNG file for inspection */
		const char *debug_png = "./debug_shared_memory_surface.png";
		cairo_status_t status = cairo_surface_write_to_png (surface, debug_png);
		if (status == CAIRO_STATUS_SUCCESS) {
			g_debug ("Wrote debug PNG to %s", debug_png);
		} else {
			g_debug ("Failed to write debug PNG: %s", cairo_status_to_string (status));
		}
	} else {
		g_warning ("Failed to get surface data");
		munmap (mapped, *data_size);
		close (memfd);
		return -1;
	}

	/* Unmap memory (keep file descriptor open for passing) */
	munmap (mapped, *data_size);

	g_debug ("Successfully created shared memory fd=%d", memfd);
	return memfd;
}

cairo_surface_t *
read_surface_from_shared_memory (gint memfd,
                                 gint width,
                                 gint height,
                                 gint stride,
                                 gint format,
                                 guint64 data_size)
{
	g_return_val_if_fail (memfd >= 0, NULL);
	g_return_val_if_fail (width > 0, NULL);
	g_return_val_if_fail (height > 0, NULL);
	g_return_val_if_fail (stride > 0, NULL);
	g_return_val_if_fail (data_size > sizeof (SharedMemoryHeader), NULL);

	g_debug ("Reading surface from shared memory: fd=%d, %dx%d, stride=%d, format=%d, size=%lu",
	         memfd, width, height, stride, format, data_size);

	/* Map memory */
	gpointer mapped = mmap (NULL, data_size, PROT_READ, MAP_SHARED, memfd, 0);
	if (mapped == MAP_FAILED) {
		g_warning ("Failed to map shared memory: %s", strerror (errno));
		return NULL;
	}

	/* Verify header */
	SharedMemoryHeader *header = (SharedMemoryHeader *) mapped;
	if (header->width != width || header->height != height ||
	    header->stride != stride || header->format != format ||
	    header->data_size != data_size) {
		g_warning ("Shared memory header mismatch");
		munmap (mapped, data_size);
		return NULL;
	}

	/* Create Cairo surface with copied data */
	guint64 image_data_size = stride * height;
	guchar *image_data = g_malloc (image_data_size);
	memcpy (image_data, (guchar *) mapped + sizeof (SharedMemoryHeader), image_data_size);

	cairo_surface_t *surface = cairo_image_surface_create_for_data (
	    image_data, format, width, height, stride);

	if (cairo_surface_status (surface) != CAIRO_STATUS_SUCCESS) {
		g_warning ("Failed to create Cairo surface: %s",
		           cairo_status_to_string (cairo_surface_status (surface)));
		g_free (image_data);
		munmap (mapped, data_size);
		return NULL;
	}

	/* Set up cleanup callback to free image data when surface is destroyed */
	static cairo_user_data_key_t data_key;
	cairo_surface_set_user_data (surface, &data_key, image_data, g_free);

	/* Unmap shared memory */
	munmap (mapped, data_size);

	g_debug ("Successfully created Cairo surface from shared memory");
	return surface;
}
