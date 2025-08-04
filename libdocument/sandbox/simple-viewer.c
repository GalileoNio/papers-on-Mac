/* SPDX-License-Identifier: GPL-2.0-or-later */
/* simple-viewer.c - Simple GTK viewer using Papers backend isolation
 *
 * Copyright (C) 2025 The Papers Developers
 */

#include "config.h"
#include "papers-document-dbus.h"
#include "papers-page-dbus.h"
#include "pps-sandboxed-document-factory.h"
#include "pps-sandboxed-page.h"
#include "process-utils.h"
#include "shared-memory.h"
#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <glib.h>
#include <gtk/gtk.h>
#include <signal.h>
#include <unistd.h>

/* Application state */
typedef struct {
	GtkApplication *app;
	GtkWindow *window;
	GtkPicture *picture; /* Changed from GtkImage to GtkPicture */
	GtkSpinButton *page_spin;
	GtkLabel *status_label;
	GtkButton *load_button;

	/* Document state */
	gchar *current_file;
	PpsSandboxedDocument *document_proxy; /* Managed by factory now */
	PpsSandboxedPage *current_page_proxy; /* Current page proxy */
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
static void on_page_spin_changed (GtkSpinButton *spin, gpointer user_data);
static void on_file_chosen (GObject *source, GAsyncResult *result, gpointer user_data);
static void on_sandboxed_document_ready (GObject *source, GAsyncResult *result, gpointer user_data);
static void on_get_npages_ready (GObject *source, GAsyncResult *result, gpointer user_data);
static void render_current_page (ViewerState *state);
static void on_get_page_ready (GObject *source, GAsyncResult *result, gpointer user_data);
static void on_render_ready (GObject *source, GAsyncResult *result, gpointer user_data);
static void update_ui_state (ViewerState *state);
static void cleanup_document (ViewerState *state);
static cairo_surface_t *create_placeholder_surface (gint width, gint height, const gchar *text);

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

	/* Page spin button */
	GtkAdjustment *page_adj = gtk_adjustment_new (1, 1, 1, 1, 10, 0);
	state->page_spin = GTK_SPIN_BUTTON (gtk_spin_button_new (page_adj, 1, 0));
	gtk_widget_set_sensitive (GTK_WIDGET (state->page_spin), FALSE);
	g_signal_connect (state->page_spin, "value-changed", G_CALLBACK (on_page_spin_changed), state);
	gtk_box_append (GTK_BOX (toolbar), GTK_WIDGET (state->page_spin));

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
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	g_autoptr (GdkPixbuf) pixbuf = gdk_pixbuf_get_from_surface (placeholder, 0, 0,
	                                                            cairo_image_surface_get_width (placeholder),
	                                                            cairo_image_surface_get_height (placeholder));
	g_autoptr (GdkTexture) texture = gdk_texture_new_for_pixbuf (pixbuf);
	G_GNUC_END_IGNORE_DEPRECATIONS

	gtk_picture_set_paintable (state->picture, GDK_PAINTABLE (texture));

	cairo_surface_destroy (placeholder);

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
	g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);

	g_autoptr (GtkFileFilter) pdf_filter = gtk_file_filter_new ();
	gtk_file_filter_set_name (pdf_filter, "PDF Documents");
	gtk_file_filter_add_mime_type (pdf_filter, "application/pdf");
	g_list_store_append (filters, pdf_filter);

	g_autoptr (GtkFileFilter) all_filter = gtk_file_filter_new ();
	gtk_file_filter_set_name (all_filter, "All Files");
	gtk_file_filter_add_pattern (all_filter, "*");
	g_list_store_append (filters, all_filter);

	gtk_file_dialog_set_filters (GTK_FILE_DIALOG (dialog), G_LIST_MODEL (filters));

	gtk_file_dialog_open (GTK_FILE_DIALOG (dialog), state->window, NULL,
	                      (GAsyncReadyCallback) on_file_chosen, state);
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
	g_autoptr (GError) error = NULL;

	g_autoptr (GFile) file = gtk_file_dialog_open_finish (dialog, result, &error);

	if (file && !error) {
		g_autofree gchar *file_uri = g_file_get_uri (file);

		if (file_uri) {
			gtk_label_set_text (state->status_label, "Loading document...");

			/* Clean up previous document */
			cleanup_document (state);

			/* Use the new factory function */
			g_debug ("Using factory to create sandboxed document for: %s", file_uri);
			pps_sandboxed_document_factory_get_document_async (
			    file_uri,
			    NULL, /* cancellable */
			    on_sandboxed_document_ready,
			    state);

			/* Store the file path for reference */
			g_free (state->current_file);
			state->current_file = g_file_get_path (file);
		}
	} else if (error) {
		if (!g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED)) {
			g_printerr ("Error opening file: %s\n", error->message);
		}
	}
}

static void
on_sandboxed_document_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;
	g_autoptr (GError) error = NULL;

	state->document_proxy = pps_sandboxed_document_factory_get_document_finish (result, &error);

	if (error) {
		g_printerr ("Error: Failed to create sandboxed document: %s\n", error->message);
		gtk_label_set_text (state->status_label, "Failed to load document");
		return;
	}

	g_debug ("Sandboxed document proxy created successfully");

	/* The factory has already tested the connection, so we can directly get pages */
	pps_sandboxed_document_get_n_pages_async (
	    state->document_proxy, NULL, on_get_npages_ready, state);
}

static void
on_get_npages_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;
	g_autoptr (GError) error = NULL;

	if (!pps_sandboxed_document_get_n_pages_finish (result, &state->total_pages, &error)) {
		g_printerr ("Error: Failed to get page count: %s\n", error->message);
		gtk_label_set_text (state->status_label, "Failed to get document information");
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

	g_autofree gchar *status = g_strdup_printf ("Rendering page %d of %d...",
	                                            state->current_page + 1, state->total_pages);
	gtk_label_set_text (state->status_label, status);

	update_ui_state (state);

	/* Get the page object path using high-level API */
	pps_sandboxed_document_get_page_async (
	    state->document_proxy, state->current_page, NULL, on_get_page_ready, state);
}

static void
on_get_page_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;
	g_autoptr (GError) error = NULL;

	/* Clean up previous page proxy */
	if (state->current_page_proxy) {
		g_object_unref (state->current_page_proxy);
		state->current_page_proxy = NULL;
	}

	state->current_page_proxy = pps_sandboxed_document_get_page_finish (result, &error);

	if (error) {
		g_printerr ("Error: Failed to get page %d: %s\n",
		            state->current_page, error->message);
		gtk_label_set_text (state->status_label, "Failed to get page");
		state->rendering = FALSE;
		update_ui_state (state);
		return;
	}

	g_debug ("Got page proxy successfully");

	/* Now render the page using high-level API */
	pps_sandboxed_page_render_async (
	    state->current_page_proxy,
	    state->render_width,
	    state->render_height,
	    NULL,
	    on_render_ready,
	    state);
}

static void
on_render_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
	ViewerState *state = (ViewerState *) user_data;
	g_autoptr (GError) error = NULL;

	cairo_surface_t *surface = pps_sandboxed_page_render_finish (result, &error);

	if (error) {
		g_printerr ("Error: Failed to render page %d: %s\n",
		            state->current_page, error->message);
		gtk_label_set_text (state->status_label, "Failed to render page");
		state->rendering = FALSE;
		update_ui_state (state);
		return;
	}

	if (!surface) {
		g_printerr ("Error: Render returned NULL surface\n");
		gtk_label_set_text (state->status_label, "Failed to render page");
		state->rendering = FALSE;
		update_ui_state (state);
		return;
	}

	gint width = cairo_image_surface_get_width (surface);
	gint height = cairo_image_surface_get_height (surface);

	g_debug ("Page rendered successfully: %dx%d", width, height);

	/* Convert Cairo surface to pixbuf for scaling */
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	g_autoptr (GdkPixbuf) pixbuf = gdk_pixbuf_get_from_surface (surface, 0, 0, width, height);
	G_GNUC_END_IGNORE_DEPRECATIONS

	if (pixbuf) {
		g_debug ("Successfully created pixbuf: %dx%d, has_alpha=%d, n_channels=%d, bits_per_sample=%d",
		         gdk_pixbuf_get_width (pixbuf), gdk_pixbuf_get_height (pixbuf),
		         gdk_pixbuf_get_has_alpha (pixbuf), gdk_pixbuf_get_n_channels (pixbuf),
		         gdk_pixbuf_get_bits_per_sample (pixbuf));

		/* Scale the pixbuf to a good viewing size */
		int target_width = 1200; /* Balanced size for readability and performance */
		int target_height = (gdk_pixbuf_get_height (pixbuf) * target_width) / gdk_pixbuf_get_width (pixbuf);

		g_autoptr (GdkPixbuf) scaled_pixbuf = gdk_pixbuf_scale_simple (pixbuf, target_width, target_height, GDK_INTERP_BILINEAR);

		g_debug ("Scaled pixbuf from %dx%d to %dx%d",
		         gdk_pixbuf_get_width (pixbuf), gdk_pixbuf_get_height (pixbuf),
		         target_width, target_height);

		/* Convert scaled pixbuf to texture and set in picture widget */
		G_GNUC_BEGIN_IGNORE_DEPRECATIONS
		g_autoptr (GdkTexture) texture = gdk_texture_new_for_pixbuf (scaled_pixbuf);
		G_GNUC_END_IGNORE_DEPRECATIONS

		gtk_picture_set_paintable (state->picture, GDK_PAINTABLE (texture));

		g_debug ("Picture widget updated with scaled texture");
	} else {
		g_printerr ("Error: Failed to create pixbuf from surface\n");
		gtk_label_set_text (state->status_label, "Failed to create image");
	}

	cairo_surface_destroy (surface);

	/* Update status */
	g_autofree gchar *status = g_strdup_printf ("Page %d of %d",
	                                            state->current_page + 1, state->total_pages);
	gtk_label_set_text (state->status_label, status);

	state->rendering = FALSE;
	update_ui_state (state);
}

static void
update_ui_state (ViewerState *state)
{
	if (!state->page_spin) {
		/* Widget not initialized yet */
		return;
	}

	gtk_widget_set_sensitive (GTK_WIDGET (state->page_spin),
	                          state->document_loaded && !state->rendering);
}

static void
cleanup_document (ViewerState *state)
{
	if (state->document_proxy) {
		g_debug ("Cleaning up document proxy");
		g_object_unref (state->document_proxy);
		state->document_proxy = NULL;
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
	cleanup_document (&state);
	g_free (state.current_file);
	g_object_unref (app);

	return status;
}
