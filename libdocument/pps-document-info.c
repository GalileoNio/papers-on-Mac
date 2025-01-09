// SPDX-License-Identifier: GPL-2.0-or-later
/*
 *  Copyright (C) 2009 Carlos Garcia Campos
 *  Copyright (C) 2004 Marco Pesenti Gritti
 *  Copyright © 2021 Christian Persch
 */

#include "config.h"

#include <stdlib.h>
#include <string.h>

#include "pps-document-info.h"
#include "pps-document-type-builtins.h"
#include "pps-xmp.h"

#ifdef HAVE__NL_MEASUREMENT_MEASUREMENT
#include <langinfo.h>
#endif

#include <glib/gi18n-lib.h>
#include <gtk/gtk.h>

struct _PpsDocumentInfo {
	GObject parent;

	char *title;
	char *format; /* eg, "pdf-1.5" */
	char *author;
	char *subject;
	char *keywords;
	char *creator;
	char *producer;
	char *linearized;
	char *security;
	GDateTime *creation_datetime;
	GDateTime *modified_datetime;
	gint layout;
	gint mode;
	guint ui_hints;
	guint permissions;
	int n_pages;
	double paper_height;
	double paper_width;

	PpsDocumentLicense *license;
	gint contains_js; /* whether it contains any javascript */
};

G_DEFINE_TYPE (PpsDocumentInfo, pps_document_info, G_TYPE_OBJECT);

enum {
	PROP_0,
	PROP_TITLE,
	PROP_AUTHOR,
	PROP_SUBJECT,
	PROP_KEYWORDS,
	PROP_CREATOR,
	PROP_PRODUCER,
	PROP_CREATION_DATETIME,
	PROP_MODIFIED_DATETIME,
	N_PROPS
};

static void
pps_document_info_init (PpsDocumentInfo *self)
{
	self->mode = self->contains_js = self->layout = -1;
}

static void
pps_document_info_get_property (GObject *object,
                                guint prop_id,
                                GValue *value,
                                GParamSpec *pspec)
{
	PpsDocumentInfo *info = PPS_DOCUMENT_INFO (object);
	switch (prop_id) {
	case PROP_TITLE:
		g_value_set_string (value, info->title);
		break;
	case PROP_AUTHOR:
		g_value_set_string (value, info->author);
		break;
	case PROP_SUBJECT:
		g_value_set_string (value, info->subject);
		break;
	case PROP_KEYWORDS:
		g_value_set_string (value, info->keywords);
		break;
	case PROP_CREATOR:
		g_value_set_string (value, info->creator);
		break;
	case PROP_PRODUCER:
		g_value_set_string (value, info->producer);
		break;
		break;
	case PROP_CREATION_DATETIME:
		g_value_set_boxed (value, info->creation_datetime);
		break;
	case PROP_MODIFIED_DATETIME:
		g_value_set_boxed (value, info->modified_datetime);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
pps_document_info_set_property (GObject *object,
                                guint prop_id,
                                const GValue *value,
                                GParamSpec *pspec)
{
	PpsDocumentInfo *info = PPS_DOCUMENT_INFO (object);
	switch (prop_id) {
	case PROP_TITLE:
		pps_document_info_set_title (info, g_value_get_string (value));
		break;
	case PROP_AUTHOR:
		pps_document_info_set_author (info, g_value_get_string (value));
		break;
	case PROP_SUBJECT:
		pps_document_info_set_subject (info, g_value_get_string (value));
		break;
	case PROP_CREATOR:
		pps_document_info_set_creator (info, g_value_get_string (value));
		break;
	case PROP_PRODUCER:
		pps_document_info_set_producer (info, g_value_get_string (value));
		break;
	case PROP_KEYWORDS:
		pps_document_info_set_keywords (info, g_value_get_string (value));
		break;
	case PROP_CREATION_DATETIME:
		pps_document_info_set_created_datetime (info, g_value_get_boxed (value));
		break;
	case PROP_MODIFIED_DATETIME:
		pps_document_info_set_created_datetime (info, g_value_get_boxed (value));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

/**
 * pps_document_info_new:
 *
 * Returns: (transfer full): a new, empty #PpsDocumentInfo
 */
PpsDocumentInfo *
pps_document_info_new (void)
{
	return g_object_new (PPS_TYPE_DOCUMENT_INFO, NULL);
}

static void
pps_document_info_dispose (GObject *object)
{
	PpsDocumentInfo *info = PPS_DOCUMENT_INFO (object);

	g_free (info->title);
	g_free (info->format);
	g_free (info->author);
	g_free (info->subject);
	g_free (info->keywords);
	g_free (info->creator);
	g_free (info->producer);
	g_free (info->linearized);
	g_free (info->security);
	pps_document_license_free (info->license);

	g_clear_pointer (&info->creation_datetime, g_date_time_unref);
	g_clear_pointer (&info->modified_datetime, g_date_time_unref);

	g_free (info);
}

static void
pps_document_info_class_init (PpsDocumentInfoClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);
	object_class->set_property = pps_document_info_set_property;
	object_class->get_property = pps_document_info_get_property;
	object_class->dispose = pps_document_info_dispose;

	g_object_class_install_property (object_class, PROP_TITLE,
	                                 g_param_spec_string ("title", "title",
	                                                      "The title of the document",
	                                                      NULL,
	                                                      G_PARAM_READWRITE |
	                                                          G_PARAM_EXPLICIT_NOTIFY |
	                                                          G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (object_class, PROP_AUTHOR,
	                                 g_param_spec_string ("author", "author",
	                                                      "The author of the document",
	                                                      NULL,
	                                                      G_PARAM_READWRITE |
	                                                          G_PARAM_EXPLICIT_NOTIFY |
	                                                          G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (object_class, PROP_SUBJECT,
	                                 g_param_spec_string ("subject", "subject",
	                                                      "The subject of the document",
	                                                      NULL,
	                                                      G_PARAM_READWRITE |
	                                                          G_PARAM_EXPLICIT_NOTIFY |
	                                                          G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (object_class, PROP_KEYWORDS,
	                                 g_param_spec_string ("keywords", "keywords",
	                                                      "The keywords of the document",
	                                                      NULL,
	                                                      G_PARAM_READWRITE |
	                                                          G_PARAM_EXPLICIT_NOTIFY |
	                                                          G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (object_class, PROP_CREATOR,
	                                 g_param_spec_string ("creator", "creator",
	                                                      "The creator of the document",
	                                                      NULL,
	                                                      G_PARAM_READWRITE |
	                                                          G_PARAM_EXPLICIT_NOTIFY |
	                                                          G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (object_class, PROP_PRODUCER,
	                                 g_param_spec_string ("producer", "producer",
	                                                      "The producer of the document",
	                                                      NULL,
	                                                      G_PARAM_READWRITE |
	                                                          G_PARAM_EXPLICIT_NOTIFY |
	                                                          G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (object_class, PROP_CREATION_DATETIME,
	                                 g_param_spec_boxed ("creation-datetime", "creation-datetime",
	                                                     "The creation date of the document",
	                                                     G_TYPE_DATE_TIME,
	                                                     G_PARAM_READWRITE |
	                                                         G_PARAM_EXPLICIT_NOTIFY |
	                                                         G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (object_class, PROP_MODIFIED_DATETIME,
	                                 g_param_spec_boxed ("modified-datetime", "modified-datetime",
	                                                     "The modification date of the document",
	                                                     G_TYPE_DATE_TIME,
	                                                     G_PARAM_READWRITE |
	                                                         G_PARAM_EXPLICIT_NOTIFY |
	                                                         G_PARAM_STATIC_STRINGS));
}

/*
 * pps_document_info_take_created_datetime:
 * @info: a #PpsDocumentInfo
 * @datetime: (transfer full): a #GDateTime
 *
 * Sets the #GDateTime for when the document was created.
 */
void
pps_document_info_take_created_datetime (PpsDocumentInfo *info,
                                         GDateTime *datetime)
{
	g_return_if_fail (info != NULL);
	g_clear_pointer (&info->creation_datetime, g_date_time_unref);

	info->creation_datetime = datetime;
}

/**
 * pps_document_info_get_created_datetime:
 * @info: a #PpsDocumentInfo
 *
 * Returns: (transfer none) (nullable): a #GDateTime for when the document was created
 */
GDateTime *
pps_document_info_get_created_datetime (const PpsDocumentInfo *info)
{
	g_return_val_if_fail (info != NULL, NULL);

	return info->creation_datetime;
}

/*
 * pps_document_info_take_modified_datetime:
 * @info: a #PpsDocumentInfo
 * @datetime: (transfer full): a #GDateTime
 *
 * Sets the #GDateTime for when the document was last modified.
 */
void
pps_document_info_take_modified_datetime (PpsDocumentInfo *info,
                                          GDateTime *datetime)
{
	g_return_if_fail (info != NULL);

	g_clear_pointer (&info->modified_datetime, g_date_time_unref);
	info->modified_datetime = datetime;
}

/**
 * pps_document_info_get_modified_datetime:
 * @info: a #PpsDocumentInfo
 *
 * Returns: (transfer none) (nullable): a #GDateTime for when the document was last modified
 */
GDateTime *
pps_document_info_get_modified_datetime (const PpsDocumentInfo *info)
{
	g_return_val_if_fail (info != NULL, NULL);

	return info->modified_datetime;
}

/*
 * pps_document_info_set_from_xmp:
 * @info: a #PpsDocumentInfo
 * @xmp: a XMP document
 * @size: the size of @xmp in bytes, or -1 if @xmp is a NUL-terminated string
 *
 * Parses the XMP document and sets @info from it.
 *
 * Returns: %TRUE iff @xmp could be successfully parsed as a XMP document
 */
gboolean
pps_document_info_set_from_xmp (PpsDocumentInfo *info,
                                const char *xmp,
                                gssize size)
{
	return pps_xmp_parse (xmp, size != -1 ? size : strlen (xmp), info);
}

static GtkUnit
get_default_user_units (void)
{
	/* Translate to the default units to use for presenting
	 * lengths to the user. Translate to default:inch if you
	 * want inches, otherwise translate to default:mm.
	 * Do *not* translate it to "predefinito:mm", if it
	 * it isn't default:mm or default:inch it will not work
	 */
	gchar *e = _ ("default:mm");

#ifdef HAVE__NL_MEASUREMENT_MEASUREMENT
	gchar *imperial = NULL;

	imperial = nl_langinfo (_NL_MEASUREMENT_MEASUREMENT);
	if (imperial && imperial[0] == 2)
		return GTK_UNIT_INCH; /* imperial */
	if (imperial && imperial[0] == 1)
		return GTK_UNIT_MM; /* metric */
#endif

	if (strcmp (e, "default:mm") == 0)
		return GTK_UNIT_MM;
	if (strcmp (e, "default:inch") == 0)
		return GTK_UNIT_INCH;

	g_warning ("Whoever translated default:mm did so wrongly.\n");

	return GTK_UNIT_MM;
}

static gdouble
get_tolerance (gdouble size)
{
	if (size < 150.0f)
		return 1.5f;
	else if (size >= 150.0f && size <= 600.0f)
		return 2.0f;
	else
		return 3.0f;
}

/**
 * pps_document_info_regular_pager_size:
 * @info: a #PpsDocumentInfo
 *
 * Returns: (transfer full) (nullable): A string represent the regular paper size
 */
char *
pps_document_info_regular_paper_size (const PpsDocumentInfo *info)
{
	GList *paper_sizes, *l;
	gchar *exact_size;
	gchar *str = NULL;
	GtkUnit units;

	g_return_val_if_fail (info->paper_width >= 0 && info->paper_height >= 0, NULL);

	units = get_default_user_units ();

	if (units == GTK_UNIT_MM) {
		exact_size = g_strdup_printf (_ ("%.0f × %.0f mm"),
		                              info->paper_width,
		                              info->paper_height);
	} else {
		exact_size = g_strdup_printf (_ ("%.2f × %.2f inch"),
		                              info->paper_width / 25.4f,
		                              info->paper_height / 25.4f);
	}

	paper_sizes = gtk_paper_size_get_paper_sizes (FALSE);

	for (l = paper_sizes; l && l->data; l = g_list_next (l)) {
		GtkPaperSize *size = (GtkPaperSize *) l->data;
		gdouble paper_width;
		gdouble paper_height;
		gdouble width_tolerance;
		gdouble height_tolerance;

		paper_width = gtk_paper_size_get_width (size, GTK_UNIT_MM);
		paper_height = gtk_paper_size_get_height (size, GTK_UNIT_MM);

		width_tolerance = get_tolerance (paper_width);
		height_tolerance = get_tolerance (paper_height);

		if (ABS (info->paper_height - paper_height) <= height_tolerance &&
		    ABS (info->paper_width - paper_width) <= width_tolerance) {
			/* Note to translators: first placeholder is the paper name (eg.
			 * A4), second placeholder is the paper size (eg. 297x210 mm) */
			str = g_strdup_printf (_ ("%s, Portrait (%s)"),
			                       gtk_paper_size_get_display_name (size),
			                       exact_size);
		} else if (ABS (info->paper_width - paper_height) <= height_tolerance &&
		           ABS (info->paper_height - paper_width) <= width_tolerance) {
			/* Note to translators: first placeholder is the paper name (eg.
			 * A4), second placeholder is the paper size (eg. 297x210 mm) */
			str = g_strdup_printf (_ ("%s, Landscape (%s)"),
			                       gtk_paper_size_get_display_name (size),
			                       exact_size);
		}
	}

	g_clear_list (&paper_sizes, (GDestroyNotify) gtk_paper_size_free);

	if (str != NULL) {
		g_free (exact_size);
		return str;
	}

	return exact_size;
}

/**
 * pps_document_info_pages:
 * @info: a #PpsDocumentInfo
 * @pages: (out) (optional):
 *
 * Returns: %TRUE iff info has this field
 */
gboolean
pps_document_info_pages (const PpsDocumentInfo *info, gint *pages)
{
	gboolean has_value = info->n_pages > 0;

	if (has_value && pages)
		*pages = info->n_pages;

	return has_value;
}

/**
 * pps_document_info_permissions:
 * @info: a #PpsDocumentInfo
 * @permissions: (out) (optional):
 *
 * Returns: %TRUE iff info has this field
 */
gboolean
pps_document_info_permissions (const PpsDocumentInfo *info, PpsDocumentPermissions *permissions)
{
	gboolean has_value = info->permissions != 0;

	if (has_value && permissions)
		*permissions = info->permissions;

	return has_value;
}

/**
 * pps_document_info_start_mode:
 * @info: a #PpsDocumentInfo
 * @mode: (out) (optional):
 *
 * Returns: %TRUE iff info has this field
 */
gboolean
pps_document_info_start_mode (const PpsDocumentInfo *info, PpsDocumentMode *mode)
{
	gboolean has_value = info->mode >= 0;

	if (has_value && mode)
		*mode = info->mode;

	return has_value;
}

/**
 * pps_document_info_license:
 * @info: a #PpsDocumentInfo
 * @license: (out) (optional):
 *
 * Returns: %TRUE iff info has this field
 */
gboolean
pps_document_info_license (const PpsDocumentInfo *info, PpsDocumentLicense **license)
{
	gboolean has_value = info->license != NULL;

	if (has_value && license)
		*license = pps_document_license_copy (info->license);

	return has_value;
}

/**
 * pps_document_info_contains_js:
 * @info: a #PpsDocumentInfo
 * @contains_js: (out) (optional):
 *
 * Returns: %TRUE iff info has this field
 */
gboolean
pps_document_info_contains_js (const PpsDocumentInfo *info, PpsDocumentContainsJS *contains_js)
{
	gboolean has_value = info->contains_js >= 0;

	if (has_value && contains_js)
		*contains_js = info->contains_js;

	return has_value;
}

/**
 * pps_document_info_title:
 * @info: a #PpsDocumentInfo
 * @title: (out) (optional) (transfer full):
 *
 * Returns: %TRUE iff info has this field
 */
gboolean
pps_document_info_title (const PpsDocumentInfo *info, gchar **title)
{
	gboolean has_value = info->title != NULL;

	if (has_value && title)
		*title = g_strdup (info->title);

	return has_value;
}

/**
 * pps_document_info_format:
 * @info: a #PpsDocumentInfo
 * @format: (out) (optional) (transfer full):
 *
 * Returns: %TRUE iff info has this field
 */
gboolean
pps_document_info_format (const PpsDocumentInfo *info, gchar **format)
{
	gboolean has_value = info->format != NULL;

	if (has_value && format)
		*format = g_strdup (info->format);

	return has_value;
}

/**
 * pps_document_info_author:
 * @info: a #PpsDocumentInfo
 * @author: (out) (optional) (transfer full):
 *
 * Returns: %TRUE iff info has this field
 */
gboolean
pps_document_info_author (const PpsDocumentInfo *info, gchar **author)
{
	gboolean has_value = info->author != NULL;

	if (has_value && author)
		*author = g_strdup (info->author);

	return has_value;
}

/**
 * pps_document_info_subject:
 * @info: a #PpsDocumentInfo
 * @subject: (out) (optional) (transfer full):
 *
 * Returns: %TRUE iff info has this field
 */
gboolean
pps_document_info_subject (const PpsDocumentInfo *info, gchar **subject)
{
	gboolean has_value = info->subject != NULL;

	if (has_value && subject)
		*subject = g_strdup (info->subject);

	return has_value;
}

/**
 * pps_document_info_keywords:
 * @info: a #PpsDocumentInfo
 * @keywords: (out) (optional) (transfer full):
 *
 * Returns: %TRUE iff info has this field
 */
gboolean
pps_document_info_keywords (const PpsDocumentInfo *info, gchar **keywords)
{
	gboolean has_value = info->keywords != NULL;

	if (has_value && keywords)
		*keywords = g_strdup (info->keywords);

	return has_value;
}

/**
 * pps_document_info_creator:
 * @info: a #PpsDocumentInfo
 * @creator: (out) (optional) (transfer full):
 *
 * Returns: %TRUE iff info has this field
 */
gboolean
pps_document_info_creator (const PpsDocumentInfo *info, gchar **creator)
{
	gboolean has_value = info->creator != NULL;

	if (has_value && creator)
		*creator = g_strdup (info->creator);

	return has_value;
}

/**
 * pps_document_info_producer:
 * @info: a #PpsDocumentInfo
 * @producer: (out) (optional) (transfer full):
 *
 * Returns: %TRUE iff info has this field
 */
gboolean
pps_document_info_producer (const PpsDocumentInfo *info, gchar **producer)
{
	gboolean has_value = info->producer != NULL;

	if (has_value && producer)
		*producer = g_strdup (info->producer);

	return has_value;
}

/**
 * pps_document_info_linearized:
 * @info: a #PpsDocumentInfo
 * @linearized: (out) (optional) (transfer full):
 *
 * Returns: %TRUE iff info has this field
 */
gboolean
pps_document_info_linearized (const PpsDocumentInfo *info, gchar **linearized)
{
	gboolean has_value = info->linearized != NULL;

	if (has_value && linearized)
		*linearized = g_strdup (info->linearized);

	return has_value;
}

/**
 * pps_document_info_security:
 * @info: a #PpsDocumentInfo
 * @security: (out) (optional) (transfer full):
 *
 * Returns: %TRUE iff info has this field
 */
gboolean
pps_document_info_security (const PpsDocumentInfo *info, gchar **security)
{
	gboolean has_value = info->security != NULL;

	if (has_value && security)
		*security = g_strdup (info->security);

	return has_value;
}

/* PpsDocumentLicense */
G_DEFINE_BOXED_TYPE (PpsDocumentLicense, pps_document_license, pps_document_license_copy, pps_document_license_free)

/**
 * pps_document_license_new:
 *
 * Returns: (transfer full): a new, empty #PpsDocumentLicense
 */
PpsDocumentLicense *
pps_document_license_new (void)
{
	return g_new0 (PpsDocumentLicense, 1);
}

/**
 * pps_document_license_copy:
 * @license: (nullable): a #PpsDocumentLicense
 *
 * Returns: (transfer full): a copy of @license, or %NULL
 */
PpsDocumentLicense *
pps_document_license_copy (PpsDocumentLicense *license)
{
	PpsDocumentLicense *new_license;

	if (!license)
		return NULL;

	new_license = pps_document_license_new ();

	if (license->text)
		new_license->text = g_strdup (license->text);
	if (license->uri)
		new_license->uri = g_strdup (license->uri);
	if (license->web_statement)
		new_license->web_statement = g_strdup (license->web_statement);

	return new_license;
}

/**
 * pps_document_license_free:
 * @license: (transfer full): a #PpsDocumentLicense
 *
 * Frees @license.
 */
void
pps_document_license_free (PpsDocumentLicense *license)
{
	if (!license)
		return;

	g_free (license->text);
	g_free (license->uri);
	g_free (license->web_statement);

	g_free (license);
}

/**
 * pps_document_license_get_text:
 * @license: (transfer full): a #PpsDocumentLicense
 *
 * Returns: (transfer none) (nullable): the license text
 */
const gchar *
pps_document_license_get_text (PpsDocumentLicense *license)
{
	return license->text;
}

/**
 * pps_document_license_get_uri:
 * @license: (transfer full): a #PpsDocumentLicense
 *
 * Returns: (transfer none) (nullable): the license URI
 */
const gchar *
pps_document_license_get_uri (PpsDocumentLicense *license)
{
	return license->uri;
}

/**
 * pps_document_license_get_web_statement
 * @license: (transfer full): a #PpsDocumentLicense
 *
 * Returns: (transfer none) (nullable): the license web statement
 */
const gchar *
pps_document_license_get_web_statement (PpsDocumentLicense *license)
{
	return license->web_statement;
}

/**
 * pps_document_info_set_title
 * @title: (transfer none) (not nullable): The new title for the document
 */
void
pps_document_info_set_title (PpsDocumentInfo *info, const gchar *title)
{
	g_return_if_fail (info != NULL);
	g_return_if_fail (title != NULL);

	g_clear_pointer (&(info->title), g_free);
	info->title = g_strdup (title);

	g_object_notify ((GObject *) info, "title");
}

/**
 * pps_document_info_set_author
 * @author: (transfer none) (not nullable): The new author for the document
 */
void
pps_document_info_set_author (PpsDocumentInfo *info, const gchar *author)
{
	g_return_if_fail (info != NULL);
	g_return_if_fail (author != NULL);

	g_clear_pointer (&(info->author), g_free);
	info->author = g_strdup (author);

	g_object_notify ((GObject *) info, "author");
}

/**
 * pps_document_info_set_subject
 * @subject: (transfer none) (not nullable): The new subject for the document
 */
void
pps_document_info_set_subject (PpsDocumentInfo *info, const gchar *subject)
{
	g_return_if_fail (info != NULL);
	g_return_if_fail (subject != NULL);

	g_clear_pointer (&(info->subject), g_free);
	info->subject = g_strdup (subject);

	g_object_notify ((GObject *) info, "subject");
}

/**
 * pps_document_info_set_creator
 * @creator: (transfer none) (not nullable): The new creator for the document
 */
void
pps_document_info_set_creator (PpsDocumentInfo *info, const gchar *creator)
{
	g_return_if_fail (info != NULL);
	g_return_if_fail (creator != NULL);

	g_clear_pointer (&(info->creator), g_free);
	info->creator = g_strdup (creator);

	g_object_notify ((GObject *) info, "creator");
}

/**
 * pps_document_info_set_producer
 * @producer: (transfer none) (not nullable): The new producer for the document
 */
void
pps_document_info_set_producer (PpsDocumentInfo *info, const gchar *producer)
{
	g_return_if_fail (info != NULL);
	g_return_if_fail (producer != NULL);

	g_clear_pointer (&(info->producer), g_free);
	info->producer = g_strdup (producer);

	g_object_notify ((GObject *) info, "producer");
}

/**
 * pps_document_info_set_keywords
 * @keywords: (transfer none) (not nullable): The keywords of the document
 */
void
pps_document_info_set_keywords (PpsDocumentInfo *info, const gchar *keywords)
{
	g_return_if_fail (info != NULL);
	g_return_if_fail (keywords != NULL);

	g_clear_pointer (&info->keywords, g_free);
	info->keywords = g_strdup (keywords);

	g_object_notify ((GObject *) info, "keywords");
}

/**
 * pps_document_info_set_created_datetime
 * @datetime: (transfer none) (nullable): The new creation date time, or NULL to unset it.
 */
void
pps_document_info_set_created_datetime (PpsDocumentInfo *info, GDateTime *datetime)
{
	g_return_if_fail (info != NULL);

	g_clear_pointer (&info->creation_datetime, g_date_time_unref);

	if (datetime) {
		info->creation_datetime = g_date_time_ref (datetime);
	}

	g_object_notify ((GObject *) info, "creation-datetime");
}

/**
 * pps_document_info_set_modified_datetime
 * @datetime: (transfer none) (nullable): The new modified date time, or NULL to unset it.
 */
void
pps_document_info_set_modified_datetime (PpsDocumentInfo *info, GDateTime *datetime)
{
	g_return_if_fail (info != NULL);

	g_clear_pointer (&info->modified_datetime, g_date_time_unref);

	if (datetime) {
		info->modified_datetime = g_date_time_ref (datetime);
	}

	g_object_notify ((GObject *) info, "modified-datetime");
}

/**
 * pps_document_info_set_format
 * @format: (transfer none) (not nullable): The format of the document
 */
void
pps_document_info_set_format (PpsDocumentInfo *info, const gchar *format)
{
	g_return_if_fail (info != NULL);
	g_return_if_fail (format != NULL);
	g_clear_pointer (&info->format, g_free);

	info->format = g_strdup (format);
}

/**
 * pps_document_info_set_n_pages
 * @n_pages: The number of pages of the document
 */
void
pps_document_info_set_n_pages (PpsDocumentInfo *info, guint n_pages)
{
	g_return_if_fail (info != NULL);
	info->n_pages = n_pages;
}

/**
 * pps_document_info_set_contains_js
 * @contains_js: Whether or not the document contains JavaScript
 */
void
pps_document_info_set_contains_js (PpsDocumentInfo *info, PpsDocumentContainsJS contains_js)
{
	g_return_if_fail (info != NULL);
	info->contains_js = contains_js;
}

/**
 * pps_document_info_set_permissions
 * @permissions: The permissions of the document
 */
void
pps_document_info_set_permissions (PpsDocumentInfo *info, PpsDocumentPermissions permissions)
{
	g_return_if_fail (info != NULL);
	info->permissions = permissions;
}

/**
 * pps_document_info_set_start_mode
 * @mode: The start mode of the document
 */
void
pps_document_info_set_start_mode (PpsDocumentInfo *info, PpsDocumentMode mode)
{
	g_return_if_fail (info != NULL);
	info->mode = mode;
}

/**
 * pps_document_info_set_layout
 * @layout: The layout of the document
 */
void
pps_document_info_set_layout (PpsDocumentInfo *info, PpsDocumentLayout layout)
{
	g_return_if_fail (info != NULL);
	info->layout = layout;
}

/**
 * pps_document_info_take_license
 * @license: (transfer full) (not nullable): The license of the document
 */
void
pps_document_info_take_license (PpsDocumentInfo *info, PpsDocumentLicense *license)
{
	g_return_if_fail (info != NULL);
	g_return_if_fail (license != NULL);

	g_clear_pointer (&info->license, pps_document_license_free);
	info->license = license;
}

/**
 * pps_document_info_set_linearized
 * @linearized: (transfer none) (not nullable): Whether or not the document is linearized, as a string
 */
void
pps_document_info_set_linearized (PpsDocumentInfo *info, const gchar *linearized)
{
	g_return_if_fail (info != NULL);
	g_return_if_fail (linearized != NULL);

	g_clear_pointer (&info->linearized, g_free);
	info->linearized = g_strdup (linearized);
}

/**
 * pps_document_info_set_security
 * @security: (transfer none) (not nullable): Whether or not the document has security, as a string
 */
void
pps_document_info_set_security (PpsDocumentInfo *info, const gchar *security)
{
	g_return_if_fail (info != NULL);
	g_clear_pointer (&info->security, g_free);
	info->security = g_strdup (security);
}

/**
 * pps_document_info_set_paper_width
 * @paper_width: The paper width of the document
 */
void
pps_document_info_set_paper_width (PpsDocumentInfo *info, double paper_width)
{
	g_return_if_fail (info != NULL);
	info->paper_width = paper_width;
}

/**
 * pps_document_info_set_paper_height
 * @paper_height: The paper height of the document
 */
void
pps_document_info_set_paper_height (PpsDocumentInfo *info, double paper_height)
{
	g_return_if_fail (info != NULL);
	info->paper_height = paper_height;
}

/**
 * pps_document_info_set_ui_hints
 * @hints: The UI hints of the document
 */
void
pps_document_info_set_ui_hints (PpsDocumentInfo *info, PpsDocumentUIHints hints)
{
	g_return_if_fail (info != NULL);
	info->ui_hints = hints;
}
