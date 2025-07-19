/* SPDX-License-Identifier: GPL-2.0-or-later */
/* simple-viewer.c - Simple GTK viewer using Papers backend isolation
 *
 * Copyright (C) 2025 The Papers Developers
 */

#include "config.h"
#include "papers-document-dbus.h"
#include "papers-page-dbus.h"
#include "process-utils.h"
#include "shared-memory.h"
#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <glib.h>
#include <gtk/gtk.h>
#include <signal.h>
#include <unistd.h>

/* Static counter for unique process IDs, just like in pps-jobs.c */
static guint document_process_id = 0;

/* Application state */
typedef struct {
	GtkApplication *app;
	GtkWindow *window;
	GtkPicture *picture; /* Changed from GtkImage to GtkPicture */
	GtkSpinButton *page_spin;
	GtkLabel *status_label;
	GtkButton *load_button;
	GtkButton *prev_button;
	GtkButton *next_button;

	/* Document state */
	gchar *current_file;
	pid_t sidecar_pid;
	guint process_id;
	gchar *bus_name;
	PapersDocumentDocument *document_proxy;
	gint total_pages;
	gint current_page;
	gint render_width;
	gint render_height;

	/* UI state */
	gboolean document_loaded;
	gboolean rendering;
} ViewerState;

/* Forward declarations */
static void activate_app (GtkApplication *app, gpointer user_data);
static GtkWidget *create_main_window (ViewerState *state);
static void on_load_button_clicked (GtkButton *button, gpointer user_data);
static void on_prev_button_clicked (GtkButton *button, gpointer user_data);
static void on_next_button_clicked (GtkButton *button, gpointer user_data);
static void on_page_spin_changed (GtkSpinButton *spin, gpointer user_data);
static void on_file_chosen (GObject *source, GAsyncResult *result, gpointer user_data);
static gchar *spawn_document_sidecar (ViewerState *state, const gchar *file_path);
static gchar *generate_dbus_path_for_document (guint process_id);
static void on_document_proxy_ready (GObject *source, GAsyncResult *result, gpointer user_data);
static void on_get_npages_ready (GObject *source, GAsyncResult *result, gpointer user_data);
static void render_current_page (ViewerState *state);
static void on_get_page_ready (GObject *source, GAsyncResult *result, gpointer user_data);
static void on_page_proxy_ready (GObject *source, GAsyncResult *result, gpointer user_data);
static void on_render_ready (GObject *source, GAsyncResult *result, gpointer user_data);
static void update_ui_state (ViewerState *state);
static void cleanup_sidecar (ViewerState *state);
static cairo_surface_t *create_placeholder_surface (gint width, gint height, const gchar *text);
static gboolean connect_to_sidecar (gpointer user_data);

static void
activate_app (GtkApplication *app, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;

	state->app = app;
	state->render_width = 1200;
	state->render_height = 1600;

	/* Create main window */
	GtkWidget *window = create_main_window (state);
	gtk_application_add_window (app, GTK_WINDOW (window));
	gtk_window_present (GTK_WINDOW (window));
}

static GtkWidget *
create_main_window (ViewerState *state)
{
	/* Main window */
	state->window = GTK_WINDOW (gtk_application_window_new (state->app));
	gtk_window_set_title (state->window, "Papers Simple Viewer");
	gtk_window_set_default_size (state->window, 1400, 1600);

	/* Main vertical box */
	GtkWidget *main_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
	gtk_window_set_child (state->window, main_box);

	/* Toolbar */
	GtkWidget *toolbar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
	gtk_widget_set_margin_start (toolbar, 12);
	gtk_widget_set_margin_end (toolbar, 12);
	gtk_widget_set_margin_top (toolbar, 12);
	gtk_widget_set_margin_bottom (toolbar, 6);
	gtk_box_append (GTK_BOX (main_box), toolbar);

	/* Load button */
	state->load_button = GTK_BUTTON (gtk_button_new_with_label ("Load Document"));
	g_signal_connect (state->load_button, "clicked", G_CALLBACK (on_load_button_clicked), state);
	gtk_box_append (GTK_BOX (toolbar), GTK_WIDGET (state->load_button));

	/* Separator */
	GtkWidget *separator1 = gtk_separator_new (GTK_ORIENTATION_VERTICAL);
	gtk_box_append (GTK_BOX (toolbar), separator1);

	/* Previous button */
	state->prev_button = GTK_BUTTON (gtk_button_new_with_label ("← Previous"));
	g_signal_connect (state->prev_button, "clicked", G_CALLBACK (on_prev_button_clicked), state);
	gtk_widget_set_sensitive (GTK_WIDGET (state->prev_button), FALSE);
	gtk_box_append (GTK_BOX (toolbar), GTK_WIDGET (state->prev_button));

	/* Page spin button */
	GtkAdjustment *page_adj = gtk_adjustment_new (1, 1, 1, 1, 10, 0);
	state->page_spin = GTK_SPIN_BUTTON (gtk_spin_button_new (page_adj, 1, 0));
	gtk_widget_set_sensitive (GTK_WIDGET (state->page_spin), FALSE);
	g_signal_connect (state->page_spin, "value-changed", G_CALLBACK (on_page_spin_changed), state);
	gtk_box_append (GTK_BOX (toolbar), GTK_WIDGET (state->page_spin));

	/* Next button */
	state->next_button = GTK_BUTTON (gtk_button_new_with_label ("Next →"));
	g_signal_connect (state->next_button, "clicked", G_CALLBACK (on_next_button_clicked), state);
	gtk_widget_set_sensitive (GTK_WIDGET (state->next_button), FALSE);
	gtk_box_append (GTK_BOX (toolbar), GTK_WIDGET (state->next_button));

	/* Separator */
	GtkWidget *separator2 = gtk_separator_new (GTK_ORIENTATION_VERTICAL);
	gtk_box_append (GTK_BOX (toolbar), separator2);

	/* Status label */
	state->status_label = GTK_LABEL (gtk_label_new ("No document loaded"));
	gtk_widget_set_hexpand (GTK_WIDGET (state->status_label), TRUE);
	gtk_widget_set_halign (GTK_WIDGET (state->status_label), GTK_ALIGN_START);
	gtk_box_append (GTK_BOX (toolbar), GTK_WIDGET (state->status_label));

	/* Scrolled window for picture */
	GtkWidget *scrolled = gtk_scrolled_window_new ();
	gtk_widget_set_vexpand (scrolled, TRUE);
	gtk_widget_set_hexpand (scrolled, TRUE);
	gtk_widget_set_margin_start (scrolled, 12);
	gtk_widget_set_margin_end (scrolled, 12);
	gtk_widget_set_margin_bottom (scrolled, 12);
	gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scrolled),
	                                GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	/* Allow natural size propagation for better scrolling */
	gtk_scrolled_window_set_propagate_natural_width (GTK_SCROLLED_WINDOW (scrolled), TRUE);
	gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scrolled), TRUE);
	gtk_box_append (GTK_BOX (main_box), scrolled);

	/* Picture widget */
	state->picture = GTK_PICTURE (gtk_picture_new ());
	gtk_widget_set_halign (GTK_WIDGET (state->picture), GTK_ALIGN_CENTER);
	gtk_widget_set_valign (GTK_WIDGET (state->picture), GTK_ALIGN_CENTER);

	/* Set picture to maintain aspect ratio and prevent shrinking */
	gtk_picture_set_content_fit (state->picture, GTK_CONTENT_FIT_SCALE_DOWN);
	gtk_picture_set_can_shrink (state->picture, FALSE);

	/* Create placeholder image */
	cairo_surface_t *placeholder = create_placeholder_surface (400, 300, "Load a document to begin");

/* Convert surface to pixbuf to texture (avoiding deprecated warnings) */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
	GdkPixbuf *pixbuf = gdk_pixbuf_get_from_surface (placeholder, 0, 0,
	                                                 cairo_image_surface_get_width (placeholder),
	                                                 cairo_image_surface_get_height (placeholder));
	GdkTexture *texture = gdk_texture_new_for_pixbuf (pixbuf);
#pragma GCC diagnostic pop

	gtk_picture_set_paintable (state->picture, GDK_PAINTABLE (texture));

	cairo_surface_destroy (placeholder);
	if (pixbuf)
		g_object_unref (pixbuf);
	if (texture)
		g_object_unref (texture);

	gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scrolled), GTK_WIDGET (state->picture));

	return GTK_WIDGET (state->window);
}

static void
on_load_button_clicked (GtkButton *button, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;

	GtkFileDialog *dialog = gtk_file_dialog_new ();
	gtk_file_dialog_set_title (GTK_FILE_DIALOG (dialog), "Open Document");

	/* Add file filters */
	GListStore *filters = g_list_store_new (GTK_TYPE_FILE_FILTER);

	GtkFileFilter *pdf_filter = gtk_file_filter_new ();
	gtk_file_filter_set_name (pdf_filter, "PDF Documents");
	gtk_file_filter_add_mime_type (pdf_filter, "application/pdf");
	g_list_store_append (filters, pdf_filter);

	GtkFileFilter *all_filter = gtk_file_filter_new ();
	gtk_file_filter_set_name (all_filter, "All Files");
	gtk_file_filter_add_pattern (all_filter, "*");
	g_list_store_append (filters, all_filter);

	gtk_file_dialog_set_filters (GTK_FILE_DIALOG (dialog), G_LIST_MODEL (filters));

	gtk_file_dialog_open (GTK_FILE_DIALOG (dialog), state->window, NULL,
	                      (GAsyncReadyCallback) on_file_chosen, state);

	g_object_unref (pdf_filter);
	g_object_unref (all_filter);
	g_object_unref (filters);
}

static void
on_prev_button_clicked (GtkButton *button, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;

	if (state->current_page > 0) {
		state->current_page--;
		gtk_spin_button_set_value (state->page_spin, state->current_page + 1);
		render_current_page (state);
	}
}

static void
on_next_button_clicked (GtkButton *button, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;

	if (state->current_page < state->total_pages - 1) {
		state->current_page++;
		gtk_spin_button_set_value (state->page_spin, state->current_page + 1);
		render_current_page (state);
	}
}

static void
on_page_spin_changed (GtkSpinButton *spin, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;

	gint new_page = (gint) gtk_spin_button_get_value (spin) - 1; /* Convert to 0-based */

	if (new_page != state->current_page && new_page >= 0 && new_page < state->total_pages) {
		state->current_page = new_page;
		render_current_page (state);
	}
}

static void
on_file_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;
	GtkFileDialog *dialog = GTK_FILE_DIALOG (source);
	GError *error = NULL;

	GFile *file = gtk_file_dialog_open_finish (dialog, result, &error);

	if (file && !error) {
		gchar *file_path = g_file_get_path (file);

		if (file_path) {
			gtk_label_set_text (state->status_label, "Loading document...");

			/* Clean up previous document */
			cleanup_sidecar (state);

			/* Spawn new sidecar */
			gchar *document_dbus_path = spawn_document_sidecar (state, file_path);
			if (document_dbus_path) {
				g_debug ("Sidecar spawned successfully, D-Bus path: %s", document_dbus_path);
				g_free (state->current_file);
				state->current_file = g_strdup (file_path);
				/* Note: Document proxy will be created in connect_to_sidecar() */
				g_free (document_dbus_path);
			} else {
				g_debug ("Failed to spawn sidecar process");
				gtk_label_set_text (state->status_label, "Failed to load document");
			}
		}

		g_free (file_path);
		g_object_unref (file);
	} else if (error) {
		if (!g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED)) {
			g_printerr ("Error opening file: %s\n", error->message);
		}
		g_error_free (error);
	}
}

/* Generate unique D-Bus path for document using static counter */
static gchar *
generate_dbus_path_for_document (guint process_id)
{
	gchar *path = g_strdup_printf ("/org/gnome/Papers/Doc%u", process_id);
	g_debug ("Generated D-Bus path: %s (process_id=%u)", path, process_id);
	return path;
}

static gchar *
spawn_document_sidecar (ViewerState *state, const gchar *file_path)
{
	gchar *dbus_path = NULL;

	if (!g_file_test (file_path, G_FILE_TEST_EXISTS)) {
		g_printerr ("Error: File does not exist: %s\n", file_path);
		return NULL;
	}

	/* Increment the static counter and generate D-Bus path */
	document_process_id++;
	dbus_path = generate_dbus_path_for_document (document_process_id);
	g_debug ("Generated D-Bus path: %s", dbus_path);

	/* Generate unique process ID and bus name */
	state->process_id = document_process_id;
	g_free (state->bus_name);
	state->bus_name = g_strdup_printf ("org.gnome.Papers.Devel.Doc%u", state->process_id);

	g_debug ("Spawning document sidecar for: %s", file_path);
	g_debug ("Using bus name: %s", state->bus_name);

	/* Try to find the document-process executable using same logic as pps-jobs.c */
	gchar *document_process_path = g_build_filename (PPS_LIBEXECDIR, "document-process", NULL);

	if (!g_file_test (document_process_path, G_FILE_TEST_IS_EXECUTABLE)) {
		g_debug ("Could not find document-process executable at %s, skipping sidecar spawn", document_process_path);
		g_free (document_process_path);
		g_free (dbus_path);
		return NULL;
	}

	g_debug ("Found document-process at: %s", document_process_path);
	g_debug ("Document path: %s", file_path);
	g_debug ("Will spawn sidecar with D-Bus path: %s", dbus_path);

	/* Direct execution */
	gchar *process_id_str = g_strdup_printf ("%u", state->process_id);
	gchar *argv[] = {
		document_process_path,
		process_id_str,       /* Pass process ID as first argument */
		g_strdup (file_path), /* Document path as second argument */
		NULL
	};

	GError *error = NULL;
	gboolean success = g_spawn_async (
	    NULL, argv, NULL,
	    G_SPAWN_DO_NOT_REAP_CHILD,
	    NULL, NULL, &state->sidecar_pid, &error);

	if (success) {
		g_debug ("Spawned sidecar process with PID: %d", state->sidecar_pid);

		/* Wait a bit, then connect to the sidecar */
		g_timeout_add (1500, (GSourceFunc) connect_to_sidecar, state);

		/* Return the D-Bus path for proxy creation */
		gchar *result_path = g_strdup (dbus_path);

		g_free (process_id_str);
		g_free (argv[2]); /* Free the file_path string */
		g_free (document_process_path);
		g_free (dbus_path);

		return result_path;
	} else {
		g_debug ("ERROR: Failed to spawn sidecar process: %s", error->message);
		g_error_free (error);

		g_free (process_id_str);
		g_free (argv[2]); /* Free the file_path string */
		g_free (document_process_path);
		g_free (dbus_path);

		return NULL;
	}
}

static void
on_document_proxy_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;
	GError *error = NULL;

	state->document_proxy = papers_document_document_proxy_new_finish (result, &error);

	if (error) {
		g_printerr ("Error: Failed to create document proxy: %s\n", error->message);
		gtk_label_set_text (state->status_label, "Failed to connect to document service");
		g_error_free (error);
		return;
	}

	g_debug ("Document proxy created successfully");

	/* Get the total number of pages */
	papers_document_document_call_get_npages (
	    state->document_proxy, NULL, on_get_npages_ready, state);
}

static void
on_get_npages_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;
	GError *error = NULL;

	if (!papers_document_document_call_get_npages_finish (
		state->document_proxy, &state->total_pages, result, &error)) {
		g_printerr ("Error: Failed to get page count: %s\n", error->message);
		gtk_label_set_text (state->status_label, "Failed to get document information");
		g_error_free (error);
		return;
	}

	g_debug ("Document has %d pages", state->total_pages);

	/* Update UI */
	state->document_loaded = TRUE;
	state->current_page = 0;

	/* Update page spinner range */
	GtkAdjustment *adj = gtk_spin_button_get_adjustment (state->page_spin);
	gtk_adjustment_set_upper (adj, state->total_pages);
	gtk_spin_button_set_value (state->page_spin, 1);

	update_ui_state (state);

	/* Render first page */
	render_current_page (state);
}

static void
render_current_page (ViewerState *state)
{
	if (!state->document_loaded || state->rendering) {
		return;
	}

	state->rendering = TRUE;

	gchar *status = g_strdup_printf ("Rendering page %d of %d...",
	                                 state->current_page + 1, state->total_pages);
	gtk_label_set_text (state->status_label, status);
	g_free (status);

	update_ui_state (state);

	/* Get the page object path */
	papers_document_document_call_get_page (
	    state->document_proxy, state->current_page, NULL, on_get_page_ready, state);
}

static void
on_get_page_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;
	GError *error = NULL;
	gchar *page_path = NULL;

	if (!papers_document_document_call_get_page_finish (
		state->document_proxy, &page_path, result, &error)) {
		g_printerr ("Error: Failed to get page %d: %s\n",
		            state->current_page, error->message);
		gtk_label_set_text (state->status_label, "Failed to get page");
		state->rendering = FALSE;
		update_ui_state (state);
		g_error_free (error);
		return;
	}

	g_debug ("Got page path: %s", page_path);

	/* Create page proxy */
	GDBusConnection *connection = g_dbus_proxy_get_connection (G_DBUS_PROXY (state->document_proxy));

	papers_page_page_proxy_new (
	    connection,
	    G_DBUS_PROXY_FLAGS_NONE,
	    state->bus_name,
	    page_path,
	    NULL,
	    (GAsyncReadyCallback) on_page_proxy_ready,
	    state);

	g_free (page_path);
}

static void
on_page_proxy_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;
	GError *error = NULL;

	PapersPagePage *page_proxy = papers_page_page_proxy_new_finish (result, &error);

	if (error) {
		g_printerr ("Error: Failed to create page proxy: %s\n", error->message);
		gtk_label_set_text (state->status_label, "Failed to create page proxy");
		state->rendering = FALSE;
		update_ui_state (state);
		g_error_free (error);
		return;
	}

	/* Store page proxy for cleanup */
	g_object_set_data_full (G_OBJECT (state->document_proxy), "current-page-proxy",
	                        page_proxy, g_object_unref);

	/* Use lower-level D-Bus call to get Unix FD list */
	GVariant *parameters = g_variant_new ("(ii)", state->render_width, state->render_height);
	g_dbus_proxy_call_with_unix_fd_list (
	    G_DBUS_PROXY (page_proxy),
	    "Render",
	    parameters,
	    G_DBUS_CALL_FLAGS_NONE,
	    -1,
	    NULL, /* out_fd_list */
	    NULL, /* cancellable */
	    (GAsyncReadyCallback) on_render_ready,
	    state);
}

static void
on_render_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;
	GDBusProxy *page_proxy = G_DBUS_PROXY (source);
	GError *error = NULL;
	GUnixFDList *fd_list = NULL;
	GVariant *reply = NULL;

	/* Call with Unix FD list support */
	reply = g_dbus_proxy_call_with_unix_fd_list_finish (
	    page_proxy, &fd_list, result, &error);

	if (error) {
		g_printerr ("Error: Failed to render page %d: %s\n",
		            state->current_page, error->message);
		gtk_label_set_text (state->status_label, "Failed to render page");
		state->rendering = FALSE;
		update_ui_state (state);
		g_error_free (error);
		return;
	}

	/* Extract values from reply */
	gint32 fd_index;
	gint width, height, stride, format;
	guint64 data_size;

	g_variant_get (reply, "(hiiiit)", &fd_index, &width, &height, &stride, &format, &data_size);
	g_debug ("Page rendered successfully: %dx%d, fd_index=%d, stride=%d, format=%d, data_size=%lu",
	         width, height, fd_index, stride, format, data_size);

	/* Extract actual file descriptor from Unix FD list */
	gint memfd = -1;
	if (fd_list && fd_index >= 0) {
		GError *fd_error = NULL;
		memfd = g_unix_fd_list_get (fd_list, fd_index, &fd_error);
		if (fd_error) {
			g_printerr ("Error: Failed to get file descriptor: %s\n", fd_error->message);
			g_error_free (fd_error);
			memfd = -1;
		} else {
			g_debug ("Successfully extracted memfd: %d", memfd);
		}
	}

	cairo_surface_t *surface = NULL;

	if (memfd >= 0) {
		/* Use the actual shared memory data */
		surface = create_surface_from_shared_memory (
		    memfd, width, height, (cairo_format_t) format, NULL, NULL, NULL);

		if (!surface) {
			g_debug ("Failed to create surface from shared memory, falling back to placeholder");
		}
	}

	if (!surface) {
		/* Fallback to placeholder if shared memory extraction failed */
		gchar *page_text = g_strdup_printf ("Page %d\n%dx%d\n(Fallback)",
		                                    state->current_page + 1, width, height);
		surface = create_placeholder_surface (width, height, page_text);
		g_free (page_text);
	}

/* Convert Cairo surface to pixbuf for scaling */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
	GdkPixbuf *pixbuf = gdk_pixbuf_get_from_surface (surface, 0, 0, width, height);
#pragma GCC diagnostic pop

	if (pixbuf) {
		g_debug ("Successfully created pixbuf: %dx%d, has_alpha=%d, n_channels=%d, bits_per_sample=%d",
		         gdk_pixbuf_get_width (pixbuf), gdk_pixbuf_get_height (pixbuf),
		         gdk_pixbuf_get_has_alpha (pixbuf), gdk_pixbuf_get_n_channels (pixbuf),
		         gdk_pixbuf_get_bits_per_sample (pixbuf));

		/* Scale the pixbuf to a good viewing size */
		int target_width = 1200; /* Balanced size for readability and performance */
		int target_height = (gdk_pixbuf_get_height (pixbuf) * target_width) / gdk_pixbuf_get_width (pixbuf);

		GdkPixbuf *scaled_pixbuf = gdk_pixbuf_scale_simple (pixbuf, target_width, target_height, GDK_INTERP_BILINEAR);

		g_debug ("Scaled pixbuf from %dx%d to %dx%d",
		         gdk_pixbuf_get_width (pixbuf), gdk_pixbuf_get_height (pixbuf),
		         target_width, target_height);

/* Convert scaled pixbuf to texture and set in picture widget */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
		GdkTexture *texture = gdk_texture_new_for_pixbuf (scaled_pixbuf);
#pragma GCC diagnostic pop

		gtk_picture_set_paintable (state->picture, GDK_PAINTABLE (texture));

		g_debug ("Picture widget updated with scaled texture");

		g_object_unref (pixbuf);
		g_object_unref (scaled_pixbuf);
		g_object_unref (texture);
	} else {
		g_printerr ("Error: Failed to create pixbuf from surface\n");
		gtk_label_set_text (state->status_label, "Failed to create image");
	}

	cairo_surface_destroy (surface);

	/* Cleanup */
	if (fd_list)
		g_object_unref (fd_list);
	if (reply)
		g_variant_unref (reply);

	/* Update status */
	gchar *status = g_strdup_printf ("Page %d of %d",
	                                 state->current_page + 1, state->total_pages);
	gtk_label_set_text (state->status_label, status);
	g_free (status);

	state->rendering = FALSE;
	update_ui_state (state);
}

static void
update_ui_state (ViewerState *state)
{
	if (!state->page_spin || !state->prev_button || !state->next_button) {
		/* Widgets not initialized yet */
		return;
	}

	gtk_widget_set_sensitive (GTK_WIDGET (state->page_spin),
	                          state->document_loaded && !state->rendering);
	gtk_widget_set_sensitive (GTK_WIDGET (state->prev_button),
	                          state->document_loaded && !state->rendering && state->current_page > 0);
	gtk_widget_set_sensitive (GTK_WIDGET (state->next_button),
	                          state->document_loaded && !state->rendering &&
	                              state->current_page < state->total_pages - 1);
}

static void
cleanup_sidecar (ViewerState *state)
{
	if (state->document_proxy) {
		g_object_unref (state->document_proxy);
		state->document_proxy = NULL;
	}

	if (state->sidecar_pid > 0) {
		g_debug ("Terminating sidecar process (PID: %d)", state->sidecar_pid);
		kill (state->sidecar_pid, SIGTERM);
		g_usleep (100000); /* 100ms */
		if (kill (state->sidecar_pid, 0) == 0) {
			kill (state->sidecar_pid, SIGKILL);
		}
		state->sidecar_pid = 0;
	}

	state->document_loaded = FALSE;
	state->rendering = FALSE;
	state->total_pages = 0;
	state->current_page = 0;

	update_ui_state (state);
}

static cairo_surface_t *
create_placeholder_surface (gint width, gint height, const gchar *text)
{
	cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, width, height);
	cairo_t *cr = cairo_create (surface);

	/* Fill with light gray background */
	cairo_set_source_rgb (cr, 0.95, 0.95, 0.95);
	cairo_paint (cr);

	/* Draw border */
	cairo_set_source_rgb (cr, 0.7, 0.7, 0.7);
	cairo_set_line_width (cr, 2);
	cairo_rectangle (cr, 1, 1, width - 2, height - 2);
	cairo_stroke (cr);

	/* Draw text */
	cairo_set_source_rgb (cr, 0.2, 0.2, 0.2);
	cairo_select_font_face (cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
	cairo_set_font_size (cr, 16);

	if (text) {
		cairo_text_extents_t extents;
		cairo_text_extents (cr, text, &extents);
		cairo_move_to (cr, (width - extents.width) / 2, (height - extents.height) / 2);
		cairo_show_text (cr, text);
	}

	cairo_destroy (cr);
	return surface;
}

static gboolean
connect_to_sidecar (gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;

	g_debug ("Connecting to document sidecar...");

	/* Create document proxy */
	GDBusConnection *connection = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
	if (!connection) {
		g_printerr ("Error: Failed to get session bus\n");
		gtk_label_set_text (state->status_label, "Failed to connect to D-Bus");
		return G_SOURCE_REMOVE;
	}

	gchar *object_path = g_strdup_printf ("/org/gnome/Papers/Doc%u", state->process_id);

	papers_document_document_proxy_new (
	    connection,
	    G_DBUS_PROXY_FLAGS_NONE,
	    state->bus_name,
	    object_path,
	    NULL,
	    on_document_proxy_ready,
	    state);

	g_free (object_path);
	g_object_unref (connection);
	return G_SOURCE_REMOVE;
}

int
main (int argc, char *argv[])
{
	ViewerState state = { 0 };

	/* Enable debug output for Papers components only */
	g_setenv ("G_MESSAGES_DEBUG", "PapersExamples", FALSE);

	g_debug ("Starting Papers Simple Viewer");

	/* Initialize GTK */
	GtkApplication *app = gtk_application_new ("org.gnome.Papers.Examples.SimpleViewer",
	                                           G_APPLICATION_NON_UNIQUE);

	g_signal_connect (app, "activate", G_CALLBACK (activate_app), &state);

	int status = g_application_run (G_APPLICATION (app), argc, argv);

	/* Cleanup */
	cleanup_sidecar (&state);
	g_free (state.current_file);
	g_free (state.bus_name);
	g_object_unref (app);

	return status;
}
