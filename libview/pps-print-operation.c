// SPDX-License-Identifier: GPL-2.0-or-later
/* this file is part of papers, a gnome document viewer
 *
 * Copyright © 2008 Carlos Garcia Campos <carlosgc@gnome.org>
 * Copyright © 2016, Red Hat, Inc.
 * Copyright © 2018, 2021 Christian Persch
 */

#include <config.h>

#include "pps-print-operation.h"

#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <unistd.h>

#include <adwaita.h>

#include "pps-job-scheduler.h"
#include "pps-jobs.h"

enum {
	PROP_0,
	PROP_DOCUMENT
};

enum {
	DONE,
	BEGIN_PRINT,
	STATUS_CHANGED,
	LAST_SIGNAL
};

static guint signals[LAST_SIGNAL] = { 0 };

struct _PpsPrintOperation {
	GObject parent;

	PpsDocument *document;

	gboolean print_preview;

	/* Progress */
	gchar *status;
	gdouble progress;
};

struct _PpsPrintOperationClass {
	GObjectClass parent_class;

	void (*set_current_page) (PpsPrintOperation *op,
	                          gint current_page);
	void (*set_print_settings) (PpsPrintOperation *op,
	                            GtkPrintSettings *print_settings);
	GtkPrintSettings *(*get_print_settings) (PpsPrintOperation *op);
	void (*set_default_page_setup) (PpsPrintOperation *op,
	                                GtkPageSetup *page_setup);
	GtkPageSetup *(*get_default_page_setup) (PpsPrintOperation *op);
	void (*set_job_name) (PpsPrintOperation *op,
	                      const gchar *job_name);
	const gchar *(*get_job_name) (PpsPrintOperation *op);
	void (*run) (PpsPrintOperation *op,
	             GtkWindow *parent);
	void (*cancel) (PpsPrintOperation *op);
	void (*get_error) (PpsPrintOperation *op,
	                   GError **error);
	void (*set_embed_page_setup) (PpsPrintOperation *op,
	                              gboolean embed);
	gboolean (*get_embed_page_setup) (PpsPrintOperation *op);

	/* signals */
	void (*done) (PpsPrintOperation *op,
	              GtkPrintOperationResult result);
	void (*begin_print) (PpsPrintOperation *op);
	void (*status_changed) (PpsPrintOperation *op);
};

G_DEFINE_ABSTRACT_TYPE (PpsPrintOperation, pps_print_operation, G_TYPE_OBJECT)

static void
pps_print_operation_finalize (GObject *object)
{
	PpsPrintOperation *op = PPS_PRINT_OPERATION (object);

	g_clear_object (&op->document);
	g_clear_pointer (&op->status, g_free);

	G_OBJECT_CLASS (pps_print_operation_parent_class)->finalize (object);
}

static void
pps_print_operation_set_property (GObject *object,
                                  guint prop_id,
                                  const GValue *value,
                                  GParamSpec *pspec)
{
	PpsPrintOperation *op = PPS_PRINT_OPERATION (object);

	switch (prop_id) {
	case PROP_DOCUMENT:
		op->document = g_value_dup_object (value);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
	}
}

static void
pps_print_operation_init (PpsPrintOperation *op)
{
}

static void
pps_print_operation_class_init (PpsPrintOperationClass *klass)
{
	GObjectClass *g_object_class = G_OBJECT_CLASS (klass);

	g_object_class->set_property = pps_print_operation_set_property;
	g_object_class->finalize = pps_print_operation_finalize;

	g_object_class_install_property (g_object_class,
	                                 PROP_DOCUMENT,
	                                 g_param_spec_object ("document",
	                                                      "Document",
	                                                      "The document to print",
	                                                      PPS_TYPE_DOCUMENT,
	                                                      G_PARAM_WRITABLE |
	                                                          G_PARAM_CONSTRUCT_ONLY |
	                                                          G_PARAM_STATIC_STRINGS));
	signals[DONE] =
	    g_signal_new ("done",
	                  G_TYPE_FROM_CLASS (g_object_class),
	                  G_SIGNAL_RUN_LAST,
	                  G_STRUCT_OFFSET (PpsPrintOperationClass, done),
	                  NULL, NULL,
	                  g_cclosure_marshal_VOID__ENUM,
	                  G_TYPE_NONE, 1,
	                  GTK_TYPE_PRINT_OPERATION_RESULT);
	signals[BEGIN_PRINT] =
	    g_signal_new ("begin_print",
	                  G_TYPE_FROM_CLASS (g_object_class),
	                  G_SIGNAL_RUN_LAST,
	                  G_STRUCT_OFFSET (PpsPrintOperationClass, begin_print),
	                  NULL, NULL,
	                  g_cclosure_marshal_VOID__VOID,
	                  G_TYPE_NONE, 0);
	signals[STATUS_CHANGED] =
	    g_signal_new ("status_changed",
	                  G_TYPE_FROM_CLASS (g_object_class),
	                  G_SIGNAL_RUN_LAST,
	                  G_STRUCT_OFFSET (PpsPrintOperationClass, status_changed),
	                  NULL, NULL,
	                  g_cclosure_marshal_VOID__VOID,
	                  G_TYPE_NONE, 0);
}

/* Public methods */
void
pps_print_operation_set_current_page (PpsPrintOperation *op,
                                      gint current_page)
{
	PpsPrintOperationClass *class = PPS_PRINT_OPERATION_GET_CLASS (op);

	g_return_if_fail (PPS_IS_PRINT_OPERATION (op));
	g_return_if_fail (current_page >= 0);

	class->set_current_page (op, current_page);
}

void
pps_print_operation_set_print_settings (PpsPrintOperation *op,
                                        GtkPrintSettings *print_settings)
{
	PpsPrintOperationClass *class = PPS_PRINT_OPERATION_GET_CLASS (op);

	g_return_if_fail (PPS_IS_PRINT_OPERATION (op));
	g_return_if_fail (GTK_IS_PRINT_SETTINGS (print_settings));

	class->set_print_settings (op, print_settings);
}

/**
 * pps_print_operation_get_print_settings:
 * @op: an #PpsPrintOperation
 *
 * Returns: (transfer none): a #GtkPrintSettings
 */
GtkPrintSettings *
pps_print_operation_get_print_settings (PpsPrintOperation *op)
{
	PpsPrintOperationClass *class = PPS_PRINT_OPERATION_GET_CLASS (op);

	g_return_val_if_fail (PPS_IS_PRINT_OPERATION (op), NULL);

	return class->get_print_settings (op);
}

void
pps_print_operation_set_default_page_setup (PpsPrintOperation *op,
                                            GtkPageSetup *page_setup)
{
	PpsPrintOperationClass *class = PPS_PRINT_OPERATION_GET_CLASS (op);

	g_return_if_fail (PPS_IS_PRINT_OPERATION (op));
	g_return_if_fail (GTK_IS_PAGE_SETUP (page_setup));

	class->set_default_page_setup (op, page_setup);
}

/**
 * pps_print_operation_get_default_page_setup:
 * @op: an #PpsPrintOperation
 *
 * Returns: (transfer none): a #GtkPageSetup
 */
GtkPageSetup *
pps_print_operation_get_default_page_setup (PpsPrintOperation *op)
{
	PpsPrintOperationClass *class = PPS_PRINT_OPERATION_GET_CLASS (op);

	g_return_val_if_fail (PPS_IS_PRINT_OPERATION (op), NULL);

	return class->get_default_page_setup (op);
}

void
pps_print_operation_set_job_name (PpsPrintOperation *op,
                                  const gchar *job_name)
{
	PpsPrintOperationClass *class = PPS_PRINT_OPERATION_GET_CLASS (op);

	g_return_if_fail (PPS_IS_PRINT_OPERATION (op));
	g_return_if_fail (job_name != NULL);

	class->set_job_name (op, job_name);
}

const gchar *
pps_print_operation_get_job_name (PpsPrintOperation *op)
{
	PpsPrintOperationClass *class = PPS_PRINT_OPERATION_GET_CLASS (op);

	g_return_val_if_fail (PPS_IS_PRINT_OPERATION (op), NULL);

	return class->get_job_name (op);
}

void
pps_print_operation_run (PpsPrintOperation *op,
                         GtkWindow *parent)
{
	PpsPrintOperationClass *class = PPS_PRINT_OPERATION_GET_CLASS (op);

	g_return_if_fail (PPS_IS_PRINT_OPERATION (op));

	class->run (op, parent);
}

void
pps_print_operation_cancel (PpsPrintOperation *op)
{
	PpsPrintOperationClass *class = PPS_PRINT_OPERATION_GET_CLASS (op);

	g_return_if_fail (PPS_IS_PRINT_OPERATION (op));

	class->cancel (op);
}

void
pps_print_operation_get_error (PpsPrintOperation *op,
                               GError **error)
{
	PpsPrintOperationClass *class = PPS_PRINT_OPERATION_GET_CLASS (op);

	g_return_if_fail (PPS_IS_PRINT_OPERATION (op));

	class->get_error (op, error);
}

void
pps_print_operation_set_embed_page_setup (PpsPrintOperation *op,
                                          gboolean embed)
{
	PpsPrintOperationClass *class = PPS_PRINT_OPERATION_GET_CLASS (op);

	g_return_if_fail (PPS_IS_PRINT_OPERATION (op));

	class->set_embed_page_setup (op, embed);
}

gboolean
pps_print_operation_get_embed_page_setup (PpsPrintOperation *op)
{
	PpsPrintOperationClass *class = PPS_PRINT_OPERATION_GET_CLASS (op);

	g_return_val_if_fail (PPS_IS_PRINT_OPERATION (op), FALSE);

	return class->get_embed_page_setup (op);
}

const gchar *
pps_print_operation_get_status (PpsPrintOperation *op)
{
	g_return_val_if_fail (PPS_IS_PRINT_OPERATION (op), NULL);

	return op->status ? op->status : "";
}

gdouble
pps_print_operation_get_progress (PpsPrintOperation *op)
{
	g_return_val_if_fail (PPS_IS_PRINT_OPERATION (op), 0.0);

	return op->progress;
}

static void
pps_print_operation_update_status (PpsPrintOperation *op,
                                   gint page,
                                   gint n_pages,
                                   gdouble progress)
{
	if (op->status && op->progress == progress)
		return;

	g_free (op->status);

	if (op->print_preview) {
		if (page == -1) {
			/* Initial state */
			op->status = g_strdup (_ ("Preparing preview…"));
		} else if (page > n_pages) {
			op->status = g_strdup (_ ("Finishing…"));
		} else {
			op->status = g_strdup_printf (_ ("Generating preview: page %d of %d"),
			                              page, n_pages);
		}
	} else {
		if (page == -1) {
			/* Initial state */
			op->status = g_strdup (_ ("Preparing to print…"));
		} else if (page > n_pages) {
			op->status = g_strdup (_ ("Finishing…"));
		} else {
			op->status = g_strdup_printf (_ ("Printing page %d of %d…"),
			                              page, n_pages);
		}
	}

	op->progress = MIN (1.0, progress);

	g_signal_emit (op, signals[STATUS_CHANGED], 0);
}

/* Print to cairo interface */
#define PPS_TYPE_PRINT_OPERATION_PRINT (pps_print_operation_print_get_type ())
#define PPS_PRINT_OPERATION_PRINT(object) (G_TYPE_CHECK_INSTANCE_CAST ((object), PPS_TYPE_PRINT_OPERATION_PRINT, PpsPrintOperationPrint))
#define PPS_PRINT_OPERATION_PRINT_CLASS(klass) (G_TYPE_CHECK_CLASS_CAST ((klass), PPS_TYPE_PRINT_OPERATION_PRINT, PpsPrintOperationPrintClass))
#define PPS_IS_PRINT_OPERATION_PRINT(object) (G_TYPE_CHECK_INSTANCE_TYPE ((object), PPS_TYPE_PRINT_OPERATION_PRINT))

typedef struct _PpsPrintOperationPrint PpsPrintOperationPrint;
typedef struct _PpsPrintOperationPrintClass PpsPrintOperationPrintClass;

static GType pps_print_operation_print_get_type (void) G_GNUC_CONST;

typedef enum {
	PPS_SCALE_NONE,
	PPS_SCALE_SHRINK_TO_PRINTABLE_AREA,
	PPS_SCALE_FIT_TO_PRINTABLE_AREA
} PpsPrintScale;

#define PPS_PRINT_SETTING_PAGE_SCALE "papers-print-setting-page-scale"
#define PPS_PRINT_SETTING_AUTOROTATE "papers-print-setting-page-autorotate"
#define PPS_PRINT_SETTING_PAGE_SIZE "papers-print-setting-page-size"
#define PPS_PRINT_SETTING_DRAW_BORDERS "papers-print-setting-page-draw-borders"

struct _PpsPrintOperationPrint {
	PpsPrintOperation parent;

	GtkPrintOperation *op;
	gint n_pages_to_print;
	gint total;
	PpsJob *job_print;
	gchar *job_name;

	/* Page handling tab */
	GtkWidget *scale_dropdown;
	PpsPrintScale page_scale;
	GtkWidget *autorotate_button;
	gboolean autorotate;
	GtkWidget *source_button;
	gboolean use_source_size;
	GtkWidget *borders_button;
	gboolean draw_borders;
};

struct _PpsPrintOperationPrintClass {
	PpsPrintOperationClass parent_class;
};

G_DEFINE_TYPE (PpsPrintOperationPrint, pps_print_operation_print, PPS_TYPE_PRINT_OPERATION)

static void
pps_print_operation_print_set_current_page (PpsPrintOperation *op,
                                            gint current_page)
{
	PpsPrintOperationPrint *print = PPS_PRINT_OPERATION_PRINT (op);

	gtk_print_operation_set_current_page (print->op, current_page);
}

static void
pps_print_operation_print_set_print_settings (PpsPrintOperation *op,
                                              GtkPrintSettings *print_settings)
{
	PpsPrintOperationPrint *print = PPS_PRINT_OPERATION_PRINT (op);

	gtk_print_operation_set_print_settings (print->op, print_settings);
}

static GtkPrintSettings *
pps_print_operation_print_get_print_settings (PpsPrintOperation *op)
{
	PpsPrintOperationPrint *print = PPS_PRINT_OPERATION_PRINT (op);

	return gtk_print_operation_get_print_settings (print->op);
}

static void
pps_print_operation_print_set_default_page_setup (PpsPrintOperation *op,
                                                  GtkPageSetup *page_setup)
{
	PpsPrintOperationPrint *print = PPS_PRINT_OPERATION_PRINT (op);

	gtk_print_operation_set_default_page_setup (print->op, page_setup);
}

static GtkPageSetup *
pps_print_operation_print_get_default_page_setup (PpsPrintOperation *op)
{
	PpsPrintOperationPrint *print = PPS_PRINT_OPERATION_PRINT (op);

	return gtk_print_operation_get_default_page_setup (print->op);
}

static void
pps_print_operation_print_set_job_name (PpsPrintOperation *op,
                                        const gchar *job_name)
{
	PpsPrintOperationPrint *print = PPS_PRINT_OPERATION_PRINT (op);

	g_free (print->job_name);
	print->job_name = g_strdup (job_name);

	gtk_print_operation_set_job_name (print->op, print->job_name);
}

static const gchar *
pps_print_operation_print_get_job_name (PpsPrintOperation *op)
{
	PpsPrintOperationPrint *print = PPS_PRINT_OPERATION_PRINT (op);

	if (!print->job_name) {
		gchar *name;

		g_object_get (print->op, "job_name", &name, NULL);
		print->job_name = name;
	}

	return print->job_name;
}

static void
pps_print_operation_print_run (PpsPrintOperation *op,
                               GtkWindow *parent)
{
	PpsPrintOperationPrint *print = PPS_PRINT_OPERATION_PRINT (op);

	gtk_print_operation_run (print->op,
	                         GTK_PRINT_OPERATION_ACTION_PRINT_DIALOG,
	                         parent, NULL);
}

static void
pps_print_operation_print_cancel (PpsPrintOperation *op)
{
	PpsPrintOperationPrint *print = PPS_PRINT_OPERATION_PRINT (op);

	if (print->job_print)
		pps_job_cancel (print->job_print);
	else
		gtk_print_operation_cancel (print->op);
}

static void
pps_print_operation_print_get_error (PpsPrintOperation *op,
                                     GError **error)
{
	PpsPrintOperationPrint *print = PPS_PRINT_OPERATION_PRINT (op);

	gtk_print_operation_get_error (print->op, error);
}

static void
pps_print_operation_print_set_embed_page_setup (PpsPrintOperation *op,
                                                gboolean embed)
{
	PpsPrintOperationPrint *print = PPS_PRINT_OPERATION_PRINT (op);

	gtk_print_operation_set_embed_page_setup (print->op, embed);
}

static gboolean
pps_print_operation_print_get_embed_page_setup (PpsPrintOperation *op)
{
	PpsPrintOperationPrint *print = PPS_PRINT_OPERATION_PRINT (op);

	return gtk_print_operation_get_embed_page_setup (print->op);
}

static void
pps_print_operation_print_begin_print (PpsPrintOperationPrint *print,
                                       GtkPrintContext *context)
{
	PpsPrintOperation *op = PPS_PRINT_OPERATION (print);
	gint n_pages;

	n_pages = pps_document_get_n_pages (op->document);
	gtk_print_operation_set_n_pages (print->op, n_pages);
	pps_print_operation_update_status (op, -1, n_pages, 0);

	g_signal_emit (op, signals[BEGIN_PRINT], 0);
}

static void
pps_print_operation_print_done (PpsPrintOperationPrint *print,
                                GtkPrintOperationResult result)
{
	PpsPrintOperation *op = PPS_PRINT_OPERATION (print);

	pps_print_operation_update_status (op, 0, print->n_pages_to_print, 1.0);

	g_signal_emit (op, signals[DONE], 0, result);
}

static void
pps_print_operation_print_status_changed (PpsPrintOperationPrint *print)
{
	GtkPrintStatus status;

	status = gtk_print_operation_get_status (print->op);
	if (status == GTK_PRINT_STATUS_GENERATING_DATA)
		print->n_pages_to_print = gtk_print_operation_get_n_pages_to_print (print->op);
}

static void
print_job_finished (PpsJobPrint *job,
                    PpsPrintOperationPrint *print)
{
	PpsPrintOperation *op = PPS_PRINT_OPERATION (print);

	gtk_print_operation_draw_page_finish (print->op);

	print->total++;
	pps_print_operation_update_status (op, print->total,
	                                   print->n_pages_to_print,
	                                   print->total / (gdouble) print->n_pages_to_print);
	pps_job_print_set_cairo (job, NULL);
}

static void
print_job_cancelled (PpsJobPrint *job,
                     PpsPrintOperationPrint *print)
{
	gtk_print_operation_draw_page_finish (print->op);
}

static void
pps_print_operation_print_request_page_setup (PpsPrintOperationPrint *print,
                                              GtkPrintContext *context,
                                              gint page_nr,
                                              GtkPageSetup *setup)
{
	PpsPrintOperation *op = PPS_PRINT_OPERATION (print);
	gdouble width, height;
	GtkPaperSize *paper_size;

	pps_document_get_page_size (op->document, page_nr,
	                            &width, &height);

	if (print->use_source_size) {
		paper_size = gtk_paper_size_new_custom ("custom", "custom",
		                                        width, height, GTK_UNIT_POINTS);
		gtk_page_setup_set_paper_size_and_default_margins (setup, paper_size);
		gtk_paper_size_free (paper_size);
	}

	if (print->autorotate) {
		gdouble paper_width, paper_height;
		gboolean page_is_landscape, paper_is_landscape;

		GtkPaperSize *psize = gtk_page_setup_get_paper_size (setup);
		paper_width = gtk_paper_size_get_width (psize, GTK_UNIT_POINTS);
		paper_height = gtk_paper_size_get_height (psize, GTK_UNIT_POINTS);

		paper_is_landscape = paper_width > paper_height;
		page_is_landscape = width > height;

		if (page_is_landscape != paper_is_landscape)
			gtk_page_setup_set_orientation (setup, GTK_PAGE_ORIENTATION_LANDSCAPE);
		else
			gtk_page_setup_set_orientation (setup, GTK_PAGE_ORIENTATION_PORTRAIT);
	}
}

static void
_print_context_get_hard_margins (GtkPrintContext *context,
                                 gdouble *top,
                                 gdouble *bottom,
                                 gdouble *left,
                                 gdouble *right)
{
	if (!gtk_print_context_get_hard_margins (context, top, bottom, left, right)) {
		*top = 0;
		*bottom = 0;
		*left = 0;
		*right = 0;
	}
}

static void
pps_print_operation_print_get_scaled_page_size (PpsPrintOperationPrint *print,
                                                gint page,
                                                gdouble *width,
                                                gdouble *height,
                                                gdouble *manual_scale)
{
	GtkPrintSettings *settings;

	pps_document_get_page_size (PPS_PRINT_OPERATION (print)->document,
	                            page, width, height);

	settings = gtk_print_operation_get_print_settings (print->op);
	*manual_scale = gtk_print_settings_get_scale (settings) / 100.0;
	if (*manual_scale == 1.0)
		return;

	*width *= *manual_scale;
	*height *= *manual_scale;
}

static void
pps_print_operation_print_draw_page (PpsPrintOperationPrint *print,
                                     GtkPrintContext *context,
                                     gint page)
{
	PpsPrintOperation *op = PPS_PRINT_OPERATION (print);
	cairo_t *cr;
	gdouble cr_width, cr_height;
	gdouble width, height, manual_scale, scale;
	gdouble x_scale, y_scale;
	gdouble x_offset, y_offset;
	gdouble top, bottom, left, right;

	gtk_print_operation_set_defer_drawing (print->op);

	if (!print->job_print) {
		print->job_print = pps_job_print_new (op->document);
		g_signal_connect (G_OBJECT (print->job_print), "finished",
		                  G_CALLBACK (print_job_finished),
		                  (gpointer) print);
		g_signal_connect (G_OBJECT (print->job_print), "cancelled",
		                  G_CALLBACK (print_job_cancelled),
		                  (gpointer) print);
	} else if (g_cancellable_is_cancelled (pps_job_get_cancellable (print->job_print))) {
		gtk_print_operation_cancel (print->op);
		pps_job_print_set_cairo (PPS_JOB_PRINT (print->job_print), NULL);
		return;
	}

	pps_job_print_set_page (PPS_JOB_PRINT (print->job_print), page);

	cr = gtk_print_context_get_cairo_context (context);
	cr_width = gtk_print_context_get_width (context);
	cr_height = gtk_print_context_get_height (context);
	pps_print_operation_print_get_scaled_page_size (print, page, &width, &height, &manual_scale);

	if (print->page_scale == PPS_SCALE_NONE) {
		/* Center document page on the printed page */
		if (print->autorotate) {
			x_offset = (cr_width - width) / (2 * manual_scale);
			y_offset = (cr_height - height) / (2 * manual_scale);
			cairo_translate (cr, x_offset, y_offset);
		}
	} else {
		_print_context_get_hard_margins (context, &top, &bottom, &left, &right);

		x_scale = (cr_width - left - right) / width;
		y_scale = (cr_height - top - bottom) / height;
		scale = MIN (x_scale, y_scale);

		/* Ignore scale > 1 when shrinking to printable area */
		if (scale > 1.0 && print->page_scale == PPS_SCALE_SHRINK_TO_PRINTABLE_AREA)
			scale = 1.0;

		if (print->autorotate) {
			x_offset = (cr_width - scale * width) / (2 * manual_scale);
			y_offset = (cr_height - scale * height) / (2 * manual_scale);
			cairo_translate (cr, x_offset, y_offset);

			/* Ensure document page is within the margins. The
			 * scale guarantees the document will fit in the
			 * margins so we just need to check each side and
			 * if it overhangs the margin, translate it to the
			 * margin. */
			if (x_offset < left)
				cairo_translate (cr, left - x_offset, 0);

			if (x_offset < right)
				cairo_translate (cr, -(right - x_offset), 0);

			if (y_offset < top)
				cairo_translate (cr, 0, top - y_offset);

			if (y_offset < bottom)
				cairo_translate (cr, 0, -(bottom - y_offset));
		} else {
			cairo_translate (cr, left, top);
		}

		if (print->page_scale == PPS_SCALE_FIT_TO_PRINTABLE_AREA || scale < 1.0) {
			cairo_scale (cr, scale, scale);
		}
	}

	if (print->draw_borders) {
		cairo_set_line_width (cr, 1);
		cairo_set_source_rgb (cr, 0., 0., 0.);
		cairo_rectangle (cr, 0, 0,
		                 gtk_print_context_get_width (context),
		                 gtk_print_context_get_height (context));
		cairo_stroke (cr);
	}

	pps_job_print_set_cairo (PPS_JOB_PRINT (print->job_print), cr);
	pps_job_scheduler_push_job (print->job_print, PPS_JOB_PRIORITY_NONE);
}

static GObject *
pps_print_operation_print_create_custom_widget (PpsPrintOperationPrint *print,
                                                GtkPrintContext *context)
{
	GtkPrintSettings *settings;
	GtkWidget *label;
	GtkWidget *grid;
	PpsPrintScale page_scale;
	gboolean autorotate;
	gboolean use_source_size;
	gboolean draw_borders;

	settings = gtk_print_operation_get_print_settings (print->op);
	page_scale = gtk_print_settings_get_int_with_default (settings, PPS_PRINT_SETTING_PAGE_SCALE, 1);
	autorotate = gtk_print_settings_has_key (settings, PPS_PRINT_SETTING_AUTOROTATE) ? gtk_print_settings_get_bool (settings, PPS_PRINT_SETTING_AUTOROTATE) : TRUE;
	use_source_size = gtk_print_settings_get_bool (settings, PPS_PRINT_SETTING_PAGE_SIZE);
	draw_borders = gtk_print_settings_has_key (settings, PPS_PRINT_SETTING_DRAW_BORDERS) ? gtk_print_settings_get_bool (settings, PPS_PRINT_SETTING_DRAW_BORDERS) : FALSE;

	grid = gtk_grid_new ();
	gtk_grid_set_row_spacing (GTK_GRID (grid), 6);
	gtk_grid_set_column_spacing (GTK_GRID (grid), 12);
	gtk_widget_set_margin_top (grid, 12);
	gtk_widget_set_margin_bottom (grid, 12);
	gtk_widget_set_margin_start (grid, 12);
	gtk_widget_set_margin_end (grid, 12);

	label = gtk_label_new (_ ("Page Scaling:"));
	gtk_widget_set_halign (GTK_WIDGET (label), GTK_ALIGN_START);

	gtk_grid_attach (GTK_GRID (grid), label, 0, 0, 1, 1);

	/* translators: Value for 'Page Scaling:' to not scale the document pages on printing */
	print->scale_dropdown = gtk_drop_down_new_from_strings ((const char *[]) {
	    _ ("None"),
	    _ ("Shrink to Printable Area"),
	    _ ("Fit to Printable Area"),
	    NULL,
	});

	gtk_drop_down_set_selected (GTK_DROP_DOWN (print->scale_dropdown), page_scale);

	gtk_widget_set_tooltip_text (print->scale_dropdown,
	                             _ ("Scale document pages to fit the selected printer page. Select from one of the following:\n"
	                                "\n"
	                                "• “None”: No page scaling is performed.\n"
	                                "\n"
	                                "• “Shrink to Printable Area”: Document pages larger than the printable area"
	                                " are reduced to fit the printable area of the printer page.\n"
	                                "\n"
	                                "• “Fit to Printable Area”: Document pages are enlarged or reduced as"
	                                " required to fit the printable area of the printer page.\n"));
	gtk_grid_attach (GTK_GRID (grid), print->scale_dropdown, 1, 0, 1, 1);

	print->autorotate_button = gtk_check_button_new_with_label (_ ("Auto Rotate and Center"));
	gtk_check_button_set_active (GTK_CHECK_BUTTON (print->autorotate_button), autorotate);
	gtk_widget_set_tooltip_text (print->autorotate_button,
	                             _ ("Rotate printer page orientation of each page to match orientation of each document page. "
	                                "Document pages will be centered within the printer page."));
	gtk_grid_attach (GTK_GRID (grid), print->autorotate_button, 0, 1, 2, 1);

	print->source_button = gtk_check_button_new_with_label (_ ("Select page size using document page size"));
	gtk_check_button_set_active (GTK_CHECK_BUTTON (print->source_button), use_source_size);
	gtk_widget_set_tooltip_text (print->source_button, _ ("When enabled, each page will be printed on "
	                                                      "the same size paper as the document page."));
	gtk_grid_attach (GTK_GRID (grid), print->source_button, 0, 2, 2, 1);

	print->borders_button = gtk_check_button_new_with_label (_ ("Draw border around pages"));
	gtk_check_button_set_active (GTK_CHECK_BUTTON (print->borders_button), draw_borders);
	gtk_widget_set_tooltip_text (print->borders_button, _ ("When enabled, a border will be drawn "
	                                                       "around each page."));
	gtk_grid_attach (GTK_GRID (grid), print->borders_button, 0, 3, 2, 1);

	return G_OBJECT (grid);
}

static void
pps_print_operation_print_custom_widget_apply (PpsPrintOperationPrint *print,
                                               GtkPrintContext *context)
{
	GtkPrintSettings *settings;

	print->page_scale = gtk_drop_down_get_selected (GTK_DROP_DOWN (print->scale_dropdown));
	print->autorotate = gtk_check_button_get_active (GTK_CHECK_BUTTON (print->autorotate_button));
	print->use_source_size = gtk_check_button_get_active (GTK_CHECK_BUTTON (print->source_button));
	print->draw_borders = gtk_check_button_get_active (GTK_CHECK_BUTTON (print->borders_button));
	settings = gtk_print_operation_get_print_settings (print->op);
	gtk_print_settings_set_int (settings, PPS_PRINT_SETTING_PAGE_SCALE, print->page_scale);
	gtk_print_settings_set_bool (settings, PPS_PRINT_SETTING_AUTOROTATE, print->autorotate);
	gtk_print_settings_set_bool (settings, PPS_PRINT_SETTING_PAGE_SIZE, print->use_source_size);
	gtk_print_settings_set_bool (settings, PPS_PRINT_SETTING_PAGE_SIZE, print->draw_borders);
}

static gboolean
pps_print_operation_print_preview (PpsPrintOperationPrint *print)
{
	PPS_PRINT_OPERATION (print)->print_preview = TRUE;

	return FALSE;
}

static void
pps_print_operation_print_finalize (GObject *object)
{
	PpsPrintOperationPrint *print = PPS_PRINT_OPERATION_PRINT (object);
	GApplication *application;

	g_clear_object (&print->op);
	g_clear_pointer (&print->job_name, g_free);

	if (print->job_print) {
		if (!pps_job_is_finished (print->job_print))
			pps_job_cancel (print->job_print);
		g_signal_handlers_disconnect_by_func (print->job_print,
		                                      print_job_finished,
		                                      print);
		g_signal_handlers_disconnect_by_func (print->job_print,
		                                      print_job_cancelled,
		                                      print);
		g_clear_object (&print->job_print);
	}

	G_OBJECT_CLASS (pps_print_operation_print_parent_class)->finalize (object);

	application = g_application_get_default ();
	if (application)
		g_application_release (application);
}

static void
pps_print_operation_print_init (PpsPrintOperationPrint *print)
{
	GApplication *application;

	print->op = gtk_print_operation_new ();
	g_signal_connect_swapped (print->op, "begin_print",
	                          G_CALLBACK (pps_print_operation_print_begin_print),
	                          print);
	g_signal_connect_swapped (print->op, "done",
	                          G_CALLBACK (pps_print_operation_print_done),
	                          print);
	g_signal_connect_swapped (print->op, "draw_page",
	                          G_CALLBACK (pps_print_operation_print_draw_page),
	                          print);
	g_signal_connect_swapped (print->op, "status_changed",
	                          G_CALLBACK (pps_print_operation_print_status_changed),
	                          print);
	g_signal_connect_swapped (print->op, "request_page_setup",
	                          G_CALLBACK (pps_print_operation_print_request_page_setup),
	                          print);
	g_signal_connect_swapped (print->op, "create_custom_widget",
	                          G_CALLBACK (pps_print_operation_print_create_custom_widget),
	                          print);
	g_signal_connect_swapped (print->op, "custom_widget_apply",
	                          G_CALLBACK (pps_print_operation_print_custom_widget_apply),
	                          print);
	g_signal_connect_swapped (print->op, "preview",
	                          G_CALLBACK (pps_print_operation_print_preview),
	                          print);
	gtk_print_operation_set_allow_async (print->op, TRUE);
	gtk_print_operation_set_use_full_page (print->op, TRUE);
	gtk_print_operation_set_unit (print->op, GTK_UNIT_POINTS);
	gtk_print_operation_set_custom_tab_label (print->op, _ ("Page Handling"));

	application = g_application_get_default ();
	if (application)
		g_application_hold (application);
}

static void
pps_print_operation_print_class_init (PpsPrintOperationPrintClass *klass)
{
	GObjectClass *g_object_class = G_OBJECT_CLASS (klass);
	PpsPrintOperationClass *pps_print_op_class = PPS_PRINT_OPERATION_CLASS (klass);

	pps_print_op_class->set_current_page = pps_print_operation_print_set_current_page;
	pps_print_op_class->set_print_settings = pps_print_operation_print_set_print_settings;
	pps_print_op_class->get_print_settings = pps_print_operation_print_get_print_settings;
	pps_print_op_class->set_default_page_setup = pps_print_operation_print_set_default_page_setup;
	pps_print_op_class->get_default_page_setup = pps_print_operation_print_get_default_page_setup;
	pps_print_op_class->set_job_name = pps_print_operation_print_set_job_name;
	pps_print_op_class->get_job_name = pps_print_operation_print_get_job_name;
	pps_print_op_class->run = pps_print_operation_print_run;
	pps_print_op_class->cancel = pps_print_operation_print_cancel;
	pps_print_op_class->get_error = pps_print_operation_print_get_error;
	pps_print_op_class->set_embed_page_setup = pps_print_operation_print_set_embed_page_setup;
	pps_print_op_class->get_embed_page_setup = pps_print_operation_print_get_embed_page_setup;

	g_object_class->finalize = pps_print_operation_print_finalize;
}

/* Factory functions */

static GType
pps_print_operation_get_gtype_for_document (PpsDocument *document)
{
	GType type = G_TYPE_INVALID;

	if (PPS_IS_DOCUMENT_PRINT (document)) {
		type = PPS_TYPE_PRINT_OPERATION_PRINT;
	}

	return type;
}

gboolean
pps_print_operation_exists_for_document (PpsDocument *document)
{
	return pps_print_operation_get_gtype_for_document (document) != G_TYPE_INVALID;
}

/**
 * pps_print_operation_new:
 * @document: a #PpsDocument
 *
 * Factory method to construct #PpsPrintOperation
 *
 * Returns: (nullable): a #PpsPrintOperation
 */
PpsPrintOperation *
pps_print_operation_new (PpsDocument *document)
{
	GType type;

	type = pps_print_operation_get_gtype_for_document (document);
	if (type == G_TYPE_INVALID)
		return NULL;

	return PPS_PRINT_OPERATION (g_object_new (type, "document", document, NULL));
}
