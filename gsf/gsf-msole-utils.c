/* vim: set sw=8: -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*- */
/*
 * gsf-msole-utils.c:
 *
 * Copyright (C) 2002-2006 Jody Goldberg (jody@gnome.org)
 * Copyright (C) 2002-2006 Dom Lachowicz (cinamod@hotmail.com)
 * excel_iconv* family of functions (C) 2001 by Vlad Harchev <hvv@hippo.ru>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of version 2.1 of the GNU Lesser General Public
 * License as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301
 * USA
 */

#include <gsf-config.h>
#include <gsf/gsf-msole-utils.h>
#include <gsf/gsf.h>

#include <locale.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <glib/gi18n-lib.h>

/* Sequester signedness casts here. */
#define CC2U(s) ((guint8 const *)(s))
#define CU2C(s) ((char const *)(s))

#define NO_DEBUG_OLE_PROPS
#ifndef NO_DEBUG_OLE_PROPS
#define d(code)	do { code } while (0)
#else
#define d(code)
#endif

enum {
	DEBUG_UNKNOWN_PROPS = 1
};

static gboolean
msole_debug (guint what)
{
	static guint flags;
	static gboolean inited = FALSE;

	if (!inited) {
		/* not static */
		const GDebugKey keys[] = {
			{ (char*)"msole_prop", DEBUG_UNKNOWN_PROPS },
		};

		const char *val = g_getenv ("GSF_DEBUG");
		flags = val
			? g_parse_debug_string (val, keys, G_N_ELEMENTS (keys))
			: 0;

		inited = TRUE;
	}

	return (flags & what) != 0;
}

/*
 * The Format Identifier for Summary Information
 * F29F85E0-4FF9-1068-AB91-08002B27B3D9
 */
static guint8 const component_guid [] = {
	0xe0, 0x85, 0x9f, 0xf2, 0xf9, 0x4f, 0x68, 0x10,
	0xab, 0x91, 0x08, 0x00, 0x2b, 0x27, 0xb3, 0xd9
};

/*
 * The Format Identifier for Document Summary Information
 * D5CDD502-2E9C-101B-9397-08002B2CF9AE
 */
static guint8 const document_guid [] = {
	0x02, 0xd5, 0xcd, 0xd5, 0x9c, 0x2e, 0x1b, 0x10,
	0x93, 0x97, 0x08, 0x00, 0x2b, 0x2c, 0xf9, 0xae
};

/*
 * The Format Identifier for User-Defined Properties
 * D5CDD505-2E9C-101B-9397-08002B2CF9AE
 */
static guint8 const user_guid [] = {
	0x05, 0xd5, 0xcd, 0xd5, 0x9c, 0x2e, 0x1b, 0x10,
	0x93, 0x97, 0x08, 0x00, 0x2b, 0x2c, 0xf9, 0xae
};

typedef enum {
	COMMON_PROP,	/* in either summary or docsummary */
	COMPONENT_PROP, /* SummaryInformation properties */
	DOC_PROP,	/* DocumentSummaryInformation properties */
	USER_PROP
} GsfMSOleMetaDataType;

typedef enum {
	VT_EMPTY	   = 0,
	VT_NULL		   = 1,
	VT_I2		   = 2,
	VT_I4		   = 3,
	VT_R4		   = 4,
	VT_R8		   = 5,
	VT_CY		   = 6,
	VT_DATE		   = 7,
	VT_BSTR		   = 8,
	VT_DISPATCH	   = 9,
	VT_ERROR	   = 10,
	VT_BOOL		   = 11,
	VT_VARIANT	   = 12,
	VT_UNKNOWN	   = 13,
	VT_DECIMAL	   = 14,

	VT_I1		   = 16,
	VT_UI1		   = 17,
	VT_UI2		   = 18,
	VT_UI4		   = 19,
	VT_I8		   = 20,
	VT_UI8		   = 21,
	VT_INT		   = 22,
	VT_UINT		   = 23,
	VT_VOID		   = 24,
	VT_HRESULT	   = 25,
	VT_PTR		   = 26,
	VT_SAFEARRAY	   = 27,
	VT_CARRAY	   = 28,
	VT_USERDEFINED	   = 29,
	VT_LPSTR	   = 30,
	VT_LPWSTR	   = 31,

	VT_FILETIME	   = 64,
	VT_BLOB		   = 65,
	VT_STREAM	   = 66,
	VT_STORAGE	   = 67,
	VT_STREAMED_OBJECT = 68,
	VT_STORED_OBJECT   = 69,
	VT_BLOB_OBJECT	   = 70,
	VT_CF		   = 71,
	VT_CLSID	   = 72,
	VT_VECTOR	   = 0x1000
} GsfMSOleVariantType;

typedef struct {
	char const		*ms_name;
	GsfMSOleMetaDataType	 section;
	char const		*gsf_name;
	guint32			 id;
	GsfMSOleVariantType	 prefered_type;
} GsfMSOleMetaDataPropMap;

typedef struct {
	guint32		id;
	gsf_off_t	offset;
} GsfMSOleMetaDataProp;

typedef struct {
	GsfMSOleMetaDataType type;
	gsf_off_t   offset;
	guint32	    size, num_props;
	GIConv	    iconv_handle;
	unsigned    char_size;
	GHashTable *dict;
} GsfMSOleMetaDataSection;

static GsfMSOleMetaDataPropMap const builtin_props [] = {
	{ "Dictionary",		  COMMON_PROP,	GSF_META_NAME_DICTIONARY,            0,	   0, /* magic */},
	{ "CodePage",		  COMMON_PROP,	GSF_META_NAME_CODEPAGE,              1,	   VT_I2 },
	{ "LOCALE_SYSTEM_DEFAULT",COMMON_PROP,	GSF_META_NAME_LOCALE_SYSTEM_DEFAULT, 0x80000000, VT_UI4},
	{ "CASE_SENSITIVE",	  COMMON_PROP,	GSF_META_NAME_CASE_SENSITIVE,        0x80000003, VT_UI4},
	{ "Category",		DOC_PROP,	GSF_META_NAME_CATEGORY,             2,	VT_LPSTR },
	{ "PresentationFormat",	DOC_PROP,	GSF_META_NAME_PRESENTATION_FORMAT,  3,	VT_LPSTR },
	{ "NumBytes",		DOC_PROP,	GSF_META_NAME_BYTE_COUNT,           4,	VT_I4 },
	{ "NumLines",		DOC_PROP,	GSF_META_NAME_LINE_COUNT,           5,	VT_I4 },
	{ "NumParagraphs",	DOC_PROP,	GSF_META_NAME_PARAGRAPH_COUNT,      6,	VT_I4 },
	{ "NumSlides",		DOC_PROP,	GSF_META_NAME_SLIDE_COUNT,          7,	VT_I4 },
	{ "NumNotes",		DOC_PROP,	GSF_META_NAME_NOTE_COUNT,           8,	VT_I4 },
	{ "NumHiddenSlides",	DOC_PROP,	GSF_META_NAME_HIDDEN_SLIDE_COUNT,   9,	VT_I4 },
	{ "NumMMClips",		DOC_PROP,	GSF_META_NAME_MM_CLIP_COUNT,       10,	VT_I4 },
	{ "Scale",		DOC_PROP,	GSF_META_NAME_SCALE,               11,	VT_BOOL },
	{ "HeadingPairs",	DOC_PROP,	GSF_META_NAME_HEADING_PAIRS,       12,	VT_VECTOR | VT_VARIANT },
	{ "DocumentParts",	DOC_PROP,	GSF_META_NAME_DOCUMENT_PARTS,      13,	VT_VECTOR | VT_LPSTR },
	{ "Manager",		DOC_PROP,	GSF_META_NAME_MANAGER,             14,	VT_LPSTR },
	{ "Company",		DOC_PROP,	GSF_META_NAME_COMPANY,             15,	VT_LPSTR },
	{ "LinksDirty",		DOC_PROP,	GSF_META_NAME_LINKS_DIRTY,         16,	VT_BOOL },
	// Possible match: { 0x0011, 0x0003, "PIDDSI_CCHWITHSPACES", "Number of characters with white-space" },
	{ "DocSumInfo_17",      DOC_PROP,	GSF_META_NAME_MSOLE_UNKNOWN_17,    17,	VT_UNKNOWN },
	{ "DocSumInfo_18",      DOC_PROP,	GSF_META_NAME_MSOLE_UNKNOWN_18,    18,	VT_UNKNOWN },
	// Possible match: { 0x0013, 0x000b, "PIDDSI_SHAREDDOC", "Shared document" },
	{ "DocSumInfo_19",      DOC_PROP,	GSF_META_NAME_MSOLE_UNKNOWN_19,    19,	VT_BOOL },
	// Possible match: +  PIDDSI_LINKBASE  = 0x0014
	{ "DocSumInfo_20",      DOC_PROP,	GSF_META_NAME_MSOLE_UNKNOWN_20,    20,	VT_UNKNOWN },
	// Possible match: +  PIDDSI_HLINKS= 0x0015,
	{ "DocSumInfo_21",      DOC_PROP,	GSF_META_NAME_MSOLE_UNKNOWN_21,    21,	VT_UNKNOWN },
	// Possible match: { 0x0016, 0x000b, "PIDDSI_HYPERLINKSCHANGED", "Hyper links changed" },
	{ "DocSumInfo_22",      DOC_PROP,	GSF_META_NAME_MSOLE_UNKNOWN_22,    22,	VT_BOOL },
	// Possible match: { 0x0017, 0x0003, "PIDDSI_VERSION", "Creating application version" },
	{ "DocSumInfo_23",      DOC_PROP,	GSF_META_NAME_MSOLE_UNKNOWN_23,    23,	VT_I4 },
	{ "ContentStatus", 		DOC_PROP,	GSF_META_NAME_STATUS,			27, 	VT_LPSTR},
	{ "Title",		COMPONENT_PROP, GSF_META_NAME_TITLE,		    2,	VT_LPSTR },
	{ "Subject",		COMPONENT_PROP, GSF_META_NAME_SUBJECT,		    3,	VT_LPSTR },
	{ "Author",		COMPONENT_PROP, GSF_META_NAME_CREATOR,		    4,	VT_LPSTR },
	{ "Keywords",		COMPONENT_PROP, GSF_META_NAME_KEYWORDS,		    5,	VT_LPSTR },
	{ "Comments",		COMPONENT_PROP, GSF_META_NAME_DESCRIPTION,	    6,	VT_LPSTR },
	{ "Template",		COMPONENT_PROP, GSF_META_NAME_TEMPLATE,		    7,	VT_LPSTR },
	{ "LastSavedBy",	COMPONENT_PROP, GSF_META_NAME_LAST_SAVED_BY,	    8,	VT_LPSTR },
	{ "RevisionNumber",	COMPONENT_PROP, GSF_META_NAME_REVISION_COUNT,	    9,	VT_LPSTR },
	{ "TotalEditingTime",	COMPONENT_PROP, GSF_META_NAME_EDITING_DURATION,	   10,	VT_FILETIME },
	{ "LastPrinted",	COMPONENT_PROP, GSF_META_NAME_LAST_PRINTED,	   11,	VT_FILETIME },
	{ "CreateTime",		COMPONENT_PROP, GSF_META_NAME_DATE_CREATED,	   12,	VT_FILETIME },
	{ "LastSavedTime",	COMPONENT_PROP, GSF_META_NAME_DATE_MODIFIED,	   13,	VT_FILETIME },
	{ "NumPages",		COMPONENT_PROP, GSF_META_NAME_PAGE_COUNT,	   14,	VT_I4 },
	{ "NumWords",		COMPONENT_PROP, GSF_META_NAME_WORD_COUNT,	   15,	VT_I4 },
	{ "NumCharacters",	COMPONENT_PROP, GSF_META_NAME_CHARACTER_COUNT,	   16,	VT_I4 },
	{ "Thumbnail",		COMPONENT_PROP, GSF_META_NAME_THUMBNAIL,	   17,	VT_CF },
	{ "AppName",		COMPONENT_PROP, GSF_META_NAME_GENERATOR,	   18,	VT_LPSTR },
	{ "Security",		COMPONENT_PROP, GSF_META_NAME_SECURITY,		   19,	VT_I4 }
};

static GHashTable *name_to_prop_hash = NULL;

static char const *
msole_vt_name (GsfMSOleVariantType type)
{
	type &= ~VT_VECTOR;
	switch (type) {
	case VT_EMPTY:           return "VT_EMPTY";
	case VT_NULL:            return "VT_NULL";
	case VT_I2:              return "VT_I2";
	case VT_I4:              return "VT_I4";
	case VT_R4:              return "VT_R4";
	case VT_R8:              return "VT_R8";
	case VT_CY:              return "VT_CY";
	case VT_DATE:            return "VT_DATE";
	case VT_BSTR:            return "VT_BSTR";
	case VT_DISPATCH:        return "VT_DISPATCH";
	case VT_ERROR:           return "VT_ERROR";
	case VT_BOOL:            return "VT_BOOL";
	case VT_VARIANT:         return "VT_VARIANT";
	case VT_UNKNOWN:         return "VT_UNKNOWN";
	case VT_DECIMAL:         return "VT_DECIMAL";
	case VT_I1:              return "VT_I1";
	case VT_UI1:             return "VT_UI1";
	case VT_UI2:             return "VT_UI2";
	case VT_UI4:             return "VT_UI4";
	case VT_I8:              return "VT_I8";
	case VT_UI8:             return "VT_UI8";
	case VT_INT:             return "VT_INT";
	case VT_UINT:            return "VT_UINT";
	case VT_VOID:            return "VT_VOID";
	case VT_HRESULT:         return "VT_HRESULT";
	case VT_PTR:             return "VT_PTR";
	case VT_SAFEARRAY:       return "VT_SAFEARRAY";
	case VT_CARRAY:          return "VT_CARRAY";
	case VT_USERDEFINED:     return "VT_USERDEFINED";
	case VT_LPSTR:           return "VT_LPSTR";
	case VT_LPWSTR:          return "VT_LPWSTR";
	case VT_FILETIME:        return "VT_FILETIME";
	case VT_BLOB:            return "VT_BLOB";
	case VT_STREAM:          return "VT_STREAM";
	case VT_STORAGE:         return "VT_STORAGE";
	case VT_STREAMED_OBJECT: return "VT_STREAMED_OBJECT";
	case VT_STORED_OBJECT:   return "VT_STORED_OBJECT";
	case VT_BLOB_OBJECT:     return "VT_BLOB_OBJECT";
	case VT_CF:              return "VT_CF";
	case VT_CLSID:           return "VT_CLSID";
	default:                 return "_UNKNOWN_";
	}
}

static char const *
msole_prop_id_to_gsf (GsfMSOleMetaDataSection *section, guint32 id, gboolean *linked)
{
	char const *res = NULL;
	GsfMSOleMetaDataPropMap const *map = NULL;
	unsigned i = 0;

	*linked = FALSE;
	if (section->dict != NULL) {
		if (id & 0x1000000) {
			*linked = TRUE;
			id &= ~0x1000000;
			d (g_print ("LINKED "););
		}

		res = g_hash_table_lookup (section->dict, GUINT_TO_POINTER (id));

		if (res != NULL) {
			d (g_print ("%s", res););
			return res;
		}
	}

	map = builtin_props ;
	i = G_N_ELEMENTS (builtin_props);
	while (i-- > 0)
		if (map[i].id == id &&
		    (map[i].section == COMMON_PROP || map[i].section == section->type)) {
			d (g_print ("%s\n", map[i].gsf_name););
			return map[i].gsf_name;
		}

	d (g_print ("_UNKNOWN_(0x%x %d)\n", id, id););

	return NULL;
}

static GsfMSOleMetaDataPropMap const *
msole_gsf_name_to_prop (char const *name)
{
	if (NULL == name_to_prop_hash) {
		int i;
		name_to_prop_hash = g_hash_table_new (g_str_hash, g_str_equal);
		for (i = G_N_ELEMENTS (builtin_props); i-- > 0; )
			g_hash_table_replace (name_to_prop_hash,
				(gpointer) builtin_props[i].gsf_name,
				(gpointer) (builtin_props+i));
	}

	return g_hash_table_lookup (name_to_prop_hash, (gpointer)name);
}

static void
set_error_missing_data (GError **error, const char *property_name, gsize size_needed, gsize size_gotten)
{
	gchar *size_needed_str, *size_gotten_str;

	size_needed_str = g_strdup_printf ("%" G_GSIZE_FORMAT, size_needed);
	size_gotten_str = g_strdup_printf ("%" G_GSIZE_FORMAT, size_gotten);
	g_set_error (error,
		     GSF_ERROR,
		     GSF_ERROR_INVALID_DATA,
		     _("Missing data when reading the %s property; got %s bytes, "
		       "but %s bytes at least are needed."),
		     property_name,
		     size_gotten_str,
		     size_needed_str);
	g_free (size_needed_str);
	g_free (size_gotten_str);
}

/* Can return errors from gsf_blob_new() and GSF_ERROR_INVALID_DATA */
static gboolean
parse_vt_cf (GValue *res, guint8 const **data, guint8 const *data_end, GError **error)
{
	/* clipboard size		uint32		sizeof (clipboard format tag) + sizeof (clipboard data)
	 * clipboard format tag		int32		see below
	 * clipboard data		byte[]		see below
	 *
	 * Clipboard format tag:
	 * -1 - Windows clipboard format
	 * -2 - Macintosh clipboard format
	 * -3 - GUID that contains a format identifier (FMTID)
	 * >0 - custom clipboard format name plus data (see msdn site below)
	 *  0 - No data
	 *
	 * References:
	 * http://msdn.microsoft.com/library/default.asp?url=/library/en-us/stg/stg/propvariant.asp
	 * http://jakarta.apache.org/poi/hpsf/thumbnails.html
	 * http://linux.com.hk/docs/poi/org/apache/poi/hpsf/Thumbnail.html
	 * http://sparks.discreet.com/knowledgebase/public/solutions/ExtractThumbnailImg.htm
	 */
	guint32 clip_size, clip_data_size;
	gint32 clip_format;
	GsfBlob *blob;
	GsfClipData *clip_data;

	/* Clipboard size field */

	if (data_end < *data + 4) {
		set_error_missing_data (error, "VT_CF", 4, data_end - *data);
		return FALSE;
	}

	clip_size = GSF_LE_GET_GUINT32 (*data);

	if (clip_size < 4) {	/* must emcompass int32 format plus data size */
		gchar *size_str;

		size_str = g_strdup_printf ("%" G_GSIZE_FORMAT, (gsize) clip_size);
		g_set_error (error,
			     GSF_ERROR,
			     GSF_ERROR_INVALID_DATA,
			     _("Corrupt data in the VT_CF property; clipboard data length must be at least 4 bytes, "
			       "but the data says it only has %s bytes available."),
			     size_str);
		g_free (size_str);
		return FALSE;
	}

	*data += 4;

	/* Check clipboard format plus data size */

	if (data_end < *data + clip_size) {
		set_error_missing_data (error, "VT_CF", clip_size, data_end - *data);
		return FALSE;
	}

	clip_format = GSF_LE_GET_GINT32 (*data);
	*data += 4;

	switch (clip_format) {
	case GSF_CLIP_FORMAT_WINDOWS_CLIPBOARD:
	case GSF_CLIP_FORMAT_MACINTOSH_CLIPBOARD:
	case GSF_CLIP_FORMAT_GUID:
	case GSF_CLIP_FORMAT_NO_DATA:
		/* everything is ok */
		break;

	default:
		if (clip_format > 0)
			clip_format = GSF_CLIP_FORMAT_CLIPBOARD_FORMAT_NAME;
		else
			clip_format = GSF_CLIP_FORMAT_UNKNOWN;

		break;
	}

	clip_data_size = clip_size - 4;

	blob = gsf_blob_new (clip_data_size, *data, error);

	*data += clip_data_size;

	if (!blob)
		return FALSE;

	clip_data = gsf_clip_data_new (clip_format, blob);
	g_object_unref (blob);

	g_value_init (res, GSF_TYPE_CLIP_DATA);
	g_value_set_object (res, clip_data);
	g_object_unref (clip_data);

	return TRUE;
}

static unsigned
msole_codepage_char_size (int codepage)
{
	return (codepage == 1200 || codepage == 1201
		? 2
		: 1);
}

/*
 * Return a number no bigger than the number of bytes used for a property
 * value of a given type.  The returned number might be too small, but
 * we try to return as big a value as possible.
 */
static size_t
msole_prop_min_size (guint32 type)
{
	switch (type) {
	case VT_EMPTY:
	case VT_NULL:
		return 0;

	case VT_I1:
	case VT_UI1:
		return 1;

	case VT_BOOL:	/* a 16-bit VARIANT_BOOL */
	case VT_I2:
	case VT_UI2:
		return 2;

	case VT_I4:
	case VT_R4:
	case VT_ERROR:
	case VT_VARIANT:
	case VT_UI4:
	case VT_LPSTR:
	case VT_LPWSTR:
	case VT_BLOB:
	case VT_BLOB_OBJECT:
	case VT_CF:
	case VT_VECTOR:
		return 4;

	case VT_BSTR:
		return 5;

	case VT_R8:
	case VT_CY:
	case VT_DATE:
	case VT_I8:
	case VT_UI8:
	case VT_FILETIME:
		return 8;

	case VT_CLSID:
		return 16;

	case VT_DISPATCH:
	case VT_UNKNOWN:
	case VT_DECIMAL:
	case VT_INT:
	case VT_UINT:
	case VT_VOID:
	case VT_HRESULT:
	case VT_PTR:
	case VT_SAFEARRAY:
	case VT_CARRAY:
	case VT_USERDEFINED:
	case VT_STREAM:
	case VT_STORAGE:
	case VT_STREAMED_OBJECT:
	case VT_STORED_OBJECT:
	default:
		return 0;
	}
}

#define NEED_RECS(_n,_size1)						\
  do {									\
        guint _s1 = (_size1);						\
	bytes_needed = (_n);						\
	if (_s1 > 0 && (data_end - *data) / _s1 < bytes_needed) {	\
		g_warning ("Invalid MS property or file truncated");	\
		return FALSE;						\
	}								\
	bytes_needed *= _s1;						\
  } while (0)

#define NEED_BYTES(_n) NEED_RECS(_n,1)

#define ADVANCE do { *data += bytes_needed; } while (0)

static gboolean
msole_prop_parse (GsfMSOleMetaDataSection *section,
		  guint32 type, guint8 const **data, guint8 const *data_end,
		  GValue *res, unsigned depth)
{
	char *str;
	guint32 len;
	gboolean const is_vector = type & VT_VECTOR;
	GError *error;
	guint bytes_needed;

	/* VT_VECTOR|VT_VARIANT elements recurse through the VT_VARIANT case; cap
	 * the nesting so a crafted self-referential chain cannot exhaust the stack. */
	if (depth > 63)
		return FALSE;

	g_return_val_if_fail (!(type & (unsigned)(~0x1fff)), FALSE); /* not valid in a prop set */

	type &= 0xfff;

	if (is_vector) {
		/*
		 *  A vector is basically an array.  If the type associated with
		 *  it is a variant, then each element can have a different
		 *  variant type.  Otherwise, each element has the same variant
		 *  type associated with the vector.
		 */
		unsigned i, n, size1;
		GsfDocPropVector *vector;

		NEED_BYTES (4);
		n = GSF_LE_GET_GUINT32 (*data);
		ADVANCE;

		d (g_print (" array with %d elem\n", n);
		   gsf_mem_dump (*data, (unsigned)(data_end - *data)););

		size1 = msole_prop_min_size (type);
		NEED_RECS(n, size1);

		vector = gsf_docprop_vector_new ();

		for (i = 0 ; i < n ; i++) {
			GValue v = G_VALUE_INIT;
			guint8 const *data0 = *data;
			d (g_print ("\t[%d] ", i););
			if (msole_prop_parse (section, type, data, data_end, &v, depth + 1)) {
				gsf_docprop_vector_append (vector, &v);
				g_value_unset (&v);
			}
			if (*data == data0)
				break;
		}

		g_value_init (res, GSF_DOCPROP_VECTOR_TYPE);
		g_value_set_object (res, vector);
		g_object_unref (vector);
		return TRUE;
	}

	d (g_print ("%s\n", msole_vt_name (type)););
	switch (type) {
	case VT_EMPTY:
		/*
		 * A property with a type indicator of VT_EMPTY has no data
		 * associated with it; that is, the size of the value is zero.
		 */
		/* value::unset == empty */
		return TRUE;

	case VT_NULL:
		/* This is like a pointer to NULL */
		/* value::unset == null too :-) do we need to distinguish ? */
		return TRUE;

	case VT_I2:
		/* 2-byte signed integer */
		NEED_BYTES (2);
		g_value_init (res, G_TYPE_INT);
		g_value_set_int	(res, GSF_LE_GET_GINT16 (*data));
		ADVANCE;
		return TRUE;

	case VT_I4:
		/* 4-byte signed integer */
		NEED_BYTES (4);
		g_value_init (res, G_TYPE_INT);
		g_value_set_int	(res, GSF_LE_GET_GINT32 (*data));
		ADVANCE;
		return TRUE;

	case VT_R4:
		/* 32-bit IEEE floating-point value */
		NEED_BYTES (4);
		g_value_init (res, G_TYPE_FLOAT);
		g_value_set_float (res, GSF_LE_GET_FLOAT (*data));
		ADVANCE;
		return TRUE;

	case VT_R8:
		/* 64-bit IEEE floating-point value */
		NEED_BYTES (8);
		g_value_init (res, G_TYPE_DOUBLE);
		g_value_set_double (res, GSF_LE_GET_DOUBLE (*data));
		ADVANCE;
		return TRUE;

	case VT_CY:
		/* 8-byte two's complement integer (scaled by 10,000) */
		NEED_BYTES (8);
		/* CHEAT : just store as an int64 for now */
		g_value_init (res, G_TYPE_INT64);
		g_value_set_int64 (res, GSF_LE_GET_GINT64 (*data));
		ADVANCE;
		return TRUE;

	case VT_DATE:
		/*
		 * 64-bit floating-point number representing the number of days
		 * (not seconds) since December 31, 1899.
		 */
		if (msole_debug (DEBUG_UNKNOWN_PROPS))
			g_warning ("Unhandled property value type %d (0x%x)",
				   type, type);
		NEED_BYTES (8);
		ADVANCE;
		return FALSE;

	case VT_BSTR:
		/*
		 * Pointer to null-terminated Unicode string; the string is pre-
		 * ceeded by a DWORD representing the byte count of the number
		 * of bytes in the string (including the  terminating null).
		 */
		if (msole_debug (DEBUG_UNKNOWN_PROPS))
			g_warning ("Unhandled property value type %d (0x%x)",
				   type, type);
		NEED_BYTES (4);
		ADVANCE;
		return FALSE;

	case VT_DISPATCH:
		if (msole_debug (DEBUG_UNKNOWN_PROPS))
			g_warning ("Unhandled property value type %d (0x%x)",
				   type, type);
		return FALSE;

	case VT_BOOL:
		/* A boolean (WORD) value containg 0 (false) or -1 (true).
		 * It is two bytes wide, which matters inside vectors.  */
		NEED_BYTES (2);
		g_value_init (res, G_TYPE_BOOLEAN);
		g_value_set_boolean (res, GSF_LE_GET_GUINT16 (*data) != 0);
		ADVANCE;
		return TRUE;

	case VT_VARIANT :	 d (g_print ("\tcontaining a "););
		/*
		 * A type indicator (a DWORD) followed by the corresponding
		 *  value.  VT_VARIANT is only used in conjunction with
		 *  VT_VECTOR.
		 */
		NEED_BYTES (4);
		type = GSF_LE_GET_GUINT32 (*data);
		ADVANCE;
		return msole_prop_parse (section, type, data, data_end, res, depth + 1);

	case VT_UI1:
		/* 1-byte unsigned integer */
		NEED_BYTES (1);
		g_value_init (res, G_TYPE_UCHAR);
		g_value_set_uchar (res, GSF_LE_GET_GUINT8 (*data));
		ADVANCE;
		return TRUE;

	case VT_I1:
		/* 1-byte signed integer */
		NEED_BYTES (1);
		g_value_init (res, G_TYPE_CHAR);
		g_value_set_schar (res, GSF_LE_GET_GINT8 (*data));
		ADVANCE;
		return TRUE;

	case VT_UI2:
		/* 2-byte unsigned integer */
		NEED_BYTES (2);
		g_value_init (res, G_TYPE_UINT);
		g_value_set_uint (res, GSF_LE_GET_GUINT16 (*data));
		ADVANCE;
		return TRUE;

	case VT_UI4:
		/* 4-type unsigned integer */
		NEED_BYTES (4);
		g_value_init (res, G_TYPE_UINT);
		g_value_set_uint (res, GSF_LE_GET_GUINT32 (*data));
		ADVANCE;
		return TRUE;

	case VT_I8 :		 d (g_print ("VT_I8\n"););
		/* 8-byte signed integer */
		NEED_BYTES (8);
		g_value_init (res, G_TYPE_INT64);
		g_value_set_int64 (res, GSF_LE_GET_GINT64 (*data));
		ADVANCE;
		return TRUE;

	case VT_UI8:
		/* 8-byte unsigned integer */
		NEED_BYTES (8);
		g_value_init (res, G_TYPE_UINT64);
		g_value_set_uint64 (res, GSF_LE_GET_GUINT64 (*data));
		ADVANCE;
		return TRUE;

	case VT_LPSTR: {
		guint32 need;
		/*
		 * This is the representation of many strings.  It is stored in
		 * the same representation as VT_BSTR.  Note that the serialized
		 * representation of VP_LPSTR has a preceding byte count,
		 * whereas the in-memory representation does not.
		 */
		NEED_BYTES (4);
		len = GSF_LE_GET_GUINT32 (*data);
		ADVANCE;

		g_return_val_if_fail (len < 0x10000, FALSE);

		need = len;
		if (section->char_size > 1 && (need & 3))
			need = (need & ~3) + 4;
		NEED_BYTES (need);

		error = NULL;
		d (gsf_mem_dump (*data, len * section->char_size););
		str = g_convert_with_iconv (CU2C (*data),
					    len > section->char_size ? len - section->char_size : 0,
			section->iconv_handle, NULL, NULL, &error);

		g_value_init (res, G_TYPE_STRING);
		if (NULL != str) {
			g_value_take_string (res, str);
		} else if (NULL != error) {
			g_warning ("error: %s", error->message);
			g_error_free (error);
		} else {
			g_warning ("unknown error converting string property, using blank");
		}
		ADVANCE;
		return TRUE;
	}

	case VT_LPWSTR:
		/*
		 * A counted and null-terminated Unicode string; a DWORD character
		 * count (where the count includes the terminating null) followed
		 * by that many Unicode (16-bit) characters.  Note that the count
		 * is character count, not byte count.
		 */

		NEED_BYTES (4);
		len = GSF_LE_GET_GUINT32 (*data);
		ADVANCE;

		NEED_RECS (len, 2);

		g_return_val_if_fail (len < 0x10000, FALSE);

		error = NULL;
		d (gsf_mem_dump (*data, len * 2););
		str = g_convert (CU2C (*data), len * 2,
				 "UTF-8", "UTF-16LE", NULL, NULL, &error);

		g_value_init (res, G_TYPE_STRING);
		if (NULL != str) {
			g_value_set_string (res, str);
			g_free (str);
		} else if (NULL != error) {
			g_warning ("error: %s", error->message);
			g_error_free (error);
		} else {
			g_warning ("unknown error converting string property, using blank");
		}
		ADVANCE;
		return TRUE;

	case VT_FILETIME : {
		/* 64-bit FILETIME structure, as defined by Win32. */
		guint64 ft;
		GsfTimestamp *ts;

		NEED_BYTES (8);

		/* ft * 100ns since Jan 1 1601 */
		ft = GSF_LE_GET_GUINT64 (*data);

		ft /= 10000000; /* convert to seconds */
		ft -= G_GINT64_CONSTANT (11644473600); /* move to Jan 1 1970 */
		ts = gsf_timestamp_new ();
		gsf_timestamp_set_time (ts, ft);
		g_value_init (res, GSF_TIMESTAMP_TYPE);
		gsf_timestamp_to_value (ts, res);
		gsf_timestamp_free (ts);

		ADVANCE;
		return TRUE;
	}

	case VT_BLOB:
		/*
		 * A DWORD count of bytes, followed by that many bytes of data.
		 * The byte count does not include the four bytes for the length
		 * of the count itself:  An empty blob would have a count of
		 * zero, followed by zero bytes.  Thus the serialized represen-
		 * tation of a VT_BLOB is similar to that of a VT_BSTR but does
		 * not guarantee a null byte at the end of the data.
		 */
		NEED_BYTES (4);
		ADVANCE;
		if (msole_debug (DEBUG_UNKNOWN_PROPS))
			g_warning ("Unhandled property value type %d (0x%x)",
				   type, type);
		return FALSE;

	case VT_STREAM:
		/*
		 * Indicates the value is stored in a stream that is sibling
		 * to the CONTENTS stream.  Following this type indicator is
		 * data in the format of a serialized VT_LPSTR, which names
		 * the stream containing the data.
		 */
		if (msole_debug (DEBUG_UNKNOWN_PROPS))
			g_warning ("Unhandled property value type %d (0x%x)",
				   type, type);
		return FALSE;

	case VT_STORAGE:
		/*
		 * Indicates the value is stored in an IStorage that is
		 * sibling to the CONTENTS stream.  Following this type
		 * indicator is data in the format of a serialized VT_LPSTR,
		 * which names the IStorage containing the data.
		 */
		if (msole_debug (DEBUG_UNKNOWN_PROPS))
			g_warning ("Unhandled property value type %d (0x%x)",
				   type, type);
		return FALSE;

	case VT_STREAMED_OBJECT:
		/*
		 * Same as VT_STREAM, but indicates that the stream contains a
		 * serialized object, which is a class ID followed by initiali-
		 * zation data for the class.
		 */
		if (msole_debug (DEBUG_UNKNOWN_PROPS))
			g_warning ("Unhandled property value type %d (0x%x)",
				   type, type);
		return FALSE;

	case VT_STORED_OBJECT:
		/*
		 * Same as VT_STORAGE, but indicates that the designated
		 * IStorage contains a loadable object.
		 */
		if (msole_debug (DEBUG_UNKNOWN_PROPS))
			g_warning ("Unhandled property value type %d (0x%x)",
				   type, type);
		return FALSE;

	case VT_BLOB_OBJECT:
		/*
		 * Contains a serialized object in the same representation as
		 * would appear in a VT_STREAMED_OBJECT.  That is, following
		 * the VT_BLOB_OBJECT tag is a DWORD byte count of the
		 * remaining data (where the byte count does not include the
		 * size of itself) which is in the format of a class ID
		 * followed by initialization data for that class
		 */
		if (msole_debug (DEBUG_UNKNOWN_PROPS))
			g_warning ("Unhandled property value type %d (0x%x)",
				   type, type);
		return FALSE;

	case VT_CF:
		error = NULL;
		if (!parse_vt_cf (res, data, data_end, &error)) {
			/* suck, we can't propagate the error upwards */
			if (error) {
				g_warning ("error: %s", error->message);
				g_error_free (error);
			}
			else {
				g_warning ("unknown error parsing vt_cf");
			}
			return FALSE;
		}
		return TRUE;

	case VT_CLSID:
		/* A class ID (or other GUID) */
		NEED_BYTES (16);
		ADVANCE;
		return FALSE;

	case VT_ERROR:
		/* A DWORD containing a status code. */
	case VT_UNKNOWN:
	case VT_DECIMAL:
	case VT_INT:
	case VT_UINT:
	case VT_VOID:
	case VT_HRESULT:
	case VT_PTR:
	case VT_SAFEARRAY:
	case VT_CARRAY:
	case VT_USERDEFINED:
		g_warning ("type %s (0x%x) is not permitted in property sets",
			   msole_vt_name (type), type);
		return FALSE;

	default:
		if (msole_debug (DEBUG_UNKNOWN_PROPS))
			g_warning ("Unknown property type %d (0x%x)",
				   type, type);
		return FALSE;
	}

	if (G_IS_VALUE (res)) {
		d ( {
			char *val = g_strdup_value_contents (res);
			g_print ("%s\n", val);
			g_free (val);
		});
	} else {
		d ({
			char const *type_name = msole_vt_name (type);
			if (type_name) {
				g_printerr ("A '%s' property could not be parsed\n", type_name);
			} else {
				g_printerr ("A %d property could not be parsed\n", type);
			}
		});
		return FALSE;
	}
	return TRUE;
}
#undef NEED_BYTES
#undef NEED_RECS
#undef ADVANCE

static gboolean
msole_prop_read (GsfInput *in,
		 GsfMSOleMetaDataSection *section,
		 GsfMSOleMetaDataProp    *props,
		 unsigned		  i,
		 GsfDocMetaData		 *accum)
{
	guint32 type;
	guint8 const *data;
	gsf_off_t size = ((i+1) >= section->num_props)
		? section->size
		: props[i+1].offset;
	char   *name;

	g_return_val_if_fail (i < section->num_props, FALSE);
	g_return_val_if_fail (size >= props[i].offset + 4, FALSE);

	size -= props[i].offset; /* includes the type id */
	/* From now on, size is actually a size.  */
	if (gsf_input_seek (in, section->offset+props[i].offset, G_SEEK_SET) ||
	    NULL == (data = gsf_input_read (in, size, NULL))) {
		g_warning ("failed to read prop #%d", i);
		return FALSE;
	}

	type = GSF_LE_GET_GUINT32 (data);
	data += 4;

	/* dictionary is magic */
	if (props[i].id == 0) {
		guint32 len, id, j, n;
		gsize gslen;
		char *name;
		guint8 const *start = data;
		guint8 const *end = start + (size - 4);

		g_return_val_if_fail (section->dict == NULL, FALSE);

		section->dict = g_hash_table_new_full (
			g_direct_hash, g_direct_equal,
			NULL, g_free);

		d ({ g_print ("Dictionary = \n"); gsf_mem_dump (data-4, size); });
		n = type;
		for (j = 0; j < n; j++) {
			guint32 byte_len;

			g_return_val_if_fail (end - data >= 8, FALSE);

			id = GSF_LE_GET_GUINT32 (data);
			len = GSF_LE_GET_GUINT32 (data + 4);

			g_return_val_if_fail (len < 0x10000, FALSE);

			/* Per MS-OLEPS 2.16:
			 * - For Unicode (char_size == 2): len should be character count
			 * - For non-Unicode (char_size == 1): len is byte count
			 *
			 * However, older libgsf versions incorrectly wrote byte count
			 * for Unicode. Detect and handle both formats by checking which
			 * interpretation results in a valid null-terminated string.
			 * Prefer byte count (old format) when both could work, as it's
			 * more common in existing files.
			 */
			if (section->char_size == 1) {
				/* Non-Unicode: len is byte count */
				byte_len = len;
			} else {
				/* Unicode: try to detect if len is character count or byte count */
				guint32 char_count_bytes = len * section->char_size;
				gboolean byte_count_valid = FALSE;
				gboolean char_count_valid = FALSE;

				/* Check byte count interpretation (old buggy format) first */
				if (len >= 2 && len <= end - (data + 8)) {
					guint8 const *byte_null_pos = data + 8 + len - 2;
					if (byte_null_pos[0] == 0 && byte_null_pos[1] == 0) {
						byte_count_valid = TRUE;
					}
				}

				/* Check character count interpretation (spec-compliant) */
				if (char_count_bytes >= 2 && char_count_bytes <= end - (data + 8)) {
					guint8 const *char_null_pos = data + 8 + char_count_bytes - 2;
					if (char_null_pos[0] == 0 && char_null_pos[1] == 0) {
						char_count_valid = TRUE;
					}
				}

				if (byte_count_valid && !char_count_valid) {
					/* Only byte count has valid null terminator */
					byte_len = len;
				} else if (char_count_valid && !byte_count_valid) {
					/* Only char count has valid null terminator */
					byte_len = char_count_bytes;
				} else if (byte_count_valid && char_count_valid) {
					/* Both have null terminators - prefer character count (spec-compliant)
					 * as this is what correctly-written files use per MS-OLEPS 2.16 */
					byte_len = char_count_bytes;
				} else if (char_count_bytes <= end - (data + 8)) {
					/* Neither has null terminator, try char count first */
					byte_len = char_count_bytes;
				} else if (len <= end - (data + 8)) {
					/* Try byte count as last resort */
					byte_len = len;
				} else {
					g_return_val_if_reached (FALSE);
				}
			}
			g_return_val_if_fail (byte_len <= end - (data + 8), FALSE);

			gslen = 0;
			name = g_convert_with_iconv (CU2C (data + 8), byte_len,
						     section->iconv_handle, &gslen, NULL, NULL);
			/* Skip the whole record even if the name could not be
			 * converted; gslen only counts what the converter read
			 * before failing.  */
			data += 8 + byte_len;

			d (g_print ("\t%u == %s\n", id, name););
			g_hash_table_replace (section->dict,
				GUINT_TO_POINTER (id), name);

			/* MS documentation blows goats !
			 * The docs claim there are padding bytes in the dictionary.
			 * Their examples show padding bytes.
			 * In reality non-unicode strings do not seem to
			 * have padding.
			 */
			if (section->char_size != 1 && (data - start) % 4)
				data += 4 - ((data - start) % 4);
		}
	} else {
		gboolean linked;
		GValue stack_val = G_VALUE_INIT;
		d (g_print ("===> %u) ", i);
		   gsf_mem_dump (data-4, size););

		name = g_strdup (msole_prop_id_to_gsf (section, props[i].id, &linked));
		d (g_print (" @ %x %x = ", (unsigned)props[i].offset, (unsigned)size););

		if (msole_prop_parse (section, type, &data, data + size - 4, &stack_val, 0)) {
			if (!G_IS_VALUE (&stack_val)) {
				/* VT_EMPTY: there is no value to record, and
				 * nothing to unset.  */
			} else if (NULL != name) {
				if (linked) {
					GsfDocProp *prop = gsf_doc_meta_data_lookup (accum, name);
					if (NULL == prop) {
						g_warning ("linking property '%s' before it\'s value is specified",
							   (name ? name : "<null>"));
					} else if (!G_VALUE_HOLDS_STRING (&stack_val)) {
						g_warning ("linking property '%s' before it\'s value is specified",
							   (name ? name : "<null>"));
					} else
						gsf_doc_prop_set_link (prop,
							g_value_dup_string (&stack_val));
					g_value_unset (&stack_val);
				} else {
					GValue *heap_val = g_new0 (GValue, 1);
					*heap_val = stack_val;
					gsf_doc_meta_data_insert (accum, name, heap_val);
					name = NULL;
				}
			} else {
				g_value_unset (&stack_val);
			}
		}
		g_free (name);
	}

	return TRUE;
}

static int
msole_prop_cmp (gconstpointer a, gconstpointer b)
{
	GsfMSOleMetaDataProp const *prop_a = a;
	GsfMSOleMetaDataProp const *prop_b = b;

	if (prop_a->offset < prop_b->offset)
		return -1;
	else if (prop_a->offset > prop_b->offset)
		return +1;
	else
		return 0;
}

/**
 * gsf_doc_meta_data_read_from_msole:
 * @accum: (transfer none): #GsfDocMetaData to fill in.
 * @in: (transfer none): #GsfInput to read from.
 *
 * Read a stream formated as a set of MS OLE properties from @in and store the
 * results in @accum.
 *
 * Since: 1.14.24
 *
 * Returns: (transfer full) (nullable): A #GError if there was an error, or %NULL on success.
 **/
GError *
gsf_doc_meta_data_read_from_msole (GsfDocMetaData *accum, GsfInput *in)
{
	guint8 const *data;
	guint16 version;
	guint32 os, num_sections;
	unsigned i, j;
	GsfMSOleMetaDataSection *sections;
	GsfMSOleMetaDataProp	*props;
	GsfDocProp		*prop;

	/* http://bugzilla.gnome.org/show_bug.cgi?id=352055
	 * psiwin generates files with empty property sections */
	if (gsf_input_size (in) <= 0)
		return NULL;

	data = gsf_input_read (in, 28, NULL);
	if (NULL == data)
		return g_error_new (gsf_input_error_id (), 0,
				    _("Unable to read MS property stream header"));

	d ({g_print ("===================================\n"
		   "header class id ==\n");
	   gsf_mem_dump (data, 28);});
	/*
	 * Validate the Property Set Header.
	 * Format (bytes):
	 *   00 - 01	Byte order		0xfffe
	 *   02 - 03	Format			0
	 *   04 - 05	OS Version		high word is the OS
	 *   06 - 07				low  word is the OS version
	 *					  0 = win16
	 *					  1 = mac
	 *					  2 = win32
	 *   08 - 23	Class Identifier	Usually Format ID
	 *   24 - 27	Section count		Should be at least 1
	 */
	os	     = GSF_LE_GET_GUINT16 (data + 6);
	version	     = GSF_LE_GET_GUINT16 (data + 2);
	num_sections = GSF_LE_GET_GUINT32 (data + 24);
	if (GSF_LE_GET_GUINT16 (data + 0) != 0xfffe
	    || (version != 0 && version != 1)
	    || os > 2
	    || num_sections > gsf_input_size(in) / 20
	    || num_sections > 100) /* arbitrary sanity check */
		return g_error_new (gsf_input_error_id (), 0,
				    _("Invalid MS property stream header"));

	/* extract the section info */
	/*
	 * The Format ID/Offset list follows.
	 * Format:
	 *   00 - 16	Section Name		Format ID
	 *   16 - 19	Section Offset		The offset is the number of
	 *					bytes from the start of the
	 *					whole stream to where the
	 *					section begins.
	 */
	sections = (GsfMSOleMetaDataSection *)g_alloca (sizeof (GsfMSOleMetaDataSection)* num_sections);
	for (i = 0 ; i < num_sections ; i++) {
		data = gsf_input_read (in, 20, NULL);
		if (NULL == data)
			return g_error_new (gsf_input_error_id (), 0,
					    _("Unable to read MS property stream header"));
		if (!memcmp (data, component_guid, sizeof (component_guid)))
			sections [i].type = COMPONENT_PROP;
		else if (!memcmp (data, document_guid, sizeof (document_guid)))
			sections [i].type = DOC_PROP;
		else if (!memcmp (data, user_guid, sizeof (user_guid)))
			sections [i].type = USER_PROP;
		else {
			sections [i].type = USER_PROP;
			g_warning ("Unknown property section type, treating it as USER");
			gsf_mem_dump (data, 16);
		}

		sections [i].offset = GSF_LE_GET_GUINT32 (data + 16);
	}

	/*
	 * A section is the third part of the property set stream.
	 * Format (bytes):
	 *   00 - 03	Section size	A byte count for the section (which is inclusive
	 *				of the byte count itself and should always be a
	 *				multiple of 4);
	 *   04 - 07	Property count	A count of the number of properties
	 *   08 - xx   			An array of 32-bit Property ID/Offset pairs
	 *   yy - zz			An array of Property Type indicators/Value pairs
	 */
	for (i = 0 ; i < num_sections ; i++) {
		if (gsf_input_seek (in, sections[i].offset, G_SEEK_SET) ||
		    NULL == (data = gsf_input_read (in, 8, NULL)))
			return g_error_new (gsf_input_error_id (), 0,
					    _("Invalid MS property section"));

		sections[i].iconv_handle = (GIConv)-1;
		sections[i].char_size    = 1;
		sections[i].dict      = NULL;
		sections[i].size      = GSF_LE_GET_GUINT32 (data); /* includes header */
		sections[i].num_props = GSF_LE_GET_GUINT32 (data + 4);

		d (g_print ("=============================================\n"
			   "===> section #%d : type %d at offset 0x%x, size 0x%x, numprops = %u\n",
			   i, (int)sections [i].type,
			   (guint32)sections [i].offset,
			   sections[i].size,
			   sections[i].num_props););

		if (sections[i].num_props <= 0)
			continue;
		if (sections[i].num_props > gsf_input_remaining(in) / 8)
			return g_error_new (gsf_input_error_id (), 0,
					    _("Invalid MS property stream header or file truncated"));

		if (sections[i].offset + sections[i].size > gsf_input_size(in))
			return g_error_new (gsf_input_error_id (), 0,
					    _("Invalid MS property stream header or file truncated"));

		/*
		 * Get and save all the Property ID/Offset pairs.
		 * Format (bytes):
		 *   00 - 03	id	Property ID
		 *   04 - 07	offset	The distance from the start of the section to the
		 *			start of the Property Type/Value pair.
		 */
		d (g_print ("Offsets\n"););
		props = g_new (GsfMSOleMetaDataProp, sections[i].num_props);
		for (j = 0; j < sections[i].num_props; j++) {
			if (NULL == (data = gsf_input_read (in, 8, NULL))) {
				g_free (props);
				return g_error_new (gsf_input_error_id (), 0,
						    _("Invalid MS property section"));
			}

			props[j].id = GSF_LE_GET_GUINT32 (data);
			props[j].offset = GSF_LE_GET_GUINT32 (data + 4);
			d (g_print ("%d) ID=%d, offset=0x%x\n", j,
				    props [j].id, (unsigned)props [j].offset););
		}

		/* FIXME: Should we check that ids are distinct?  */

		/* order prop info by offset to facilitate bounds checking */
		qsort (props, sections[i].num_props,
		       sizeof (GsfMSOleMetaDataProp),
		       msole_prop_cmp);

		/* Sanity checks.  */
		for (j = 0; j < sections[i].num_props; j++) {
			guint end = (j == sections[i].num_props - 1)
				? sections[i].size
				: props[j + 1].offset;
			if (props[j].offset < 0 || props[j].offset + 4 > end) {
				g_free (props);
				return g_error_new (gsf_input_error_id (), 0,
						    _("Invalid MS property section"));
			}
		}

		/*
		 * Find and process the code page.
		 * Property ID 1 is reserved as an indicator of the code page.
		 */
		sections[i].iconv_handle = (GIConv)-1;
		sections[i].char_size = 1;
		for (j = 0; j < sections[i].num_props; j++) /* first codepage */
			if (props[j].id == 1) {
				msole_prop_read (in, sections+i, props, j, accum);
				if (NULL != (prop = gsf_doc_meta_data_lookup (accum, GSF_META_NAME_CODEPAGE))) {
					GValue const *val = gsf_doc_prop_get_val (prop);
					if (NULL != val && G_VALUE_HOLDS_INT (val)) {
						int codepage = g_value_get_int (val);
						// [MS-OLEPS] gives a section at most one
						// codepage property, but a malformed file can
						// contain several.
						// It's unclear which one we should honour, so
						// arbitrarily pick the last one.
						if (sections[i].iconv_handle != (GIConv)-1)
							gsf_iconv_close (sections[i].iconv_handle);
						sections[i].iconv_handle =
							gsf_msole_iconv_open_for_import (codepage);
						sections[i].char_size = msole_codepage_char_size (codepage);
					}
				}
			}

		if (sections[i].iconv_handle == (GIConv)-1)
			sections[i].iconv_handle = gsf_msole_iconv_open_for_import (1252);

		/*
		 * Find and process the Property Set Dictionary
		 * Property ID 0 is reserved as an indicator of the dictionary.
		 * For User Defined Sections, Property ID 0 is NOT a dictionary.
		 */
		for (j = 0; j < sections[i].num_props; j++) /* then dictionary */
			if (props[j].id == 0)
				msole_prop_read (in, sections+i, props, j, accum);

		/* Process all the properties */
		for (j = 0; j < sections[i].num_props; j++) /* the rest */
			if (props[j].id > 1)
				msole_prop_read (in, sections+i, props, j, accum);

		gsf_iconv_close (sections[i].iconv_handle);
		g_free (props);
		if (sections[i].dict != NULL)
			g_hash_table_destroy (sections[i].dict);
	}
	return NULL;
}

/**
 * gsf_msole_metadata_read: (skip)
 * @in: #GsfInput
 * @accum: #GsfDocMetaData
 *
 * Read a stream formated as a set of MS OLE properties from @in and store the
 * results in @accum.
 *
 * Deprecated: 1.14.24, use gsf_doc_meta_data_read_from_msole
 *
 * Returns: (transfer full): A #GError if there was an error.
 **/
GError *
gsf_msole_metadata_read	(GsfInput *in, GsfDocMetaData *accum)
{
	return gsf_doc_meta_data_read_from_msole (accum, in);
}

/****************************************************************************/

typedef struct {
	GsfOutput  *out;
	gboolean    doc_not_component;

	GHashTable *dict;
	struct {
		unsigned count;	 /* includes 2nd prop for links */
		GSList  *props;
	} builtin, user;

	unsigned codepage;
	GIConv iconv_handle;
	unsigned char_size;

	gboolean failed;	/* a write to the sink failed */
} WritePropState;

static GsfMSOleVariantType
gvalue_to_msole_vt (GValue const *value, GsfMSOleMetaDataPropMap const *map)
{
	g_return_val_if_fail (value != NULL, VT_EMPTY);

	switch (G_TYPE_FUNDAMENTAL (G_VALUE_TYPE (value))) {
	case G_TYPE_BOOLEAN:	return VT_BOOL;
	case G_TYPE_UCHAR:	return VT_UI1;
	case G_TYPE_FLOAT:	return VT_R4;
	case G_TYPE_DOUBLE:	return VT_R8;
	case G_TYPE_STRING: 	return VT_LPSTR;  /* Will be changed to VT_LPWSTR for Unicode codepage in msole_metadata_write_prop */
	case G_TYPE_INT:
		return (NULL != map && map->prefered_type == VT_I2)
			? VT_I2 : VT_I4;
	case G_TYPE_UINT:
		return (NULL != map && map->prefered_type == VT_UI2)
			? VT_UI2 : VT_UI4;
	case G_TYPE_BOXED:
		if (VAL_IS_GSF_TIMESTAMP (value))
			return VT_FILETIME;
		return VT_UNKNOWN;
	case G_TYPE_OBJECT:
		if (VAL_IS_GSF_DOCPROP_VECTOR (value)) {
			GArray *vector = gsf_value_get_docprop_array (value);
			unsigned i, n;
			GsfMSOleVariantType type, tmp;

			if (vector == NULL)
				return VT_UNKNOWN;

			if (map != NULL) {
				type = map->prefered_type & (~VT_VECTOR);
				if (type == VT_VARIANT)
					return VT_VECTOR | VT_VARIANT;
			} else
				type = VT_UNKNOWN;
			n = vector->len;
			for (i = 0; i < n; i++) {
				tmp = gvalue_to_msole_vt (
					&g_array_index (vector, GValue, i), NULL);
				if (type == VT_UNKNOWN)
					type = tmp;
				else if (type != tmp)
					return VT_VECTOR | VT_VARIANT;
			}
			return VT_VECTOR | type;
		}
		break;
	}
	return VT_UNKNOWN;
}

static gboolean
msole_metadata_write_string (WritePropState *state, const char *txt)
{
	guint8 buf[4];
	guint32 len;
	gchar *ctxt;
	gsize bytes_written;
	gboolean res;

	if (!txt) txt = "";
	len = strlen (txt);
	ctxt = g_convert_with_iconv (txt, len, state->iconv_handle,
				     NULL, &bytes_written, NULL);
	if (!ctxt) {
		/* See bug #703952 */
		g_warning ("Failed to write metadata string");
		bytes_written = 0;
	}

	/* Per MS-OLEPS:
	 * - Dictionary entries (2.16): For Unicode, length is character count; for non-Unicode, byte count
	 * - VT_LPWSTR (2.5 UnicodeString): Length is character count
	 * - VT_LPSTR (2.5 CodePageString): Length is byte count
	 * All lengths include the null terminator.
	 *
	 * For Unicode (char_size == 2), we always use character count because:
	 * - Dictionary entries require character count per spec
	 * - Property values should use VT_LPWSTR which also uses character count
	 */
	if (state->char_size == 2) {
		/* Unicode: character count */
		GSF_LE_SET_GUINT32 (buf, (bytes_written / state->char_size) + 1);
	} else {
		/* Non-Unicode: byte count */
		GSF_LE_SET_GUINT32 (buf, bytes_written + state->char_size);
	}
	res = gsf_output_write (state->out, 4, buf);

	res = res && gsf_output_write (state->out, bytes_written, CC2U (ctxt));

	GSF_LE_SET_GUINT32 (buf, 0);
	res = res && gsf_output_write (state->out, state->char_size, buf);

	if (state->char_size > 1) {
		unsigned padding = 4 - (bytes_written + state->char_size) % 4;
		if (padding < 4)
			res = res && gsf_output_write (state->out, padding, buf);
	}

	g_free (ctxt);
	return res;
}


/* Returns: TRUE on success */
static gboolean
msole_metadata_write_prop (WritePropState *state,
			   char const *name,
			   GValue const *value,
			   gboolean suppress_type)
{
	GsfMSOleMetaDataPropMap const *map =
		(name != NULL) ? msole_gsf_name_to_prop (name) : NULL;
	GsfMSOleVariantType type;
	guint8 buf[8];

	g_return_val_if_fail (value != NULL, FALSE);

	type = gvalue_to_msole_vt (value, map);

	/* For Unicode codepage (1200), use VT_LPWSTR instead of VT_LPSTR.
	 * VT_LPWSTR uses character count which is what we write for Unicode.
	 * This applies to plain strings and to string vectors alike.  */
	if (state->char_size == 2) {
		if (type == VT_LPSTR)
			type = VT_LPWSTR;
		else if (type == (VT_VECTOR | VT_LPSTR))
			type = VT_VECTOR | VT_LPWSTR;
	}

	if (!suppress_type) {
		GSF_LE_SET_GUINT32 (buf, type);
		if (!gsf_output_write (state->out, 4, buf))
			return FALSE;
	}
	if (NULL != map && map->prefered_type != type) {
		d(g_print ("Exporting property '%s' with type 0x%x rather than the usual 0x%x\n",
			   map->gsf_name, type, map->prefered_type););
	}

	if (type & VT_VECTOR) {
		GArray *vector = gsf_value_get_docprop_array (value);
		unsigned i, n = vector->len;
		gboolean res;

		GSF_LE_SET_GINT32 (buf, n);
		res = gsf_output_write (state->out, 4, buf);
		for (i = 0; i < n; i++) {
			gboolean suppress = type != (VT_VECTOR | VT_VARIANT);
			res &= msole_metadata_write_prop (state, NULL,
			        &g_array_index (vector, GValue, i),
				suppress);
		}
		return res;
	}

	switch (type) {
	case VT_BOOL:
		if (g_value_get_boolean (value))
			GSF_LE_SET_GINT32 (buf, 0xffffffff);
		else
			GSF_LE_SET_GINT32 (buf, 0);
		return gsf_output_write (state->out, 4, buf);
	case VT_UI1:
		GSF_LE_SET_GUINT32 (buf, g_value_get_uchar (value));
		return gsf_output_write (state->out, 4, buf);
	case VT_I2:
		GSF_LE_SET_GINT16 (buf, g_value_get_int (value));
		GSF_LE_SET_GUINT16 (buf+2, 0);
		return gsf_output_write (state->out, 4, buf);
	case VT_I4:
		GSF_LE_SET_GINT32 (buf, g_value_get_int (value));
		return gsf_output_write (state->out, 4, buf);
	case VT_UI2:
	case VT_UI4:
		GSF_LE_SET_GUINT32 (buf, g_value_get_uint (value));
		return gsf_output_write (state->out, 4, buf);
	case VT_R4:
		GSF_LE_SET_FLOAT (buf, g_value_get_float (value));
		return gsf_output_write (state->out, 4, buf);
	case VT_R8:
		GSF_LE_SET_DOUBLE (buf, g_value_get_double (value));
		return gsf_output_write (state->out, 8, buf);

	case VT_LPSTR:
	case VT_LPWSTR:
		return msole_metadata_write_string (state, g_value_get_string (value));

	case VT_FILETIME : {
		GsfTimestamp const *ts = g_value_get_boxed (value);
		guint64 ft;

		/* Properties are filtered by cb_count_props, but vector
		 * elements are not; keep the stream well-formed.  An
		 * all-zero FILETIME is the conventional "no time".  */
		if (ts == NULL)
			ft = 0;
		else {
			ft = ts->timet + G_GINT64_CONSTANT (11644473600);
			ft *= 10000000;
		}

		GSF_LE_SET_GUINT64 (buf, ft);

		return gsf_output_write (state->out, 8, buf);
	}

	default:
		break;
	}

	g_warning ("Ignoring property '%s', how do we export a property of type '%s'",
		name ? name : "<unnamed>",
		g_type_name (G_TYPE_FUNDAMENTAL (G_VALUE_TYPE (value))));
	return FALSE;
}

static void
cb_write_dict (char const *name, gpointer id, WritePropState *state)
{
	guint8 buf[4];

	GSF_LE_SET_GUINT32 (buf, GPOINTER_TO_UINT (id));
	if (!gsf_output_write (state->out, 4, buf) ||
	    !msole_metadata_write_string (state, name))
		state->failed = TRUE;
}

static gboolean
msole_metadata_write_section (WritePropState *state, gboolean user)
{
	char const *name;
	guint8	  buf [8];
	GSList   *ptr   = user ? state->user.props : state->builtin.props;
	unsigned  count = user ? state->user.count : state->builtin.count;
	gsf_off_t len, base  = gsf_output_tell (state->out);
	GsfMSOleMetaDataProp *offsets;
	GsfMSOleMetaDataPropMap const *map;
	GsfDocProp const *prop;
	gpointer tmp;
	unsigned i;
	GValue	 scratch;
	gboolean ok = TRUE;

	if (user && state->dict == NULL)
		return TRUE;

	offsets = g_try_new (GsfMSOleMetaDataProp, MAX (count, 1));
	if (offsets == NULL)
		return FALSE;

	// Skip past the size+count and id/offset pairs
	GSF_LE_SET_GUINT32 (buf, 0);
	for (i = 0; i < 1 + 1 + 2 * count; i++)
		if (!gsf_output_write (state->out, 4, buf))
			ok = FALSE;

	memset (&scratch,  0, sizeof (GValue));
	g_value_init (&scratch, G_TYPE_STRING);

	i = 0;

	/* 0) codepage */
	if (i < count) {
		offsets[0].id = 1;
		offsets[0].offset = gsf_output_tell (state->out);
		GSF_LE_SET_GUINT32 (buf, VT_I2);
		GSF_LE_SET_GUINT32 (buf+4, state->codepage);
		if (!gsf_output_write (state->out, 8, buf))
			ok = FALSE;
		i++;
	}

	/* 1) dictionary */
	if (user && i < count) {
		offsets[1].id = 0;
		offsets[1].offset = gsf_output_tell (state->out);
		GSF_LE_SET_GUINT32 (buf, g_hash_table_size (state->dict));
		if (!gsf_output_write (state->out, 4, buf))
			ok = FALSE;
		g_hash_table_foreach (state->dict,
			(GHFunc) cb_write_dict, state);
		if (state->failed)
			ok = FALSE;
		i++;
	}

	/* 2) props */
	for (; ptr != NULL && i < count ; ptr = ptr->next, i++) {
		offsets[i].offset = gsf_output_tell (state->out);
		prop = ptr->data;
		name = gsf_doc_prop_get_name (prop);
		if (user) {
			tmp = g_hash_table_lookup (state->dict, name);
			offsets[i].id = GPOINTER_TO_UINT (tmp);
			if (offsets[i].id < 2) {
				g_warning ("Invalid ID (%d) for custom name '%s'", offsets[i].id, name);
				continue;
			}
		} else {
			map = msole_gsf_name_to_prop (name);
			if (map == NULL) {
				g_warning ("Missing map for built-in property '%s'", name);
				continue;
			}
			offsets[i].id = map->id;
		}

		if (!msole_metadata_write_prop (state, name,
						gsf_doc_prop_get_val (prop), FALSE))
			ok = FALSE;
		if (gsf_doc_prop_get_link (prop)) {
			i++;
			offsets[i].id     = offsets[i-1].id | 0x1000000;
			offsets[i].offset = gsf_output_tell (state->out);
			g_value_set_static_string (&scratch,
				gsf_doc_prop_get_link (prop));
			if (!msole_metadata_write_prop (state, NULL, &scratch, FALSE))
				ok = FALSE;
		}
	}

	while (i < count) {
		static gboolean warned = FALSE;
		if (!warned) {
			warned = TRUE;
			g_warning ("Something strange in msole_metadata_write_section");
		}
		offsets[i].id = 0;
		offsets[i].offset = offsets[i - 1].offset;
		i++;
	}

	len = gsf_output_tell (state->out) - base;
	if (!gsf_output_seek (state->out, base, G_SEEK_SET))
		ok = FALSE;
	GSF_LE_SET_GUINT32 (buf, len);
	GSF_LE_SET_GUINT32 (buf+4, count);
	if (!gsf_output_write (state->out, 8, buf))
		ok = FALSE;
	for (i = 0 ; i < count ; i++) {
		GSF_LE_SET_GUINT32 (buf, offsets[i].id);
		GSF_LE_SET_GUINT32 (buf+4, offsets[i].offset - base);
		if (!gsf_output_write (state->out, 8, buf))
			ok = FALSE;
	}

	g_free (offsets);

	if (!gsf_output_seek (state->out, 0, G_SEEK_END))
		ok = FALSE;
	return ok;
}

/* A property can exist without anything to write: no GValue, an
 * uninitialized one, or a timestamp GValue that holds no timestamp.  */
static gboolean
msole_prop_has_value (GValue const *val)
{
	if (val == NULL || !G_IS_VALUE (val))
		return FALSE;
	if (VAL_IS_GSF_TIMESTAMP (val) && g_value_get_boxed (val) == NULL)
		return FALSE;
	return TRUE;
}

static void
cb_count_props (char const *name, GsfDocProp *prop, WritePropState *state)
{
	GsfMSOleMetaDataPropMap const *map = msole_gsf_name_to_prop (name);

	/* Do not allocate an id or a slot for something we cannot write.  */
	if (!msole_prop_has_value (gsf_doc_prop_get_val (prop)))
		return;
	if (gvalue_to_msole_vt (gsf_doc_prop_get_val (prop), map) == VT_UNKNOWN) {
		g_warning ("Ignoring property '%s', how do we export a property of type '%s'",
			   name,
			   g_type_name (G_TYPE_FUNDAMENTAL
					(G_VALUE_TYPE (gsf_doc_prop_get_val (prop)))));
		return;
	}

	/* allocate predefined ids or add it to the dictionary */
	if (map != NULL) {
		if (map->id == 0) return; /* dictionary is handled elsewhere */
		if (map->section == (state->doc_not_component ? COMPONENT_PROP : DOC_PROP))
			return;
		if (map->id == 1) { /*codepage */
			GValue const *val = gsf_doc_prop_get_val (prop);
			if (NULL != val && G_VALUE_HOLDS_INT (val))
				state->codepage = g_value_get_int (val);
			return;
		}

		d (g_print ("%d) Adding builtin %s'\n",
			    state->builtin.count, map->gsf_name););
		state->builtin.count += gsf_doc_prop_get_link (prop) ? 2 : 1;
		state->builtin.props = g_slist_prepend (state->builtin.props, prop);
	} else if (state->doc_not_component) { /* keep user props in the document */
		d (g_print("user defined named '%s' assigned id = %d\n",
			   name, state->user.count););
		if (NULL == state->dict)
			state->dict = g_hash_table_new (g_str_hash, g_str_equal);
		g_hash_table_insert (state->dict,
			(gpointer) name, GUINT_TO_POINTER (state->user.count));
		state->user.count += gsf_doc_prop_get_link (prop) ? 2 : 1;
		state->user.props = g_slist_prepend (state->user.props, prop);
	}
}

static void
guess_codepage_string (WritePropState *state, const char *str)
{
	const char *p;
	gboolean is_ascii;
	gsize bytes_written;
	char *cstr;

	if (state->codepage)
		return;

	if (!str)
		return;

	// Don't bother with ascii strings
	is_ascii = TRUE;
	for (p = str; *p && is_ascii; p++)
		is_ascii = (*p & 0x80) == 0;
	if (is_ascii)
		return;

	cstr = g_convert_with_iconv (str, strlen (str), state->iconv_handle,
				     NULL, &bytes_written, NULL);
	if (cstr) {
		g_free (cstr);
		return;
	}

	// Conversion failed.  Switch to UTF-8
	state->codepage = -535;
}

static void
guess_codepage_prop (WritePropState *state, const char *name, GValue const *value)
{
	GsfMSOleMetaDataPropMap const *map =
		(name != NULL) ? msole_gsf_name_to_prop (name) : NULL;
	GsfMSOleVariantType type;

	type = gvalue_to_msole_vt (value, map);

	if (type & VT_VECTOR) {
		GArray *vector = gsf_value_get_docprop_array (value);
		unsigned i, n = vector->len;
		for (i = 0; i < n; i++)
			guess_codepage_prop (state, NULL, &g_array_index (vector, GValue, i));
		return;
	}

	switch (type) {
	case VT_LPSTR:
		guess_codepage_string (state, g_value_get_string (value));
		return;
	default:
		// Don't care.
		return;
	}
}

static void
guess_codepage (WritePropState *state, gboolean user)
{
	GSList   *ptr   = user ? state->user.props : state->builtin.props;
	unsigned  count = user ? state->user.count : state->builtin.count;
	unsigned i = 0;

	if (i < count) {
		// Codepage
		i++;
	}

	if (user && i < count) {
		// Dictionary
		i++;
	}

	for (; ptr != NULL && i < count ; ptr = ptr->next, i++) {
		GsfDocProp const *prop = ptr->data;
		const char *name = gsf_doc_prop_get_name (prop);
		guess_codepage_string (state, name);
		guess_codepage_prop (state, name, gsf_doc_prop_get_val (prop));
	}
}


/**
 * gsf_doc_meta_data_write_to_msole:
 * @meta_data: #GsfDocMetaData
 * @out: #GsfOutput
 * @doc_not_component: a kludge to differentiate DocumentSummary from Summary
 *
 * Since: 1.14.24
 *
 * Returns: %TRUE on success;
 **/
gboolean
gsf_doc_meta_data_write_to_msole (GsfDocMetaData const *meta_data,
                                  GsfOutput *out,
				  gboolean doc_not_component)
{
	static guint8 const header[] = {
		0xfe, 0xff,	/* byte order */
		   0,    0,	/* Format */
		0x04, 0x0a,	/* OS : XP == 0xA04 */
		0x02, 0x00,	/* win32 == 2 */
		0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, /* clasid = 0 */
	};

	gboolean	success = FALSE;
	guint8		buf [4];
	WritePropState	state;
	const int default_codepage = 1252;

	state.codepage		= 0;
	state.iconv_handle      = (GIConv)-1;
	state.char_size         = 1;
	state.out		= out;
	state.failed		= FALSE;
	state.dict		= NULL;
	state.builtin.count     = 1; /* codepage */
	state.user.count	= 2; /* codepage and dictionary */
	state.builtin.props     = state.user.props = NULL;
	state.doc_not_component = doc_not_component;
	d (g_print ("================================\nFinding props\n"););
	gsf_doc_meta_data_foreach (meta_data,
		(GHFunc) cb_count_props, &state);
	d (g_print ("Done\n"
		    "================================\n"););

	state.iconv_handle = gsf_msole_iconv_open_codepage_for_export (default_codepage);
	if (state.codepage == 0) {
		guess_codepage (&state, FALSE);
		if (state.dict)
			guess_codepage (&state, TRUE);
		if (state.codepage == 0)
			state.codepage = default_codepage;
	}
	gsf_iconv_close (state.iconv_handle);

	state.iconv_handle = gsf_msole_iconv_open_codepage_for_export (state.codepage);
	state.char_size = msole_codepage_char_size (state.codepage);

	/* Write stream header */
	GSF_LE_SET_GUINT32 (buf, (state.dict != NULL) ? 2 : 1);
	if (!gsf_output_write (out, sizeof (header), header) ||
	    !gsf_output_write (out, 4, buf))
		goto err;

	/* Write section header(s) */
	GSF_LE_SET_GUINT32 (buf, (state.dict != NULL) ? 0x44 : 0x30);
	if (!gsf_output_write (out, 16,
		doc_not_component ? document_guid : component_guid) ||
	    !gsf_output_write (out, 4, buf))
		goto err;
	if (state.dict != NULL) {
		GSF_LE_SET_GUINT32 (buf, 0);
		if (!gsf_output_write (out, sizeof (user_guid), user_guid) ||
		    !gsf_output_write (out, 4, buf)) /* bogus position, fix it later */
			goto err;
	}

	/* Write section(s) */
	if (!msole_metadata_write_section (&state, FALSE))
		goto err;
	if (state.dict != NULL) {
		gsf_off_t base  = gsf_output_tell (state.out);
		GSF_LE_SET_GUINT32 (buf, base);
		if (!gsf_output_seek (state.out, 0x40, G_SEEK_SET) ||
		    !gsf_output_write (out, 4, buf) ||
		    !gsf_output_seek (state.out, 0, G_SEEK_END) ||
		    !msole_metadata_write_section (&state, TRUE))
			goto err;
	}

	success = TRUE;
err:
	gsf_iconv_close (state.iconv_handle);
	g_slist_free (state.builtin.props);
	g_slist_free (state.user.props);
	if (state.dict != NULL)
		g_hash_table_destroy (state.dict);
	return success;
}

/**
 * gsf_msole_metadata_write: (skip)
 * @out: #GsfOutput
 * @meta_data: #GsfDocMetaData
 * @doc_not_component: a kludge to differentiate DocumentSummary from Summary
 *
 * Deprecated: 1.14.24, use gsf_doc_meta_data_write_to_msole
 *
 * Returns: %TRUE on success;
 **/
gboolean
gsf_msole_metadata_write (GsfOutput *out,
			  GsfDocMetaData const *meta_data,
			  gboolean doc_not_component)
{
	return gsf_doc_meta_data_write_to_msole (meta_data, out, doc_not_component);
}

static struct {
	char const *tag;
	guint	lid;
} const gsf_msole_language_ids[] = {
	{ "-none-", 0x0000 }, /* none (language neutral) */
	{ "-none-", 0x0400 }, /* none */
	{ "af_ZA",  0x0436 }, /* Afrikaans */
	{ "am",     0x045e }, /* Amharic */
	{ "sq_AL",  0x041c }, /* Albanian */
	{ "ar_SA",  0x0401 }, /* Arabic (Saudi) */
	{ "ar_IQ",  0x0801 }, /* Arabic (Iraq) */
	{ "ar_EG",  0x0c01 }, /* Arabic (Egypt) */
	{ "ar_LY",  0x1001 }, /* Arabic (Libya) */
	{ "ar_DZ",  0x1401 }, /* Arabic (Algeria) */
	{ "ar_MA",  0x1801 }, /* Arabic (Morocco) */
	{ "ar_TN",  0x1c01 }, /* Arabic (Tunisia) */
	{ "ar_OM",  0x2001 }, /* Arabic (Oman) */
	{ "ar_YE",  0x2401 }, /* Arabic (Yemen) */
	{ "ar_SY",  0x2801 }, /* Arabic (Syria) */
	{ "ar_JO",  0x2c01 }, /* Arabic (Jordan) */
	{ "ar_LB",  0x3001 }, /* Arabic (Lebanon) */
	{ "ar_KW",  0x3401 }, /* Arabic (Kuwait) */
	{ "ar_AE",  0x3801 }, /* Arabic (United Arab Emirates) */
	{ "ar_BH",  0x3c01 }, /* Arabic (Bahrain) */
	{ "ar_QA",  0x4001 }, /* Arabic (Qatar) */
	{ "as",     0x044d }, /* Assamese */
	{ "az",     0x042c }, /* Azerbaijani */
	{ "hy_AM",  0x042b }, /* Armenian */
	{ "az",     0x082c }, /* Azeri (Cyrillic) az_ */
	{ "eu_ES",  0x042d }, /* Basque */
	{ "be_BY",  0x0423 }, /* Belarussian */
	{ "bn",     0x0445 }, /* Bengali bn_ */
	{ "bg_BG",  0x0402 }, /* Bulgarian */
	{ "ca_ES",  0x0403 }, /* Catalan */
	{ "zh_TW",  0x0404 }, /* Chinese (Taiwan) */
	{ "zh_CN",  0x0804 }, /* Chinese (PRC) */
	{ "zh_HK",  0x0c04 }, /* Chinese (Hong Kong) */
	{ "zh_SG",  0x1004 }, /* Chinese (Singapore) */
	{ "ch_MO",  0x1404 }, /* Chinese (Macau SAR) */
	{ "hr_HR",  0x041a }, /* Croatian */
	{ "cs_CZ",  0x0405 }, /* Czech */
	{ "da_DK",  0x0406 }, /* Danish */
	{ "div",    0x465 }, /* Divehi div_*/
	{ "nl_NL",  0x0413 }, /* Dutch (Netherlands) */
	{ "nl_BE",  0x0813 }, /* Dutch (Belgium) */
	{ "en_US",  0x0409 }, /* English (USA) */
	{ "en_GB",  0x0809 }, /* English (UK) */
	{ "en_AU",  0x0c09 }, /* English (Australia) */
	{ "en_CA",  0x1009 }, /* English (Canada) */
	{ "en_NZ",  0x1409 }, /* English (New Zealand) */
	{ "en_IE",  0x1809 }, /* English (Ireland) */
	{ "en_ZA",  0x1c09 }, /* English (South Africa) */
	{ "en_JM",  0x2009 }, /* English (Jamaica) */
	{ "en",     0x2409 }, /* English (Caribbean) */
	{ "en_BZ",  0x2809 }, /* English (Belize) */
	{ "en_TT",  0x2c09 }, /* English (Trinidad) */
	{ "en_ZW",  0x3009 }, /* English (Zimbabwe) */
	{ "en_PH",  0x3409 }, /* English (Phillipines) */
	{ "et_EE",  0x0425 }, /* Estonian */
	{ "fo",     0x0438 }, /* Faeroese fo_ */
	{ "fa_IR",  0x0429 }, /* Farsi */
	{ "fi_FI",  0x040b }, /* Finnish */
	{ "fr_FR",  0x040c }, /* French (France) */
	{ "fr_BE",  0x080c }, /* French (Belgium) */
	{ "fr_CA",  0x0c0c }, /* French (Canada) */
	{ "fr_CH",  0x100c }, /* French (Switzerland) */
	{ "fr_LU",  0x140c }, /* French (Luxembourg) */
	{ "fr_MC",  0x180c }, /* French (Monaco) */
	{ "gl",     0x0456 }, /* Galician gl_ */
	{ "ga_IE",  0x083c }, /* Irish Gaelic */
	{ "gd_GB",  0x0491 }, /* Scottish Gaelic */
	{ "ka_GE",  0x0437 }, /* Georgian */
	{ "de_DE",  0x0407 }, /* German (Germany) */
	{ "de_CH",  0x0807 }, /* German (Switzerland) */
	{ "de_AT",  0x0c07 }, /* German (Austria) */
	{ "de_LU",  0x1007 }, /* German (Luxembourg) */
	{ "de_LI",  0x1407 }, /* German (Liechtenstein) */
	{ "el_GR",  0x0408 }, /* Greek */
	{ "gu",     0x0447 }, /* Gujarati gu_ */
	{ "ha",     0x0468 }, /* Hausa */
	{ "he_IL",  0x040d }, /* Hebrew */
	{ "hi_IN",  0x0439 }, /* Hindi */
	{ "hu_HU",  0x040e }, /* Hungarian */
	{ "is_IS",  0x040f }, /* Icelandic */
	{ "id_ID",  0x0421 }, /* Indonesian */
	{ "iu",     0x045d }, /* Inkutitut */
	{ "it_IT",  0x0410 }, /* Italian (Italy) */
	{ "it_CH",  0x0810 }, /* Italian (Switzerland) */
	{ "ja_JP",  0x0411}, /* Japanese */
	{ "kn",     0x044b }, /* Kannada kn_ */
	{ "ks",     0x0860 }, /* Kashmiri (India) ks_ */
	{ "kk",     0x043f }, /* Kazakh kk_ */
	{ "kok",    0x0457 }, /* Konkani kok_ */
	{ "ko_KR",  0x0412 }, /* Korean */
	{ "ko",     0x0812 }, /* Korean (Johab) ko_ */
	{ "kir",    0x0440 }, /* Kyrgyz */
	{ "la",     0x0476 }, /* Latin */
	{ "lo",     0x0454 }, /* Laothian */
	{ "lv_LV",  0x0426 }, /* Latvian */
	{ "lt_LT",  0x0427 }, /* Lithuanian */
	{ "lt_LT",  0x0827 }, /* Lithuanian (Classic) */
	{ "mk",     0x042f }, /* FYRO Macedonian */
	{ "ms_MY",  0x043e }, /* Malay (Malaysia) */
	{ "ms_BN",  0x083e }, /* Malay (Brunei Darussalam) */
	{ "ml",     0x044c }, /* Malayalam ml_ */
	{ "mr",     0x044e }, /* Marathi mr_ */
	{ "mt",     0x043a }, /* Maltese */
	{ "mo",     0x0450 }, /* Mongolian */
	{ "ne_NP",  0x0461 }, /* Napali (Nepal) */
	{ "ne_IN",  0x0861 }, /* Nepali (India) */
	{ "nb_NO",  0x0414 }, /* Norwegian (Bokmaal) */
	{ "nn_NO",  0x0814 }, /* Norwegian (Nynorsk) */
	{ "or",     0x0448 }, /* Oriya or_ */
	{ "om",     0x0472 }, /* Oromo (Afan, Galla) */
	{ "pl_PL",  0x0415 }, /* Polish */
	{ "pt_BR",  0x0416 }, /* Portuguese (Brazil) */
	{ "pt_PT",  0x0816 }, /* Portuguese (Portugal) */
	{ "pa",     0x0446 }, /* Punjabi pa_ */
	{ "ps",     0x0463 }, /* Pashto (Pushto) */
	{ "rm",     0x0417 }, /* Rhaeto_Romanic rm_ */
	{ "ro_RO",  0x0418 }, /* Romanian */
	{ "ro_MD",  0x0818 }, /* Romanian (Moldova) */
	{ "ru_RU",  0x0419 }, /* Russian */
	{ "ru_MD",  0x0819 }, /* Russian (Moldova) */
	{ "se",     0x043b }, /* Sami (Lappish) se_ */
	{ "sa",     0x044f }, /* Sanskrit sa_ */
	{ "sr",     0x0c1a }, /* Serbian (Cyrillic) sr_ */
	{ "sr",     0x081a }, /* Serbian (Latin) sr_ */
	{ "sd",     0x0459 }, /* Sindhi sd_ */
	{ "sk_SK",  0x041b }, /* Slovak */
	{ "sl_SI",  0x0424 }, /* Slovenian */
	{ "wen",    0x042e }, /* Sorbian wen_ */
	{ "so",     0x0477 }, /* Somali */
	{ "es_ES",  0x040a }, /* Spanish (Spain, Traditional) */
	{ "es_MX",  0x080a }, /* Spanish (Mexico) */
	{ "es_ES",  0x0c0a }, /* Spanish (Modern) */
	{ "es_GT",  0x100a }, /* Spanish (Guatemala) */
	{ "es_CR",  0x140a }, /* Spanish (Costa Rica) */
	{ "es_PA",  0x180a }, /* Spanish (Panama) */
	{ "es_DO",  0x1c0a }, /* Spanish (Dominican Republic) */
	{ "es_VE",  0x200a }, /* Spanish (Venezuela) */
	{ "es_CO",  0x240a }, /* Spanish (Colombia) */
	{ "es_PE",  0x280a }, /* Spanish (Peru) */
	{ "es_AR",  0x2c0a }, /* Spanish (Argentina) */
	{ "es_EC",  0x300a }, /* Spanish (Ecuador) */
	{ "es_CL",  0x340a }, /* Spanish (Chile) */
	{ "es_UY",  0x380a }, /* Spanish (Uruguay) */
	{ "es_PY",  0x3c0a }, /* Spanish (Paraguay) */
	{ "es_BO",  0x400a }, /* Spanish (Bolivia) */
	{ "es_SV",  0x440a }, /* Spanish (El Salvador) */
	{ "es_HN",  0x480a }, /* Spanish (Honduras) */
	{ "es_NI",  0x4c0a }, /* Spanish (Nicaragua) */
	{ "es_PR",  0x500a }, /* Spanish (Puerto Rico) */
	{ "sx",     0x0430 }, /* Sutu */
	{ "sw",     0x0441 }, /* Swahili (Kiswahili/Kenya) */
	{ "sv_SE",  0x041d }, /* Swedish */
	{ "sv_FI",  0x081d }, /* Swedish (Finland) */
	{ "ta",     0x0449 }, /* Tamil ta_ */
	{ "tt",     0x0444 }, /* Tatar (Tatarstan) tt_ */
	{ "te",     0x044a }, /* Telugu te_ */
	{ "th_TH",  0x041e }, /* Thai */
	{ "ts",     0x0431 }, /* Tsonga ts_ */
	{ "tn",     0x0432 }, /* Tswana tn_ */
	{ "tr_TR",  0x041f }, /* Turkish */
	{ "tl",     0x0464 }, /* Tagalog */
	{ "tg",     0x0428 }, /* Tajik */
	{ "bo",     0x0451 }, /* Tibetan */
	{ "ti",     0x0473 }, /* Tigrinya */
	{ "uk_UA",  0x0422 }, /* Ukrainian */
	{ "ur_PK",  0x0420 }, /* Urdu (Pakistan) */
	{ "ur_IN",  0x0820 }, /* Urdu (India) */
	{ "uz",     0x0443 }, /* Uzbek (Latin) uz_ */
	{ "uz",     0x0843 }, /* Uzbek (Cyrillic) uz_ */
	{ "ven",    0x0433 }, /* Venda ven_ */
	{ "vi_VN",  0x042a }, /* Vietnamese */
	{ "cy_GB",  0x0452 }, /* Welsh */
	{ "xh",     0x0434 }, /* Xhosa xh */
	{ "yi",     0x043d }, /* Yiddish yi_ */
	{ "yo",     0x046a }, /* Yoruba */
	{ "zu",     0x0435 }, /* Zulu zu_ */
	{ "en_US",  0x0800 } /* Default */
};

/**
 * gsf_msole_lid_for_language:
 * @lang: (nullable): Language id, i.e., locale name.
 *
 * Returns: the LID (Language Identifier) for the input language.
 * 	If lang is %NULL, return 0x0400 ("-none-"), and not 0x0000 ("no proofing")
 **/
guint
gsf_msole_lid_for_language (char const *lang)
{
	guint i = 0 ;
	size_t len;

	if (lang == NULL)
		return 0x0400;   /* return -none- */

	/* Allow lang to match as a prefix (eg fr == fr_FR@euro) */
	len = strlen (lang);
	for (i = 0 ; i < G_N_ELEMENTS(gsf_msole_language_ids); i++)
		if (!strncmp (lang, gsf_msole_language_ids[i].tag, len))
			return gsf_msole_language_ids[i].lid;

	return 0x0400 ;   /* return -none- */
}

/**
 * gsf_msole_language_for_lid:
 * @lid: numerical language id
 *
 * Returns: (transfer none): the xx_YY style string (can be just xx or
 * xxx) for the given LID.  If the LID is not found, is set to 0x0400,
 * or is set to 0x0000, will return "-none-"
 **/
char const *
gsf_msole_language_for_lid (guint lid)
{
	guint i = 0 ;

	for (i = 0 ; i < G_N_ELEMENTS(gsf_msole_language_ids); i++)
		if (gsf_msole_language_ids[i].lid == lid)
			return gsf_msole_language_ids[i].tag;

	return "-none-"; /* default */
}

/**
 * gsf_msole_codepage_to_lid:
 * @codepage: character code page.
 *
 * Convert the the codepage into an applicable LID
 **/
guint
gsf_msole_codepage_to_lid (int codepage)
{
	switch (codepage) {
	case 77:		/* MAC_CHARSET */
		return 0xFFF;	/* This number is a hack */
	case 128:		/* SHIFTJIS_CHARSET */
		return 0x411;	/* Japanese */
	case 129:		/* HANGEUL_CHARSET */
		return 0x412;	/* Korean */
	case 130:		/* JOHAB_CHARSET */
		return 0x812;	/* Korean (Johab) */
	case 134:		/* GB2312_CHARSET - Chinese Simplified */
		return 0x804;	/* China PRC - And others!! */
	case 136:		/* CHINESEBIG5_CHARSET - Chinese Traditional */
		return 0x404;	/* Taiwan - And others!! */
	case 161:		/* GREEK_CHARSET */
		return 0x408;	/* Greek */
	case 162:		/* TURKISH_CHARSET */
		return 0x41f;	/* Turkish */
	case 163:		/* VIETNAMESE_CHARSET */
		return 0x42a;	/* Vietnamese */
	case 177:		/* HEBREW_CHARSET */
		return 0x40d;	/* Hebrew */
	case 178:		/* ARABIC_CHARSET */
		return 0x01;	/* Arabic */
	case 186:		/* BALTIC_CHARSET */
		return 0x425;	/* Estonian - And others!! */
	case 204:		/* RUSSIAN_CHARSET */
		return 0x419;	/* Russian - And others!! */
	case 222:		/* THAI_CHARSET */
		return 0x41e;	/* Thai */
	case 238:		/* EASTEUROPE_CHARSET */
		return 0x405;	/* Czech - And many others!! */
	}

	/* default */
	return 0x0;
}

/**
 * gsf_msole_lid_to_codepage:
 * @lid: numerical language id
 *
 * Returns: our best guess at the codepage for the given language id
 **/
int
gsf_msole_lid_to_codepage (guint lid)
{
	if (lid == 0x0FFF) /* Macintosh Hack */
		return 0x0FFF;

	switch (lid & 0xff) {
	case 0x01:		/* Arabic */
		return 1256;
	case 0x02:		/* Bulgarian */
		return 1251;
	case 0x03:		/* Catalan */
		return 1252;
	case 0x04:		/* Chinese */
		switch (lid) {
		case 0x1004:		/* Chinese (Singapore) */
		case 0x0404:		/* Chinese (Taiwan) */
		case 0x1404:		/* Chinese (Macau SAR) */
		case 0x0c04:		/* Chinese (Hong Kong SAR, PRC) */
			return 950;

		case 0x0804:		/* Chinese (PRC) */
			return 936;
		default:
			break;
		}
		break;
	case 0x05:		/* Czech */
		return 1250;
	case 0x06:		/* Danish */
		return 1252;
	case 0x07:		/* German */
		return 1252;
	case 0x08:		/* Greek */
		return 1253;
	case 0x09:		/* English */
		return 1252;
	case 0x0a:		/* Spanish */
		return 1252;
	case 0x0b:		/* Finnish */
		return 1252;
	case 0x0c:		/* French */
		return 1252;
	case 0x0d:		/* Hebrew */
		return 1255;
	case 0x0e:		/* Hungarian */
		return 1250;
	case 0x0f:		/* Icelandic */
		return 1252;
	case 0x10:		/* Italian */
		return 1252;
	case 0x11:		/* Japanese */
		return 932;
	case 0x12:		/* Korean */
		switch (lid) {
		case 0x0812:		/* Korean (Johab) */
			return 1361;
		case 0x0412:		/* Korean */
			return 949;
		default:
			break;
		}
		break;
	case 0x13:		/* Dutch */
		return 1252;
	case 0x14:		/* Norwegian */
		return 1252;
	case 0x15:		/* Polish */
		return 1250;
	case 0x16:		/* Portuguese */
		return 1252;
	case 0x17:		/* Rhaeto-Romanic */
		return 1252;
	case 0x18:		/* Romanian */
		return 1250;
	case 0x19:		/* Russian */
		return 1251;
	case 0x1a:		/* Serbian, Croatian, (Bosnian?) */
		switch (lid) {
		case 0x041a:		/* Croatian */
			return 1252;
		case 0x0c1a:		/* Serbian (Cyrillic) */
			return 1251;
		case 0x081a:		/* Serbian (Latin) */
			return 1252;
		default:
			break;
		}
		break;
	case 0x1b:		/* Slovak */
		return 1250;
	case 0x1c:		/* Albanian */
		return 1251;
	case 0x1d:		/* Swedish */
		return 1252;
	case 0x1e:		/* Thai */
		return 874;
	case 0x1f:		/* Turkish */
		return 1254;
	case 0x20:		/* Urdu. This is Unicode only. */
		return 0;
	case 0x21:		/* Bahasa Indonesian */
		return 1252;
	case 0x22:		/* Ukrainian */
		return 1251;
	case 0x23:		/* Byelorussian / Belarusian */
		return 1251;
	case 0x24:		/* Slovenian */
		return 1250;
	case 0x25:		/* Estonian */
		return 1257;
	case 0x26:		/* Latvian */
		return 1257;
	case 0x27:		/* Lithuanian */
		return 1257;
	case 0x29:		/* Farsi / Persian. This is Unicode only. */
		return 0;
	case 0x2a:		/* Vietnamese */
		return 1258;
	case 0x2b:		/* Windows 2000: Armenian. This is Unicode only. */
		return 0;
	case 0x2c:		/* Azeri */
		switch (lid) {
		case 0x082c:		/* Azeri (Cyrillic) */
			return 1251;
		default:
			break;
		}
		break;
	case 0x2d:		/* Basque */
		return 1252;
	case 0x2f:		/* Macedonian */
		return 1251;
	case 0x36:		/* Afrikaans */
		return 1252;
	case 0x37:		/* Windows 2000: Georgian. This is Unicode only. */
		return 0;
	case 0x38:		/* Faeroese */
		return 1252;
	case 0x39:		/* Windows 2000: Hindi. This is Unicode only. */
		return 0;
	case 0x3E:		/* Malaysian / Malay */
		return 1252;
	case 0x41:		/* Swahili */
		return 1252;
	case 0x43:		/* Uzbek */
		switch (lid) {
		case 0x0843:		/* Uzbek (Cyrillic) */
			return 1251;
		default:
			break;
		}
		break;
	case 0x45:		/* Windows 2000: Bengali. This is Unicode only. */
	case 0x46:		/* Windows 2000: Punjabi. This is Unicode only. */
	case 0x47:		/* Windows 2000: Gujarati. This is Unicode only. */
	case 0x48:		/* Windows 2000: Oriya. This is Unicode only. */
	case 0x49:		/* Windows 2000: Tamil. This is Unicode only. */
	case 0x4a:		/* Windows 2000: Telugu. This is Unicode only. */
	case 0x4b:		/* Windows 2000: Kannada. This is Unicode only. */
	case 0x4c:		/* Windows 2000: Malayalam. This is Unicode only. */
	case 0x4d:		/* Windows 2000: Assamese. This is Unicode only. */
	case 0x4e:		/* Windows 2000: Marathi. This is Unicode only. */
	case 0x4f:		/* Windows 2000: Sanskrit. This is Unicode only. */
	case 0x55:		/* Myanmar / Burmese. This is Unicode only. */
	case 0x57:		/* Windows 2000: Konkani. This is Unicode only. */
	case 0x61:		/* Windows 2000: Nepali (India). This is Unicode only. */
		return 0;

#if 0
		/******************************************************************
		 * Below this line is untested, unproven, and are just guesses.   *
		 * Insert above and use at your own risk                          *
		 ******************************************************************/

	case 0x042c:		/* Azeri (Latin) */
	case 0x0443:		/* Uzbek (Latin) */
	case 0x30:		/* Sutu */
		return 1252; /* UNKNOWN, believed to be CP1252 */

	case 0x3f:		/* Kazakh */
		return 1251; /* JUST UNKNOWN, probably CP1251 */

	case 0x44:		/* Tatar */
	case 0x58:		/* Manipuri */
	case 0x59:		/* Sindhi */
	case 0x60:		/* Kashmiri (India) */
		return 0; /* UNKNOWN, believed to be Unicode only */
#endif
	};

	/* This is just a guess, but it will be a frequent guess */
	return 1252;
}

/**
 * gsf_msole_lid_to_codepage_str:
 * @lid: numerical language id
 *
 * Returns: (transfer full): the Iconv codepage string for the given
 * LID.
 **/
gchar *
gsf_msole_lid_to_codepage_str (guint lid)
{
	guint cp = 0;

	if (lid == 0x0FFF)	/* Macintosh Hack */
		return g_strdup ("MACINTOSH");

	cp = gsf_msole_lid_to_codepage (lid);
	return g_strdup_printf ("CP%d", cp);
}

/**
 * gsf_msole_iconv_win_codepage:
 *
 * Returns: our best guess at the applicable windows code page based on an
 * 	environment variable or the current locale.
 **/
int
gsf_msole_iconv_win_codepage (void)
{
	const char *win_lang;
	char *lang = NULL;

	win_lang = g_getenv("WINDOWS_LANGUAGE");
	if (win_lang) {
		lang = g_strdup (win_lang);
	} else {
		char const *locale = setlocale (LC_CTYPE, NULL);
		if (locale != NULL) {
			char const *lang_sep = strchr (locale, '.');
			if (lang_sep)
				lang = g_strndup (locale, lang_sep - locale);
			else
				lang = g_strdup (locale);
		}
	}

	if (lang != NULL) {
		guint lid = gsf_msole_lid_for_language (lang);
		g_free (lang);
		return gsf_msole_lid_to_codepage (lid);
	}
	return 1252; /* default ansi */
}

static GSList *
gsf_msole_iconv_get_codepage_string_list (int codepage)
{
	GSList *cp_list = NULL;

	switch (codepage) {
		case 1200:
			cp_list = g_slist_prepend (cp_list, g_strdup ("UTF-16LE"));
			break;
		case 1201:
			cp_list = g_slist_prepend (cp_list, g_strdup ("UTF-16BE"));
			break;
		case 0x8000:
		case 10000:
		case 0x0FFF:	/* Macintosh pseudo codepage, see gsf_msole_lid_to_codepage */
			cp_list = g_slist_prepend (cp_list, g_strdup ("MACROMAN"));
			cp_list = g_slist_prepend (cp_list, g_strdup ("MACINTOSH"));
			break;
		case -535:
		case 65001:
			cp_list = g_slist_prepend (cp_list, g_strdup ("UTF-8"));
			break;
		case 0x8001:
			/* according to OOo docs 8001 is a synonym CP1252 */
			codepage = 1252;
			/* fallthrough */

		default:
			cp_list = g_slist_prepend (cp_list, g_strdup_printf ("CP%u", codepage));
	}

	return cp_list;
}

/**
 * gsf_msole_iconv_open_codepage_for_import: (skip)
 * @to: the target encoding.
 * @codepage: the source code page.
 *
 * NOTE: skipped since GIConv is not exported to introspection.
 *
 * Returns: an iconv converter for @codepage -> utf8.
 **/
GIConv
gsf_msole_iconv_open_codepage_for_import (char const *to, int codepage)
{
	GIConv iconv_handle = (GIConv)(-1);
	gchar *codepage_str;
	GSList *codepage_list, *cp;
	g_return_val_if_fail (to != NULL, (GIConv)(-1));

	cp = codepage_list = gsf_msole_iconv_get_codepage_string_list (codepage);
	while (cp) {
		codepage_str = cp->data;
		if (iconv_handle == (GIConv)(-1))
			iconv_handle = g_iconv_open (to, codepage_str);
		g_free (codepage_str);
		cp = cp->next;
	}
	g_slist_free (codepage_list);

	if (iconv_handle == (GIConv)(-1))
		g_warning ("Unable to open an iconv handle from codepage %d -> %s",
			   codepage, to);
	return iconv_handle;
}

/**
 * gsf_msole_iconv_open_for_import: (skip)
 * @codepage: the source code page.
 *
 * NOTE: skipped since GIConv is not exported to introspection.
 *
 * Returns: an iconv converter for single byte encodings @codepage -> utf8.
 * 	Attempt to handle the semantics of a specification for multibyte encodings
 * 	since this is only supposed to be used for single bytes.
 **/
GIConv
gsf_msole_iconv_open_for_import (int codepage)
{
	return gsf_msole_iconv_open_codepage_for_import ("UTF-8", codepage);
}

/**
 * gsf_msole_iconv_open_codepages_for_export: (skip)
 * @codepage_to: the target code page.
 * @from: the source encoding.
 *
 * NOTE: skipped since GIConv is not exported to introspection.
 *
 * Returns: an iconv converter to go from utf8 -> to our best guess at a useful
 * 	windows codepage.
 **/
GIConv
gsf_msole_iconv_open_codepages_for_export (int codepage_to, char const *from)
{
	GIConv iconv_handle = (GIConv)(-1);
	gchar *codepage_str;
	GSList *codepage_list, *cp;
	g_return_val_if_fail (from != NULL, (GIConv)(-1));

	cp = codepage_list = gsf_msole_iconv_get_codepage_string_list (codepage_to);
	while (cp) {
		codepage_str = cp->data;
		if (iconv_handle == (GIConv)(-1))
			iconv_handle = g_iconv_open (codepage_str, from);
		g_free (codepage_str);
		cp = cp->next;
	}
	g_slist_free (codepage_list);

	if (iconv_handle == (GIConv)(-1))
		g_warning ("Unable to open an iconv handle from %s -> codepage %u",
			   from, codepage_to);
	return iconv_handle;
}

/**
 * gsf_msole_iconv_open_codepage_for_export: (skip)
 * @codepage_to: the target code page.
 *
 * NOTE: skipped since GIConv is not exported to introspection.
 *
 * Returns: an iconv converter to go from utf8 -> to our best guess at a useful
 * 	windows codepage.
 **/
GIConv
gsf_msole_iconv_open_codepage_for_export (int codepage_to)
{
	return gsf_msole_iconv_open_codepages_for_export (codepage_to, "UTF-8");
}

/**
 * gsf_msole_iconv_open_for_export: (skip)
 *
 * NOTE: skipped since GIConv is not exported to introspection.
 *
 * Returns: an iconv convert to go from utf8 -> to our best guess at a useful
 * 	windows codepage.
 **/
GIConv
gsf_msole_iconv_open_for_export (void)
{
	return gsf_msole_iconv_open_codepage_for_export (gsf_msole_iconv_win_codepage ());
}

#define VBA_COMPRESSION_WINDOW 4096

/**
 * gsf_msole_inflate:
 * @input: stream to read from
 * @offset: offset into it for start byte of compresse stream
 *
 * Decompresses an LZ compressed stream.
 *
 * Return value: (transfer full): A GByteArray
 **/
GByteArray *
gsf_msole_inflate (GsfInput *input, gsf_off_t offset)
{
	GByteArray *res;
	unsigned	i, win_pos, pos = 0;
	unsigned	mask, shift, distance;
	guint8		flag, buffer [VBA_COMPRESSION_WINDOW];
	guint8 const   *tmp;
	guint16		token, len;
	gboolean	clean = TRUE;

	if (gsf_input_seek (input, offset, G_SEEK_SET))
		return NULL;

	res = g_byte_array_new ();

	/* explaination from libole2/ms-ole-vba.c */
	/* The first byte is a flag byte.  Each bit in this byte
	 * determines what the next byte is.  If the bit is zero,
	 * the next byte is a character.  Otherwise the  next two
	 * bytes contain the number of characters to copy from the
	 * umcompresed buffer and where to copy them from (offset,
	 * length).
	 */
	while (NULL != gsf_input_read (input, 1, &flag))
		for (mask = 1; mask < 0x100 ; mask <<= 1)
			if (flag & mask) {
				if (NULL == (tmp = gsf_input_read (input, 2, NULL)))
					break;
				win_pos = pos % VBA_COMPRESSION_WINDOW;
				if (win_pos <= 0x80) {
					if (win_pos <= 0x20)
						shift = (win_pos <= 0x10) ? 12 : 11;
					else
						shift = (win_pos <= 0x40) ? 10 : 9;
				} else {
					if (win_pos <= 0x200)
						shift = (win_pos <= 0x100) ? 8 : 7;
					else if (win_pos <= 0x800)
						shift = (win_pos <= 0x400) ? 6 : 5;
					else
						shift = 4;
				}

				token = GSF_LE_GET_GUINT16 (tmp);
				len = (token & ((1 << shift) - 1)) + 3;
				distance = token >> shift;
				clean = TRUE;
/*				fprintf (stderr, "Shift %d, token len %d, distance %d bytes %.2x %.2x\n",
				shift, len, distance, (token & 0xff), (token >> 8)); */

				if (distance >= pos) {
					g_warning ("Corrupted compressed stream");
					break;
				}

				for (i = 0; i < len; i++) {
					unsigned srcpos = (pos - distance - 1) % VBA_COMPRESSION_WINDOW;
					guint8 c = buffer [srcpos];
					buffer [pos++ % VBA_COMPRESSION_WINDOW] = c;
				}
			} else {
				if ((pos != 0) && ((pos % VBA_COMPRESSION_WINDOW) == 0) && clean) {
					(void) gsf_input_read (input, 2, NULL);
					clean = FALSE;
					g_byte_array_append (res, buffer, VBA_COMPRESSION_WINDOW);
					break;
				}
				if (NULL != gsf_input_read (input, 1, buffer + (pos % VBA_COMPRESSION_WINDOW)))
					pos++;
				clean = TRUE;
			}

	if (pos % VBA_COMPRESSION_WINDOW)
		g_byte_array_append (res, buffer, pos % VBA_COMPRESSION_WINDOW);
	else if (pos > 0 && res->len + VBA_COMPRESSION_WINDOW == pos) {
		/* The stream ended exactly on a window boundary and the last
		 * window has not been appended yet (that only happens when
		 * more data follows it).  */
		g_byte_array_append (res, buffer, VBA_COMPRESSION_WINDOW);
	}
	return res;
}


struct GsfMSOleSortingKey_ {
	gunichar2 *name;
	size_t len;
};

/**
 * gsf_msole_sorting_key_new:
 * @name: (nullable): the name of the sorting key
 *
 * Returns: (transfer full): a new #GsfMSOleSortingKey.
 **/
GsfMSOleSortingKey *
gsf_msole_sorting_key_new (const char *name)
{
	GsfMSOleSortingKey *res = g_new (GsfMSOleSortingKey, 1);
	size_t name_len;
	const char *p;

	if (!name)
		name = "";
	name_len = strlen (name);

	res->name = g_new (gunichar2, name_len + 1);
	res->len = 0;

	/* This code is a bit like g_utf8_to_utf16.  */

	for (p = name; *p; p = g_utf8_next_char (p)) {
		gunichar wc =
			g_utf8_get_char_validated (p, name_len - (p - name));
		if (wc & 0x80000000)
			break; /* Something invalid or incomplete */
		if (wc < 0x10000) {
			wc = g_unichar_toupper (wc);
			/* Let's hope no uppercase char is above 0xffff! */
			res->name[res->len++] = wc;
		} else {
			res->name[res->len++] =	(wc - 0x10000) / 0x400 + 0xd800;
			res->name[res->len++] =	(wc - 0x10000) % 0x400 + 0xdc00;
		}
	}
	res->name[res->len] = 0;

	return res;
}

/**
 * gsf_msole_sorting_key_free:
 * @sk: (transfer full) (nullable): the sorting key to free
 *
 * Releases the memory used by @sk.
 **/
void
gsf_msole_sorting_key_free (GsfMSOleSortingKey *sk)
{
	if (sk) {
		g_free (sk->name);
		g_free (sk);
	}
}

static GsfMSOleSortingKey *
gsf_ms_ole_sorting_key_copy (GsfMSOleSortingKey *sk)
{
	GsfMSOleSortingKey *res = g_new (GsfMSOleSortingKey, 1);
	res->len = sk->len;
	res->name = g_new (gunichar2, sk->len + 1);
	memcpy (res->name, sk->name, (sk->len + 1) * sizeof (gunichar2));
	return res;
}

GType
gsf_msole_sorting_key_get_type (void)
{
    static GType type = 0;

    if (type == 0)
	type = g_boxed_type_register_static
	    ("GsfMSOleSortingKey",
	     (GBoxedCopyFunc) gsf_ms_ole_sorting_key_copy,
	     (GBoxedFreeFunc) gsf_msole_sorting_key_free);

    return type;
}

/**
 * gsf_msole_sorting_key_cmp:
 * @a: a sorting key
 * @b: another sorting key
 *
 * Compares @a and @b the way the MS OLE code orders property names.
 *
 * Returns: an integer less than, equal to, or greater than zero if @a is
 * respectively less than, equal to, or greater than @b.
 **/
int
gsf_msole_sorting_key_cmp (const GsfMSOleSortingKey *a,
			   const GsfMSOleSortingKey *b)
{
	long diff;
	/* According to the docs length is more important than lexical order */
	if (a->len != b->len)
		diff = a->len - b->len;
	else {
		const gunichar2 *pa = a->name;
		const gunichar2 *pb = b->name;
		while (*pa == *pb && *pa)
			pa++, pb++;
		diff = *pa - *pb;
	}

	/* Note, that diff might not fit "int" */
	return diff > 0 ? +1 : (diff < 0 ? -1 : 0);
}
