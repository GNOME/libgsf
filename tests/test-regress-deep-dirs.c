/*
 * Regression test for bug 57: an archive with very deeply nested
 * directories made libgsf and its users recurse until the stack overflowed.
 *
 * Archives nested deeper than the limit must be rejected, and opening and
 * freeing one at the limit must not need stack space proportional to its
 * depth.  To check the latter, the work is done on a thread with a small
 * stack.  Covers the tar and zip readers.
 */
#include <gsf-config.h>
#include <gsf/gsf.h>
#include <gsf/gsf-zip-impl.h>
#include <string.h>
#ifdef G_OS_UNIX
#include <pthread.h>
#endif

#define MAX_DEPTH 4000		/* As in gsf-infile-tar.c and gsf-infile-zip.c */
#define STACK_SIZE (64 * 1024)

typedef GsfInfile *(*Opener) (int depth, GError **err);

static GString *
deep_name (int depth)
{
	GString *name = g_string_new (NULL);
	int i;
	for (i = 0; i < depth; i++)
		g_string_append (name, "a/");
	return name;
}

/* ---- tar ---- */

static void
tar_header (GByteArray *tar, char const *name, char type, size_t size)
{
	char h[512];
	unsigned sum = 0, ui;

	memset (h, 0, sizeof (h));
	strncpy (h, name, 100);
	g_snprintf (h + 124, 12, "%011o", (unsigned)size);
	g_snprintf (h + 136, 12, "%011o", 0u);
	memset (h + 148, ' ', 8);
	h[156] = type;
	memcpy (h + 257, "ustar  ", 8);
	for (ui = 0; ui < sizeof (h); ui++)
		sum += (unsigned char)h[ui];
	g_snprintf (h + 148, 8, "%06o", sum);
	g_byte_array_append (tar, (guint8 const *)h, sizeof (h));
}

/* A GNU tar archive holding one directory, @depth levels down.  */
static GsfInfile *
open_deep_tar (int depth, GError **err)
{
	static guint8 const zero[1024];
	GByteArray *tar = g_byte_array_new ();
	GString *name = deep_name (depth);
	GsfInput *src;
	GsfInfile *res;

	tar_header (tar, "././@LongLink", 'L', name->len + 1);
	g_byte_array_append (tar, (guint8 const *)name->str, name->len + 1);
	g_byte_array_append (tar, zero, (512 - tar->len % 512) % 512);
	tar_header (tar, name->str, '5', 0);
	g_byte_array_append (tar, zero, sizeof (zero));

	src = gsf_input_memory_new_clone (tar->data, tar->len);
	res = gsf_infile_tar_new (src, err);

	g_object_unref (src);
	g_string_free (name, TRUE);
	g_byte_array_free (tar, TRUE);
	return res;
}

/* ---- zip ---- */

static void
put16 (GByteArray *b, unsigned v)
{
	guint8 x[2] = { v & 0xff, (v >> 8) & 0xff };
	g_byte_array_append (b, x, 2);
}

static void
put32 (GByteArray *b, unsigned v)
{
	put16 (b, v & 0xffff);
	put16 (b, v >> 16);
}

/* A zip archive holding one directory, @depth levels down.  */
static GsfInfile *
open_deep_zip (int depth, GError **err)
{
	GByteArray *zip = g_byte_array_new ();
	GString *name = deep_name (depth);
	unsigned cd_start, cd_size;
	GsfInput *src;
	GsfInfile *res;

	/* Local file header */
	put32 (zip, 0x04034b50);
	put16 (zip, 20); put16 (zip, 0); put16 (zip, 0);
	put16 (zip, 0); put16 (zip, 0x21);
	put32 (zip, 0); put32 (zip, 0); put32 (zip, 0);
	put16 (zip, name->len); put16 (zip, 0);
	g_byte_array_append (zip, (guint8 const *)name->str, name->len);

	/* Central directory */
	cd_start = zip->len;
	put32 (zip, 0x02014b50);
	put16 (zip, 20); put16 (zip, 20); put16 (zip, 0); put16 (zip, 0);
	put16 (zip, 0); put16 (zip, 0x21);
	put32 (zip, 0); put32 (zip, 0); put32 (zip, 0);
	put16 (zip, name->len); put16 (zip, 0); put16 (zip, 0);
	put16 (zip, 0); put16 (zip, 0); put32 (zip, 0x10); put32 (zip, 0);
	g_byte_array_append (zip, (guint8 const *)name->str, name->len);
	cd_size = zip->len - cd_start;

	/* End of central directory */
	put32 (zip, 0x06054b50);
	put16 (zip, 0); put16 (zip, 0); put16 (zip, 1); put16 (zip, 1);
	put32 (zip, cd_size); put32 (zip, cd_start); put16 (zip, 0);

	src = gsf_input_memory_new_clone (zip->data, zip->len);
	res = gsf_infile_zip_new (src, err);

	g_object_unref (src);
	g_string_free (name, TRUE);
	g_byte_array_free (zip, TRUE);
	return res;
}

/* ---- driver ---- */

static struct {
	char const *name;
	Opener open;
	int too_deep[2];	/* Includes the deepest the format can express */
} const formats[] = {
	{ "tar", open_deep_tar, { MAX_DEPTH + 1, 100000 } },
	{ "zip", open_deep_zip, { MAX_DEPTH + 1, 32767 } }
};

static int failed;

static void
fail (char const *fmt, char const *name, int depth)
{
	g_printerr (fmt, name, depth);
	failed = 1;
}

/* Copying and freeing a deep vdir tree, which is public API.  */
static void
test_vdir_copy (void)
{
	GsfZipVDir *root = gsf_zip_vdir_new ("", TRUE, NULL);
	GsfZipVDir *v = root, *copy, *c;
	int i, depth = 0;

	for (i = 0; i < MAX_DEPTH; i++) {
		GsfZipVDir *child = gsf_zip_vdir_new ("a", TRUE, NULL);
		gsf_zip_vdir_add_child (v, child);
		v = child;
	}
	gsf_zip_vdir_add_child (v, gsf_zip_vdir_new ("leaf", FALSE, NULL));

	copy = g_boxed_copy (gsf_zip_vdir_get_type (), root);
	gsf_zip_vdir_free (root, FALSE);

	for (c = copy; c->children->len > 0; c = g_ptr_array_index (c->children, 0))
		depth++;
	if (depth != MAX_DEPTH + 1 || strcmp (c->name, "leaf") != 0 ||
	    c->is_directory)
		fail ("vdir copy is wrong (%s, depth %d)\n", "zip", depth);
	g_boxed_free (gsf_zip_vdir_get_type (), copy);

	/* Freeing has always tolerated NULL (children).  */
	gsf_zip_vdir_free (NULL, FALSE);
	root = gsf_zip_vdir_new ("", TRUE, NULL);
	gsf_zip_vdir_add_child (root, NULL);
	gsf_zip_vdir_add_child (root, gsf_zip_vdir_new ("x", FALSE, NULL));
	gsf_zip_vdir_free (root, FALSE);
}

static void *
run_tests (void *unused)
{
	unsigned fi, ui;

	test_vdir_copy ();

	for (fi = 0; fi < G_N_ELEMENTS (formats); fi++) {
		char const *name = formats[fi].name;
		GError *err = NULL;
		GsfInfile *arc;
		GsfInput *child, *grandchild;

		for (ui = 0; ui < G_N_ELEMENTS (formats[fi].too_deep); ui++) {
			int depth = formats[fi].too_deep[ui];
			arc = formats[fi].open (depth, &err);
			if (arc || !err)
				fail ("%s: depth %d was not rejected\n",
				      name, depth);
			g_clear_object (&arc);
			g_clear_error (&err);
		}

		arc = formats[fi].open (MAX_DEPTH, &err);
		if (!arc) {
			fail ("%s: depth %d was rejected\n", name, MAX_DEPTH);
			g_clear_error (&err);
			continue;
		}

		/* A subdirectory we hold must survive freeing the root.  */
		child = gsf_infile_child_by_name (arc, "a");
		g_object_unref (arc);
		grandchild = child
			? gsf_infile_child_by_name (GSF_INFILE (child), "a")
			: NULL;
		if (!grandchild)
			fail ("%s: held subdirectory lost its contents (%d)\n",
			      name, 0);
		g_clear_object (&grandchild);
		g_clear_object (&child);
	}

	return NULL;
}

int
main (void)
{
	gsf_init ();

#ifdef G_OS_UNIX
	{
		pthread_attr_t attr;
		pthread_t thread;

		if (pthread_attr_init (&attr) ||
		    pthread_attr_setstacksize (&attr, STACK_SIZE) ||
		    pthread_create (&thread, &attr, run_tests, NULL) ||
		    pthread_join (thread, NULL)) {
			g_printerr ("Failed to run test thread\n");
			failed = 1;
		}
		pthread_attr_destroy (&attr);
	}
#else
	run_tests (NULL);
#endif

	gsf_shutdown ();
	return failed;
}
