#define _GNU_SOURCE /* for memfd_create */
#include "pps-shared-memory.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

/* User data key for cleanup callback */
static cairo_user_data_key_t shared_memory_key;

/* Cleanup function called when Cairo surface is destroyed */
static void
shared_memory_cleanup (void *data)
{
	struct {
		gpointer mapped;
		guint64 size;
		gint memfd;
		gboolean should_close_fd;
	} *cleanup_data = data;

	if (cleanup_data) {
		if (cleanup_data->mapped && cleanup_data->mapped != MAP_FAILED) {
			munmap (cleanup_data->mapped, cleanup_data->size);
		}
		if (cleanup_data->should_close_fd && cleanup_data->memfd >= 0) {
			close (cleanup_data->memfd);
		}
		g_free (cleanup_data);
	}
}

cairo_surface_t *
create_surface_from_shared_memory (gint memfd, /* -1 to create new, >=0 to use existing */
                                   gint width,
                                   gint height,
                                   cairo_format_t format,
                                   gint *out_memfd, /* receives new fd if memfd was -1 */
                                   gint *out_stride,
                                   guint64 *out_data_size)
{
	g_return_val_if_fail (width > 0, NULL);
	g_return_val_if_fail (height > 0, NULL);

	gint stride = cairo_format_stride_for_width (format, width);
	if (stride <= 0) {
		g_warning ("Invalid stride calculated for format %d and width %d", format, width);
		return NULL;
	}

	guint64 image_data_size = stride * height;
	guint64 total_size = sizeof (SharedMemoryHeader) + image_data_size;

	gint fd_to_use;
	gpointer mapped;
	gboolean is_new_fd = (memfd == -1);

	if (is_new_fd) {
		/* Server side: create new shared memory */
		g_debug ("Creating new shared memory: %dx%d, stride=%d, format=%d, total_size=%lu",
		         width, height, stride, format, total_size);

		/* Create anonymous file descriptor */
		fd_to_use = memfd_create ("papers-render", MFD_CLOEXEC);
		if (fd_to_use == -1) {
			g_warning ("Failed to create memfd: %s", strerror (errno));
			return NULL;
		}

		/* Set file size */
		if (ftruncate (fd_to_use, total_size) == -1) {
			g_warning ("Failed to set memfd size: %s", strerror (errno));
			close (fd_to_use);
			return NULL;
		}

		/* Map memory for read/write */
		mapped = mmap (NULL, total_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd_to_use, 0);
		if (mapped == MAP_FAILED) {
			g_warning ("Failed to map memfd: %s", strerror (errno));
			close (fd_to_use);
			return NULL;
		}

		/* Write header */
		SharedMemoryHeader *header = (SharedMemoryHeader *) mapped;
		header->width = width;
		header->height = height;
		header->stride = stride;
		header->format = format;
		header->data_size = total_size;
		memset (header->reserved, 0, sizeof (header->reserved));

		/* Return the new fd to caller */
		if (out_memfd)
			*out_memfd = fd_to_use;
	} else {
		/* Client side: use existing shared memory */
		g_debug ("Using existing shared memory: fd=%d, %dx%d, stride=%d, format=%d, size=%lu",
		         memfd, width, height, stride, format, total_size);

		fd_to_use = memfd;

		/* Map memory for read-only */
		mapped = mmap (NULL, total_size, PROT_READ, MAP_SHARED, fd_to_use, 0);
		if (mapped == MAP_FAILED) {
			g_warning ("Failed to map shared memory: %s", strerror (errno));
			return NULL;
		}

		/* Verify header */
		SharedMemoryHeader *header = (SharedMemoryHeader *) mapped;
		if (header->width != width || header->height != height ||
		    header->stride != stride || header->format != format ||
		    header->data_size != total_size) {
			g_warning ("Shared memory header mismatch: got %dx%d stride=%d fmt=%d size=%lu, expected %dx%d stride=%d fmt=%d size=%lu",
			           header->width, header->height, header->stride, header->format, header->data_size,
			           width, height, stride, format, total_size);
			munmap (mapped, total_size);
			return NULL;
		}
	}

	/* Return calculated values to caller */
	if (out_stride)
		*out_stride = stride;
	if (out_data_size)
		*out_data_size = total_size;

	/* Get pointer to image data (after header) */
	guchar *image_data = (guchar *) mapped + sizeof (SharedMemoryHeader);

	/* Create Cairo surface backed by the shared memory */
	cairo_surface_t *surface = cairo_image_surface_create_for_data (
	    image_data, format, width, height, stride);

	if (cairo_surface_status (surface) != CAIRO_STATUS_SUCCESS) {
		g_warning ("Failed to create Cairo surface: %s",
		           cairo_status_to_string (cairo_surface_status (surface)));
		munmap (mapped, total_size);
		if (is_new_fd)
			close (fd_to_use);
		return NULL;
	}

	/* Set up cleanup callback */
	struct {
		gpointer mapped;
		guint64 size;
		gint memfd;
		gboolean should_close_fd;
	} *cleanup_data = g_malloc (sizeof (*cleanup_data));

	cleanup_data->mapped = mapped;
	cleanup_data->size = total_size;
	cleanup_data->memfd = is_new_fd ? -1 : fd_to_use; /* Don't close new fd in cleanup */
	cleanup_data->should_close_fd = !is_new_fd;       /* Only close fd if it wasn't created by us */

	cairo_surface_set_user_data (surface, &shared_memory_key, cleanup_data, shared_memory_cleanup);

	g_debug ("Successfully created Cairo surface with shared memory fd=%d", fd_to_use);
	return surface;
}

/* Export Cairo surface to PNG file for testing/debugging */
gboolean
write_surface_to_png (cairo_surface_t *surface, const gchar *filename)
{
	g_return_val_if_fail (surface != NULL, FALSE);
	g_return_val_if_fail (filename != NULL, FALSE);

	cairo_status_t status = cairo_surface_write_to_png (surface, filename);
	if (status != CAIRO_STATUS_SUCCESS) {
		g_warning ("Failed to write surface to PNG '%s': %s",
		           filename, cairo_status_to_string (status));
		return FALSE;
	}

	g_debug ("Successfully wrote surface to PNG: %s", filename);
	return TRUE;
}
