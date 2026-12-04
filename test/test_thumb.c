// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * The thumbnail runner (src/thumb.c): cache hits and misses, the convention's keys and failed
 * markers, the confinement (network, other files, writing, time, output size), and the shipped
 * thumbnailers on generated books, hostile ones included.
 */
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "../src/thumb.h"
#include "t.h"

static char top[1024], T[1200], CACHE[1300], BOOKS[1300], DATA[1300], BOOK[1400];
static struct thumb_cfg cfg;
static bool landlock;

static void sh(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void sh(const char *fmt, ...)
{
	char c[4096];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(c, sizeof c, fmt, ap);
	va_end(ap);
	if (system(c))
		fprintf(stderr, "test_thumb: failed: %s\n", c);
}

static char *slurp(const char *p, size_t *n)
{
	FILE *f = fopen(p, "rb");
	if (!f)
		return NULL;
	char *b = malloc(1 << 20);
	size_t got = fread(b, 1, 1 << 20, f);
	fclose(f);
	if (n)
		*n = got;
	b[got] = 0;
	return b;
}

/* a .thumbnailer for the fake program: its mode (and extra argument) in the Exec line */
static void install(const char *mode, const char *extra)
{
	char p[1600], d[1500];
	snprintf(d, sizeof d, "%s/thumbnailers", DATA);
	sh("rm -rf '%s' && mkdir -p '%s'", d, d);
	snprintf(p, sizeof p, "%s/fake.thumbnailer", d);
	FILE *f = fopen(p, "w");
	fprintf(f, "[Thumbnailer Entry]\nTryExec=%s/out/fake-thumbnailer\nExec=%s/out/fake-thumbnailer %s %%s %%i %%o %s\n"
		   "MimeType=application/x-test-book;\n", top, top, mode, extra);
	fclose(f);
}

static void fresh_book(const char *name)
{
	snprintf(BOOK, sizeof BOOK, "%s/%s", BOOKS, name);
	FILE *f = fopen(BOOK, "w");
	fputs("book contents, long enough to read\n", f);
	fclose(f);
	sh("rm -rf '%s' && mkdir -p '%s'", CACHE, CACHE);
}

static void touch_later(const char *p, int secs)
{
	struct stat st;
	stat(p, &st);
	struct timeval tv[2] = { { st.st_mtime + secs, 0 }, { st.st_mtime + secs, 0 } };
	utimes(p, tv);
}

static const char *md5_of(const char *book, char *out)
{
	char *uri = g_filename_to_uri(book, NULL, NULL);
	char *m = g_compute_checksum_for_string(G_CHECKSUM_MD5, uri, -1);
	snprintf(out, 33, "%s", m);
	g_free(m);
	g_free(uri);
	return out;
}

static int count_tmp(void)
{
	char d[1400];
	snprintf(d, sizeof d, "%s/thumbnails", CACHE);
	DIR *dp = opendir(d);
	int n = 0;
	struct dirent *e;
	while (dp && (e = readdir(dp)))
		if (e->d_name[0] == '.' && strlen(e->d_name) > 2)
			n++;
	if (dp)
		closedir(dp);
	return n;
}

static long long ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

static void failed_marker(const char *book, bool *exists, char *mtime)
{
	char md5[33], p[1500];
	md5_of(book, md5);
	snprintf(p, sizeof p, "%s/thumbnails/fail/%s/%s.png", CACHE, THUMB_FAIL_APP, md5);
	size_t n;
	char *d = slurp(p, &n);
	*exists = d != NULL;
	mtime[0] = 0;
	if (d)
		png_text_get((unsigned char *)d, n, "Thumb::MTime", mtime, 32);
	free(d);
}

static void cache_and_convention(void)
{
	fresh_book("one.bin");
	install("ok", "");
	char out[1200], md5[33];
	md5_of(BOOK, md5);
	CHECK(!thumb_find(BOOK, true, 0, &cfg, out, sizeof out));
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_OK);
	char want[1400];
	snprintf(want, sizeof want, "%s/thumbnails/large/%s.png", CACHE, md5);
	CHECK_STR(out, want);
	struct stat st, bs;
	CHECK_INT(stat(out, &st), 0);
	CHECK_INT(st.st_mode & 0777, 0600);
	char d[1500];
	snprintf(d, sizeof d, "%s/thumbnails/large", CACHE);
	CHECK_INT(stat(d, &st), 0);
	CHECK_INT(st.st_mode & 0777, 0700);
	size_t n;
	unsigned char *png = (unsigned char *)slurp(out, &n);
	unsigned w = 0, h = 0;
	CHECK(png && png_check(png, n, &w, &h));
	CHECK(w == 128 && h == 192); /* what the program drew for size 256 */
	char v[1200], *uri = g_filename_to_uri(BOOK, NULL, NULL);
	CHECK(png && png_text_get(png, n, "Thumb::URI", v, sizeof v) && !strcmp(v, uri));
	stat(BOOK, &bs);
	char mt[32];
	snprintf(mt, sizeof mt, "%lld", (long long)bs.st_mtime);
	CHECK(png && png_text_get(png, n, "Thumb::MTime", v, sizeof v) && !strcmp(v, mt));
	g_free(uri);
	free(png);
	CHECK_INT(count_tmp(), 0); /* the scratch folder is gone */
	/* found without running anything: the program is gone, the thumbnail stays */
	install("fail", "");
	char found[1200];
	CHECK(thumb_find(BOOK, true, (long long)bs.st_mtime, &cfg, found, sizeof found));
	CHECK_STR(found, out);
	/* a book that changed since: the thumbnail is out of date */
	CHECK(!thumb_find(BOOK, true, (long long)bs.st_mtime + 5, &cfg, found, sizeof found));
	/* ... and not comparable (the book isn't there): taken as it is */
	CHECK(thumb_find(BOOK, false, 0, &cfg, found, sizeof found));
	/* a made-again one carries the new date */
	install("ok", "");
	touch_later(BOOK, 100);
	stat(BOOK, &bs);
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_OK);
	png = (unsigned char *)slurp(out, &n);
	snprintf(mt, sizeof mt, "%lld", (long long)bs.st_mtime);
	CHECK(png && png_text_get(png, n, "Thumb::MTime", v, sizeof v) && !strcmp(v, mt));
	free(png);
	/* a thumbnail by another program without MTime is accepted */
	CHECK_INT(thumb_size_for(64, 96), 128);
	CHECK_INT(thumb_size_for(200, 190), 256);
	CHECK_INT(thumb_size_for(300, 100), 512);
	CHECK_INT(thumb_size_for(900, 100), 1024);
	CHECK_INT(thumb_size_for(5000, 100), 1024);
	snprintf(d, sizeof d, "%s/thumbnails/normal", CACHE);
	sh("mkdir -p '%s'", d);
	CHECK_INT(thumb_make(BOOK, 128, &cfg, out, sizeof out), THUMB_OK);
	snprintf(want, sizeof want, "%s/thumbnails/normal/%s.png", CACHE, md5);
	CHECK_STR(out, want);
	/* sizes that aren't the standard's */
	CHECK_INT(thumb_make(BOOK, 100, &cfg, out, sizeof out), THUMB_ERROR);
}

static void failed_markers(void)
{
	fresh_book("two.bin");
	install("fail", "");
	char out[1200], mt[32];
	bool ex;
	struct stat bs;
	stat(BOOK, &bs);
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_FAILED);
	failed_marker(BOOK, &ex, mt);
	CHECK(ex);
	char want[32];
	snprintf(want, sizeof want, "%lld", (long long)bs.st_mtime);
	CHECK_STR(mt, want);
	char fd[1500];
	snprintf(fd, sizeof fd, "%s/thumbnails/fail/%s", CACHE, THUMB_FAIL_APP);
	struct stat st;
	CHECK_INT(stat(fd, &st), 0);
	CHECK_INT(st.st_mode & 0777, 0700);
	CHECK_INT(count_tmp(), 0);
	/* the program would work now: it isn't asked again while the book is the same */
	install("ok", "");
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_KNOWN_FAILED);
	CHECK(!thumb_find(BOOK, true, (long long)bs.st_mtime, &cfg, out, sizeof out));
	/* the book changed: tried again */
	touch_later(BOOK, 50);
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_OK);

	/* no thumbnailer for the type: nothing recorded, and one installed later is used at once */
	fresh_book("three.bin");
	char empty[1500];
	snprintf(empty, sizeof empty, "%s/thumbnailers", DATA);
	sh("rm -rf '%s'", empty);
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_NONE);
	failed_marker(BOOK, &ex, mt);
	CHECK(!ex);
	install("ok", "");
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_OK);
	/* a program that isn't there (the TryExec check) and a type nobody handles */
	{
		char p[1500];
		snprintf(p, sizeof p, "%s/thumbnailers/fake.thumbnailer", DATA);
		FILE *f = fopen(p, "w");
		fprintf(f, "[Thumbnailer Entry]\nTryExec=/nonexistent/prog\nExec=/nonexistent/prog %%s %%i %%o\nMimeType=application/x-test-book;\n");
		fclose(f);
		fresh_book("four.bin");
		CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_NONE);
		struct thumb_cfg other = cfg;
		other.mime = "application/x-other";
		install("ok", "");
		CHECK_INT(thumb_make(BOOK, 256, &other, out, sizeof out), THUMB_NONE);
	}
	/* not a regular file, or no such file */
	CHECK_INT(thumb_make(BOOKS, 256, &cfg, out, sizeof out), THUMB_ERROR);
	char nf[1500];
	snprintf(nf, sizeof nf, "%s/missing.bin", BOOKS);
	CHECK_INT(thumb_make(nf, 256, &cfg, out, sizeof out), THUMB_ERROR);
	char ln[1500];
	snprintf(ln, sizeof ln, "%s/link.bin", BOOKS);
	unlink(ln);
	CHECK_INT(symlink(BOOK, ln), 0);
	CHECK_INT(thumb_make(ln, 256, &cfg, out, sizeof out), THUMB_ERROR); /* a link is not followed */
}

static void confinement(void)
{
	char out[1200], mt[32];
	bool ex;
	/* the time limit */
	fresh_book("hang.bin");
	install("hang", "");
	struct thumb_cfg c = cfg;
	c.timeout_ms = 400;
	long long t0 = ms();
	CHECK_INT(thumb_make(BOOK, 256, &c, out, sizeof out), THUMB_FAILED);
	CHECK(ms() - t0 < 3000);
	failed_marker(BOOK, &ex, mt);
	CHECK(ex);

	/* too much output: stopped at the file size limit, whatever it writes after */
	fresh_book("filesize.bin");
	install("filesize", "");
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_FAILED);

	/* garbage and an oversized picture are refused, not stored */
	fresh_book("garbage.bin");
	install("garbage", "");
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_FAILED);
	CHECK(!thumb_find(BOOK, false, 0, &cfg, out, sizeof out));
	fresh_book("toobig.bin");
	install("toobig", "");
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_FAILED);
	CHECK(!thumb_find(BOOK, false, 0, &cfg, out, sizeof out));

	/* the environment: nothing of the user's session */
	setenv("DISPLAY", ":0", 1);
	setenv("WAYLAND_DISPLAY", "wayland-0", 1);
	fresh_book("env.bin");
	install("env", "");
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_OK);
	unsetenv("DISPLAY");
	unsetenv("WAYLAND_DISPLAY");

	/* the network: a listener on this machine is never reached (the filter is on with or without Landlock) */
	int ls = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
	struct sockaddr_in a = { .sin_family = AF_INET };
	inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
	CHECK_INT(bind(ls, (struct sockaddr *)&a, sizeof a), 0);
	CHECK_INT(listen(ls, 4), 0);
	socklen_t al = sizeof a;
	getsockname(ls, (struct sockaddr *)&a, &al);
	char port[16];
	snprintf(port, sizeof port, "%d", ntohs(a.sin_port));
	fresh_book("net.bin");
	install("net", port);
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_FAILED);
	CHECK(accept(ls, NULL, NULL) < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
	close(ls);

	/* the book itself is readable (the control) */
	fresh_book("control.bin");
	install("readbook", "");
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_OK);

	if (!landlock) {
		printf("test_thumb: no Landlock here: the file confinement checks are skipped\n");
		return;
	}
	/* another file of the user's: not readable */
	char secret[1500];
	snprintf(secret, sizeof secret, "%s/secret.txt", T);
	FILE *f = fopen(secret, "w");
	fputs("secret", f);
	fclose(f);
	fresh_book("other.bin");
	install("readother", secret);
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_FAILED);
	/* the book's own folder neighbours too */
	char sib[1500];
	snprintf(sib, sizeof sib, "%s/sibling.bin", BOOKS);
	f = fopen(sib, "w");
	fputs("x", f);
	fclose(f);
	fresh_book("other2.bin");
	install("readother", sib);
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_FAILED);

	/* writing outside the scratch folder: not possible, nothing is made */
	char wr[1500];
	snprintf(wr, sizeof wr, "%s/written.txt", T);
	unlink(wr);
	fresh_book("write.bin");
	install("writeother", wr);
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_FAILED);
	CHECK(access(wr, F_OK) != 0);
	snprintf(wr, sizeof wr, "%s/books/injected.txt", T);
	fresh_book("write2.bin");
	install("writeother", wr);
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_FAILED);
	CHECK(access(wr, F_OK) != 0);
	/* nor a folder, even in the cache */
	snprintf(wr, sizeof wr, "%s/thumbnails/evil-dir", CACHE);
	fresh_book("mkdir.bin");
	install("mkdir", wr);
	CHECK_INT(thumb_make(BOOK, 256, &cfg, out, sizeof out), THUMB_FAILED);
	CHECK(access(wr, F_OK) != 0);
	CHECK_INT(count_tmp(), 0);
}

/* the shipped thumbnailers, through the runner and the real .thumbnailer files */
static void install_real(void)
{
	char d[1500], p[1700];
	snprintf(d, sizeof d, "%s/thumbnailers", DATA);
	sh("rm -rf '%s' && mkdir -p '%s'", d, d);
	static const char *const names[] = { "glassine-epub", "glassine-pdf" };
	for (int i = 0; i < 2; i++) {
		snprintf(p, sizeof p, "%s/thumbnailers/%s.thumbnailer", top, names[i]);
		char *src = slurp(p, NULL);
		GString *s = g_string_new(src);
		free(src);
		/* the installed programs are on PATH; here they are the freshly built ones */
		char tool[1500];
		snprintf(tool, sizeof tool, "%s/%s/%s-thumbnailer", top, i ? "thumbnailers" : "out", names[i]);
		char from[128];
		snprintf(from, sizeof from, "%s-thumbnailer", names[i]);
		g_string_replace(s, from, tool, 0);
		snprintf(p, sizeof p, "%s/%s.thumbnailer", d, names[i]);
		FILE *f = fopen(p, "w");
		fputs(s->str, f);
		fclose(f);
		g_string_free(s, TRUE);
	}
}

static unsigned find_png(const char *book, unsigned *h, enum thumb_status want, const char *what)
{
	char out[1200];
	enum thumb_status st = thumb_make(book, 256, &cfg, out, sizeof out);
	if (st != want)
		fprintf(stderr, "test_thumb: %s: status %d, want %d\n", what, st, want);
	CHECK_INT(st, want);
	if (st != THUMB_OK)
		return 0;
	size_t n;
	unsigned char *png = (unsigned char *)slurp(out, &n);
	unsigned w = 0;
	CHECK(png && png_check(png, n, &w, h));
	free(png);
	return w;
}

static void shipped(void)
{
	char b[1500], book[1600];
	snprintf(b, sizeof b, "%s/shipped", T);
	sh("rm -rf '%s' && mkdir -p '%s' && '%s/out/mkbooks' '%s'", b, b, top, b);
	install_real();
	cfg.mime = NULL; /* from the file names, as in use */
	gboolean unc;
	char *mt = g_content_type_guess("x.epub", NULL, 0, &unc);
	bool have_mime = mt && !strcmp(mt, "application/epub+zip");
	g_free(mt);
	if (!have_mime) {
		printf("test_thumb: no shared-mime-info here: the shipped thumbnailers aren't run\n");
		return;
	}
	unsigned w, h;
#define BOOK_AT(n) (snprintf(book, sizeof book, "%s/%s", b, n), sh("rm -rf '%s'", CACHE), book)
	/* a PNG cover (EPUB 3), 600 x 900 into 256: 171 x 256 */
	w = find_png(BOOK_AT("good3.epub"), &h, THUMB_OK, "good3");
	CHECK(w >= 170 && w <= 171 && h == 256);
	/* a JPEG cover (EPUB 2), 800 x 1200: 171 x 256 */
	w = find_png(BOOK_AT("good2.epub"), &h, THUMB_OK, "good2");
	CHECK(w >= 170 && w <= 171 && h == 256);
	/* nothing to show: the failure is recorded, and these are all quiet */
	static const char *const bad[] = { "nocover.epub", "xhtmlcover.epub", "traversal.epub", "bomb.epub",
					   "hugepng.epub", "bigopf.epub", "badzip.epub" };
	for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
		find_png(BOOK_AT(bad[i]), &h, THUMB_FAILED, bad[i]);
		bool ex;
		char m[32];
		failed_marker(book, &ex, m);
		CHECK(ex);
	}
	/* the hostile book's names wrote nothing outside */
	char evil[1700];
	snprintf(evil, sizeof evil, "%s/evil.txt", T);
	CHECK(access(evil, F_OK) != 0);
	snprintf(evil, sizeof evil, "%s/abs-evil.txt", b);
	CHECK(access(evil, F_OK) != 0);
	CHECK(access("/abs-evil.txt", F_OK) != 0);
	/* the books were not changed */
	CHECK_INT(count_tmp(), 0);

	if (system("pdftoppm -v >/dev/null 2>&1") == 0) {
		w = find_png(BOOK_AT("good.pdf"), &h, THUMB_OK, "good.pdf");
		CHECK(w >= 170 && w <= 171 && h == 256); /* 200 x 300 */
	} else {
		printf("test_thumb: no pdftoppm here: the PDF thumbnailer isn't run\n");
	}
	/* no thumbnailer at all: no cover and nothing recorded */
	char d[1500];
	snprintf(d, sizeof d, "%s/thumbnailers", DATA);
	sh("rm -rf '%s'", d);
	find_png(BOOK_AT("good3.epub"), &h, THUMB_NONE, "none");
}

int main(void)
{
	if (!getcwd(top, sizeof top))
		return 1;
	snprintf(T, sizeof T, "%s/out/thumb-test", top);
	snprintf(CACHE, sizeof CACHE, "%s/cache", T);
	snprintf(BOOKS, sizeof BOOKS, "%s/books", T);
	snprintf(DATA, sizeof DATA, "%s/data", T);
	sh("rm -rf '%s' && mkdir -p '%s' '%s' '%s'", T, CACHE, BOOKS, DATA);
	setenv("HOME", T, 1);
	landlock = thumb_confinement_available();
	cfg.cache_home = CACHE;
	cfg.data_dirs = DATA;
	cfg.mime = "application/x-test-book";
	cfg.test_no_landlock = true; /* where there is none: seccomp and the limits still apply */
	cache_and_convention();
	failed_markers();
	confinement();
	shipped();
	return t_done("thumb");
}
