// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * glassine-epub-thumbnailer SIZE BOOK.epub OUT.png
 *
 * A freedesktop thumbnailer (see glassine-epub.thumbnailer): writes the book's cover, scaled to fit
 * SIZE x SIZE (never enlarged), as a PNG. The cover is the manifest item the package document
 * names: EPUB 3 properties="cover-image", else EPUB 2 <meta name="cover" content="ID">. A book
 * without one, or a cover that isn't a JPEG or a PNG, gives no thumbnail (exit 1).
 *
 * The book is hostile input. It is opened as a zip and read only through the three names the
 * format gives (container.xml, the package document, the cover); nothing is ever written to a
 * path made from a name in the book. What is read is capped by the bytes actually read, not by
 * the sizes the zip claims, and the cover's pixels are counted from its header before they are
 * decoded. Home runs this program confined (no network, only the book readable, one scratch
 * folder, time and memory limits); the caps here keep a bad book from using all of that.
 */
#include <errno.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>

#include <cairo.h>
#include <glib.h>
#include <zip.h>

#define MAX_CONTAINER (64 * 1024)
#define MAX_OPF (4 * 1024 * 1024)
#define MAX_COVER (24 * 1024 * 1024)
#define MAX_ENTRIES 100000
#define MAX_ITEMS 20000
#define MAX_JPEG_PX (36LL * 1000 * 1000)
#define MAX_PNG_PX (25LL * 1000 * 1000)
#define MAX_SIDE 100000

/* ---- reading an entry of the zip, bounded ------------------------------------------------ */

static unsigned char *zip_slurp(zip_t *z, const char *name, size_t cap, size_t *n)
{
	zip_int64_t idx = zip_name_locate(z, name, ZIP_FL_ENC_RAW);
	if (idx < 0)
		return NULL;
	zip_file_t *f = zip_fopen_index(z, (zip_uint64_t)idx, 0);
	if (!f)
		return NULL;
	size_t have = 0, room = 4096;
	unsigned char *buf = malloc(room);
	while (buf) {
		if (have == room) {
			if (room >= cap) { /* the cap is reached with data still coming: refuse, don't cut */
				free(buf);
				buf = NULL;
				break;
			}
			room = room * 2 > cap ? cap : room * 2;
			unsigned char *nb = realloc(buf, room);
			if (!nb) {
				free(buf);
				buf = NULL;
				break;
			}
			buf = nb;
		}
		zip_int64_t r = zip_fread(f, buf + have, room - have);
		if (r < 0) {
			free(buf);
			buf = NULL;
			break;
		}
		if (r == 0)
			break;
		have += (size_t)r;
	}
	zip_fclose(f);
	if (buf)
		*n = have;
	return buf;
}

/* ---- the two XML documents ---------------------------------------------------------------- */

static const char *local_name(const char *n)
{
	const char *c = strrchr(n, ':');
	return c ? c + 1 : n;
}

static const char *attr(const char **names, const char **vals, const char *want)
{
	for (int i = 0; names[i]; i++)
		if (!strcmp(local_name(names[i]), want))
			return vals[i];
	return NULL;
}

struct container { char *rootfile; };

static void c_start(GMarkupParseContext *c, const char *el, const char **names, const char **vals, gpointer ud, GError **e)
{
	struct container *ct = ud;
	if (!strcmp(local_name(el), "rootfile") && !ct->rootfile) {
		const char *fp = attr(names, vals, "full-path");
		if (fp)
			ct->rootfile = g_strdup(fp);
	}
}

struct item { char *id, *href, *type, *props; };
struct opf {
	struct item *items;
	size_t n;
	char *cover_meta;
	bool overflow;
};

static void o_start(GMarkupParseContext *c, const char *el, const char **names, const char **vals, gpointer ud, GError **e)
{
	struct opf *o = ud;
	const char *ln = local_name(el);
	if (!strcmp(ln, "item")) {
		if (o->n >= MAX_ITEMS) {
			o->overflow = true;
			return;
		}
		struct item *it = o->items + o->n++;
		const char *v;
		it->id = (v = attr(names, vals, "id")) ? g_strdup(v) : NULL;
		it->href = (v = attr(names, vals, "href")) ? g_strdup(v) : NULL;
		it->type = (v = attr(names, vals, "media-type")) ? g_strdup(v) : NULL;
		it->props = (v = attr(names, vals, "properties")) ? g_strdup(v) : NULL;
	} else if (!strcmp(ln, "meta") && !o->cover_meta) {
		const char *nm = attr(names, vals, "name"), *ct = attr(names, vals, "content");
		if (nm && ct && !strcmp(nm, "cover"))
			o->cover_meta = g_strdup(ct);
	}
}

static const GMarkupParser CONTAINER_P = { c_start, NULL, NULL, NULL, NULL };
static const GMarkupParser OPF_P = { o_start, NULL, NULL, NULL, NULL };

/* ---- a manifest path to a name in the zip ------------------------------------------------- */

/* dir of the package document + href, percent-decoded, ./.. resolved, never above the root */
static char *resolve(const char *opf_path, const char *href)
{
	if (!href[0] || strchr(href, '\\') || strstr(href, "://") || href[0] == '/')
		return NULL;
	char *h = g_strdup(href);
	char *cut = strpbrk(h, "#?");
	if (cut)
		*cut = 0;
	char *dec = g_uri_unescape_string(h, NULL); /* NULL for a NUL byte (%00) */
	g_free(h);
	if (!dec)
		return NULL;
	char *dir = g_path_get_dirname(opf_path);
	char *joined = !strcmp(dir, ".") ? g_strdup(dec) : g_strdup_printf("%s/%s", dir, dec);
	g_free(dir);
	g_free(dec);
	gchar **parts = g_strsplit(joined, "/", -1);
	g_free(joined);
	GPtrArray *out = g_ptr_array_new();
	bool ok = true;
	for (int i = 0; parts[i] && ok; i++) {
		if (!parts[i][0] || !strcmp(parts[i], "."))
			continue;
		if (!strcmp(parts[i], "..")) {
			if (!out->len)
				ok = false;
			else
				g_ptr_array_remove_index(out, out->len - 1);
		} else {
			g_ptr_array_add(out, parts[i]);
		}
	}
	char *r = NULL;
	if (ok && out->len) {
		g_ptr_array_add(out, NULL);
		r = g_strjoinv("/", (gchar **)out->pdata);
	}
	g_ptr_array_free(out, TRUE);
	g_strfreev(parts);
	return r;
}

static bool has_token(const char *list, const char *tok)
{
	if (!list)
		return false;
	gchar **v = g_strsplit_set(list, " \t\r\n", -1);
	bool f = false;
	for (int i = 0; v[i]; i++)
		if (!strcmp(v[i], tok))
			f = true;
	g_strfreev(v);
	return f;
}

/* the zip name of the cover image, or NULL */
static char *cover_name(zip_t *z)
{
	size_t n = 0;
	unsigned char *cx = zip_slurp(z, "META-INF/container.xml", MAX_CONTAINER, &n);
	if (!cx)
		return NULL;
	struct container ct = { 0 };
	GMarkupParseContext *pc = g_markup_parse_context_new(&CONTAINER_P, 0, &ct, NULL);
	bool ok = g_markup_parse_context_parse(pc, (char *)cx, (gssize)n, NULL) && g_markup_parse_context_end_parse(pc, NULL);
	g_markup_parse_context_free(pc);
	free(cx);
	char *opf_path = ok && ct.rootfile ? resolve("x", ct.rootfile) : NULL; /* the same checks as any href */
	g_free(ct.rootfile);
	if (!opf_path)
		return NULL;
	unsigned char *ox = zip_slurp(z, opf_path, MAX_OPF, &n);
	if (!ox) {
		g_free(opf_path);
		return NULL;
	}
	struct opf o = { g_new0(struct item, MAX_ITEMS), 0, NULL, false };
	pc = g_markup_parse_context_new(&OPF_P, 0, &o, NULL);
	ok = g_markup_parse_context_parse(pc, (char *)ox, (gssize)n, NULL) && g_markup_parse_context_end_parse(pc, NULL);
	g_markup_parse_context_free(pc);
	free(ox);
	const struct item *pick = NULL;
	for (size_t i = 0; ok && !o.overflow && i < o.n && !pick; i++)
		if (has_token(o.items[i].props, "cover-image"))
			pick = &o.items[i];
	for (size_t i = 0; ok && !o.overflow && i < o.n && !pick && o.cover_meta; i++)
		if (o.items[i].id && !strcmp(o.items[i].id, o.cover_meta))
			pick = &o.items[i];
	char *name = pick && pick->href ? resolve(opf_path, pick->href) : NULL;
	for (size_t i = 0; i < o.n; i++) {
		g_free(o.items[i].id);
		g_free(o.items[i].href);
		g_free(o.items[i].type);
		g_free(o.items[i].props);
	}
	g_free(o.items);
	g_free(o.cover_meta);
	g_free(opf_path);
	return name;
}

/* ---- the picture -------------------------------------------------------------------------- */

struct jerr { struct jpeg_error_mgr pub; jmp_buf jb; };

static void jerr_exit(j_common_ptr c)
{
	longjmp(((struct jerr *)c->err)->jb, 1);
}

static void jerr_quiet(j_common_ptr c, int lvl) {}

/* a JPEG into an RGB24 surface, decoded at 1/2, 1/4 or 1/8 where the target stays covered */
static cairo_surface_t *decode_jpeg(const unsigned char *d, size_t n, int tw, int th)
{
	struct jpeg_decompress_struct ci;
	struct jerr je;
	cairo_surface_t *volatile s = NULL;
	unsigned char *volatile row = NULL;
	ci.err = jpeg_std_error(&je.pub);
	je.pub.error_exit = jerr_exit;
	je.pub.emit_message = jerr_quiet;
	if (setjmp(je.jb)) {
		jpeg_destroy_decompress(&ci);
		free(row);
		if (s)
			cairo_surface_destroy(s);
		return NULL;
	}
	jpeg_create_decompress(&ci);
	ci.mem->max_memory_to_use = 400L * 1024 * 1024;
	jpeg_mem_src(&ci, d, n);
	jpeg_read_header(&ci, TRUE);
	if ((long long)ci.image_width * ci.image_height > MAX_JPEG_PX || ci.image_width > MAX_SIDE || ci.image_height > MAX_SIDE)
		longjmp(je.jb, 1);
	ci.out_color_space = JCS_RGB;
	ci.scale_num = 1;
	ci.scale_denom = 1;
	for (int den = 8; den > 1; den /= 2)
		if ((int)ci.image_width / den >= tw && (int)ci.image_height / den >= th) {
			ci.scale_denom = (unsigned)den;
			break;
		}
	jpeg_start_decompress(&ci);
	int w = (int)ci.output_width, h = (int)ci.output_height;
	if (ci.output_components != 3 || w < 1 || h < 1)
		longjmp(je.jb, 1);
	s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS)
		longjmp(je.jb, 1);
	unsigned char *px = cairo_image_surface_get_data(s);
	int st = cairo_image_surface_get_stride(s);
	row = malloc((size_t)w * 3);
	if (!row)
		longjmp(je.jb, 1);
	while (ci.output_scanline < ci.output_height) {
		unsigned y = ci.output_scanline;
		JSAMPROW rp = row;
		if (jpeg_read_scanlines(&ci, &rp, 1) != 1)
			break;
		uint32_t *o = (uint32_t *)(px + (size_t)y * st);
		for (int x = 0; x < w; x++)
			o[x] = 0xff000000u | (uint32_t)row[x * 3] << 16 | (uint32_t)row[x * 3 + 1] << 8 | row[x * 3 + 2];
	}
	free(row);
	row = NULL;
	jpeg_finish_decompress(&ci);
	jpeg_destroy_decompress(&ci);
	cairo_surface_mark_dirty(s);
	return s;
}

struct mem { const unsigned char *d; size_t n, pos; };
static cairo_status_t mem_read(void *c, unsigned char *out, unsigned len)
{
	struct mem *m = c;
	if (m->n - m->pos < len)
		return CAIRO_STATUS_READ_ERROR;
	memcpy(out, m->d + m->pos, len);
	m->pos += len;
	return CAIRO_STATUS_SUCCESS;
}

static cairo_surface_t *decode_png(const unsigned char *d, size_t n)
{
	if (n < 24)
		return NULL;
	uint32_t w = (uint32_t)d[16] << 24 | d[17] << 16 | d[18] << 8 | d[19];
	uint32_t h = (uint32_t)d[20] << 24 | d[21] << 16 | d[22] << 8 | d[23];
	if (!w || !h || w > MAX_SIDE || h > MAX_SIDE || (long long)w * h > MAX_PNG_PX)
		return NULL;
	struct mem m = { d, n, 0 };
	cairo_surface_t *s = cairo_image_surface_create_from_png_stream(mem_read, &m);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(s);
		return NULL;
	}
	return s;
}

/* the picture's size from its header, so the target is known before decoding; 0 = not a JPEG or PNG */
static int sniff(const unsigned char *d, size_t n, unsigned *w, unsigned *h)
{
	if (n > 24 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8) && !memcmp(d + 12, "IHDR", 4)) {
		*w = (unsigned)d[16] << 24 | (unsigned)d[17] << 16 | (unsigned)d[18] << 8 | d[19];
		*h = (unsigned)d[20] << 24 | (unsigned)d[21] << 16 | (unsigned)d[22] << 8 | d[23];
		return 2;
	}
	if (n > 4 && d[0] == 0xff && d[1] == 0xd8 && d[2] == 0xff) {
		struct jpeg_decompress_struct ci;
		struct jerr je;
		ci.err = jpeg_std_error(&je.pub);
		je.pub.error_exit = jerr_exit;
		je.pub.emit_message = jerr_quiet;
		if (setjmp(je.jb)) {
			jpeg_destroy_decompress(&ci);
			return 0;
		}
		jpeg_create_decompress(&ci);
		jpeg_mem_src(&ci, d, n);
		jpeg_read_header(&ci, TRUE);
		*w = ci.image_width;
		*h = ci.image_height;
		jpeg_destroy_decompress(&ci);
		return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc != 4) {
		fprintf(stderr, "usage: %s SIZE BOOK.epub OUT.png\n", argv[0]);
		return 2;
	}
	char *end;
	long size = strtol(argv[1], &end, 10);
	if (*end || size < 16 || size > 1024) {
		fprintf(stderr, "glassine-epub-thumbnailer: bad size\n");
		return 2;
	}
	int err = 0;
	zip_t *z = zip_open(argv[2], ZIP_RDONLY, &err);
	if (!z) {
		fprintf(stderr, "glassine-epub-thumbnailer: not a zip file\n");
		return 1;
	}
	if (zip_get_num_entries(z, 0) > MAX_ENTRIES) {
		fprintf(stderr, "glassine-epub-thumbnailer: too many entries\n");
		return 1;
	}
	char *name = cover_name(z);
	if (!name) {
		fprintf(stderr, "glassine-epub-thumbnailer: no cover in this book\n");
		return 1;
	}
	size_t n = 0;
	unsigned char *img = zip_slurp(z, name, MAX_COVER, &n);
	g_free(name);
	zip_discard(z);
	if (!img) {
		fprintf(stderr, "glassine-epub-thumbnailer: the cover can't be read\n");
		return 1;
	}
	unsigned w = 0, h = 0;
	int kind = sniff(img, n, &w, &h);
	if (!kind || !w || !h || w > MAX_SIDE || h > MAX_SIDE) {
		fprintf(stderr, "glassine-epub-thumbnailer: the cover is not a JPEG or PNG\n");
		return 1;
	}
	double s = (double)size / (w > h ? w : h);
	if (s > 1)
		s = 1;
	int tw = (int)(w * s + 0.5), th = (int)(h * s + 0.5);
	tw = tw < 1 ? 1 : tw;
	th = th < 1 ? 1 : th;
	cairo_surface_t *src = kind == 1 ? decode_jpeg(img, n, tw, th) : decode_png(img, n);
	free(img);
	if (!src) {
		fprintf(stderr, "glassine-epub-thumbnailer: the cover can't be decoded\n");
		return 1;
	}
	cairo_surface_t *dst = cairo_image_surface_create(CAIRO_FORMAT_RGB24, tw, th);
	cairo_t *cr = cairo_create(dst);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_paint(cr);
	cairo_scale(cr, (double)tw / cairo_image_surface_get_width(src), (double)th / cairo_image_surface_get_height(src));
	cairo_set_source_surface(cr, src, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(src);
	cairo_status_t st = cairo_surface_write_to_png(dst, argv[3]);
	cairo_surface_destroy(dst);
	if (st != CAIRO_STATUS_SUCCESS) {
		fprintf(stderr, "glassine-epub-thumbnailer: can't write the thumbnail\n");
		return 1;
	}
	return 0;
}
