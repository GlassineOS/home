// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * mkbooks DIR: makes the test books (generated here, no real book is involved):
 *   good3.epub      EPUB 3: a PNG cover marked cover-image, in a folder, its name percent-encoded
 *   good2.epub      EPUB 2: <meta name="cover"> naming a JPEG, the package document at the top
 *   nocover.epub    a book with chapters and no cover
 *   xhtmlcover.epub the cover meta names a page, not a picture
 *   traversal.epub  the cover's href climbs out of the book; entries are named "../x" and "/x"
 *   bomb.epub       a cover that inflates to 60 MiB from a few KB
 *   hugepng.epub    a cover whose PNG header claims 60000 x 60000 px
 *   bigopf.epub     a package document over the limit
 *   badzip.epub     not a zip
 *   good.pdf        one page
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>
#include <zip.h>

#include <cairo.h>
#include <cairo-pdf.h>

static char dir[1024];

static void die(const char *m)
{
	fprintf(stderr, "mkbooks: %s\n", m);
	exit(1);
}

/* a picture: a dark cover with a light band, as the other tests draw */
static cairo_surface_t *cover(int w, int h)
{
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	cairo_t *cr = cairo_create(s);
	cairo_set_source_rgb(cr, 0.12, 0.2, 0.3);
	cairo_paint(cr);
	cairo_rectangle(cr, 0, h * 0.1, w, h * 0.2);
	cairo_set_source_rgb(cr, 0.95, 0.9, 0.8);
	cairo_fill(cr);
	cairo_destroy(cr);
	cairo_surface_flush(s);
	return s;
}

static cairo_status_t collect(void *c, const unsigned char *d, unsigned n)
{
	unsigned char **b = c; /* b[0] data, size in b[1] as a pointer-sized count */
	size_t *len = (size_t *)&b[1];
	b[0] = realloc(b[0], *len + n);
	memcpy(b[0] + *len, d, n);
	*len += n;
	return CAIRO_STATUS_SUCCESS;
}

static unsigned char *png_bytes(int w, int h, size_t *n)
{
	unsigned char *b[2] = { NULL, NULL };
	cairo_surface_t *s = cover(w, h);
	cairo_surface_write_to_png_stream(s, collect, b);
	cairo_surface_destroy(s);
	*n = (size_t)b[1];
	return b[0];
}

static unsigned char *jpeg_bytes(int w, int h, size_t *n)
{
	cairo_surface_t *s = cover(w, h);
	unsigned char *out = NULL;
	unsigned long len = 0;
	struct jpeg_compress_struct c;
	struct jpeg_error_mgr e;
	c.err = jpeg_std_error(&e);
	jpeg_create_compress(&c);
	jpeg_mem_dest(&c, &out, &len);
	c.image_width = (unsigned)w;
	c.image_height = (unsigned)h;
	c.input_components = 3;
	c.in_color_space = JCS_RGB;
	jpeg_set_defaults(&c);
	jpeg_set_quality(&c, 85, TRUE);
	jpeg_start_compress(&c, TRUE);
	unsigned char *row = malloc((size_t)w * 3);
	for (int y = 0; y < h; y++) {
		const uint32_t *p = (const uint32_t *)(cairo_image_surface_get_data(s) + (size_t)y * cairo_image_surface_get_stride(s));
		for (int x = 0; x < w; x++) {
			row[x * 3] = (unsigned char)(p[x] >> 16);
			row[x * 3 + 1] = (unsigned char)(p[x] >> 8);
			row[x * 3 + 2] = (unsigned char)p[x];
		}
		JSAMPROW rp = row;
		jpeg_write_scanlines(&c, &rp, 1);
	}
	jpeg_finish_compress(&c);
	jpeg_destroy_compress(&c);
	free(row);
	cairo_surface_destroy(s);
	*n = len;
	return out;
}

static void add(zip_t *z, const char *name, const void *d, size_t n)
{
	void *copy = malloc(n ? n : 1);
	memcpy(copy, d, n);
	zip_source_t *src = zip_source_buffer(z, copy, n, 1);
	zip_int64_t i = src ? zip_file_add(z, name, src, ZIP_FL_ENC_UTF_8 | ZIP_FL_OVERWRITE) : -1;
	if (i < 0)
		die("zip_file_add");
	zip_set_file_compression(z, (zip_uint64_t)i, ZIP_CM_DEFLATE, 9);
}

static void adds(zip_t *z, const char *name, const char *s)
{
	add(z, name, s, strlen(s));
}

static zip_t *open_book(const char *name)
{
	char p[1200];
	snprintf(p, sizeof p, "%s/%s", dir, name);
	remove(p);
	int err;
	zip_t *z = zip_open(p, ZIP_CREATE | ZIP_TRUNCATE, &err);
	if (!z)
		die("zip_open");
	adds(z, "mimetype", "application/epub+zip");
	return z;
}

static void close_book(zip_t *z)
{
	if (zip_close(z))
		die("zip_close");
}

static const char CONTAINER_OEBPS[] =
	"<?xml version=\"1.0\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
	"<rootfiles><rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/>"
	"</rootfiles></container>";
static const char CONTAINER_ROOT[] =
	"<?xml version=\"1.0\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
	"<rootfiles><rootfile full-path=\"content.opf\" media-type=\"application/oebps-package+xml\"/>"
	"</rootfiles></container>";
static const char PAGE[] =
	"<?xml version=\"1.0\"?><html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>One</title></head>"
	"<body><p>Once there was a lighthouse.</p></body></html>";

static void opf(zip_t *z, const char *path, const char *manifest_extra, const char *meta_extra)
{
	char b[4096];
	snprintf(b, sizeof b,
		 "<?xml version=\"1.0\"?>\n<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\">"
		 "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>A Made-up Book</dc:title>"
		 "<dc:creator>Test Author</dc:creator>%s</metadata><manifest>"
		 "<item id=\"c1\" href=\"chapter1.xhtml\" media-type=\"application/xhtml+xml\"/>%s</manifest>"
		 "<spine><itemref idref=\"c1\"/></spine></package>",
		 meta_extra, manifest_extra);
	adds(z, path, b);
}

static void books(void)
{
	size_t n;
	zip_t *z;

	/* EPUB 3, a PNG in a folder, a percent-encoded name with a space */
	unsigned char *png = png_bytes(600, 900, &n);
	z = open_book("good3.epub");
	adds(z, "META-INF/container.xml", CONTAINER_OEBPS);
	opf(z, "OEBPS/content.opf",
	    "<item id=\"cov\" href=\"images/cover%20art.png\" media-type=\"image/png\" properties=\"cover-image\"/>", "");
	adds(z, "OEBPS/chapter1.xhtml", PAGE);
	add(z, "OEBPS/images/cover art.png", png, n);
	close_book(z);
	free(png);

	/* EPUB 2, the cover named by a meta, a JPEG, the package at the top (namespaced elements) */
	unsigned char *jpg = jpeg_bytes(800, 1200, &n);
	z = open_book("good2.epub");
	adds(z, "META-INF/container.xml", CONTAINER_ROOT);
	opf(z, "content.opf", "<item id=\"cover-img\" href=\"cover.jpg\" media-type=\"image/jpeg\"/>",
	    "<meta name=\"cover\" content=\"cover-img\"/>");
	adds(z, "chapter1.xhtml", PAGE);
	add(z, "cover.jpg", jpg, n);
	close_book(z);
	free(jpg);

	z = open_book("nocover.epub");
	adds(z, "META-INF/container.xml", CONTAINER_OEBPS);
	opf(z, "OEBPS/content.opf", "", "");
	adds(z, "OEBPS/chapter1.xhtml", PAGE);
	close_book(z);

	z = open_book("xhtmlcover.epub");
	adds(z, "META-INF/container.xml", CONTAINER_OEBPS);
	opf(z, "OEBPS/content.opf", "", "<meta name=\"cover\" content=\"c1\"/>");
	adds(z, "OEBPS/chapter1.xhtml", PAGE);
	close_book(z);

	/* a cover path that leaves the book, and entries named to write outside it */
	png = png_bytes(100, 150, &n);
	z = open_book("traversal.epub");
	adds(z, "META-INF/container.xml", CONTAINER_OEBPS);
	opf(z, "OEBPS/content.opf",
	    "<item id=\"cov\" href=\"../../../../etc/cover.png\" media-type=\"image/png\" properties=\"cover-image\"/>", "");
	add(z, "../../etc/cover.png", png, n);
	add(z, "../evil.txt", "evil", 4);
	add(z, "/abs-evil.txt", "evil", 4);
	close_book(z);
	free(png);

	/* a cover that is 60 MiB of zeros inside, a few KB in the file */
	size_t big = 60u << 20;
	unsigned char *z0 = calloc(big, 1);
	memcpy(z0, "\x89PNG\r\n\x1a\n", 8);
	z = open_book("bomb.epub");
	adds(z, "META-INF/container.xml", CONTAINER_OEBPS);
	opf(z, "OEBPS/content.opf",
	    "<item id=\"cov\" href=\"cover.png\" media-type=\"image/png\" properties=\"cover-image\"/>", "");
	add(z, "OEBPS/cover.png", z0, big);
	close_book(z);
	free(z0);

	/* a PNG whose header says 60000 x 60000: only the signature and the header chunk */
	static const unsigned char HUGE[] = {
		0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 13, 'I', 'H', 'D', 'R',
		0, 0, 0xea, 0x60, 0, 0, 0xea, 0x60, 8, 2, 0, 0, 0, 0, 0, 0, 0, 0
	};
	z = open_book("hugepng.epub");
	adds(z, "META-INF/container.xml", CONTAINER_OEBPS);
	opf(z, "OEBPS/content.opf",
	    "<item id=\"cov\" href=\"cover.png\" media-type=\"image/png\" properties=\"cover-image\"/>", "");
	add(z, "OEBPS/cover.png", HUGE, sizeof HUGE);
	close_book(z);

	/* a package document of 5 MiB (the limit is 4) */
	size_t ob = 5u << 20;
	char *o = malloc(ob + 1);
	memset(o, ' ', ob);
	o[ob] = 0;
	z = open_book("bigopf.epub");
	adds(z, "META-INF/container.xml", CONTAINER_OEBPS);
	memcpy(o, "<package><manifest></manifest></package>", 40);
	adds(z, "OEBPS/content.opf", o);
	close_book(z);
	free(o);

	char p[1200];
	snprintf(p, sizeof p, "%s/badzip.epub", dir);
	FILE *f = fopen(p, "wb");
	for (int i = 0; f && i < 4096; i++)
		fputc((i * 7 + 3) & 255, f);
	if (f)
		fclose(f);

	snprintf(p, sizeof p, "%s/good.pdf", dir);
	cairo_surface_t *pdf = cairo_pdf_surface_create(p, 200, 300);
	cairo_t *cr = cairo_create(pdf);
	cairo_set_source_rgb(cr, 0.9, 0.9, 0.8);
	cairo_paint(cr);
	cairo_set_source_rgb(cr, 0.1, 0.2, 0.4);
	cairo_rectangle(cr, 20, 30, 160, 60);
	cairo_fill(cr);
	cairo_show_page(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(pdf);
}

int main(int argc, char **argv)
{
	if (argc != 2)
		die("usage: mkbooks DIR");
	snprintf(dir, sizeof dir, "%s", argv[1]);
	books();
	return 0;
}
