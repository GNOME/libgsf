/*
 * Regression test for bug 57: a tar archive with very deeply nested
 * directories made libgsf and its users recurse until the stack overflowed.
 *
 * Archives nested deeper than the limit must be rejected, and freeing a
 * tree at the limit must not need stack space proportional to its depth.
 * To check the latter, the work is done on a thread with a small stack.
 */
#include <gsf-config.h>
#include <gsf/gsf.h>
#include <string.h>
#ifdef G_OS_UNIX
#include <pthread.h>
#endif

#define MAX_DEPTH 4000		/* As in gsf-infile-tar.c */
#define STACK_SIZE (128 * 1024)

static void
add_header (GByteArray *tar, char const *name, char type, size_t size)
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
	GString *name = g_string_new (NULL);
	GsfInput *src;
	GsfInfile *res;
	int i;

	for (i = 0; i < depth; i++)
		g_string_append (name, "a/");

	add_header (tar, "././@LongLink", 'L', name->len + 1);
	g_byte_array_append (tar, (guint8 const *)name->str, name->len + 1);
	g_byte_array_append (tar, zero, (512 - tar->len % 512) % 512);
	add_header (tar, name->str, '5', 0);
	g_byte_array_append (tar, zero, sizeof (zero));

	src = gsf_input_memory_new_clone (tar->data, tar->len);
	res = gsf_infile_tar_new (src, err);

	g_object_unref (src);
	g_string_free (name, TRUE);
	g_byte_array_free (tar, TRUE);
	return res;
}

static void *
run_tests (void *failed_)
{
	int *failed = failed_;
	int const too_deep[] = { MAX_DEPTH + 1, 100000 };
	GError *err = NULL;
	GsfInfile *tar;
	GsfInput *child, *grandchild;
	unsigned ui;

	for (ui = 0; ui < G_N_ELEMENTS (too_deep); ui++) {
		tar = open_deep_tar (too_deep[ui], &err);
		if (tar || !err) {
			g_printerr ("Depth %d was not rejected\n", too_deep[ui]);
			*failed = 1;
		}
		g_clear_object (&tar);
		g_clear_error (&err);
	}

	tar = open_deep_tar (MAX_DEPTH, &err);
	if (!tar) {
		g_printerr ("Depth %d was rejected\n", MAX_DEPTH);
		g_clear_error (&err);
		*failed = 1;
		return NULL;
	}

	/* A subdirectory we hold must survive freeing the root.  */
	child = gsf_infile_child_by_name (GSF_INFILE (tar), "a");
	g_object_unref (tar);
	grandchild = child
		? gsf_infile_child_by_name (GSF_INFILE (child), "a")
		: NULL;
	if (!grandchild) {
		g_printerr ("Held subdirectory lost its contents\n");
		*failed = 1;
	}
	g_clear_object (&grandchild);
	g_clear_object (&child);

	return NULL;
}

int
main (void)
{
	int failed = 0;

	gsf_init ();

#ifdef G_OS_UNIX
	{
		pthread_attr_t attr;
		pthread_t thread;

		if (pthread_attr_init (&attr) ||
		    pthread_attr_setstacksize (&attr, STACK_SIZE) ||
		    pthread_create (&thread, &attr, run_tests, &failed) ||
		    pthread_join (thread, NULL)) {
			g_printerr ("Failed to run test thread\n");
			failed = 1;
		}
		pthread_attr_destroy (&attr);
	}
#else
	run_tests (&failed);
#endif

	gsf_shutdown ();
	return failed;
}
