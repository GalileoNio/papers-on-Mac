// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2025 Qiu Wenbo <qiuwenbo@gnome.org>

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pps-view-layout.h"
#include "pps-view-page.h"
#include "pps-view-private.h"

typedef struct
{
	gint spacing;

	PpsDocumentModel *model;
	GtkRequisition requisition;
	PpsHeightToPageCache *height_to_page_cache;
} PpsViewLayoutPrivate;

G_DEFINE_TYPE_WITH_PRIVATE (PpsViewLayout, pps_view_layout, GTK_TYPE_LAYOUT_MANAGER)

#define GET_PRIVATE(o) pps_view_layout_get_instance_private (o)

/* HeightToPage cache */
#define PPS_HEIGHT_TO_PAGE_CACHE_KEY "pps-height-to-page-cache"

static PpsView *
pps_view_layout_get_view (PpsViewLayout *layout)
{
	return PPS_VIEW (gtk_layout_manager_get_widget (GTK_LAYOUT_MANAGER (layout)));
}

static gint
pps_view_layout_get_current_page (PpsViewLayout *layout)
{
	PpsView *view = pps_view_layout_get_view (layout);

	return pps_view_get_current_page (view);
}

static void
pps_view_layout_build_height_to_page_cache (PpsViewLayout *layout,
                                            PpsHeightToPageCache *cache)
{
	gboolean swap, uniform;
	int i;
	double uniform_height, page_height, next_page_height;
	double saved_height;
	gdouble u_width, u_height;
	gint n_pages;
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);
	PpsDocument *document = pps_document_model_get_document (priv->model);
	gint rotation = pps_document_model_get_rotation (priv->model);

	swap = (rotation == 90 || rotation == 270);

	uniform = pps_document_is_page_size_uniform (document);
	n_pages = pps_document_get_n_pages (document);

	g_free (cache->height_to_page);
	g_free (cache->dual_height_to_page);

	cache->rotation = rotation;
	cache->dual_even_left = !pps_document_model_get_dual_page_odd_pages_left (priv->model);
	cache->height_to_page = g_new0 (gdouble, n_pages + 1);
	cache->dual_height_to_page = g_new0 (gdouble, n_pages + 2);

	if (uniform)
		pps_document_get_page_size (document, 0, &u_width, &u_height);

	saved_height = 0;
	for (i = 0; i <= n_pages; i++) {
		if (uniform) {
			uniform_height = swap ? u_width : u_height;
			cache->height_to_page[i] = i * uniform_height;
		} else {
			if (i < n_pages) {
				gdouble w, h;

				pps_document_get_page_size (document, i, &w, &h);
				page_height = swap ? w : h;
			} else {
				page_height = 0;
			}
			cache->height_to_page[i] = saved_height;
			saved_height += page_height;
		}
	}

	if (cache->dual_even_left && !uniform) {
		gdouble w, h;

		pps_document_get_page_size (document, 0, &w, &h);
		saved_height = swap ? w : h;
	} else {
		saved_height = 0;
	}

	for (i = cache->dual_even_left; i < n_pages + 2; i += 2) {
		if (uniform) {
			uniform_height = swap ? u_width : u_height;
			cache->dual_height_to_page[i] = ((i + cache->dual_even_left) / 2) * uniform_height;
			if (i + 1 < n_pages + 2)
				cache->dual_height_to_page[i + 1] = ((i + cache->dual_even_left) / 2) * uniform_height;
		} else {
			if (i + 1 < n_pages) {
				gdouble w, h;

				pps_document_get_page_size (document, i + 1, &w, &h);
				next_page_height = swap ? w : h;
			} else {
				next_page_height = 0;
			}

			if (i < n_pages) {
				gdouble w, h;

				pps_document_get_page_size (document, i, &w, &h);
				page_height = swap ? w : h;
			} else {
				page_height = 0;
			}

			if (i + 1 < n_pages + 2) {
				cache->dual_height_to_page[i] = saved_height;
				cache->dual_height_to_page[i + 1] = saved_height;
				saved_height += MAX (page_height, next_page_height);
			} else {
				cache->dual_height_to_page[i] = saved_height;
			}
		}
	}
}

static void
pps_height_to_page_cache_free (PpsHeightToPageCache *cache)
{
	g_clear_pointer (&cache->height_to_page, g_free);
	g_clear_pointer (&cache->dual_height_to_page, g_free);
	g_free (cache);
}

static PpsHeightToPageCache *
pps_view_layout_get_height_to_page_cache (PpsViewLayout *layout)
{
	PpsHeightToPageCache *cache;
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);
	PpsDocument *document = pps_document_model_get_document (priv->model);

	if (!document)
		return NULL;

	cache = g_object_get_data (G_OBJECT (document), PPS_HEIGHT_TO_PAGE_CACHE_KEY);
	if (!cache) {
		cache = g_new0 (PpsHeightToPageCache, 1);
		pps_view_layout_build_height_to_page_cache (layout, cache);
		g_object_set_data_full (G_OBJECT (document),
		                        PPS_HEIGHT_TO_PAGE_CACHE_KEY,
		                        cache,
		                        (GDestroyNotify) pps_height_to_page_cache_free);
	}

	return cache;
}

static void
pps_view_layout_get_height_to_page (PpsViewLayout *layout,
                                    gint page,
                                    gint *height,
                                    gint *dual_height)
{
	PpsHeightToPageCache *cache = NULL;
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);
	gdouble h, dh, scale;

	scale = pps_document_model_get_scale (priv->model);

	if (!priv->height_to_page_cache)
		return;

	cache = priv->height_to_page_cache;
	if (cache->rotation != pps_document_model_get_rotation (priv->model) ||
	    cache->dual_even_left != !pps_document_model_get_dual_page_odd_pages_left (priv->model)) {
		pps_view_layout_build_height_to_page_cache (layout, cache);
	}

	if (height) {
		h = cache->height_to_page[page];
		*height = (gint) (h * scale + 0.5);
	}

	if (dual_height) {
		dh = cache->dual_height_to_page[page];
		*dual_height = (gint) (dh * scale + 0.5);
	}
}

static gboolean
is_dual_page (PpsViewLayout *layout,
              gboolean *odd_left_out)
{
	gboolean dual = FALSE;
	gboolean odd_left = FALSE;
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);
	PpsDocument *document = pps_document_model_get_document (priv->model);
	PpsView *view = pps_view_layout_get_view (layout);

	switch (pps_document_model_get_page_layout (priv->model)) {
	case PPS_PAGE_LAYOUT_AUTOMATIC: {
		double scale;
		double doc_width;
		double doc_height;

		scale = pps_document_misc_get_widget_dpi (GTK_WIDGET (view)) / 72.0;

		pps_document_get_max_page_size (document, &doc_width, &doc_height);

		/* If the width is ok and the height is pretty close, try to fit it in */
		if (pps_document_get_n_pages (document) > 1 &&
		    doc_width < doc_height &&
		    gtk_widget_get_width (GTK_WIDGET (view)) > (2 * doc_width * scale) &&
		    gtk_widget_get_height (GTK_WIDGET (view)) > (doc_height * scale * 0.9)) {
			odd_left = pps_document_model_get_dual_page_odd_pages_left (priv->model);
			dual = TRUE;
		}
	} break;
	case PPS_PAGE_LAYOUT_DUAL:
		odd_left = pps_document_model_get_dual_page_odd_pages_left (priv->model);
		if (pps_document_get_n_pages (document) > 1)
			dual = TRUE;
		break;
	case PPS_PAGE_LAYOUT_SINGLE:
		break;
	default:
		g_assert_not_reached ();
	}

	if (odd_left_out)
		*odd_left_out = odd_left;

	return dual;
}

static void
get_page_y_offset (PpsViewLayout *layout, int page, int *y_offset)
{
	int offset = 0;
	gboolean odd_left;
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);

	g_return_if_fail (y_offset != NULL);

	if (is_dual_page (layout, &odd_left)) {
		pps_view_layout_get_height_to_page (layout, page, NULL, &offset);
		offset += ((page + !odd_left) / 2 + 1) * priv->spacing;
	} else {
		pps_view_layout_get_height_to_page (layout, page, &offset, NULL);
		offset += (page + 1) * priv->spacing;
	}

	*y_offset = offset;
}

void
pps_view_layout_get_page_extents (PpsViewLayout *layout,
                                  gint page,
                                  GdkRectangle *page_area)
{
	GtkWidget *widget = GTK_WIDGET (pps_view_layout_get_view (layout));
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);
	int width, height, widget_width, widget_height;

	widget_width = gtk_widget_get_width (widget);
	widget_height = gtk_widget_get_height (widget);

	/* Get the size of the page */
	pps_document_model_get_page_size (priv->model, page, &width, &height);
	page_area->width = width;
	page_area->height = height;

	if (pps_document_model_get_continuous (priv->model)) {
		gint max_width;
		gint x, y;
		gboolean odd_left;

		pps_document_model_get_max_page_size (priv->model, &max_width, NULL);
		/* Get the location of the bounding box */
		if (is_dual_page (layout, &odd_left)) {
			gboolean right_page;

			right_page = (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_LTR && page % 2 == !odd_left) ||
			             (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL && page % 2 == odd_left);

			x = priv->spacing + (right_page ? 0 : 1) * (max_width + priv->spacing);
			x = x + MAX (0, widget_width - (max_width * 2 + priv->spacing * 3)) / 2;
			if (right_page)
				x = x + (max_width - width);
		} else {
			x = priv->spacing;
			x = x + MAX (0, widget_width - (width + priv->spacing * 2)) / 2;
		}

		get_page_y_offset (layout, page, &y);

		page_area->x = x;
		page_area->y = y;
	} else {
		gint x, y;
		gboolean odd_left;

		if (is_dual_page (layout, &odd_left)) {
			gint width_2, height_2;
			gint max_width = width;
			gint max_height = height;
			gint other_page;

			other_page = (page % 2 == !odd_left) ? page + 1 : page - 1;

			/* First, we get the bounding box of the two pages */
			if (other_page < pps_document_get_n_pages (pps_document_model_get_document (priv->model)) && (0 <= other_page)) {
				pps_document_model_get_page_size (priv->model, other_page,
				                                  &width_2, &height_2);
				if (width_2 > width)
					max_width = width_2;
				if (height_2 > height)
					max_height = height_2;
			}

			/* Find the offsets */
			x = priv->spacing;
			y = priv->spacing;

			/* Adjust for being the left or right page */
			if ((gtk_widget_get_direction (widget) == GTK_TEXT_DIR_LTR && page % 2 == !odd_left) ||
			    (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL && page % 2 == odd_left))
				x = x + max_width - width;
			else
				x = x + max_width + priv->spacing;

			y = y + (max_height - height) / 2;

			/* Adjust for extra allocation */
			x = x + MAX (0, widget_width -
			                    (max_width * 2 + priv->spacing * 3)) /
			            2;
			y = y + MAX (0, widget_height - (height + priv->spacing * 2)) / 2;
		} else {
			x = priv->spacing;
			y = priv->spacing;

			/* Adjust for extra allocation */
			x = x + MAX (0, widget_width - (width + priv->spacing * 2)) / 2;
			y = y + MAX (0, widget_height - (height + priv->spacing * 2)) / 2;
		}

		page_area->x = x;
		page_area->y = y;
	}
}

static void
pps_view_layout_size_request_continuous_dual_page (PpsViewLayout *layout,
                                                   GtkRequisition *requisition)
{
	gint n_pages;
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);

	n_pages = pps_document_get_n_pages (pps_document_model_get_document (priv->model)) + 1;
	get_page_y_offset (layout, n_pages, &requisition->height);

	if (pps_document_model_get_sizing_mode (priv->model) == PPS_SIZING_FREE) {
		gint max_width;

		pps_document_model_get_max_page_size (priv->model, &max_width, NULL);
		requisition->width = max_width * 2 + priv->spacing * 3;
	} else {
		requisition->width = 1;
	}
}

static void
pps_view_layout_size_request_continuous (PpsViewLayout *layout,
                                         GtkRequisition *requisition)
{
	gint n_pages;
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);

	n_pages = pps_document_get_n_pages (pps_document_model_get_document (priv->model));
	get_page_y_offset (layout, n_pages, &requisition->height);

	if (pps_document_model_get_sizing_mode (priv->model) == PPS_SIZING_FREE) {
		gint max_width;

		pps_document_model_get_max_page_size (priv->model, &max_width, NULL);
		requisition->width = max_width + priv->spacing * 2;
	} else {
		requisition->width = 1;
	}
}

static void
pps_view_layout_size_request_dual_page (PpsViewLayout *layout,
                                        GtkRequisition *requisition)
{
	gint width, height;
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);
	PpsDocument *document = pps_document_model_get_document (priv->model);
	PpsSizingMode sizing_mode = pps_document_model_get_sizing_mode (priv->model);
	gint current_page = pps_view_layout_get_current_page (layout);

	/* Find the largest of the two. */
	pps_document_model_get_page_size (priv->model,
	                                  current_page,
	                                  &width, &height);
	if (current_page + 1 < pps_document_get_n_pages (document)) {
		gint width_2, height_2;
		pps_document_model_get_page_size (priv->model,
		                                  current_page + 1,
		                                  &width_2, &height_2);
		if (width_2 > width) {
			width = width_2;
			height = height_2;
		}
	}

	if (sizing_mode == PPS_SIZING_FIT_PAGE) {
		requisition->height = 1;
	} else {
		requisition->height = height + priv->spacing * 2;
	}

	if (sizing_mode == PPS_SIZING_FREE) {
		requisition->width = width * 2 + priv->spacing * 3;
	} else {
		requisition->width = 1;
	}
}

static void
pps_view_layout_size_request_single_page (PpsViewLayout *layout,
                                          GtkRequisition *requisition)
{
	gint width, height;
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);
	PpsSizingMode sizing_mode = pps_document_model_get_sizing_mode (priv->model);
	gint current_page = pps_view_layout_get_current_page (layout);

	pps_document_model_get_page_size (priv->model, current_page, &width, &height);

	if (sizing_mode == PPS_SIZING_FIT_PAGE) {
		requisition->height = 1;
	} else {
		requisition->height = height + (2 * priv->spacing);
	}

	if (sizing_mode == PPS_SIZING_FREE) {
		requisition->width = width + (2 * priv->spacing);
	} else {
		requisition->width = 1;
	}
}

void
pps_view_layout_size_request (PpsViewLayout *layout)
{
	gboolean dual_page, continuous;
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);

	if (pps_document_model_get_document (priv->model) == NULL) {
		priv->requisition.width = 1;
		priv->requisition.height = 1;
	} else {
		dual_page = is_dual_page (layout, NULL);
		continuous = pps_document_model_get_continuous (priv->model);

		if (continuous && dual_page)
			pps_view_layout_size_request_continuous_dual_page (layout, &priv->requisition);
		else if (continuous)
			pps_view_layout_size_request_continuous (layout, &priv->requisition);
		else if (dual_page)
			pps_view_layout_size_request_dual_page (layout, &priv->requisition);
		else
			pps_view_layout_size_request_single_page (layout, &priv->requisition);
	}
}

static GtkSizeRequestMode
pps_view_layout_get_request_mode (GtkLayoutManager *manager,
                                  GtkWidget *widget)
{
	return GTK_SIZE_REQUEST_CONSTANT_SIZE;
}

static void
pps_view_layout_measure (GtkLayoutManager *manager,
                         GtkWidget *widget,
                         GtkOrientation orientation,
                         int for_size,
                         int *minimum,
                         int *natural,
                         int *minimum_baseline,
                         int *natural_baseline)
{
	PpsViewLayout *layout = PPS_VIEW_LAYOUT (manager);
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);

	pps_view_layout_size_request (layout);

	if (natural) {
		if (orientation == GTK_ORIENTATION_HORIZONTAL)
			*natural = priv->requisition.width;

		if (orientation == GTK_ORIENTATION_VERTICAL)
			*natural = priv->requisition.height;
	}

	if (minimum)
		*minimum = 0;
}

static void
pps_view_layout_allocate (GtkLayoutManager *manager,
                          GtkWidget *widget,
                          int width,
                          int height,
                          int baseline)
{
	PpsViewLayout *layout = PPS_VIEW_LAYOUT (manager);
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);
	PpsView *view = PPS_VIEW (gtk_layout_manager_get_widget (GTK_LAYOUT_MANAGER (layout)));

	PpsSizingMode sizing_mode = pps_document_model_get_sizing_mode (priv->model);
	GdkRectangle view_area;
	guint scroll_x, scroll_y;
	gint x, y;

	if (!pps_document_model_get_document (priv->model))
		return;

	if (sizing_mode == PPS_SIZING_FIT_WIDTH ||
	    sizing_mode == PPS_SIZING_FIT_PAGE ||
	    sizing_mode == PPS_SIZING_AUTOMATIC)
		pps_view_zoom_for_size (view, width, height);

	pps_view_update_adjustment_values (view);
	view_update_range_and_current_page (view);

	pps_view_set_pending_scroll (view, SCROLL_TO_KEEP_POSITION);

	get_scroll_offset (view, &scroll_x, &scroll_y);

	view_area.x = 0;
	view_area.y = 0;
	view_area.width = width;
	view_area.height = height;

	for (GtkWidget *child = gtk_widget_get_first_child (widget);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		GdkRectangle page_area;
		PpsViewPage *page;
		gint page_index;

		if (!PPS_IS_VIEW_PAGE (child))
			continue;

		page = PPS_VIEW_PAGE (child);
		page_index = pps_view_page_get_page (page);

		if (page_index < 0) {
			gtk_widget_set_child_visible (GTK_WIDGET (page), FALSE);
			continue;
		}

		if (!pps_view_is_page_visible (view, page_index)) {
			gtk_widget_set_child_visible (GTK_WIDGET (page), FALSE);
			continue;
		}

		pps_view_layout_get_page_extents (layout, page_index, &page_area);
		page_area.x -= scroll_x;
		page_area.y -= scroll_y;

		// TODO: should use CSS padding box
		gtk_widget_set_child_visible (GTK_WIDGET (page), gdk_rectangle_intersect (&page_area, &view_area, NULL));
		gtk_widget_size_allocate (GTK_WIDGET (page), &page_area, baseline);
	}

	for (GtkWidget *child = gtk_widget_get_first_child (widget);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		PpsViewChild *data = g_object_get_data (G_OBJECT (child), "pps-child");
		GdkRectangle view_area;

		if (!data || !gtk_widget_get_visible (child))
			continue;

		_pps_view_transform_doc_rect_to_view_rect (view, data->page, &data->doc_rect, &view_area);
		view_area.x -= scroll_x;
		view_area.y -= scroll_y;

		gtk_widget_set_size_request (child, view_area.width, view_area.height);
		// TODO: this is a temporary solution to eliminate the warning
		gtk_widget_measure (child, GTK_ORIENTATION_HORIZONTAL, view_area.width, NULL, NULL, NULL, NULL);
		gtk_widget_size_allocate (child, &view_area, baseline);
	}

	if (pps_document_misc_get_pointer_position (GTK_WIDGET (view), &x, &y))
		pps_view_handle_cursor_over_xy (view, x, y);
}

static void
pps_view_layout_init (PpsViewLayout *layout)
{
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);

	priv->spacing = 12;
}

static void
pps_view_layout_dispose (GObject *object)
{
	PpsViewLayout *layout = PPS_VIEW_LAYOUT (object);
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);

	g_clear_object (&priv->model);

	G_OBJECT_CLASS (pps_view_layout_parent_class)->dispose (object);
}

static void
pps_view_layout_class_init (PpsViewLayoutClass *layout_class)
{
	GObjectClass *object_class = G_OBJECT_CLASS (layout_class);
	GtkLayoutManagerClass *layout_manager_class = GTK_LAYOUT_MANAGER_CLASS (layout_class);

	object_class->dispose = pps_view_layout_dispose;

	layout_manager_class->measure = pps_view_layout_measure;
	layout_manager_class->allocate = pps_view_layout_allocate;
	layout_manager_class->get_request_mode = pps_view_layout_get_request_mode;
}

static void
pps_view_layout_document_changed_cb (PpsDocumentModel *model,
                                     GParamSpec *pspec,
                                     PpsViewLayout *layout)
{
	// TODO: clear cache first
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);

	priv->height_to_page_cache = pps_view_layout_get_height_to_page_cache (layout);
}

void
pps_view_layout_set_model (PpsViewLayout *layout,
                           PpsDocumentModel *model)
{
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);

	g_set_object (&priv->model, model);

	g_signal_connect (priv->model, "notify::document",
	                  G_CALLBACK (pps_view_layout_document_changed_cb),
	                  layout);
}

void
pps_view_layout_get_requisition (PpsViewLayout *layout,
                                 GtkRequisition *requisition)
{
	PpsViewLayoutPrivate *priv = GET_PRIVATE (layout);

	*requisition = priv->requisition;
}
