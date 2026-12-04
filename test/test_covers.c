// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Book covers on the screen (spec 001 FR-027): the Continue reading widget's cover slot, filled by the
 * system's thumbnailer for the book's type (the EPUB one shipped with Home, run confined), with one
 * partial refresh of that slot; no run for a book outside the widget's reads; a failed book recorded
 * and not tried again. Uses test_home.c's harness and fixtures.
 */
#define main test_home_main
#include "test_home.c"
#undef main

#include <sys/time.h>

#include "../src/thumb.h"

static char COVERS[1400];

static void md5_path(const char *book, const char *sub, char *out, size_t n)
{
	char *uri = g_filename_to_uri(book, NULL, NULL);
	char *m = g_compute_checksum_for_string(G_CHECKSUM_MD5, uri, -1);
	snprintf(out, n, "%s/.cache/thumbnails/%s/%s.png", HM, sub, m);
	g_free(m);
	g_free(uri);
}

/* the EPUB thumbnailer as the package installs it, but the program is the one just built */
/* mode 1: the shipped EPUB thumbnailer; 0: one that always fails; 2: one that always makes a cover */
static void install_thumbnailer(int mode)
{
	sh("rm -rf '%s/.local/share/thumbnailers' && mkdir -p '%s/.local/share/thumbnailers'", HM, HM);
	char p[2048];
	snprintf(p, sizeof p, "%s/.local/share/thumbnailers/glassine-epub.thumbnailer", HM);
	FILE *f = fopen(p, "w");
	fprintf(f, "[Thumbnailer Entry]\nTryExec=%s/out/glassine-epub-thumbnailer\nExec=%s/out/%s %%s %%i %%o\n"
		   "MimeType=application/epub+zip;\n",
		top, top, mode == 1 ? "glassine-epub-thumbnailer" : mode == 2 ? "fake-thumbnailer ok" : "fake-thumbnailer fail");
	fclose(f);
}

static void history(const char *book)
{
	char p[2048], t[4096];
	snprintf(p, sizeof p, "%s/.config/koreader/history.lua", HM);
	snprintf(t, sizeof t, "return {\n  [1] = { [\"file\"] = \"%s\", [\"time\"] = 1793988660 },\n}\n", book);
	put(p, t);
}

static void book_from(const char *src, const char *dst)
{
	sh("mkdir -p \"$(dirname \"%s\")\" && cp \"%s/%s\" \"%s\"", dst, COVERS, src, dst);
}

static void begin(struct home *h, struct zygote *z)
{
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	reset();
	/* only the Continue reading widget: its slot is the only thing that can change */
	char cp[2048];
	snprintf(cp, sizeof cp, "%s/home.conf", T);
	put(cp, "version = 1\nfavourites = [\"koreader\"]\n[[widget]]\nuuid = \"00000000-0000-4000-8000-000000000001\"\n"
		"widget = \"builtin/reading\"\nsize = \"wide\"\n");
	struct home_io io = { .commit = on_commit };
	home_init(h, z, &io);
	ui_draw_init();
	home_resize(h, 702, 884, 1);
	home_appear(h);
}

static void cover_made(struct zygote *z)
{
	char book[2048], thumb[2048], t[4096];
	snprintf(book, sizeof book, "%s/Books/The Lighthouse Keeper's Almanac.epub", HM);
	sh("rm -rf '%s/.cache/thumbnails'", HM);
	book_from("good3.epub", book);
	history(book);
	install_thumbnailer(1);
	struct home h;
	begin(&h, z);

	/* laid out at once, a dashed frame until the picture is ready */
	loop(&h, false, 0, -1, NULL);
	home_paint(&h, true);
	CHECK(h.cards[C_READING].img[0].queued && !h.cards[C_READING].img[0].surf);
	/* the thumbnailer runs in the background; the slot fills in, and only the slot is painted */
	int before = h.commits;
	last_n = 0;
	loop(&h, true, 0, -1, NULL);
	home_paint(&h, true);
	CHECK(h.cards[C_READING].img[0].surf != NULL);
	CHECK(h.commits > before);
	damage_names(&h, t, sizeof t);
	CHECK_INT(h.commits - before, 1);
	CHECK(!strcmp(t, "slot0") || !strcmp(t, "card0 slot0")); /* the card's own slot, nothing of other cards or the page */
	/* the cover is in the shared cache with the convention's keys */
	md5_path(book, "normal", thumb, sizeof thumb); /* the slot is 64 x 96: the 128 px size */
	size_t n;
	char *png = NULL;
	{
		FILE *f = fopen(thumb, "rb");
		CHECK(f != NULL);
		if (f) {
			png = malloc(1 << 20);
			n = fread(png, 1, 1 << 20, f);
			fclose(f);
			char v[1200];
			CHECK(png_text_get((unsigned char *)png, n, "Thumb::MTime", v, sizeof v));
			char *uri = g_filename_to_uri(book, NULL, NULL);
			CHECK(png_text_get((unsigned char *)png, n, "Thumb::URI", v, sizeof v) && !strcmp(v, uri));
			g_free(uri);
		}
		free(png);
	}
	home_free(&h);

	/* and the next start finds it there: nothing is run (the program is gone) */
	install_thumbnailer(0);
	sh("rm -rf '%s/.cache/glassine-home'", HM);
	begin(&h, z);
	settle(&h);
	CHECK(h.cards[C_READING].img[0].surf != NULL);
	home_free(&h);
}

static void outside_reads(struct zygote *z)
{
	char book[2048], thumb[2048], fail[2048];
	snprintf(book, sizeof book, "%s/Elsewhere/lost.epub", HM);
	sh("rm -rf '%s/.cache/thumbnails'", HM);
	book_from("good3.epub", book);
	history(book);
	install_thumbnailer(1);
	struct home h;
	begin(&h, z);
	settle(&h);
	CHECK(h.cards[C_READING].img[0].surf == NULL && h.cards[C_READING].img[0].failed);
	md5_path(book, "normal", thumb, sizeof thumb);
	md5_path(book, "fail/" THUMB_FAIL_APP, fail, sizeof fail);
	CHECK(access(thumb, F_OK) != 0);
	CHECK(access(fail, F_OK) != 0);
	home_free(&h);
}

static void failed_book(struct zygote *z)
{
	char book[2048], fail[2048];
	snprintf(book, sizeof book, "%s/Books/Broken.epub", HM);
	sh("rm -rf '%s/.cache/thumbnails'", HM);
	book_from("badzip.epub", book);
	history(book);
	install_thumbnailer(1);
	struct home h;
	begin(&h, z);
	settle(&h);
	CHECK(h.cards[C_READING].img[0].surf == NULL && h.cards[C_READING].img[0].failed);
	md5_path(book, "fail/" THUMB_FAIL_APP, fail, sizeof fail);
	CHECK(access(fail, F_OK) == 0); /* recorded where the convention puts it */
	home_free(&h);

	/* the next appearance doesn't try again, though a thumbnailer that would make a cover is there now */
	install_thumbnailer(2);
	sh("rm -rf '%s/.cache/glassine-home'", HM);
	begin(&h, z);
	settle(&h);
	CHECK(h.cards[C_READING].img[0].surf == NULL && h.cards[C_READING].img[0].failed);
	home_free(&h);

	/* the book replaced by a good one: made now */
	book_from("good3.epub", book);
	struct timeval tv[2] = { { time(NULL) + 3600, 0 }, { time(NULL) + 3600, 0 } };
	utimes(book, tv);
	sh("rm -rf '%s/.cache/glassine-home'", HM);
	begin(&h, z);
	settle(&h);
	CHECK(h.cards[C_READING].img[0].surf != NULL);
	home_free(&h);
}

int main(void)
{
	if (!thumb_confinement_available()) { /* Home makes no cover without it, so there is nothing to show */
		printf("test_covers: no Landlock on this kernel: skipped\n");
		return 0;
	}
	setup();
	struct zygote z;
	if (!zygote_start(&z)) {
		perror("zygote");
		return 1;
	}
	snprintf(COVERS, sizeof COVERS, "%s/out/covers", top);
	sh("rm -rf '%s' && mkdir -p '%s' && '%s/out/mkbooks' '%s'", COVERS, COVERS, top, COVERS);
	cover_made(&z);
	outside_reads(&z);
	failed_book(&z);
	zygote_stop(&z);
	return t_done("covers");
}
