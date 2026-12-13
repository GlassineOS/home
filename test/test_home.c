// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * The Home screen, offscreen: every home.* board of the design in the three voices,
 * portrait and landscape, as PNGs in out/renders/; taps and keys against fake launch and
 * hide commands (test/screen/launch.sh logs them); and what gets committed when a widget
 * runs again: nothing when its output is the same, one rectangle (its card) when it changed.
 *
 * Fixtures (test/screen/): desktop files (a Flatpak twin of KOReader among them), widgets
 * from apps and of the user's own, their data in a home directory, and Continue
 * reading's KOReader data from test/fixtures/reading. Pictures are drawn here.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>

#include "../src/home.h"
#include "fixtures/home2-layout.h"
#include "t.h"

static char top[1024], T[1100], HM[1200], LOG[1200];

/* ---- fixtures ------------------------------------------------------------------- */

static void sh(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void sh(const char *fmt, ...)
{
	char cmd[4096];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(cmd, sizeof cmd, fmt, ap);
	va_end(ap);
	if (system(cmd) != 0) {
		fprintf(stderr, "test_home: failed: %s\n", cmd);
		exit(1);
	}
}

static void put(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");
	if (!f || fputs(text, f) < 0 || fclose(f)) {
		fprintf(stderr, "test_home: can't write %s\n", path);
		exit(1);
	}
}

/* a picture to load: a moon, a meadow, a book cover */
static void picture(const char *path, int w, int h, int kind)
{
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	cairo_t *cr = cairo_create(s);
	if (kind == 0) { /* moon: a lit disc on black, 42 % */
		cairo_set_source_rgb(cr, 0.05, 0.05, 0.08);
		cairo_paint(cr);
		cairo_arc(cr, w / 2.0, h / 2.0, w * 0.42, 0, 2 * G_PI);
		cairo_set_source_rgb(cr, 0.9, 0.9, 0.85);
		cairo_fill(cr);
		cairo_arc(cr, w * 0.62, h / 2.0, w * 0.40, 0, 2 * G_PI);
		cairo_set_source_rgb(cr, 0.05, 0.05, 0.08);
		cairo_fill(cr);
	} else if (kind == 1) { /* meadow: sky gradient, river, grass */
		cairo_pattern_t *p = cairo_pattern_create_linear(0, 0, 0, h);
		cairo_pattern_add_color_stop_rgb(p, 0, 0.55, 0.7, 0.9);
		cairo_pattern_add_color_stop_rgb(p, 0.55, 0.92, 0.94, 0.96);
		cairo_pattern_add_color_stop_rgb(p, 0.56, 0.35, 0.55, 0.25);
		cairo_pattern_add_color_stop_rgb(p, 1, 0.15, 0.3, 0.1);
		cairo_set_source(cr, p);
		cairo_paint(cr);
		cairo_pattern_destroy(p);
		cairo_move_to(cr, 0, h * 0.75);
		cairo_curve_to(cr, w * 0.3, h * 0.6, w * 0.6, h * 0.95, w, h * 0.7);
		cairo_set_line_width(cr, h * 0.06);
		cairo_set_source_rgb(cr, 0.7, 0.8, 0.9);
		cairo_stroke(cr);
	} else { /* cover: a dark cover with a light band and a lighthouse */
		cairo_set_source_rgb(cr, 0.12, 0.2, 0.3);
		cairo_paint(cr);
		cairo_rectangle(cr, 0, h * 0.1, w, h * 0.2);
		cairo_set_source_rgb(cr, 0.95, 0.9, 0.8);
		cairo_fill(cr);
		cairo_rectangle(cr, w * 0.45, h * 0.45, w * 0.1, h * 0.45);
		cairo_fill(cr);
		cairo_move_to(cr, w * 0.4, h * 0.45);
		cairo_line_to(cr, w * 0.5, h * 0.36);
		cairo_line_to(cr, w * 0.6, h * 0.45);
		cairo_fill(cr);
	}
	cairo_destroy(cr);
	cairo_surface_write_to_png(s, path);
	cairo_surface_destroy(s);
}

static const char CONF[] =
	"version = 1\n"
	"favourites = [\"koreader\", \"firefox-esr\", \"org.gnome.TextEditor\", \"foot\", \"org.gnome.Calendar\",\n"
	"  \"org.gnome.Nautilus\", \"org.glassine.Settings\", \"org.gnome.Software\"]\n"
	"[[widget]]\nuuid = \"00000000-0000-4000-8000-000000000001\"\nwidget = \"builtin/reading\"\nsize = \"wide\"\n"
	"[[widget]]\nuuid = \"00000000-0000-4000-8000-000000000002\"\nwidget = \"system/notes-recent\"\nsize = \"half\"\n"
	"[[widget]]\nuuid = \"00000000-0000-4000-8000-000000000003\"\nwidget = \"system/calendar-next\"\nsize = \"half\"\n"
	"[[widget]]\nuuid = \"00000000-0000-4000-8000-000000000004\"\nwidget = \"home/favourites\"\nsize = 2\n"
	"[[widget]]\nuuid = \"00000000-0000-4000-8000-000000000005\"\nwidget = \"system/package-updates\"\nsize = \"half\"\n"
	"[[widget]]\nuuid = \"00000000-0000-4000-8000-000000000006\"\nwidget = \"user/sky\"\nsize = \"half\"\n"
	"[[widget]]\nuuid = \"00000000-0000-4000-8000-000000000007\"\nwidget = \"home/all-apps\"\nsize = 3\n"
	"[[widget]]\nuuid = \"00000000-0000-4000-8000-000000000008\"\nwidget = \"home/app-category\"\nsize = 2\n"
	"props = { category = \"Games\" }\n"
	"[[widget]]\nuuid = \"00000000-0000-4000-8000-000000000009\"\nwidget = \"system/photo-frame\"\nsize = \"wide\"\n";

/* card indexes in CONF */
enum { C_READING, C_NOTES, C_CAL, C_FAVS, C_UPDATES, C_SKY, C_ALL, C_CAT, C_PHOTO };

static void setup(void)
{
	if (!getcwd(top, sizeof top))
		exit(1);
	snprintf(T, sizeof T, "%s/out/home-test", top);
	snprintf(HM, sizeof HM, "%s/home", T);
	snprintf(LOG, sizeof LOG, "%s/commands.log", T);
	sh("rm -rf '%s' && mkdir -p '%s' '%s/out/renders' && cp -R test/screen/home '%s' && cp -R test/fixtures/reading/home/. '%s'",
	   T, T, top, HM, HM);
	sh("find '%s' -name '*.lua' -exec sed -i 's|@HOME@|%s|g' {} +", HM, HM);
	/* the book was read two hours before the test's now */
	sh("sed -i 's|1699990000|1793988660|' '%s/.config/koreader/history.lua'", HM);
	sh("mkdir -p '%s/Pictures/Frame' '%s/.cache/sky' '%s/.cache/thumbnails/large' '%s/power/BAT0' '%s/.config'",
	   HM, HM, HM, T, HM);

	char p[2048];
	snprintf(p, sizeof p, "%s/.cache/sky/moon.png", HM);
	picture(p, 112, 112, 0);
	snprintf(p, sizeof p, "%s/Pictures/Frame/elbe.png", HM);
	picture(p, 480, 300, 1);
	/* KOReader's book has a freedesktop thumbnail, as a file manager would make it */
	snprintf(p, sizeof p, "%s/Books/The Lighthouse Keeper's Almanac.epub", HM);
	gchar *uri = g_filename_to_uri(p, NULL, NULL);
	gchar *md5 = g_compute_checksum_for_string(G_CHECKSUM_MD5, uri, -1);
	snprintf(p, sizeof p, "%s/.cache/thumbnails/large/%s.png", HM, md5);
	picture(p, 170, 256, 2);
	g_free(uri);
	g_free(md5);

	snprintf(p, sizeof p, "%s/power/BAT0/type", T);
	put(p, "Battery\n");
	snprintf(p, sizeof p, "%s/power/BAT0/capacity", T);
	put(p, "69\n");
	snprintf(p, sizeof p, "%s/eink.conf", T);
	put(p, "@dither=off\n");

	char v[4096];
	setenv("HOME", HM, 1);
	setenv("TZ", "UTC", 1);
	tzset();
	snprintf(v, sizeof v, "%s/.config", HM);
	setenv("XDG_CONFIG_HOME", v, 1);
	snprintf(v, sizeof v, "%s/.cache", HM);
	setenv("XDG_CACHE_HOME", v, 1);
	snprintf(v, sizeof v, "%s/.local/state", HM);
	setenv("XDG_STATE_HOME", v, 1);
	snprintf(v, sizeof v, "%s/.local/share", HM);
	setenv("XDG_DATA_HOME", v, 1);
	snprintf(v, sizeof v, "%s/test/screen/share/applications:%s/test/screen/flatpak/exports/share/applications", top, top);
	setenv("GLASSINE_HOME_APPS", v, 1);
	snprintf(v, sizeof v, "%s/widgets", top);
	setenv("GLASSINE_HOME_WIDGETS", v, 1);
	snprintf(v, sizeof v, "%s/test/screen/system-widgets", top);
	setenv("GLASSINE_HOME_SYSTEM_WIDGETS", v, 1);
	snprintf(v, sizeof v, "%s/test/screen/user-widgets", top);
	setenv("GLASSINE_HOME_USER_WIDGETS", v, 1);
	snprintf(v, sizeof v, "%s/out/modules", top);
	setenv("GLASSINE_HOME_MODULES", v, 1);
	gh_module_trusted_uid = geteuid(); /* the test's own build, not root's */
	snprintf(v, sizeof v, "%s/home.conf", T);
	setenv("GLASSINE_HOME_CONF", v, 1);
	snprintf(v, sizeof v, "%s/eink.conf", T);
	setenv("GLASSINE_HOME_EINK_CONF", v, 1);
	snprintf(v, sizeof v, "%s/power", T);
	setenv("GLASSINE_HOME_POWER", v, 1);
	setenv("GLASSINE_HOME_NOW", "1793995860", 1); /* Friday 6 November 2026, 20:11 UTC */
	snprintf(v, sizeof v, "sh %s/test/screen/launch.sh launch", top);
	setenv("GLASSINE_HOME_LAUNCH", v, 1);
	snprintf(v, sizeof v, "sh %s/test/screen/launch.sh hide", top);
	setenv("GLASSINE_HOME_HIDE", v, 1);
	setenv("GLASSINE_HOME_TEST_LOG", LOG, 1);
}

/* a fresh layout file and no cached images: each Home starts from the same state */
static void reset(void)
{
	char p[2048];
	snprintf(p, sizeof p, "%s/home.conf", T);
	put(p, CONF);
	sh("rm -rf '%s/.cache/glassine-home' '%s/.local/state/glassine-home' '%s'", HM, HM, LOG);
}

/* ---- driving Home ----------------------------------------------------------------- */

static struct rect last_dmg[MAX_DAMAGE];
static int last_n;

static void on_commit(void *ud, const struct rect *r, int n)
{
	last_n = n;
	memcpy(last_dmg, r, (size_t)n * sizeof *r);
}

static long long ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

static bool busy(const struct home *h, bool images)
{
	if (h->run)
		return true;
	for (size_t i = 0; i < h->ncards; i++) {
		const struct card *c = &h->cards[i];
		if (c->want_run || c->want_edit || c->db.pending)
			return true;
		for (int k = 0; images && k < DESC_MAX_IMAGES; k++)
			if (c->img[k].queued && !c->img[k].surf && !c->img[k].failed)
				return true;
	}
	return false;
}

/*
 * Runs the event loop: until nothing is left to do (for_ms 0), or for for_ms. Without
 * images, finished pictures stay in the queue (the images-pending board). watch_card:
 * set *ran when that card's widget ran.
 */
static void loop(struct home *h, bool images, int for_ms, int watch_card, bool *ran)
{
	long long end = ms() + (for_ms ? for_ms : 10000);
	while (ms() < end) {
		int wait = home_tick(h);
		if (ran && h->run && h->run_card == watch_card)
			*ran = true;
		if (!for_ms && !busy(h, images))
			break;
		int fds[8], n = home_fds(h, fds, 8);
		struct pollfd pf[8];
		int np = 0;
		for (int i = 0; i < n; i++)
			if (images || fds[i] != imgq_fd(h->iq))
				pf[np++] = (struct pollfd){ .fd = fds[i], .events = POLLIN };
		if (wait > 20)
			wait = 20;
		if (poll(pf, (nfds_t)np, wait) > 0)
			for (int i = 0; i < np; i++)
				if (pf[i].revents)
					home_ready(h, pf[i].fd);
	}
}

/* an app tile is a module's area that answers a hold; the app it opens is what a tap on it answers */
#define A_APP A_MODULE
static const char *hit_app(const struct home *h, int i)
{
	const struct hit *t = &h->hits[i];
	if (t->act != A_MODULE || !t->hold || t->a < 0 || (size_t)t->a >= h->ncards)
		return NULL;
	struct ghm_action a = card_module_act(&((struct home *)h)->cards[t->a], false, &t->r);
	return a.kind == GHM_OPEN_APP ? a.app : NULL;
}

static int find_hit(const struct home *h, enum act act, int a, const char *id)
{
	for (int i = 0; i < h->nhits; i++) {
		if (h->hits[i].act != act || (a >= 0 && h->hits[i].a != a))
			continue;
		if (!id || (act == A_MODULE ? hit_app(h, i) && !strcmp(hit_app(h, i), id) : !strcmp(h->hits[i].id, id)))
			return i;
	}
	return -1;
}

/* a point of hit i that no later hit covers (a page swap button sits on a peek's edge) */
static bool hit_point(const struct home *h, int i, double *px, double *py)
{
	const struct rect *r = &h->hits[i].r;
	for (int sy = 1; sy < 8; sy++)
		for (int sx = 1; sx < 8; sx++) {
			double x = r->x + r->w * sx / 8, y = r->y + r->h * sy / 8;
			int top = -1;
			for (int k = h->nhits - 1; k >= 0 && top < 0; k--) {
				const struct rect *q = &h->hits[k].r;
				if (x >= q->x && x < q->x + q->w && y >= q->y && y < q->y + q->h)
					top = k;
			}
			if (top == i) {
				*px = x;
				*py = y;
				return true;
			}
		}
	return false;
}

static bool tap_index(struct home *h, int i)
{
	double x, y;
	if (!hit_point(h, i, &x, &y)) {
		fprintf(stderr, "test_home: hit %d is covered\n", i);
		return false;
	}
	home_press(h, x, y);
	home_release(h, x, y);
	home_tick(h);
	return true;
}

static bool tap(struct home *h, enum act act, int a, const char *id)
{
	int i = find_hit(h, act, a, id);
	if (i < 0) {
		fprintf(stderr, "test_home: no hit for act %d (%d, %s)\n", act, a, id ? id : "-");
		return false;
	}
	return tap_index(h, i);
}

static bool hold(struct home *h, enum act act, int a, const char *id)
{
	int i = find_hit(h, act, a, id);
	if (i < 0)
		return false;
	double x = h->hits[i].r.x + h->hits[i].r.w / 2, y = h->hits[i].r.y + h->hits[i].r.h / 2;
	home_press(h, x, y);
	loop(h, true, HOLD_MS + 100, -1, NULL);
	home_release(h, x, y);
	home_tick(h);
	return h->sheet == SHEET_MENU;
}

/* paints and writes the board; every board but home.images waits for its pictures */
static void save(struct home *h, const char *voice, const char *orient, const char *state)
{
	home_paint(h, true);
	if (strcmp(state, "images")) {
		loop(h, true, 0, -1, NULL);
		home_paint(h, true);
	}
	char p[2048];
	snprintf(p, sizeof p, "%s/out/renders/home.%s-%s-%s.png", top, state, voice, orient);
	CHECK(cairo_surface_write_to_png(h->cur, p) == CAIRO_STATUS_SUCCESS);
}

/* the log's lines, waiting for want of them (the commands run detached) */
static int log_lines(char lines[][512], int want)
{
	int n = 0;
	for (long long end = ms() + 3000; ms() < end; usleep(20000)) {
		FILE *f = fopen(LOG, "r");
		n = 0;
		if (f) {
			while (n < 16 && fgets(lines[n], 512, f))
				lines[n][strcspn(lines[n], "\n")] = 0, n++;
			fclose(f);
		}
		if (n >= want)
			break;
	}
	return n;
}

static bool card_on_page(struct home *h, int card)
{
	for (int i = 0; i < h->nregions; i++)
		if (h->regions[i].kind == R_CARD && h->regions[i].card == card)
			return true;
	return false;
}

static void show_page(struct home *h, int page);

static void turn_to(struct home *h, int card)
{
	for (int p = 0; p < 6 && !card_on_page(h, card); p++)
		show_page(h, p);
}


/* ---- Arrange and the layout file ------------------------------------------------ */

static void conf_path(char *p, size_t n)
{
	snprintf(p, n, "%s/home.conf", T);
}

/* a page's tree as text: rows (a b), columns [a b], items by widget id; "*N" is a weight, "+" grows */
static void fmt_tree(const struct home_conf *c, const struct lnode *n, char *out, size_t len, size_t *l)
{
	if (n->kind == LN_ITEM) {
		int i = conf_find(c, n->uuid);
		const char *w = i >= 0 ? c->w[i].widget : "?";
		*l += (size_t)snprintf(out + *l, len - *l, "%s", strchr(w, '/') + 1);
	} else {
		*l += (size_t)snprintf(out + *l, len - *l, "%c", n->kind == LN_ROW ? '(' : '[');
		for (int k = 0; k < n->nc; k++) {
			if (k)
				*l += (size_t)snprintf(out + *l, len - *l, " ");
			fmt_tree(c, n->c[k], out, len, l);
		}
		*l += (size_t)snprintf(out + *l, len - *l, "%c", n->kind == LN_ROW ? ')' : ']');
	}
	if (n->weight > 1)
		*l += (size_t)snprintf(out + *l, len - *l, "*%d", n->weight);
	if (n->grow)
		*l += (size_t)snprintf(out + *l, len - *l, "+");
}

/* the layout file as pages of trees, "[a (b c)] | [d]", and its uuids in widget order */
static void file_layout(char *out, size_t n, char uuids[][37], size_t *nu)
{
	struct home_conf c;
	char err[256], p[2048];
	conf_path(p, sizeof p);
	out[0] = 0;
	if (!conf_load(p, &c, err, sizeof err)) {
		snprintf(out, n, "unreadable: %s", err);
		return;
	}
	size_t l = 0;
	for (size_t k = 0; k < c.npages; k++) {
		if (k)
			l += (size_t)snprintf(out + l, n - l, " | ");
		fmt_tree(&c, c.pages[k], out, n, &l);
	}
	for (size_t i = 0; i < c.n && uuids && i < 32; i++)
		memcpy(uuids[i], c.w[i].uuid, 37);
	if (nu)
		*nu = c.n;
	conf_free(&c);
}

/* "00…0N" for CONF's widgets, "new" for one Home made */
static void uuid_tags(char *out, size_t n)
{
	char u[32][37], lay[2048];
	size_t nu = 0, l = 0;
	file_layout(lay, sizeof lay, u, &nu);
	out[0] = 0;
	for (size_t i = 0; i < nu && i < 32; i++) {
		bool fixed = !strncmp(u[i], "00000000-0000-4000-8000-00000000000", 35);
		if (fixed)
			l += (size_t)snprintf(out + l, n - l, "%s%c", i ? " " : "", u[i][35]);
		else
			l += (size_t)snprintf(out + l, n - l, "%snew", i ? " " : "");
	}
}

/*
 * The last commit's rectangles, each named by the region it is: the smallest region
 * whose rectangle it covers, grown by at most a tile of changed pixels beyond it
 * ("card3", "page", "header", "sheet"); "all" for the whole canvas.
 */
static void damage_names(const struct home *h, char *out, size_t n)
{
	char names[MAX_DAMAGE][24];
	int k = 0;
	for (int i = 0; i < last_n; i++) {
		const struct rect *d = &last_dmg[i];
		int best = -1;
		double area = 1e18;
		if (d->x <= 0 && d->y <= 0 && d->w >= h->W * h->S && d->h >= h->H * h->S) {
			snprintf(names[k++], 24, "all");
			continue;
		}
		for (int r = 0; r < h->nregions; r++) {
			struct rect g = h->regions[r].r;
			double x0 = g.x * h->S, y0 = g.y * h->S, x1 = (g.x + g.w) * h->S, y1 = (g.y + g.h) * h->S;
			if (y1 > h->H * h->S)
				y1 = h->H * h->S; /* a damage rectangle stops at the screen's edge */
			bool covers = d->x <= x0 + 1 && d->y <= y0 + 1 && d->x + d->w >= x1 - 1 && d->y + d->h >= y1 - 1;
			bool near = d->x >= x0 - 17 && d->y >= y0 - 17 && d->x + d->w <= x1 + 17 && d->y + d->h <= y1 + 17;
			if (covers && near && g.w * g.h < area) {
				area = g.w * g.h;
				best = r;
			}
		}
		if (best < 0) {
			snprintf(names[k++], 24, "?%.0f,%.0f,%.0fx%.0f", d->x, d->y, d->w, d->h);
			continue;
		}
		const struct region *g = &h->regions[best];
		static const char *const kinds[] = { "header", "page", "card", "slot", "hint", "sheet" };
		if (g->kind == R_CARD || g->kind == R_SLOT)
			snprintf(names[k++], 24, "%s%d", kinds[g->kind], g->card);
		else
			snprintf(names[k++], 24, "%s", kinds[g->kind]);
	}
	/* sorted, so a check doesn't depend on the scan order */
	for (int i = 0; i < k; i++)
		for (int j = i + 1; j < k; j++)
			if (strcmp(names[j], names[i]) < 0) {
				char t[24];
				memcpy(t, names[i], 24);
				memcpy(names[i], names[j], 24);
				memcpy(names[j], t, 24);
			}
	size_t l = 0;
	out[0] = 0;
	for (int i = 0; i < k; i++)
		l += (size_t)snprintf(out + l, n - l, "%s%s", i ? " " : "", names[i]);
}

/* A tap that must be one action: one commit, its damage named; then the event loop runs dry. */
static int commits_before;

/* runs until nothing is left to paint: widget runs, images (requested when a card is laid out) */
static void settle(struct home *h)
{
	for (int i = 0; i < 6; i++) {
		loop(h, true, 0, -1, NULL);
		int c = h->commits;
		home_paint(h, true);
		if (c == h->commits && !busy(h, true))
			break;
	}
}

static bool act(struct home *h, enum act a, int arg, char *dmg, size_t n)
{
	settle(h);
	commits_before = h->commits;
	last_n = 0;
	bool ok = tap(h, a, arg, NULL);
	CHECK_INT(h->commits - commits_before, 1);
	damage_names(h, dmg, n);
	return ok;
}

static int hit_count(const struct home *h, enum act a)
{
	int n = 0;
	for (int i = 0; i < h->nhits; i++)
		n += h->hits[i].act == a;
	return n;
}

static bool fx(struct home *h, int op, int arg);

static void show_page(struct home *h, int page)
{
	if (h->arr) { /* Arrange turns the page it works on */
		if (page != h->page)
			fx(h, HO_PAGE, page);
		return;
	}
	h->page = page;
	h->dirty_now = true;
	home_paint(h, true);
}

/* Arrange: the library's chrome has A_FLEX hits (a = the op, b = its argument) */
static bool fx(struct home *h, int op, int arg)
{
	for (int i = 0; i < h->nhits; i++)
		if (h->hits[i].act == A_FLEX && h->hits[i].a == op && (arg < -1 || arg == -1 || h->hits[i].b == arg))
			return tap_index(h, i);
	fprintf(stderr, "test_home: no flex hit %d (%d)\n", op, arg);
	return false;
}

static bool has_fx(const struct home *h, int op, int arg)
{
	for (int i = 0; i < h->nhits; i++)
		if (h->hits[i].act == A_FLEX && h->hits[i].a == op && (arg == -1 || h->hits[i].b == arg))
			return true;
	return false;
}

/* turns sheet pages until a gallery row's Add shows; false if it never does */
static bool gallery_find(struct home *h, int row)
{
	for (int p = 0; p < 8; p++) {
		if (has_fx(h, HO_ADD_ROW, row))
			return true;
		if (find_hit(h, A_SHEET_NEXT, -1, NULL) < 0 || !tap(h, A_SHEET_NEXT, -1, NULL))
			return false;
	}
	return false;
}

/* the gallery's row of a widget (modules first, then the catalog) */
static int gallery_row(const struct home *h, const char *ref)
{
	for (size_t e = 0; e < h->cat.n; e++)
		if (!strcmp(h->cat.e[e].ref, ref))
			return (int)(h->mods.n + e);
	for (size_t i = 0; i < h->mods.n; i++)
		if (!strcmp(h->mods.e[i].ref, ref))
			return (int)i;
	return -1;
}

static bool tap_ab(struct home *h, enum act a, int x, int y)
{
	for (int i = 0; i < h->nhits; i++)
		if (h->hits[i].act == a && h->hits[i].a == x && h->hits[i].b == y)
			return tap_index(h, i);
	fprintf(stderr, "test_home: no hit for act %d (%d, %d)\n", a, x, y);
	return false;
}

/* the page that shows card i (Arrange) */
static void page_with(struct home *h, int card)
{
	for (int p = 0; p < 6 && !card_on_page(h, card); p++)
		show_page(h, p);
}

/* the library's select of card i's item (its place in the laid-out page) */
static int grid_of(const struct home *h, int card)
{
	if (!h->arr || card < 0 || (size_t)card >= h->conf.n)
		return -1;
	for (int i = 0; i < h->arr->grid.n; i++)
		if (!strcmp((const char *)((const UiFlexNode *)h->arr->grid.p[i].n)->item, h->conf.w[card].uuid))
			return i;
	return -1;
}

static bool select_card(struct home *h, int card)
{
	page_with(h, card);
	int g = grid_of(h, card);
	if (g < 0)
		return false;
	return tap_ab(h, A_FLEX, UI_FLEX_SELECT, g);
}

/* the gap between the boxes of two neighbouring widgets, from the library's own list of gaps */
static bool gap_between(const struct home *h, int ca, int cb, UiFlexGapZone *out)
{
	int ia = grid_of(h, ca), ib = grid_of(h, cb);
	if (ia < 0 || ib < 0)
		return false;
	const UiFlexPlaced *a = &h->arr->grid.p[ia], *b = &h->arr->grid.p[ib];
	UiFlexGapZone z[UI_FLEX_MAX * 2];
	int n = ui_flex_gaps(&h->arr->a, &h->arr->grid, z, UI_FLEX_MAX * 2);
	for (int i = 0; i < n; i++) {
		double c = z[i].vertical ? (a->x < b->x ? (a->x + a->w + b->x) / 2 : (b->x + b->w + a->x) / 2)
					 : (a->y < b->y ? (a->y + a->h + b->y) / 2 : (b->y + b->h + a->y) / 2);
		if (fabs(c - z[i].c) < 1.5 && (z[i].vertical ? a->x != b->x : a->y != b->y)) {
			*out = z[i];
			return true;
		}
	}
	return false;
}

/* a finger on the gap, taken delta px along its axis in steps (positive: right or down), lifted there; returns whether
 * the press started a gap drag */
static bool drag_gap(struct home *h, const UiFlexGapZone *z, double delta, int steps)
{
	double mid = (z->c0 + z->c1) / 2;
	double x = h->arr->ox + (z->vertical ? z->c : mid), y = h->arr->oy + (z->vertical ? mid : z->c);
	home_press(h, x, y);
	bool ok = h->dragging && h->arr->a.drag == UI_FLEX_DRAG_GAP;
	for (int k = 1; k <= steps; k++)
		home_motion(h, x + (z->vertical ? delta * k / steps : 0), y + (z->vertical ? 0 : delta * k / steps));
	home_paint(h, true);
	home_release(h, x + (z->vertical ? delta : 0), y + (z->vertical ? 0 : delta));
	home_tick(h);
	return ok;
}

/* removes the card at i, as Arrange's Remove does (nothing is written until Done) */
static void remove_card(struct home *h, int i, char *d, size_t n)
{
	CHECK(select_card(h, i));
	CHECK(act(h, A_FLEX, UI_FLEX_REMOVE, d, n));
	CHECK(strchr(d, '?') == NULL);
}

static bool arr_done(struct home *h)
{
	return fx(h, HO_DONE, -1);
}

/* Add widget's button, then the gallery row's Add */
static void add_from_gallery(struct home *h, int row, char *d, size_t n)
{
	CHECK(act(h, A_FLEX, UI_FLEX_ADD, d, n));
	CHECK(h->sheet == SHEET_GALLERY);
	CHECK(gallery_find(h, row));
	settle(h);
	commits_before = h->commits;
	last_n = 0;
	CHECK(tap_ab(h, A_FLEX, HO_ADD_ROW, row));
	CHECK_INT(h->commits - commits_before, 1);
	damage_names(h, d, n);
	CHECK(strchr(d, '?') == NULL);
}

/* ---- the boards ----------------------------------------------------------------- */

static void board_ready(struct home *h)
{
	loop(h, true, 0, -1, NULL);
	home_paint(h, true);
	loop(h, true, 0, -1, NULL);
}

static void boards(struct zygote *z, const char *voice, bool landscape)
{
	const char *o = landscape ? "landscape" : "portrait";
	setenv("GLASSINE_HOME_VOICE", voice, 1);
	reset();
	struct home h;
	struct home_io io = { .commit = on_commit };
	home_init(&h, z, &io);
	ui_draw_init();
	home_resize(&h, landscape ? 936 : 702, landscape ? 702 : 884, 1);
	home_appear(&h);

	/* home2.page: laid out at once, frames until the pictures are ready */
	loop(&h, false, 0, -1, NULL);
	save(&h, voice, o, "images");
	CHECK(h.cards[C_READING].img[0].queued && !h.cards[C_READING].img[0].surf);
	for (size_t i = 0; i < h.ncards; i++)
		if (h.cards[i].m && !h.cards[i].mod && h.cards[i].st.last != RUN_OK)
			fprintf(stderr, "test_home: card %zu: %s\n", i, h.cards[i].fail);
	board_ready(&h);
	save(&h, voice, o, "screen");
	CHECK(h.cards[C_READING].img[0].surf != NULL);
	/* every card of the page sits inside the page area, and the page fits (nothing clipped) */
	{
		struct rect pr = scene_page_rect(&h, h.W, h.H);
		int n = 0;
		CHECK(!h.page_short);
		for (int i = 0; i < h.nregions; i++)
			if (h.regions[i].kind == R_CARD) {
				const struct rect *r = &h.regions[i].r;
				CHECK(r->x >= pr.x - 1e-6 && r->y >= pr.y - 1e-6 && r->x + r->w <= pr.x + pr.w + 1e-6 &&
				      r->y + r->h <= pr.y + pr.h + 1e-6);
				n++;
			}
		CHECK(n >= 2);
	}

	turn_to(&h, C_ALL);
	save(&h, voice, o, "page-2");
	turn_to(&h, C_PHOTO);
	board_ready(&h);
	save(&h, voice, o, "page-3");
	CHECK(h.cards[C_PHOTO].img[0].surf != NULL);

	h.page = 0;
	h.dirty_now = true;
	home_paint(&h, true);
	CHECK(hold(&h, A_APP, -1, "koreader"));
	save(&h, voice, o, "app-menu");
	home_key(&h, K_ESCAPE);
	home_tick(&h);
	CHECK(h.sheet == SHEET_NONE);

	/* home2.arrange: the page keeps its size and place; a widget selected shows its tag and bars */
	CHECK(tap(&h, A_ARRANGE, -1, NULL));
	CHECK(h.edit);
	save(&h, voice, o, "edit");
	CHECK(select_card(&h, C_NOTES));
	save(&h, voice, o, "edit-selected");
	{
		UiFlexGapZone gzs[UI_FLEX_MAX * 2];
		int nz = ui_flex_gaps(&h.arr->a, &h.arr->grid, gzs, UI_FLEX_MAX * 2);
		CHECK(nz > 0);
		for (int i = 0; i < nz; i++) { /* the first gap that moves, dragged: divider and weights while down, once on release */
			double mid = (gzs[i].c0 + gzs[i].c1) / 2;
			home_press(&h, h.arr->ox + (gzs[i].vertical ? gzs[i].c : mid), h.arr->oy + (gzs[i].vertical ? mid : gzs[i].c));
			bool moves = h.arr->a.drag == UI_FLEX_DRAG_GAP && h.arr->a.gap.pos[0] != h.arr->a.gap.pos[h.arr->a.gap.n - 1];
			home_cancel(&h);
			if (moves && drag_gap(&h, &gzs[i], 60, 3))
				break;
		}
	}
	save(&h, voice, o, "edit-heavier");
	CHECK(fx(&h, UI_FLEX_TURN, -1));
	CHECK(h.arr->a.turned);
	save(&h, voice, o, "edit-turned");
	CHECK(fx(&h, UI_FLEX_TURN, -1));
	/* a focus ring, on the first focusable control */
	home_key(&h, K_TAB);
	home_tick(&h);
	save(&h, voice, o, "edit-focus");
	home_key(&h, K_BACKTAB);

	turn_to(&h, C_CAT);
	CHECK(select_card(&h, C_CAT));
	CHECK(fx(&h, UI_FLEX_SETTINGS, -1));
	CHECK(h.sheet == SHEET_SETTINGS);
	loop(&h, true, 0, -1, NULL);
	save(&h, voice, o, "widget-settings");
	home_key(&h, K_ESCAPE);
	home_tick(&h);

	/* home2.add: the sheet of widgets, by where they come from */
	CHECK(fx(&h, UI_FLEX_ADD, -1));
	CHECK(h.sheet == SHEET_GALLERY);
	save(&h, voice, o, "add-widget");
	home_key(&h, K_ESCAPE);
	home_tick(&h);
	CHECK(h.sheet == SHEET_NONE && h.edit);

	/* a page that doesn't fit: Done is off and the message says by how much */
	for (int k = 0; k < 6 && h.arr->bad_page < 0; k++) {
		CHECK(select_card(&h, C_READING));
		CHECK(fx(&h, UI_FLEX_ADD, -1));
		CHECK(gallery_find(&h, gallery_row(&h, "home/app-category")));
		CHECK(tap_ab(&h, A_FLEX, HO_ADD_ROW, gallery_row(&h, "home/app-category")));
		home_key(&h, K_ESCAPE); /* its settings */
		home_tick(&h);
		home_paint(&h, true);
	}
	CHECK(h.arr->bad_page >= 0 && h.arr->bad_deficit > 0);
	save(&h, voice, o, "edit-fit");
	/* Cancel asks, then puts everything back */
	CHECK(fx(&h, HO_CANCEL, -1));
	CHECK(h.arr && h.arr->asking);
	save(&h, voice, o, "edit-discard");
	CHECK(fx(&h, HO_DISCARD, -1));
	CHECK(!h.edit && !h.arr);
	CHECK_INT(h.ncards, 9);

	/* an empty page of Arrange */
	CHECK(tap(&h, A_ARRANGE, -1, NULL));
	for (int i = 0; i < 9 && h.ncards; i++) {
		CHECK(select_card(&h, 0));
		CHECK(fx(&h, UI_FLEX_REMOVE, -1));
	}
	save(&h, voice, o, "edit-empty");
	CHECK(fx(&h, HO_CANCEL, -1));
	CHECK(fx(&h, HO_DISCARD, -1));
	CHECK(!h.edit);
	CHECK_INT(h.ncards, 9);

	home_free(&h);
}

/* ---- taps and keys -------------------------------------------------------------- */

static void commands(struct zygote *z)
{
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	reset();
	struct home h;
	struct home_io io = { .commit = on_commit };
	home_init(&h, z, &io);
	ui_draw_init();
	home_resize(&h, 702, 884, 1);
	home_appear(&h);
	loop(&h, true, 0, -1, NULL);
	home_paint(&h, true);

	char l[16][512];
	/* a tap opens on a new screen */
	CHECK(tap(&h, A_APP, -1, "firefox-esr"));
	CHECK_INT(log_lines(l, 1), 1);
	CHECK_STR(l[0], "launch firefox-esr new");

	/* hold, then Open on this screen */
	CHECK(hold(&h, A_APP, -1, "org.gnome.Calendar"));
	CHECK(tap(&h, A_MENU_HERE, -1, NULL));
	CHECK_INT(log_lines(l, 2), 2);
	CHECK_STR(l[1], "launch org.gnome.Calendar here");
	CHECK(h.sheet == SHEET_NONE);

	/* Continue reading's button: KOReader with the book; "koreader" resolves to the
	 * package (exact id) though the Flatpak exists too */
	int b = find_hit(&h, A_WBUTTON, C_READING, NULL);
	CHECK(b >= 0);
	CHECK(tap(&h, A_WBUTTON, C_READING, NULL));
	CHECK_INT(log_lines(l, 3), 3);
	char want[1024];
	snprintf(want, sizeof want, "launch koreader new %s/Books/The Lighthouse Keeper's Almanac.epub", HM);
	CHECK_STR(l[2], want);

	/* Updates' Review: a Settings page */
	CHECK(tap(&h, A_WBUTTON, C_UPDATES, NULL));
	CHECK_INT(log_lines(l, 4), 4);
	CHECK_STR(l[3], "launch org.glassine.Settings new updates");

	/* KOReader not installed: Continue shows greyed with "Not installed", and a tap there
	 * starts nothing; installed again, the button works again */
	{
		char saved[8][APP_ID_MAX];
		size_t si[8], ns = 0;
		b = find_hit(&h, A_WBUTTON, C_READING, NULL);
		CHECK(b >= 0);
		struct rect was = b >= 0 ? h.hits[b].r : (struct rect){ 0 };
		for (size_t i = 0; i < h.apps.n && ns < 8; i++)
			if (strstr(h.apps.a[i].id, "koreader")) {
				si[ns] = i;
				snprintf(saved[ns], APP_ID_MAX, "%s", h.apps.a[i].id);
				snprintf(h.apps.a[i].id, APP_ID_MAX, "gone.removed%zu", ns);
				ns++;
			}
		CHECK_INT((int)ns, 2); /* the package and the Flatpak */
		h.dirty_now = true;
		save(&h, "white", "portrait", "not-installed");
		CHECK(find_hit(&h, A_WBUTTON, C_READING, NULL) < 0);
		home_press(&h, was.x + was.w / 2, was.y + was.h / 2);
		home_release(&h, was.x + was.w / 2, was.y + was.h / 2);
		home_tick(&h);
		CHECK_INT(log_lines(l, 4), 4);
		for (size_t k = 0; k < ns; k++)
			snprintf(h.apps.a[si[k]].id, APP_ID_MAX, "%s", saved[k]);
		h.dirty_now = true;
		home_paint(&h, true);
		CHECK(find_hit(&h, A_WBUTTON, C_READING, NULL) >= 0);
	}

	/* keys: Tab to the first app of Favourite apps and Enter; Escape hides */
	int n = 0;
	for (int i = 0; i < 64; i++) {
		home_key(&h, K_TAB);
		home_tick(&h);
		int fi = 0, k = -1;
		for (int j = 0; j < h.nhits; j++)
			if (h.hits[j].focus && fi++ == h.focus)
				k = j;
		if (k >= 0 && hit_app(&h, k)) {
			n = 1;
			home_key(&h, K_ENTER);
			home_tick(&h);
			CHECK_INT(log_lines(l, 5), 5);
			char w2[600];
			snprintf(w2, sizeof w2, "launch %s new", hit_app(&h, k));
			CHECK_STR(l[4], w2);
			break;
		}
	}
	CHECK_INT(n, 1);
	home_key(&h, K_ESCAPE);
	CHECK_INT(log_lines(l, 6), 6);
	CHECK_STR(l[5], "hide");

	/* the menu's Configure: Settings on the app's page, "app:" and its desktop id */
	CHECK(hold(&h, A_APP, -1, "org.gnome.Calendar"));
	CHECK(tap(&h, A_MENU_CONF, -1, NULL));
	CHECK_INT(log_lines(l, 7), 7);
	CHECK_STR(l[6], "launch org.glassine.Settings new app:org.gnome.Calendar");

	/* a removed favourite (the menu's toggle) is saved in the layout file */
	CHECK(hold(&h, A_APP, -1, "foot"));
	CHECK(tap(&h, A_MENU_FAV, -1, NULL));
	CHECK(!home_is_fav(&h, "foot"));
	struct home_conf c;
	char err[256], p[2048];
	snprintf(p, sizeof p, "%s/home.conf", T);
	CHECK(conf_load(p, &c, err, sizeof err));
	bool has = false;
	for (size_t i = 0; i < c.nfav; i++)
		has |= !strcmp(c.favourites[i], "foot");
	CHECK(!has);
	conf_free(&c);

	/* ---- commits: an unchanged run commits nothing; a changed card is one rectangle */
	h.sheet = SHEET_NONE;
	h.dirty_now = true;
	loop(&h, true, 1500, -1, NULL);
	int before = h.commits;
	char np[2048];
	snprintf(np, sizeof np, "%s/data/notes.lua", HM);
	sh("cp '%s' '%s.new' && mv '%s.new' '%s'", np, np, np, np); /* same bytes, a new file */
	bool ran = false;
	loop(&h, true, 2500, C_NOTES, &ran);
	CHECK(ran);
	CHECK_INT(h.commits, before);

	snprintf(np, sizeof np, "%s/data/updates.lua", HM);
	put(np, "return { names = { \"Firefox ESR\", \"KOReader\", \"libwayland\", \"mesa\" }, checked = \"07:12\" }\n");
	ran = false;
	loop(&h, true, 2500, C_UPDATES, &ran);
	CHECK(ran);
	CHECK_INT(h.commits, before + 1);
	CHECK_INT(last_n, 1);
	struct rect cr = { 0 };
	for (int i = 0; i < h.nregions; i++)
		if (h.regions[i].kind == R_CARD && h.regions[i].card == C_UPDATES)
			cr = h.regions[i].r;
	CHECK(cr.w > 0);
	CHECK(last_dmg[0].x >= cr.x - 1 && last_dmg[0].y >= cr.y - 1 &&
	      last_dmg[0].x + last_dmg[0].w <= cr.x + cr.w + 1 && last_dmg[0].y + last_dmg[0].h <= cr.y + cr.h + 1);

	home_free(&h);
}

/* ---- a run in flight while the layout or the catalog changes ------------------------ */

/* starts card's widget run on the next tick; the run is in flight until Home steps it */
static bool start_run(struct home *h, int card)
{
	h->cards[card].want_run = true;
	h->cards[card].trig = TRIGGER_APPEAR;
	home_tick(h);
	return h->run && h->run_card == card;
}

/* every card's last output, by instance */
struct outputs {
	size_t n;
	char uuid[16][37];
	char *json[16];
};

static void outputs_of(const struct home *h, struct outputs *o)
{
	o->n = 0;
	for (size_t i = 0; i < h->ncards && i < 16; i++, o->n++) {
		snprintf(o->uuid[i], sizeof o->uuid[i], "%s", h->cards[i].uuid);
		struct buf j = { 0 };
		if (h->cards[i].desc)
			v_to_json(h->cards[i].desc, &j);
		o->json[i] = strdup(j.p ? j.p : "");
		buf_free(&j);
	}
}

/* each card still in h shows what it showed in before */
static void same_outputs(const struct home *h, const struct outputs *before)
{
	struct outputs now;
	outputs_of(h, &now);
	for (size_t i = 0; i < now.n; i++)
		for (size_t k = 0; k < before->n; k++)
			if (!strcmp(now.uuid[i], before->uuid[k]))
				CHECK_STR(now.json[i], before->json[k]);
	for (size_t i = 0; i < now.n; i++)
		free(now.json[i]);
}

static void outputs_free(struct outputs *o)
{
	for (size_t i = 0; i < o->n; i++)
		free(o->json[i]);
	o->n = 0;
}

static void in_flight(struct zygote *z)
{
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	reset();
	/* a user widget root of the test's own, to add a folder to */
	char users[2048], was[2048];
	snprintf(was, sizeof was, "%s", getenv("GLASSINE_HOME_USER_WIDGETS"));
	snprintf(users, sizeof users, "%s/user-widgets", T);
	sh("rm -rf '%s' && cp -R test/screen/user-widgets '%s'", users, users);
	setenv("GLASSINE_HOME_USER_WIDGETS", users, 1);
	struct home h;
	struct home_io io = { .commit = on_commit };
	home_init(&h, z, &io);
	home_resize(&h, 702, 884, 1);
	home_appear(&h);
	loop(&h, true, 0, -1, NULL);
	CHECK_INT(h.cards[C_PHOTO].st.last, RUN_OK);

	/* a widget folder appears while Photo of the day runs: the catalog is rescanned
	 * (its manifests freed) before the run's file request and image are checked */
	CHECK(start_run(&h, C_PHOTO));
	sh("mkdir '%s/arrived'", users);
	struct pollfd pf = { .fd = h.ino, .events = POLLIN };
	CHECK(poll(&pf, 1, 2000) == 1);
	home_ready(&h, h.ino);
	CHECK(h.run != NULL); /* still in flight */
	loop(&h, true, 0, -1, NULL);
	CHECK_INT(h.cards[C_PHOTO].st.last, RUN_OK);
	CHECK_STR(h.cards[C_PHOTO].fail, "");
	struct buf j = { 0 };
	v_to_json(h.cards[C_PHOTO].desc, &j);
	CHECK(j.p && strstr(j.p, "Pictures/Frame/elbe.png") != NULL);
	buf_free(&j);

	/* Arrange moves Notes after Calendar while Notes runs: the result stays with Notes (same widget,
	 * new place), and Calendar keeps its own */
	CHECK(tap(&h, A_ARRANGE, -1, NULL));
	struct outputs before;
	outputs_of(&h, &before);
	CHECK(strcmp(before.json[C_NOTES], before.json[C_CAL]) != 0);
	CHECK(start_run(&h, C_NOTES));
	CHECK(select_card(&h, C_NOTES));
	{ /* Notes dropped onto the far edge of Calendar (the same row or column) */
		const UiFlexPlaced *n = &h.arr->grid.p[grid_of(&h, C_NOTES)], *c = &h.arr->grid.p[grid_of(&h, C_CAL)];
		double fx0 = h.arr->ox + n->x + n->w / 2, fy0 = h.arr->oy + n->y + n->h / 2;
		bool row = c->x > n->x + n->w - 1;
		double tx = h.arr->ox + (row ? c->x + c->w - 6 : c->x + c->w / 2), ty = h.arr->oy + (row ? c->y + c->h / 2 : c->y + c->h - 6);
		home_press(&h, fx0, fy0);
		for (int k = 1; k <= 4; k++)
			home_motion(&h, fx0 + (tx - fx0) * k / 4, fy0 + (ty - fy0) * k / 4);
		home_release(&h, tx, ty);
		home_tick(&h);
	}
	home_paint(&h, true);
	loop(&h, true, 0, -1, NULL);
	CHECK_STR(h.cards[C_NOTES].uuid, before.uuid[C_NOTES]); /* the cards keep their places in the list */
	CHECK_INT(h.cards[C_NOTES].st.last, RUN_OK);
	same_outputs(&h, &before);

	/* Notes is removed while it runs: its result goes nowhere, and the card that takes its
	 * index keeps its own output */
	CHECK(start_run(&h, C_NOTES));
	CHECK(select_card(&h, C_NOTES));
	CHECK(fx(&h, UI_FLEX_REMOVE, -1));
	CHECK_INT(h.ncards, (int)before.n - 1);
	CHECK_INT(h.run_card, -1);
	loop(&h, true, 0, -1, NULL);
	same_outputs(&h, &before); /* by uuid: the others keep their own */
	outputs_free(&before);
	CHECK(fx(&h, HO_CANCEL, -1) && fx(&h, HO_DISCARD, -1));
	CHECK_INT(h.ncards, 9);

	home_free(&h);
	setenv("GLASSINE_HOME_USER_WIDGETS", was, 1);
}

/* ---- touch targets: a press counts within 48 px around a smaller control (FR-041) ---- */

static void press_at(struct home *h, double x, double y)
{
	home_press(h, x, y);
	home_release(h, x, y);
	home_tick(h);
}

static struct rect hit_rect(const struct home *h, enum act act, int a)
{
	int i = find_hit(h, act, a, NULL);
	CHECK(i >= 0);
	return i >= 0 ? h->hits[i].r : (struct rect){ -100, -100, 0, 0 };
}

/* the page's region (R_PAGE): browse and Arrange lay the page out in the same area */
static struct rect page_region(const struct home *h)
{
	for (int i = 0; i < h->nregions; i++)
		if (h->regions[i].kind == R_PAGE)
			return h->regions[i].r;
	CHECK(false);
	return (struct rect){ 0, 0, 0, 0 };
}

static void same_page_area(struct home *h)
{
	struct rect b = page_region(h), pr = scene_page_rect(h, h->W, h->H);
	for (int i = 0; i < h->nregions; i++)
		if (h->regions[i].kind == R_HEADER) /* browse: the page is right under the header, no reserved band */
			CHECK(pr.y - (h->regions[i].r.y + h->regions[i].r.h) <= 12.5);
	CHECK(tap(h, A_ARRANGE, -1, NULL));
	home_paint(h, true);
	struct rect a = page_region(h);
	CHECK(a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h);
	CHECK(h->arr->ox == pr.x && h->arr->oy == pr.y);
	CHECK(scene_page_rect(h, h->W, h->H).h == pr.h);
	/* Arrange's controls are in the header and the bar under it, above the page */
	int sw = find_hit(h, A_FLEX, HO_PAGE_NEW, NULL);
	CHECK(sw >= 0 && h->hits[sw].r.y + h->hits[sw].r.h <= pr.y);
	int add = find_hit(h, A_FLEX, UI_FLEX_ADD, NULL), rm = find_hit(h, A_FLEX, UI_FLEX_REMOVE, NULL),
	    tn = find_hit(h, A_FLEX, UI_FLEX_TURN, NULL);
	CHECK(add >= 0 && h->hits[add].r.y + h->hits[add].r.h <= pr.y);
	CHECK(rm < 0 || h->hits[rm].r.y + h->hits[rm].r.h <= pr.y); /* no hit while nothing is selected */
	CHECK(tn >= 0 && h->hits[tn].r.y + h->hits[tn].r.h <= pr.y);
	CHECK(h->hits[add].r.h >= TOUCH_MIN - 0.5 && h->hits[add].r.w >= TOUCH_MIN - 0.5);
	CHECK(fx(h, HO_CANCEL, -1));
	home_paint(h, true);
}

/* one page: no page marks anywhere, and the page gets the foot's room */
static void one_page_no_marks(struct zygote *z)
{
	char p[2048];
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	reset();
	snprintf(p, sizeof p, "%s/home.conf", T);
	put(p, "version = 1\nfavourites = [\"koreader\", \"firefox-esr\"]\n"
	       "[[widget]]\nuuid = \"00000000-0000-4000-8000-000000000004\"\nwidget = \"home/favourites\"\nsize = 2\n");
	struct home h;
	struct home_io io = { .commit = on_commit };
	home_init(&h, z, &io);
	home_resize(&h, 702, 884, 1);
	home_appear(&h);
	loop(&h, true, 0, -1, NULL);
	home_paint(&h, true);
	CHECK_INT((int)h.conf.npages, 1);
	CHECK(find_hit(&h, A_PAGE_NEXT, -1, NULL) < 0 && find_hit(&h, A_PAGE_PREV, -1, NULL) < 0 &&
	      find_hit(&h, A_PAGE_GOTO, 0, NULL) < 0);
	struct rect pr = scene_page_rect(&h, h.W, h.H);
	CHECK(pr.y + pr.h > h.H - 40); /* no foot: the page runs to the bottom margin */
	same_page_area(&h);
	home_free(&h);
}

static void touch_targets(struct zygote *z)
{
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	reset();
	struct home h;
	struct home_io io = { .commit = on_commit };
	home_init(&h, z, &io);
	home_resize(&h, 702, 884, 1);
	home_appear(&h);
	loop(&h, true, 0, -1, NULL);
	home_paint(&h, true);

	/* the foot's next page is 48 px square, and a press at its corner counts */
	struct rect r = hit_rect(&h, A_PAGE_NEXT, -1);
	CHECK(r.h >= TOUCH_MIN - 0.5 && r.w >= TOUCH_MIN - 0.5);
	/* with 2+ pages the page marks are in the header (above the page), none in a foot */
	CHECK(h.conf.npages >= 2);
	CHECK(r.y + r.h <= scene_page_rect(&h, h.W, h.H).y);
	same_page_area(&h);
	CHECK(find_hit(&h, A_PAGE_GOTO, 0, NULL) >= 0);
	int page = h.page;
	press_at(&h, r.x + r.w - 1, r.y + r.h - 1);
	CHECK_INT(h.page, page + 1);
	h.page = 0;
	h.dirty_now = true;
	home_tick(&h);

	/* Arrange's controls (the tag's buttons, the bar's) are at least 48 px each way */
	CHECK(tap(&h, A_ARRANGE, -1, NULL));
	CHECK(select_card(&h, C_FAVS));
	for (int i = 0; i < h.nhits; i++)
		if (h.hits[i].act == A_FLEX && h.hits[i].a != UI_FLEX_SELECT) {
			CHECK(h.hits[i].r.w >= TOUCH_MIN - 0.5);
			CHECK(h.hits[i].r.h >= TOUCH_MIN - 0.5);
		}
	/* a press just outside the Remove button's drawing still removes (inside its 48 px) */
	struct rect rm = hit_rect(&h, A_FLEX, UI_FLEX_REMOVE);
	(void)rm;
	size_t n = h.ncards;
	CHECK(fx(&h, UI_FLEX_REMOVE, -1));
	CHECK_INT(h.ncards, n - 1);

	/* an open sheet's backdrop is a barrier: a press at a control under it closes the sheet
	 * and does nothing else */
	CHECK(fx(&h, UI_FLEX_ADD, -1));
	CHECK(h.sheet == SHEET_GALLERY);
	n = h.ncards;
	int barrier = -1;
	for (int i = 0; i < h.nhits; i++)
		if (h.hits[i].act == A_SHEET_OUTSIDE)
			barrier = i;
	CHECK(barrier >= 0);
	/* a control under the sheet: the tag's buttons or the header's */
	double px = -1, py = -1;
	for (int i = 0; i < barrier && px < 0; i++) {
		struct rect u = h.hits[i].r;
		double x = u.x + u.w / 2, y = u.y + u.h / 2;
		bool clear = true;
		for (int k = barrier + 1; k < h.nhits && clear; k++) {
			struct rect t = h.hits[k].r;
			clear = !(x >= t.x && x < t.x + t.w && y >= t.y && y < t.y + t.h);
		}
		if (clear && h.hits[i].act != A_NONE)
			px = x, py = y;
	}
	CHECK(px >= 0);
	press_at(&h, px, py);
	CHECK(h.sheet == SHEET_NONE);
	CHECK_INT(h.ncards, n);
	CHECK(fx(&h, HO_CANCEL, -1) && fx(&h, HO_DISCARD, -1));

	home_free(&h);
}

/* ---- wl.c's frames: a paint while both buffers are busy is owed, and nothing is lost --- */

/* the widget helper is killed while Home is idle: the next run fails at once with the
 * message, and home_helper_gone tells the loop to exit (wl.c) */
static void helper_gone(struct zygote *z)
{
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	reset();
	struct home h;
	struct home_io io = { .commit = on_commit };
	home_init(&h, z, &io);
	home_resize(&h, 702, 884, 1);
	home_appear(&h);
	loop(&h, true, 0, -1, NULL);
	CHECK_INT(h.cards[C_NOTES].st.last, RUN_OK);
	CHECK(!home_helper_gone(&h));
	kill(z->pid, SIGKILL);
	waitpid(z->pid, NULL, 0);
	start_run(&h, C_NOTES);
	loop(&h, true, 0, -1, NULL);
	CHECK(home_helper_gone(&h));
	CHECK_INT(h.cards[C_NOTES].st.last, RUN_CRASH);
	CHECK_STR(h.cards[C_NOTES].fail, "could not start the run: Home's widget helper stopped; widgets run again when Home restarts");
	home_free(&h);
}

static void frames_busy(void)
{
	struct frames f;
	frames_init(&f);
	struct rect a = { 0, 0, 10, 10 }, b = { 20, 20, 5, 5 }, c = { 40, 0, 8, 8 }, d = { 0, 40, 6, 6 };
	frames_damage(&f, &a, 1);
	CHECK_INT(frames_pick(&f), 0);
	CHECK(f.b[0].all); /* never shown: copied whole */
	frames_shown(&f, 0);
	frames_damage(&f, &b, 1);
	CHECK_INT(frames_pick(&f), 1);
	frames_shown(&f, 1);
	CHECK(!f.owed);

	/* both with the compositor: two paints wait, nothing is committed */
	frames_damage(&f, &c, 1);
	CHECK_INT(frames_pick(&f), -1);
	CHECK(f.owed);
	frames_damage(&f, &d, 1);
	CHECK_INT(frames_pick(&f), -1);

	/* buffer 0 comes back: it copies all it missed (b, c, d), the surface damages
	 * what changed since the last commit (c, d), and nothing is owed any more */
	frames_released(&f, 0);
	CHECK_INT(frames_pick(&f), 0);
	CHECK(!f.b[0].all);
	CHECK_INT(f.b[0].ndmg, 3);
	CHECK(f.b[0].ndmg == 3 && f.b[0].dmg[0].x == 20 && f.b[0].dmg[1].x == 40 && f.b[0].dmg[2].y == 40);
	CHECK_INT(f.nsdmg, 2);
	CHECK(f.nsdmg == 2 && f.sdmg[0].x == 40 && f.sdmg[1].y == 40);
	frames_shown(&f, 0);
	CHECK(!f.owed);
	CHECK_INT(f.nsdmg, 0);
	/* buffer 1, still away, keeps c and d for when it is used next */
	CHECK_INT(f.b[1].ndmg, 2);

	/* more rectangles than the lists hold: the buffer and the surface go whole */
	frames_released(&f, 1);
	struct rect many[MAX_DAMAGE + 1];
	for (int i = 0; i <= MAX_DAMAGE; i++)
		many[i] = (struct rect){ i, 0, 1, 1 };
	frames_damage(&f, many, MAX_DAMAGE + 1);
	CHECK(f.b[1].all && f.sall);
	CHECK_INT(frames_pick(&f), 1);
	frames_shown(&f, 1);
	CHECK(!f.b[1].all && !f.sall);

	/* the re-review's sequence: buffer 0 is held while the canvas turns 70 x 88 -> 88 x 70,
	 * paints twice there and turns back; buffer 0 is the old size again but copies whole,
	 * not a rect from the wide canvas */
	frames_init(&f);
	frames_canvas(&f, 70, 88);
	CHECK_INT(frames_pick(&f), 0);
	frames_shown(&f, 0);
	frames_canvas(&f, 88, 70);
	CHECK(f.b[0].all && f.b[1].all && f.sall);
	struct rect wide = { 80, 0, 8, 8 };
	frames_damage(&f, &wide, 1);
	CHECK_INT(frames_pick(&f), 1);
	frames_shown(&f, 1);
	frames_released(&f, 1);
	frames_damage(&f, &wide, 1);
	CHECK_INT(frames_pick(&f), 1);
	frames_shown(&f, 1);
	frames_canvas(&f, 70, 88);
	frames_released(&f, 0);
	CHECK_INT(frames_pick(&f), 0);
	CHECK(f.b[0].all && f.b[0].ndmg == 0 && f.sall);
	frames_canvas(&f, 70, 88); /* the same size: nothing changes */
	frames_shown(&f, 0);
	frames_canvas(&f, 70, 88);
	CHECK(!f.b[0].all && !f.sall);

	/* a rect is clipped to the buffer; one outside it or empty is skipped */
	int x0, y0, x1, y1;
	CHECK(!frames_clip(&wide, 70, 88, &x0, &y0, &x1, &y1));
	CHECK(frames_clip(&(struct rect){ -5, -5, 10, 10 }, 70, 88, &x0, &y0, &x1, &y1));
	CHECK(x0 == 0 && y0 == 0 && x1 == 5 && y1 == 5);
	CHECK(frames_clip(&(struct rect){ 60, 80, 20, 20 }, 70, 88, &x0, &y0, &x1, &y1));
	CHECK(x0 == 60 && y0 == 80 && x1 == 70 && y1 == 88);
	CHECK(!frames_clip(&(struct rect){ 10, 10, 0, 5 }, 70, 88, &x0, &y0, &x1, &y1));
	CHECK(!frames_clip(&(struct rect){ 10, 90, 5, 5 }, 70, 88, &x0, &y0, &x1, &y1));
	CHECK(!frames_clip(&(struct rect){ NAN, 0, 5, 5 }, 70, 88, &x0, &y0, &x1, &y1));
}

/* ---- image limits: a source's pixels, not its bytes, decide what decoding costs ------- */

static long peak_rss_kb(void)
{
	struct rusage ru;
	getrusage(RUSAGE_SELF, &ru);
	return ru.ru_maxrss;
}

static unsigned char *prepare_file(const char *path, int w, int h, bool contain, long long max_px)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	CHECK(fd >= 0);
	unsigned char *g = fd >= 0 ? img_prepare(fd, w, h, contain, 0, max_px) : NULL;
	if (fd >= 0)
		close(fd);
	return g;
}

/* ---- pictures by the byte: headers to measure, and a large PNG without a compressor ---- */

static uint32_t crc32_of(uint32_t c, const unsigned char *p, size_t n)
{
	c = ~c;
	while (n--) {
		c ^= *p++;
		for (int k = 0; k < 8; k++)
			c = c >> 1 ^ (0xedb88320u & -(c & 1));
	}
	return ~c;
}

static void be32_put(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static void le32_put(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)v;
	p[1] = (unsigned char)(v >> 8);
	p[2] = (unsigned char)(v >> 16);
	p[3] = (unsigned char)(v >> 24);
}

/* a PNG chunk at p: its length, type, data and CRC; returns its size */
static size_t png_chunk(unsigned char *p, const char *type, const void *d, uint32_t n)
{
	be32_put(p, n);
	memcpy(p + 4, type, 4);
	if (n)
		memcpy(p + 8, d, n);
	be32_put(p + 8 + n, crc32_of(0, p + 4, (size_t)n + 4));
	return (size_t)n + 12;
}

/* the signature and IHDR of a w x h 8-bit grey PNG */
static size_t png_start(unsigned char *p, uint32_t w, uint32_t h)
{
	unsigned char ih[13] = { 0 };
	be32_put(ih, w);
	be32_put(ih + 4, h);
	ih[8] = 8;
	memcpy(p, "\x89PNG\r\n\x1a\n", 8);
	return 8 + png_chunk(p + 8, "IHDR", ih, 13);
}

/* deflate's bits, the lowest first; a Huffman code goes in from its highest bit */
struct bits { unsigned char *p; size_t n; unsigned acc, nb; };

static void bits_put(struct bits *b, uint32_t v, int n)
{
	for (int i = 0; i < n; i++) {
		b->acc |= (v >> i & 1) << b->nb;
		if (++b->nb == 8) {
			b->p[b->n++] = (unsigned char)b->acc;
			b->acc = b->nb = 0;
		}
	}
}

static void bits_code(struct bits *b, uint32_t code, int n)
{
	for (int i = n - 1; i >= 0; i--)
		bits_put(b, code >> i & 1, 1);
}

/*
 * A valid w x h 8-bit grey PNG, all black, without a compressor: every byte of the image
 * data is 0 (each row's filter, then its pixels), so it is one fixed-Huffman deflate block
 * of a literal 0 and copies of 258 bytes at distance 1. 16000 x 16000 is 1.6 MB.
 */
static void grey_png(const char *path, uint32_t w, uint32_t h)
{
	unsigned long long total = ((unsigned long long)w + 1) * h, left = total - 1;
	size_t cap = (size_t)(total / 258 * 13 / 8) + 512;
	unsigned char *z = malloc(cap), *png = malloc(cap + 128);
	CHECK(z && png);
	if (!z || !png)
		exit(1);
	struct bits b = { z, 0, 0, 0 };
	z[b.n++] = 0x78; /* zlib: deflate, 32K window */
	z[b.n++] = 0x01;
	bits_put(&b, 1, 1);     /* the last block */
	bits_put(&b, 1, 2);     /* fixed Huffman codes */
	bits_code(&b, 0x30, 8); /* literal 0 */
	for (; left >= 258; left -= 258) {
		bits_code(&b, 0xc5, 8); /* length 258 (code 285) */
		bits_code(&b, 0, 5);    /* distance 1 */
	}
	for (; left; left--)
		bits_code(&b, 0x30, 8);
	bits_code(&b, 0, 7); /* end of block */
	if (b.nb)
		bits_put(&b, 0, 8 - (int)b.nb);
	be32_put(z + b.n, (uint32_t)(total % 65521) << 16 | 1); /* Adler-32 of zeros */
	b.n += 4;
	size_t n = png_start(png, w, h);
	n += png_chunk(png + n, "IDAT", z, (uint32_t)b.n);
	n += png_chunk(png + n, "IEND", NULL, 0);
	FILE *f = fopen(path, "wb");
	CHECK(f && fwrite(png, 1, n, f) == n && fclose(f) == 0);
	free(z);
	free(png);
}

static bool measures(const void *d, size_t n, const char *type, int w, int h)
{
	int mw = -1, mh = -1;
	const char *t = img_measure(d, n, &mw, &mh);
	if (!type)
		return t == NULL;
	if (!t || strcmp(t, type) || mw != w || mh != h) {
		fprintf(stderr, "test_home: measured %s %d x %d, want %s %d x %d\n", t ? t : "(none)", mw, mh, type, w, h);
		return false;
	}
	return true;
}

/* the header parsers on crafted bytes: what each format's header says, and what's refused */
static void headers(void)
{
	unsigned char b[512];
	size_t n;
	/* PNG: IHDR's size; the chunks up to the first IDAT are walked, and an acTL there is APNG */
	n = png_start(b, 640, 480);
	n += png_chunk(b + n, "tEXt", "k\0v", 3);
	n += png_chunk(b + n, "IDAT", NULL, 0);
	CHECK(measures(b, n, "image/png", 640, 480));
	n = png_start(b, 640, 480);
	n += png_chunk(b + n, "acTL", "\0\0\0\2\0\0\0\0", 8);
	n += png_chunk(b + n, "IDAT", NULL, 0);
	CHECK(measures(b, n, NULL, 0, 0));
	n = png_start(b, 640, 480); /* no IDAT */
	CHECK(measures(b, n, NULL, 0, 0));
	n = png_start(b, 640, 480);
	n += png_chunk(b + n, "tEXt", "k\0v", 3);
	CHECK(measures(b, n - 1, NULL, 0, 0)); /* a chunk past the end */
	n = png_start(b, 0, 480);
	n += png_chunk(b + n, "IDAT", NULL, 0);
	CHECK(measures(b, n, NULL, 0, 0));

	/* JPEG: segments by their length, so a frame inside an Exif thumbnail isn't the one;
	 * fill bytes before a marker; a progressive frame (SOF2) */
	static const unsigned char jpg[] = "\xff\xd8"
		"\xff\xe1\x00\x0e" "Exif\0\0" "\xff\xc0\x00\x11\x08\x00"
		"\xff\xff\xc2\x00\x11\x08\x00\x30\x00\x40\x03\x01\x22\x00\x02\x11\x01\x03\x11\x01";
	CHECK(measures(jpg, sizeof jpg - 1, "image/jpeg", 64, 48));
	unsigned char j[64];
	memcpy(j, jpg, sizeof jpg - 1);
	j[24] = j[25] = 0; /* height from a DNL marker */
	CHECK(measures(j, sizeof jpg - 1, NULL, 0, 0));
	memcpy(j, jpg, sizeof jpg - 1);
	j[20] = 0xc5; /* differential (hierarchical) */
	CHECK(measures(j, sizeof jpg - 1, NULL, 0, 0));
	CHECK(measures("\xff\xd8\xff\xda\x00\x02", 6, NULL, 0, 0)); /* scan data before a frame */
	CHECK(measures("\xff\xd8\xff\xe1\x00\x40" "Exif", 10, NULL, 0, 0)); /* past the end */
	CHECK(measures(jpg, 20, NULL, 0, 0));

	/* WebP: lossy (14 bits, the scale bits left out), lossless, extended with its canvas */
	unsigned char w[64];
	memcpy(w, "RIFF\0\0\0\0WEBPVP8 \x0a\0\0\0\0\0\0\x9d\x01\x2a", 26);
	w[26] = 320 & 255;
	w[27] = 320 >> 8 | 0x40;
	w[28] = 240;
	w[29] = 0;
	CHECK(measures(w, 30, "image/webp", 320, 240));
	w[24] = 0x2b; /* not a key frame's start code */
	CHECK(measures(w, 30, NULL, 0, 0));
	memcpy(w + 12, "VP8L\x05\0\0\0\x2f", 9);
	le32_put(w + 21, 399 | 299u << 14);
	CHECK(measures(w, 25, "image/webp", 400, 300));
	memcpy(w + 12, "VP8X\x0a\0\0\0\x10\0\0\0", 12);
	w[24] = 999 & 255, w[25] = 999 >> 8, w[26] = 0;
	w[27] = 749 & 255, w[28] = 749 >> 8, w[29] = 0;
	memcpy(w + 30, "VP8L\x05\0\0\0\x2f", 9);
	le32_put(w + 39, 999 | 749u << 14);
	CHECK(measures(w, 43, "image/webp", 1000, 750));
	w[20] |= 0x02; /* the animation flag */
	CHECK(measures(w, 43, NULL, 0, 0));
	w[20] &= ~0x02;
	memcpy(w + 30, "ANIM", 4); /* an animation's chunk without the flag */
	CHECK(measures(w, 43, NULL, 0, 0));
	CHECK(measures("RIFF\0\0\0\0WAVEfmt \x10\0\0\0", 20, NULL, 0, 0));

	/* GIF: one image; its extent past the logical screen counts; a second image is animation */
	static const unsigned char gif[] = "GIF89a\x01\x00\x01\x00\x80\x00\x00\x00\x00\x00\xff\xff\xff"
		"\x21\xf9\x04\x01\x00\x00\x00\x00\x2c\x00\x00\x00\x00\x01\x00\x01\x00\x00\x02\x02\x44\x01\x00\x3b";
	CHECK(measures(gif, sizeof gif - 1, "image/gif", 1, 1));
	unsigned char g[128];
	memcpy(g, gif, sizeof gif - 1);
	g[32] = 10;
	g[34] = 5;
	CHECK(measures(g, sizeof gif - 1, "image/gif", 10, 5));
	memcpy(g, gif, sizeof gif - 1);
	memcpy(g + 42, gif + 19, sizeof gif - 1 - 19); /* the frame again, then the trailer */
	CHECK(measures(g, 42 + sizeof gif - 1 - 19, NULL, 0, 0));

	/* other formats, and nothing */
	CHECK(measures("BM\x36\0\0\0\0\0\0\0\x36\0\0\0", 14, NULL, 0, 0));
	static const char svg[] = "<svg xmlns=\"http://www.w3.org/2000/svg\"/>";
	CHECK(measures(svg, sizeof svg - 1, NULL, 0, 0));
	CHECK(measures("", 0, NULL, 0, 0));
}

static void image_limits(void)
{
	int tw = 0, th = 0;
	/* a long thin source for a cover slot decodes at its own size, never slot x aspect */
	CHECK(img_decode_size(1, 4000, 300, 300, false, IMAGE_MAX_SOURCE_PX, &tw, &th));
	CHECK(tw == 1 && th == 4000);
	/* a photo shrinks to the fit: cover overflows one side (cropped later), contain fits */
	CHECK(img_decode_size(6000, 4000, 132, 78, false, IMAGE_MAX_SOURCE_PX, &tw, &th));
	CHECK(tw == 132 && th == 88);
	CHECK(img_decode_size(6000, 4000, 132, 78, true, IMAGE_MAX_SOURCE_PX, &tw, &th));
	CHECK(tw == 117 && th == 78);
	/* small sources aren't enlarged at decoding */
	CHECK(img_decode_size(100, 100, 300, 300, false, IMAGE_MAX_SOURCE_PX, &tw, &th));
	CHECK(tw == 100 && th == 100);
	/* the pixel limit: 40 million is in, one row more is out; 16000 x 16000 is out */
	CHECK(img_decode_size(8000, 5000, 300, 300, false, IMAGE_MAX_SOURCE_PX, &tw, &th));
	CHECK(!img_decode_size(8000, 5001, 300, 300, false, IMAGE_MAX_SOURCE_PX, &tw, &th));
	CHECK(!img_decode_size(16000, 16000, 300, 300, false, IMAGE_MAX_SOURCE_PX, &tw, &th));
	CHECK(!img_decode_size(0, 10, 300, 300, false, IMAGE_MAX_SOURCE_PX, &tw, &th));

	/* a 1 x 4000 PNG, white with a black band in the middle rows, in a 300 x 300 cover slot:
	 * the middle is kept, and decoding it costs little (it took about 1 GB) */
	char p[2048];
	snprintf(p, sizeof p, "%s/thin.png", T);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1, 4000);
	cairo_t *cr = cairo_create(s);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_paint(cr);
	cairo_rectangle(cr, 0, 1990, 1, 20);
	cairo_set_source_rgb(cr, 0, 0, 0);
	cairo_fill(cr);
	cairo_destroy(cr);
	CHECK(cairo_surface_write_to_png(s, p) == CAIRO_STATUS_SUCCESS);
	cairo_surface_destroy(s);
	long before = peak_rss_kb();
	unsigned char *g = prepare_file(p, 300, 300, false, IMAGE_MAX_SOURCE_PX);
	CHECK(g != NULL);
	CHECK(peak_rss_kb() - before < 100 * 1024);
	int darkest = 0, lightest = 0;
	for (int i = 0; g && i < 300 * 300; i++) {
		darkest += g[i] < 8;
		lightest = g[i] > lightest ? g[i] : lightest;
	}
	CHECK_INT(darkest, 300 * 300);
	CHECK(lightest < 8);
	free(g);

	/* a 16000 x 16000 8-bit grey PNG is refused before decoding: told to stop, glycin
	 * decoded it all the same (about 1 GB). Its 3000 x 3000 twin decodes, all black, so the
	 * file is one the decoder reads. */
	snprintf(p, sizeof p, "%s/grey.png", T);
	grey_png(p, 3000, 3000);
	g = prepare_file(p, 300, 300, false, IMAGE_MAX_SOURCE_PX);
	CHECK(g != NULL);
	darkest = 0;
	for (int i = 0; g && i < 300 * 300; i++)
		darkest += g[i] == 0;
	CHECK_INT(darkest, 300 * 300);
	free(g);
	grey_png(p, 16000, 16000);
	before = peak_rss_kb();
	CHECK(prepare_file(p, 300, 300, false, IMAGE_MAX_SOURCE_PX) == NULL);
	CHECK(peak_rss_kb() - before < 100 * 1024);

	/* the loader is the one for the measured type: a JPEG and a GIF decode */
	GdkPixbuf *pb = gdk_pixbuf_new(GDK_COLORSPACE_RGB, false, 8, 64, 48);
	gdk_pixbuf_fill(pb, 0xffffffff);
	GdkPixbuf *half = gdk_pixbuf_new_subpixbuf(pb, 0, 0, 32, 48);
	gdk_pixbuf_fill(half, 0x000000ff);
	g_object_unref(half);
	gchar *jbuf = NULL;
	gsize jlen = 0;
	CHECK(gdk_pixbuf_save_to_buffer(pb, &jbuf, &jlen, "jpeg", NULL, "quality", "95", NULL));
	g_object_unref(pb);
	CHECK(measures(jbuf, jlen, "image/jpeg", 64, 48));
	snprintf(p, sizeof p, "%s/half.jpg", T);
	FILE *f = fopen(p, "wb");
	CHECK(f && fwrite(jbuf, 1, jlen, f) == jlen && fclose(f) == 0);
	g_free(jbuf);
	g = prepare_file(p, 32, 24, true, IMAGE_MAX_SOURCE_PX);
	CHECK(g != NULL);
	CHECK(g && g[12 * 32 + 4] < 32 && g[12 * 32 + 27] > 224);
	free(g);
	static const unsigned char gif[] = "GIF89a\x01\x00\x01\x00\x80\x00\x00\x00\x00\x00\xff\xff\xff"
		"\x21\xf9\x04\x01\x00\x00\x00\x00\x2c\x00\x00\x00\x00\x01\x00\x01\x00\x00\x02\x02\x44\x01\x00\x3b";
	snprintf(p, sizeof p, "%s/dot.gif", T);
	f = fopen(p, "wb");
	CHECK(f && fwrite(gif, 1, sizeof gif - 1, f) == sizeof gif - 1 && fclose(f) == 0);
	g = prepare_file(p, 4, 4, false, IMAGE_MAX_SOURCE_PX);
	CHECK(g != NULL);
	free(g);

	/* over the limit, a well-formed image is refused by the loader in use (the limit is
	 * passed small here); under it, the same file decodes */
	snprintf(p, sizeof p, "%s/meadow.png", T);
	picture(p, 200, 150, 1);
	CHECK(prepare_file(p, 100, 75, false, 200 * 150 - 1) == NULL);
	g = prepare_file(p, 100, 75, false, 200 * 150);
	CHECK(g != NULL);
	free(g);
}

/* ---- Arrange by taps and keys, the layout file after each -------------------------- */

/* CONF (version 1) as Home converts it: the blocks of each page, weights and growing widgets */
#define CONVERTED "[[reading (notes-recent calendar-next)]*2 [favourites*2+ (package-updates sky)]*3] | [all-apps*3+ app-category*2+] | [photo-frame]"
#define NO_SKY "[[reading (notes-recent calendar-next)]*2 [favourites*2+ package-updates]*3] | [all-apps*3+ app-category*2+] | [photo-frame]"
#define FIRST "[reading favourites+] | [all-apps+]"

#define CHECK_LAYOUT(lay, tags) do { char _l[2048], _u[512]; file_layout(_l, sizeof _l, NULL, NULL); \
	uuid_tags(_u, sizeof _u); CHECK_STR(_l, lay); CHECK_STR(_u, tags); } while (0)

static const struct value *edit_row(const struct card *c, const char *label, int *item, int *row)
{
	const struct value *dsc = c->edit_desc;
	for (size_t i = 0; dsc && i < dsc->u.a.n; i++) {
		const struct value *rows = v_map_get(dsc->u.a.v[i], "rows");
		for (size_t k = 0; rows && k < rows->u.a.n; k++) {
			const struct value *lb = v_map_get(rows->u.a.v[k], "label");
			if (lb && lb->t == V_STR && !strcmp(lb->u.s.p, label)) {
				*item = (int)i;
				*row = (int)k;
				return rows->u.a.v[k];
			}
		}
	}
	return NULL;
}

static const char *saved_prop(int idx, const char *key, char *buf, size_t n)
{
	struct home_conf c;
	char err[256], p[2048];
	conf_path(p, sizeof p);
	buf[0] = 0;
	if (conf_load(p, &c, err, sizeof err) && (size_t)idx < c.n) {
		const struct value *v = v_map_get(c.w[idx].props, key);
		if (v && v->t == V_STR)
			snprintf(buf, n, "%s", v->u.s.p);
	}
	conf_free(&c);
	return buf;
}

/* the layout in memory as pages of trees (Arrange works on it before Done writes) */
static void mem_layout(const struct home *h, char *out, size_t n)
{
	size_t l = 0;
	out[0] = 0;
	for (size_t k = 0; k < h->conf.npages; k++) {
		if (k)
			l += (size_t)snprintf(out + l, n - l, " | ");
		fmt_tree(&h->conf, h->conf.pages[k], out, n, &l);
	}
}

static int weight_of(const struct home *h, int card)
{
	for (size_t p = 0; p < h->conf.npages; p++) {
		const struct lnode *it = ln_find(h->conf.pages[p], h->conf.w[card].uuid);
		if (it)
			return it->weight;
	}
	return -1;
}

static char *slurp(const char *path);
static int card_of(const struct home *h, const char *uuid);
static void with_favourites(const char *favs, char *out, size_t n);
static void outside_write(const char *text, bool locked, int *lk);
static bool file_has(const char *what);

#define CHECK_MEM(lay) do { char _m[2048]; mem_layout(&h, _m, sizeof _m); CHECK_STR(_m, lay); } while (0)
#define CHECK_FILE_SAME(text) CHECK_STR(slurp(p), text)

static void arrange(struct zygote *z)
{
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	reset();
	struct home h;
	struct home_io io = { .commit = on_commit };
	home_init(&h, z, &io);
	ui_draw_init();
	home_resize(&h, 702, 771, 1); /* tall enough for the same page area the weights below were worked out for */
	home_appear(&h);
	loop(&h, true, 0, -1, NULL);
	home_paint(&h, true);
	char d[512], p[2048], f0[8192], lay[2048];
	conf_path(p, sizeof p);

	/* the version 1 file Home started with is the version 2 file now, with its pages as trees (once) */
	snprintf(f0, sizeof f0, "%s", slurp(p));
	CHECK(strstr(f0, "version = 2") != NULL && strstr(f0, "[[page]]") != NULL && strstr(f0, "size =") == NULL);
	CHECK_LAYOUT(CONVERTED, "1 2 3 4 5 6 7 8 9");
	CHECK(!h.conf.converted);

	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	CHECK(h.edit && h.arr);
	CHECK(strchr(d, '?') == NULL); /* every changed pixel is in a region */
	CHECK(find_hit(&h, A_FLEX, HO_DONE, NULL) >= 0 && find_hit(&h, A_FLEX, HO_CANCEL, NULL) >= 0);

	/* a tap selects; the bar's Remove is off until then; Escape with nothing changed leaves at once */
	CHECK(!has_fx(&h, UI_FLEX_REMOVE, -1));
	CHECK(select_card(&h, C_NOTES));
	CHECK_INT(arrange_selected(&h), C_NOTES);
	CHECK(has_fx(&h, UI_FLEX_REMOVE, -1));
	/* the tag's settings control is there for a widget that has settings and only for one (the rest is no button) */
	CHECK_INT(has_fx(&h, UI_FLEX_SETTINGS, -1), card_has_settings(&h, &h.cards[C_NOTES]));
	CHECK(select_card(&h, C_READING));
	CHECK_INT(arrange_selected(&h), C_READING);
	CHECK(!arrange_changed(&h));
	home_key(&h, K_ESCAPE);
	home_tick(&h);
	CHECK(!h.edit);
	CHECK_FILE_SAME(f0);

	/* weight: dragging a gap, with nothing selected; nothing is written. Weights are shares: the pair's come to 10 on the
	 * scale that gives them the most steps. A gap whose neighbours already have all they need can't move (Notes and
	 * Calendar fill their row exactly), so the first gap the weights can move is found */
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	CHECK(!h.arr->a.sel);
	UiFlexGapZone gz[UI_FLEX_MAX * 2], g1 = { 0 };
	int ngz = ui_flex_gaps(&h.arr->a, &h.arr->grid, gz, UI_FLEX_MAX * 2), movable = -1, still = -1;
	for (int i = 0; i < ngz; i++) {
		double mid = (gz[i].c0 + gz[i].c1) / 2;
		home_press(&h, h.arr->ox + (gz[i].vertical ? gz[i].c : mid), h.arr->oy + (gz[i].vertical ? mid : gz[i].c));
		const UiFlexGapDrag *gd = &h.arr->a.gap;
		if (h.arr->a.drag == UI_FLEX_DRAG_GAP && gd->pos[0] != gd->pos[gd->n - 1] && movable < 0)
			movable = i;
		if (h.arr->a.drag == UI_FLEX_DRAG_GAP && gd->pos[0] == gd->pos[gd->n - 1] && still < 0)
			still = i;
		home_cancel(&h);
	}
	CHECK(movable >= 0 && still >= 0);
	/* the gap that can't move: dragged, nothing changes and nothing is dirty */
	if (still >= 0) {
		CHECK(drag_gap(&h, &gz[still], 200, 4));
		CHECK(!arrange_changed(&h) && !h.arr->a.dirty);
	}
	if (movable >= 0)
		g1 = gz[movable];
	/* the finger down on a gap that moves: the layout and the weights stay, the divider and weights are shown */
	{
		double mid = (g1.c0 + g1.c1) / 2;
		double px = h.arr->ox + (g1.vertical ? g1.c : mid), py = h.arr->oy + (g1.vertical ? mid : g1.c);
		home_press(&h, px, py);
		CHECK(h.dragging && h.arr->a.drag == UI_FLEX_DRAG_GAP);
		home_motion(&h, px + (g1.vertical ? 70 : 0), py + (g1.vertical ? 0 : 70));
		CHECK(h.arr->a.gap.shown);
		home_paint(&h, true);
		CHECK_MEM(CONVERTED);
		CHECK(!arrange_changed(&h));
		home_cancel(&h);
		CHECK(!h.dragging && !h.arr->a.gap.shown);
	}
	CHECK(drag_gap(&h, &g1, 600, 8));
	CHECK(arrange_changed(&h) && h.arr->a.dirty);
	CHECK(strcmp((mem_layout(&h, lay, sizeof lay), lay), CONVERTED) != 0);
	CHECK_FILE_SAME(f0);
	CHECK(h.arr->a.gap.shown == 0);

	/* a press on a gap that doesn't move is a tap on what is under it */
	char before_tap[2048];
	mem_layout(&h, before_tap, sizeof before_tap);
	CHECK(drag_gap(&h, &g1, 4, 1));
	CHECK_MEM(before_tap);

	/* the tag's controls are the settings control alone: by keys, Tab to the bar's Turned and Enter (the preview) */
	int target = -1;
	for (int t = 0; t < 80 && target < 0; t++) {
		home_key(&h, K_TAB);
		home_tick(&h);
		int idx[MAX_HITS], n = 0;
		for (int i = 0; i < h.nhits; i++)
			if (h.hits[i].focus)
				idx[n++] = i;
		const struct hit *f = h.focus >= 0 && h.focus < n ? &h.hits[idx[h.focus]] : NULL;
		if (f && f->act == A_FLEX && f->a == UI_FLEX_TURN)
			target = h.focus;
	}
	CHECK(target >= 0);
	home_key(&h, K_ENTER);
	home_tick(&h);
	CHECK(h.arr->a.turned);
	home_key(&h, K_ENTER);
	home_tick(&h);
	CHECK(!h.arr->a.turned);
	CHECK_FILE_SAME(f0);
	/* Cancel asks (the weights changed), Discard puts everything back; Arrange opens again on the page as it was */
	CHECK(fx(&h, HO_CANCEL, -1));
	CHECK(h.arr && h.arr->asking);
	CHECK(fx(&h, HO_DISCARD, -1));
	CHECK(!h.edit && !h.arr);
	CHECK_MEM(CONVERTED);
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));

	/* a drag by hand: the selected widget onto another's edge (steps: the marker follows, release drops) */
	CHECK(select_card(&h, C_NOTES));
	int gi = grid_of(&h, C_NOTES), gt = grid_of(&h, C_READING);
	CHECK(gi >= 0 && gt >= 0);
	if (gi >= 0 && gt >= 0) {
		const UiFlexPlaced *from = &h.arr->grid.p[gi], *to = &h.arr->grid.p[gt];
		double fx0 = h.arr->ox + from->x + from->w / 2, fy0 = h.arr->oy + from->y + from->h / 2;
		double tx = h.arr->ox + to->x + to->w / 2, ty = h.arr->oy + to->y + to->h - 6; /* the lower edge of Continue reading */
		home_press(&h, fx0, fy0);
		CHECK(h.dragging);
		for (int k = 1; k <= 6; k++)
			home_motion(&h, fx0 + (tx - fx0) * k / 6, fy0 + (ty - fy0) * k / 6);
		home_paint(&h, true);
		CHECK(h.arr->a.drop_target != NULL); /* the marker shows where it would land */
		CHECK_MEM(CONVERTED);                /* and the layout holds until the release */
		home_release(&h, tx, ty);
		home_tick(&h);
		CHECK(!h.dragging);
		mem_layout(&h, lay, sizeof lay);
		CHECK(strcmp(lay, CONVERTED) != 0);
		CHECK_INT(arrange_selected(&h), C_NOTES); /* no tap followed the drop */
		CHECK(arrange_changed(&h));
	}
	CHECK_FILE_SAME(f0);

	/* a press on the selection that doesn't move is a tap (nothing to drop), and a cancelled drag leaves the layout */
	char dragged[2048];
	mem_layout(&h, dragged, sizeof dragged);
	if (gi >= 0) {
		int g2 = grid_of(&h, C_NOTES);
		const UiFlexPlaced *q = &h.arr->grid.p[g2];
		home_press(&h, h.arr->ox + q->x + q->w / 2, h.arr->oy + q->y + q->h / 2);
		home_motion(&h, h.arr->ox + q->x + q->w / 2 + 40, h.arr->oy + q->y + q->h / 2 + 40);
		home_cancel(&h);
		CHECK(!h.dragging && h.arr->a.drag == 0);
		CHECK_MEM(dragged);
	}

	/* the turned preview: the same page in the other orientation, nothing changes */
	CHECK(fx(&h, UI_FLEX_TURN, -1));
	CHECK(h.arr->a.turned);
	CHECK_MEM(dragged);
	CHECK(fx(&h, UI_FLEX_TURN, -1));
	CHECK(!h.arr->a.turned);

	/* Cancel asks once something changed; Keep editing, then Discard puts everything back */
	CHECK(fx(&h, HO_CANCEL, -1));
	CHECK(h.arr && h.arr->asking);
	CHECK(fx(&h, UI_FLEX_CLOSE, -1));
	CHECK(h.arr && !h.arr->asking);
	home_key(&h, K_ESCAPE); /* Escape is Cancel */
	home_tick(&h);
	CHECK(h.arr && h.arr->asking);
	CHECK(fx(&h, HO_DISCARD, -1));
	CHECK(!h.edit && !h.arr);
	CHECK_LAYOUT(CONVERTED, "1 2 3 4 5 6 7 8 9");
	CHECK_FILE_SAME(f0);
	CHECK_MEM(CONVERTED);

	/* pages: swap the shown page with the next, add one, and Done writes it all at once */
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	CHECK(fx(&h, HO_PAGE_SWAP, 1));
	CHECK_INT(h.page, 1);
	CHECK_MEM("[all-apps*3+ app-category*2+] | [[reading (notes-recent calendar-next)]*2 [favourites*2+ (package-updates sky)]*3] | [photo-frame]");
	CHECK(fx(&h, HO_PAGE_SWAP, -1));
	CHECK_INT(h.page, 0);
	CHECK_MEM(CONVERTED);
	CHECK(fx(&h, HO_PAGE_NEW, -1));
	CHECK_INT(h.page, 1);
	CHECK_INT((int)h.arr->npages, 4);
	CHECK_FILE_SAME(f0);
	/* an empty page is allowed while arranging and closes up on Done */
	CHECK(arr_done(&h));
	CHECK(!h.edit);
	CHECK_LAYOUT(CONVERTED, "1 2 3 4 5 6 7 8 9");
	CHECK_INT((int)h.conf.npages, 3);

	/* remove: All apps too; the gallery offers it again. Nothing is on the disk before Done */
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	remove_card(&h, C_ALL, d, sizeof d);
	CHECK_MEM("[[reading (notes-recent calendar-next)]*2 [favourites*2+ (package-updates sky)]*3] | [app-category*2+] | [photo-frame]");
	CHECK_FILE_SAME(f0);
	CHECK_INT(h.ncards, 8);
	int row = gallery_row(&h, "home/all-apps");
	CHECK(row >= 0);
	add_from_gallery(&h, row, d, sizeof d);
	CHECK(h.sheet == SHEET_NONE);
	CHECK_INT(h.ncards, 9);
	CHECK_INT(arrange_selected(&h), 8); /* the new widget is selected, in the same row or column as the one before */
	CHECK(act(&h, A_FLEX, UI_FLEX_ADD, d, sizeof d));
	CHECK(find_hit(&h, A_SHEET_OUTSIDE, -1, NULL) >= 0);
	CHECK(!has_fx(&h, HO_ADD_ROW, row)); /* on Home: a check, no button */
	home_key(&h, K_ESCAPE);
	home_tick(&h);
	CHECK(h.sheet == SHEET_NONE && h.edit);

	/* a widget's settings in Arrange apply at once to the layout in memory, to the file at Done */
	static const char CATU[] = "00000000-0000-4000-8000-000000000008";
	int cat_i = card_of(&h, CATU);
	CHECK(cat_i >= 0);
	CHECK(select_card(&h, cat_i));
	CHECK(fx(&h, UI_FLEX_SETTINGS, -1));
	CHECK(h.sheet == SHEET_SETTINGS && h.sheet_card == cat_i);
	settle(&h);
	int item = -1, orow = -1;
	const struct value *office = edit_row(&h.cards[cat_i], "Office", &item, &orow);
	CHECK(office && !v_map_get(office, "selected"));
	CHECK(find_hit(&h, A_SET_ROW, item, NULL) >= 0);
	CHECK(tap_ab(&h, A_SET_ROW, item, orow));
	char b[64];
	CHECK_STR(saved_prop(7, "category", b, sizeof b), "Games"); /* on disk (its place there): still Games */
	loop(&h, true, 1500, -1, NULL);
	const struct value *cat = v_map_get(h.cards[cat_i].props, "category");
	CHECK(cat && cat->t == V_STR && !strcmp(cat->u.s.p, "Office"));
	home_key(&h, K_ESCAPE);
	home_tick(&h);

	/* Done writes the arrangement and the settings together */
	CHECK(arr_done(&h));
	CHECK(!h.edit);
	CHECK_STR(saved_prop(cat_i, "category", b, sizeof b), "Office");
	mem_layout(&h, lay, sizeof lay);
	{
		char fl[2048];
		file_layout(fl, sizeof fl, NULL, NULL);
		CHECK_STR(fl, lay);
	}

	/* an outside change of the favourites while Arrange is open: the file stays as it is until Done,
	 * and Done keeps both (Home's arrangement, Settings' favourites) */
	char before_done[8192], text[8192];
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	remove_card(&h, C_SKY, d, sizeof d);
	snprintf(before_done, sizeof before_done, "%s", slurp(p));
	with_favourites("\"foot\", \"koreader\"", text, sizeof text);
	outside_write(text, false, NULL);
	loop(&h, true, 1500, -1, NULL);
	CHECK_STR(slurp(p), text);                       /* what Settings wrote, not Home's arrangement */
	CHECK(strstr(slurp(p), "user/sky") != NULL);     /* Home hasn't written anything */
	CHECK(h.edit && home_is_fav(&h, "foot"));        /* the favourites are taken in at once */
	CHECK_INT(h.ncards, 8);
	CHECK(arr_done(&h));
	CHECK(!file_has("sky"));
	CHECK(home_is_fav(&h, "foot") && !home_is_fav(&h, "org.gnome.Calendar"));
	{
		struct home_conf c;
		char err[256];
		CHECK(conf_load(p, &c, err, sizeof err));
		CHECK(c.nfav == 2 && !strcmp(c.favourites[0], "foot"));
		conf_free(&c);
	}
	(void)before_done;

	/* the page doesn't fit: Done is off, says by how much, and works again once it fits */
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	int adds = 0;
	for (; adds < 8 && h.arr->bad_page < 0; adds++) {
		CHECK(select_card(&h, C_READING));
		add_from_gallery(&h, gallery_row(&h, "home/app-category"), d, sizeof d);
		if (h.sheet == SHEET_SETTINGS) {
			home_key(&h, K_ESCAPE);
			home_tick(&h);
		}
		home_paint(&h, true);
	}
	CHECK(h.arr->bad_page >= 0 && h.arr->bad_deficit > 0);
	char file_now[8192];
	snprintf(file_now, sizeof file_now, "%s", slurp(p));
	CHECK(!has_fx(&h, HO_DONE, -1)); /* drawn dashed, no target */
	CHECK(!arrange_act(&h, HO_DONE, 0) || h.arr != NULL);
	CHECK(h.arr != NULL); /* refused */
	CHECK_STR(slurp(p), file_now);
	CHECK(h.arr->bad_page >= 0);
	for (int k = 0; k < adds && h.arr->bad_page >= 0; k++) {
		CHECK(select_card(&h, (int)h.conf.n - 1));
		CHECK(fx(&h, UI_FLEX_REMOVE, -1));
		home_paint(&h, true);
	}
	CHECK(h.arr->bad_page < 0);
	CHECK(arr_done(&h));
	CHECK(!h.edit);

	/* leaving Arrange by hiding Home keeps it open (the layout is not applied) */
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	CHECK(select_card(&h, C_NOTES));
	CHECK(fx(&h, UI_FLEX_REMOVE, -1));
	home_key(&h, K_ESCAPE);
	home_tick(&h);
	CHECK(h.arr && h.arr->asking);
	CHECK(fx(&h, HO_DISCARD, -1));
	CHECK(!h.edit);
	home_free(&h);
}

/* ---- the shared layout against the design's boards ------------------------------------ */

/* the tree of a fixture case (preorder) as the library's plain tree, with each widget's declared sizes */
static UiFlexNode *h2_tree(const struct h2_case *c, int *at)
{
	const struct h2_node *n = &c->nodes[(*at)++];
	UiFlexNode *f = ui_flex_node_new(n->kind);
	f->land = n->land;
	f->weight = n->weight;
	f->grow = n->grow;
	if (n->kind == UI_FLEX_ITEM) {
		f->item = (void *)n->id;
		f->min_w = n->mw;
		f->need_w = n->nw;
		f->min_h = n->mh;
		f->need_h = n->nh;
		return f;
	}
	for (int i = 0; i < n->nc; i++)
		f->c[f->nc++] = h2_tree(c, at);
	return f;
}

/* Home's layout (the shared one, through the same call Home makes) gives the design's rectangles for the
 * design's pages: p1, p2, p3 and the arranging variants, upright and turned */
static void start(struct home *h, struct zygote *z);
static void check_pages_fit(struct home *h);

static void board_rects(void)
{
	for (size_t k = 0; k < sizeof H2_CASES / sizeof *H2_CASES; k++) {
		const struct h2_case *c = &H2_CASES[k];
		int at = 0;
		UiFlexNode *root = h2_tree(c, &at);
		UiFlexPlain plain = { root };
		UiFlexGrid g;
		ui_flex_solve(&ui_flex_plain_ops, &plain, c->w, c->h, c->land, NULL, &g);
		CHECK_INT(g.n, c->nr);
		for (int i = 0; i < g.n && i < c->nr; i++) {
			const char *id = (const char *)((const UiFlexNode *)g.p[i].n)->item;
			const struct h2_rect *r = &c->rects[i];
			bool same = !strcmp(id, r->id) && fabs(g.p[i].x - r->x) < 1.01 && fabs(g.p[i].y - r->y) < 1.01 &&
				    fabs(g.p[i].w - r->w) < 1.01 && fabs(g.p[i].h - r->h) < 1.01;
			if (!same)
				fprintf(stderr, "%s: %s: got %.0f,%.0f %.0fx%.0f, board %.0f,%.0f %.0fx%.0f\n", c->name, r->id, g.p[i].x,
					g.p[i].y, g.p[i].w, g.p[i].h, r->x, r->y, r->w, r->h);
			CHECK(same);
		}
		CHECK_INT(g.short_ != 0, c->short_);
		if (c->short_)
			CHECK(fabs(g.deficit - c->deficit) < 1.01);
		ui_flex_node_free(root);
	}
}

/* every page fits the design's screens, upright and turned (FR-004), and no widget is under its least */
static void check_pages_fit(struct home *h)
{
	int w0 = h->W, h0 = h->H;
	for (int turned = 0; turned < 2; turned++) {
		for (int land = 0; land < 2; land++) {
			home_resize(h, land ? 936 : 702, land ? 702 : 884, 1);
			double tw, th;
			ui_flex_turned_size(h->W, h->H, SYS_BAR, &tw, &th);
			struct rect pr = turned ? scene_page_rect(h, (int)lround(tw), (int)lround(th)) : scene_page_rect(h, h->W, h->H);
			bool up = (h->W > h->H) ^ turned;
			for (int p = 0; p < (int)h->conf.npages; p++) {
				UiFlexNode *t = arrange_page_tree(h, p);
				UiFlexGrid g;
				arrange_solve(h, t, pr.w, pr.h, up, &g);
				if (g.short_)
					fprintf(stderr, "page %d %s %s: short by %.0f\n", p + 1, land ? "landscape" : "portrait",
						turned ? "turned" : "upright", g.deficit);
				CHECK(!g.short_);
				for (int i = 0; i < g.n; i++) {
					struct node_sizes sz;
					int ci = conf_find(&h->conf, (const char *)((const UiFlexNode *)g.p[i].n)->item);
					arrange_card_sizes(h, ci, up, pr.w, &sz);
					CHECK(g.p[i].w >= sz.min_w - 1 && g.p[i].h >= sz.min_h - 1);
					bool in = g.p[i].x >= 0 && g.p[i].y >= 0 && g.p[i].x + g.p[i].w <= pr.w + 1e-6 && g.p[i].y + g.p[i].h <= pr.h + 1e-6;
					CHECK(in); /* a place never leaves its page */
				}
				ui_flex_node_free(t);
			}
		}
	}
	home_resize(h, w0, h0, 1);
}

/* the pages Home makes of a version 1 file fit */
static void converted_pages_fit(struct zygote *z)
{
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	reset();
	struct home h;
	start(&h, z);
	CHECK_INT((int)h.conf.npages, 3);
	check_pages_fit(&h);
	home_free(&h);
}

/* ---- the layout file shared with Settings ------------------------------------------- */

static char *slurp(const char *path)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return NULL;
	static char b[65536];
	size_t n = fread(b, 1, sizeof b - 1, f);
	fclose(f);
	b[n] = 0;
	return b;
}

/* the file with its favourites replaced, as Settings writes it: every other line as it was */
static void with_favourites(const char *favs, char *out, size_t n)
{
	char p[2048];
	conf_path(p, sizeof p);
	const char *t = slurp(p), *a = t ? strstr(t, "favourites = [") : NULL, *b = a ? strchr(a, ']') : NULL;
	if (!b) {
		snprintf(out, n, "no favourites in the file");
		return;
	}
	snprintf(out, n, "%.*sfavourites = [%s]%s", (int)(a - t), t, favs, b + 1);
}

/* Settings' write: a temporary file beside it, renamed over; with the lock (left held when lk) or without */
static void outside_write(const char *text, bool locked, int *lk)
{
	char p[2048], tmp[2200];
	conf_path(p, sizeof p);
	snprintf(tmp, sizeof tmp, "%s/.home.conf.settings", T);
	int fd = locked ? conf_lock(p, -1) : -1;
	CHECK(!locked || fd >= 0);
	put(tmp, text);
	CHECK(rename(tmp, p) == 0);
	if (lk)
		*lk = fd;
	else
		conf_unlock(fd);
}

/* the layout file, changed by hand: f(c) edits it, then it is written outside */
static void outside_edit(void (*f)(struct home_conf *c, const char *arg), const char *arg)
{
	struct home_conf c;
	char err[256], p[2048];
	size_t len;
	conf_path(p, sizeof p);
	CHECK(conf_load(p, &c, err, sizeof err));
	f(&c, arg);
	char *text = conf_format(&c, &len, err, sizeof err);
	CHECK(text != NULL);
	if (text)
		outside_write(text, true, NULL);
	free(text);
	conf_free(&c);
}

static void drop_widget(struct home_conf *c, const char *ref)
{
	for (size_t i = 0; i < c->n; i++)
		if (!strcmp(c->w[i].widget, ref)) {
			conf_remove(c, i);
			return;
		}
}

static void category_office(struct home_conf *c, const char *uuid)
{
	int i = conf_find(c, uuid);
	if (i >= 0)
		v_map_set(c->w[i].props, "category", v_str("Office"));
}

static int card_of(const struct home *h, const char *uuid)
{
	return conf_find(&h->conf, uuid);
}

static void shared(struct zygote *z)
{
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	reset();
	struct home h;
	struct home_io io = { .commit = on_commit };
	home_init(&h, z, &io);
	ui_draw_init();
	home_resize(&h, 702, 884, 1);
	home_appear(&h);
	settle(&h);
	char p[2048], text[8192], d[512];
	conf_path(p, sizeof p);

	/* Settings changes favourites without the lock: Home reloads, only Favourite apps redraws */
	int c0 = h.commits, r0 = h.reloads;
	with_favourites("\"foot\", \"koreader\", \"firefox-esr\"", text, sizeof text);
	outside_write(text, false, NULL);
	loop(&h, true, 1500, -1, NULL);
	CHECK_INT(h.reloads, r0 + 1);
	CHECK_INT(h.commits, c0 + 1);
	damage_names(&h, d, sizeof d);
	/* the card, and the cards its new height (8 apps are two rows, 3 are one) moves */
	CHECK(strstr(d, "card3") != NULL && strchr(d, '?') == NULL);
	CHECK(home_is_fav(&h, "foot") && !home_is_fav(&h, "org.gnome.Calendar"));
	CHECK_STR(h.conf.favourites[0], "foot");
	CHECK_INT(h.page, 0);
	CHECK_STR(slurp(p), text); /* Home doesn't write it back */

	/* and with the lock still held: the reload doesn't wait for it */
	int lk = -1;
	c0 = h.commits;
	with_favourites("\"foot\", \"koreader\", \"firefox-esr\", \"org.gnome.Calendar\"", text, sizeof text);
	outside_write(text, true, &lk);
	loop(&h, true, 1500, -1, NULL);
	CHECK_INT(h.reloads, r0 + 2);
	CHECK_INT(h.commits, c0 + 1);
	damage_names(&h, d, sizeof d);
	CHECK_STR(d, "card3");
	CHECK(home_is_fav(&h, "org.gnome.Calendar"));
	conf_unlock(lk);

	/* Home's write can't have Settings' lock (held 1.5 s): the change shows at once, input isn't held
	 * up, and home_tick writes it when the lock is free, keeping Settings' favourites and its own change */
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	settle(&h);
	remove_card(&h, C_SKY, d, sizeof d);
	char lockp[2100], tmp[2200];
	snprintf(lockp, sizeof lockp, "%s.lock", p);
	snprintf(tmp, sizeof tmp, "%s/.home.conf.settings", T);
	with_favourites("\"koreader\"", text, sizeof text);
	size_t tl = strlen(text);
	int pfd[2];
	CHECK(pipe(pfd) == 0);
	pid_t kid = fork();
	if (kid == 0) {
		/* only system calls here: the parent has threads */
		int fd = open(lockp, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
		if (fd < 0 || flock(fd, LOCK_EX))
			_exit(1);
		if (write(pfd[1], "y", 1) != 1)
			_exit(1);
		struct timespec ts = { 1, 500 * 1000000L };
		nanosleep(&ts, NULL);
		int t = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
		if (t < 0 || write(t, text, tl) != (ssize_t)tl || fsync(t) || close(t) || rename(tmp, p))
			_exit(1);
		_exit(0); /* exit releases the lock */
	}
	char y = 0;
	CHECK(read(pfd[0], &y, 1) == 1 && y == 'y');
	long long t0 = ms();
	CHECK(arr_done(&h)); /* Done writes: the lock is held, so the write waits */
	long long waited = ms() - t0;
	CHECK(!h.edit && !h.arr);
	CHECK(waited < 1000); /* CONF_LOCK_WAIT_MS, not the holder's 1.5 s (generous: a busy host) */
	CHECK(h.save_pending);
	CHECK(strstr(slurp(p), "favourites = [\"foot\", \"koreader\", \"firefox-esr\", \"org.gnome.Calendar\"]") != NULL);
	for (int i = 0; i < 100 && h.save_pending; i++)
		loop(&h, true, 100, -1, NULL);
	int st = -1;
	waitpid(kid, &st, 0);
	close(pfd[0]);
	close(pfd[1]);
	CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
	CHECK(!h.save_pending);
	CHECK(ms() - t0 >= 1000); /* it was written after the holder let go, not before */
	CHECK_LAYOUT(NO_SKY, "1 2 3 4 5 7 8 9");
	struct home_conf c;
	char err[256];
	CHECK(conf_load(p, &c, err, sizeof err));
	CHECK(c.nfav == 1 && !strcmp(c.favourites[0], "koreader"));
	conf_free(&c);
	CHECK(h.conf.nfav == 1 && !home_is_fav(&h, "foot"));
	settle(&h);

	/* a broken file from outside: Home stays as it is and doesn't write over it, not even after a change */
	static const char BROKEN[] = "version = 1\nfavourites = 3\n";
	char aside[2100];
	snprintf(aside, sizeof aside, "%s.broken", p);
	int f0 = h.conf_refused;
	c0 = h.commits;
	r0 = h.reloads;
	outside_write(BROKEN, false, NULL);
	loop(&h, true, 1500, -1, NULL);
	CHECK_INT(h.conf_refused, f0 + 1);
	CHECK_INT(h.reloads, r0);
	CHECK_INT(h.commits, c0);
	CHECK_INT(h.ncards, 8);
	CHECK(access(aside, F_OK) != 0);
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	remove_card(&h, 4, d, sizeof d); /* Updates */
	CHECK(arr_done(&h));
	CHECK_INT(h.ncards, 7);
	CHECK_STR(slurp(p), BROKEN);
	CHECK_INT(h.conf_refused, f0 + 2);
	/* a newer version: the same */
	outside_write("version = 3\nsomething = \"new\"\n", false, NULL);
	loop(&h, true, 300, -1, NULL);
	CHECK_INT(h.conf_refused, f0 + 3);
	CHECK_STR(slurp(p), "version = 3\nsomething = \"new\"\n");
	/* mended (the last good file, with favourites changed): Home takes the favourites, then
	 * writes the change it kept */
	struct home_conf good;
	CHECK(conf_parse(h.disk_text, h.disk_len, &good, err, sizeof err));
	free(good.favourites[0]);
	good.favourites[0] = strdup("foot");
	size_t gl;
	char *gt = conf_format(&good, &gl, err, sizeof err);
	outside_write(gt, true, NULL);
	free(gt);
	conf_free(&good);
	loop(&h, true, 1500, -1, NULL);
	CHECK_INT(h.reloads, r0 + 1);
	CHECK(home_is_fav(&h, "foot") && !home_is_fav(&h, "koreader"));
	CHECK_LAYOUT("[[reading (notes-recent calendar-next)]*2 favourites*2+] | [all-apps*3+ app-category*2+] | [photo-frame]",
		     "1 2 3 4 7 8 9");
	CHECK(conf_load(p, &c, err, sizeof err));
	CHECK(c.nfav == 1 && !strcmp(c.favourites[0], "foot"));
	conf_free(&c);

	/* widgets changed outside while Arrange shows a widget's settings: they wait until Arrange closes
	 * (FR-031); Cancel then takes them in */
	static const char CAT[] = "00000000-0000-4000-8000-000000000008";
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	CHECK(select_card(&h, card_of(&h, CAT)));
	CHECK(fx(&h, UI_FLEX_SETTINGS, -1));
	settle(&h);
	CHECK(h.sheet == SHEET_SETTINGS);
	int ncards = (int)h.ncards;
	outside_edit((void (*)(struct home_conf *, const char *))drop_widget, "system/notes-recent");
	loop(&h, true, 1500, -1, NULL);
	CHECK_INT(h.ncards, ncards);                /* not yet */
	CHECK(h.edit && h.sheet == SHEET_SETTINGS); /* nothing moved under the sheet */
	CHECK(h.pending_outside);
	home_key(&h, K_ESCAPE); /* the sheet */
	home_tick(&h);
	CHECK(fx(&h, HO_CANCEL, -1)); /* nothing changed: Cancel leaves at once */
	CHECK(!h.edit);
	CHECK_INT(h.ncards, ncards - 1);            /* the removed widget is gone */
	CHECK(!h.pending_outside);
	CHECK(h.page >= 0 && h.page < (int)h.conf.npages);
	/* its settings changed outside: the card follows */
	outside_edit((void (*)(struct home_conf *, const char *))category_office, CAT);
	loop(&h, true, 1500, -1, NULL);
	settle(&h);
	const struct value *cat = v_map_get(h.cards[card_of(&h, CAT)].props, "category");
	CHECK(cat && cat->t == V_STR && !strcmp(cat->u.s.p, "Office"));
	/* and removed outside while its sheet is open (browse has no sheet for it: the card goes) */
	outside_edit((void (*)(struct home_conf *, const char *))drop_widget, "home/app-category");
	loop(&h, true, 1500, -1, NULL);
	CHECK_INT(h.ncards, ncards - 2);
	CHECK(h.sheet == SHEET_NONE && !h.edit);
	CHECK(h.page >= 0 && h.page < (int)h.conf.npages);
	home_free(&h);
}

/* ---- a first start on a file Settings made ----------------------------------------- */

static void first_start(struct zygote *z)
{
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	reset();
	char p[2048], d[512];
	conf_path(p, sizeof p);
	/* Settings' favourites page was used before Home ever ran: only version and favourites */
	put(p, "version = 1\nfavourites = [\"foot\"]\n");
	struct home h;
	struct home_io io = { .commit = on_commit };
	home_init(&h, z, &io);
	ui_draw_init();
	home_resize(&h, 702, 884, 1);
	home_appear(&h);
	settle(&h);
	CHECK_LAYOUT(FIRST, "new new new");
	check_pages_fit(&h); /* the first layout fits a screen upright and turned */
	CHECK(h.conf.nfav == 1 && home_is_fav(&h, "foot"));
	CHECK(strstr(slurp(p), "favourites = [\"foot\"]") != NULL);

	/* Settings writes such a file again (say after the user deleted it): Home's widgets stay */
	outside_write("version = 1\nfavourites = [\"koreader\"]\n", true, NULL);
	loop(&h, true, 1500, -1, NULL);
	CHECK(home_is_fav(&h, "koreader") && !home_is_fav(&h, "foot"));
	CHECK_INT(h.ncards, 3);
	CHECK_LAYOUT(FIRST, "new new new");
	CHECK(strstr(slurp(p), "favourites = [\"koreader\"]") != NULL);

	/* everything removed: the file says so, and the next start doesn't lay Home out again */
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	for (int i = 0; i < 3; i++)
		remove_card(&h, 0, d, sizeof d);
	CHECK(arr_done(&h));
	CHECK_INT(h.ncards, 0);
	CHECK(strstr(slurp(p), "\nwidget = []\n") != NULL);
	home_free(&h);
	home_init(&h, z, &io);
	CHECK_INT(h.conf.n, 0);
	CHECK(h.conf.nfav == 1);
	home_free(&h);
}

/* ---- the layout file: gone, not readable, not writable ---------------------------- */

static void start(struct home *h, struct zygote *z)
{
	struct home_io io = { .commit = on_commit };
	home_init(h, z, &io);
	ui_draw_init();
	home_resize(h, 702, 884, 1);
	home_appear(h);
	settle(h);
}

static bool file_has(const char *what)
{
	char lay[2048];
	file_layout(lay, sizeof lay, NULL, NULL);
	return strstr(lay, what) != NULL;
}

/* home.conf removed from outside: Home keeps its layout, writes the file again at its next change */
static void conf_removed(struct zygote *z)
{
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	reset();
	struct home h;
	start(&h, z);
	char p[2048], d[512];
	conf_path(p, sizeof p);
	unlink(p);
	loop(&h, true, 1000, -1, NULL);
	CHECK(access(p, F_OK) != 0); /* not written back on its own */
	CHECK_INT(h.ncards, 9);
	CHECK_INT(h.reloads, 0);
	CHECK_INT(h.conf_refused, 0);
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	remove_card(&h, C_SKY, d, sizeof d);
	CHECK(arr_done(&h));
	CHECK_INT(h.ncards, 8);
	CHECK_LAYOUT(NO_SKY, "1 2 3 4 5 7 8 9");
	CHECK(h.conf.nfav == 8 && home_is_fav(&h, "koreader"));
	CHECK(strstr(slurp(p), "favourites = [\"koreader\"") != NULL);
	home_free(&h);
}

/* a file Home can't read when it starts is left alone: no .broken, nothing written over it */
static void bad_start(struct zygote *z)
{
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	char p[2048], aside[2100], d[512], err[256];
	conf_path(p, sizeof p);
	snprintf(aside, sizeof aside, "%s.broken", p);
	static const char *const bad[] = { "version = 1\nfavourites = 3\n", "version = 3\nsomething = \"new\"\n" };
	for (int k = 0; k < 2; k++) {
		reset();
		put(p, bad[k]);
		unlink(aside);
		struct home h;
		start(&h, z);
		CHECK_INT(h.ncards, 0);
		CHECK(h.conf.read_only);
		CHECK(access(aside, F_OK) != 0);
		CHECK_STR(slurp(p), bad[k]);
		/* a change in the meantime isn't written over it */
		CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
		add_from_gallery(&h, gallery_row(&h, "home/all-apps"), d, sizeof d);
		CHECK(arr_done(&h));
		CHECK_INT(h.ncards, 1);
		CHECK_STR(slurp(p), bad[k]);
		/* mended: Home takes the favourites, and writes the widget it kept */
		outside_write("version = 1\nfavourites = [\"foot\"]\n", true, NULL);
		loop(&h, true, 1500, -1, NULL);
		CHECK_INT(h.reloads, 1);
		CHECK(!h.conf.read_only);
		CHECK(home_is_fav(&h, "foot"));
		CHECK_INT(h.ncards, 1);
		CHECK(file_has("all-apps"));
		CHECK(access(aside, F_OK) != 0);
		struct home_conf c;
		CHECK(conf_load(p, &c, err, sizeof err));
		CHECK(c.nfav == 1 && !strcmp(c.favourites[0], "foot") && c.n == 1);
		conf_free(&c);
		home_free(&h);
	}
	/* the same on a file that is mended before anything changes: Home just takes it */
	reset();
	put(p, bad[0]);
	struct home h;
	start(&h, z);
	outside_write(CONF, true, NULL);
	loop(&h, true, 1500, -1, NULL);
	CHECK(!h.conf.read_only);
	CHECK_INT(h.ncards, 9);
	CHECK_STR(slurp(p), CONF);
	home_free(&h);
}

/* both sides changed the same part, and a write that fails */
static void conf_conflicts(struct zygote *z)
{
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	reset();
	struct home h;
	start(&h, z);
	char p[2048], d[512], text[8192], tmpdir[2100];
	conf_path(p, sizeof p);
	snprintf(tmpdir, sizeof tmpdir, "%s.tmp", p);

	/* both changed the widget list: Settings' (the lock held, nothing read yet) and Home's.
	 * Home's wins; the favourites Settings changed are kept */
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	int lk = conf_lock(p, -1);
	CHECK(lk >= 0);
	remove_card(&h, C_SKY, d, sizeof d);
	CHECK(arr_done(&h)); /* Home: no sky; its write waits */
	CHECK(h.save_pending);
	struct home_conf c;
	char err[256];
	CHECK(conf_load(p, &c, err, sizeof err));
	conf_remove(&c, C_CAL); /* Settings' file: no calendar, other favourites */
	free(c.favourites[0]);
	c.favourites[0] = strdup("foot");
	size_t len;
	char *t = conf_format(&c, &len, err, sizeof err);
	conf_free(&c);
	outside_write(t, false, NULL);
	free(t);
	conf_unlock(lk);
	for (int i = 0; i < 50 && h.save_pending; i++)
		loop(&h, true, 100, -1, NULL);
	CHECK(!h.save_pending);
	CHECK_LAYOUT(NO_SKY, "1 2 3 4 5 7 8 9");
	CHECK(file_has("calendar-next") && !file_has("sky"));
	CHECK(home_is_fav(&h, "foot") && !home_is_fav(&h, "koreader"));
	CHECK(conf_load(p, &c, err, sizeof err));
	CHECK(c.nfav == 8 && !strcmp(c.favourites[0], "foot"));
	conf_free(&c);
	settle(&h);

	/* a write that fails (the temporary file can't be made): the change stays pending, is tried again
	 * and logged once; Settings' favourites taken in the same call are what Home last read, so
	 * Settings' next change is not overwritten by them */
	CHECK_INT(mkdir(tmpdir, 0700), 0);
	with_favourites("\"firefox-esr\", \"koreader\"", text, sizeof text);
	outside_write(text, false, NULL);
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	remove_card(&h, C_NOTES, d, sizeof d);
	CHECK(arr_done(&h)); /* Home: no notes, before the file's event is read */
	CHECK(h.save_pending);
	CHECK(home_is_fav(&h, "firefox-esr") && !home_is_fav(&h, "foot")); /* taken in the same call */
	CHECK(file_has("notes-recent"));                                  /* the failed write left the file */
	long long fail_until = h.save_retry_ms;
	CHECK(fail_until > 0);
	with_favourites("\"org.gnome.Calendar\"", text, sizeof text);
	outside_write(text, false, NULL);
	loop(&h, true, 1500, -1, NULL);
	CHECK(home_is_fav(&h, "org.gnome.Calendar") && !home_is_fav(&h, "firefox-esr"));
	CHECK(h.save_pending && file_has("notes-recent")); /* still can't write */
	CHECK_INT(rmdir(tmpdir), 0);
	for (int i = 0; i < 50 && h.save_pending; i++)
		loop(&h, true, 100, -1, NULL);
	CHECK(!h.save_pending);
	CHECK_INT(h.save_retry_ms, 0);
	CHECK(!file_has("notes-recent"));
	CHECK(conf_load(p, &c, err, sizeof err));
	CHECK(c.nfav == 1 && !strcmp(c.favourites[0], "org.gnome.Calendar"));
	conf_free(&c);

	/* a change still waiting when Home exits gets one last try, without waiting for the lock */
	static const char CAL[] = "00000000-0000-4000-8000-000000000003";
	lk = conf_lock(p, -1);
	CHECK(lk >= 0);
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	remove_card(&h, card_of(&h, CAL), d, sizeof d);
	CHECK(arr_done(&h));
	CHECK(h.save_pending);
	CHECK(file_has("calendar-next"));
	conf_unlock(lk);
	home_free(&h);
	CHECK(!file_has("calendar-next"));
}

/* the config folder itself removed, and made again by Home's next write */
static void conf_dir_gone(struct zygote *z)
{
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	char dir[2048], p[2048], d[512], text[8192];
	snprintf(dir, sizeof dir, "%s/conf-dir", T);
	snprintf(p, sizeof p, "%s/home.conf", dir);
	sh("rm -rf '%s' && mkdir -p '%s'", dir, dir);
	setenv("GLASSINE_HOME_CONF", p, 1);
	reset();
	put(p, CONF);
	struct home h;
	start(&h, z);
	CHECK(h.wd_conf >= 0);
	sh("rm -rf '%s'", dir);
	loop(&h, true, 300, -1, NULL);
	CHECK(h.wd_conf < 0); /* its watch ended with the folder */
	CHECK(act(&h, A_ARRANGE, -1, d, sizeof d));
	remove_card(&h, C_SKY, d, sizeof d);
	CHECK(arr_done(&h));
	CHECK(access(p, F_OK) == 0); /* the folder and file are made again */
	CHECK(h.wd_conf >= 0);
	/* and Settings' write there is seen again */
	snprintf(text, sizeof text, "%s", slurp(p));
	char *a = strstr(text, "favourites = [");
	CHECK(a != NULL);
	if (a) {
		char out[8192];
		char *b = strchr(a, ']');
		snprintf(out, sizeof out, "%.*sfavourites = [\"foot\"]%s", (int)(a - text), text, b + 1);
		char tmp[2200];
		snprintf(tmp, sizeof tmp, "%s/.home.conf.settings", dir);
		put(tmp, out);
		CHECK(rename(tmp, p) == 0);
		loop(&h, true, 1500, -1, NULL);
		CHECK(home_is_fav(&h, "foot") && !home_is_fav(&h, "koreader"));
	}
	home_free(&h);
	snprintf(text, sizeof text, "%s/home.conf", T);
	setenv("GLASSINE_HOME_CONF", text, 1);
}


/* ---- widget modules: a card that changes by itself, and the ones that fail ---------- */

static void module_cards(struct zygote *z)
{
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	char mods[2048], conf[2048], old_mods[2048];
	snprintf(old_mods, sizeof old_mods, "%s", getenv("GLASSINE_HOME_MODULES"));
	snprintf(mods, sizeof mods, "%s/out/testmod", top);
	snprintf(conf, sizeof conf, "%s/home.conf", T);
	setenv("GLASSINE_HOME_MODULES", mods, 1);
	put(conf, "version = 1\n"
		  "[[widget]]\nuuid = \"00000000-0000-4000-8000-0000000000a1\"\nwidget = \"module/counter\"\nsize = 1\n"
		  "[[widget]]\nuuid = \"00000000-0000-4000-8000-0000000000a2\"\nwidget = \"module/initfail\"\nsize = 1\n"
		  "[[widget]]\nuuid = \"00000000-0000-4000-8000-0000000000a3\"\nwidget = \"module/nosym\"\nsize = 1\n"
		  "[[widget]]\nuuid = \"00000000-0000-4000-8000-0000000000a4\"\nwidget = \"module/major2\"\nsize = 1\n");
	struct home h;
	start(&h, z);
	CHECK_INT(h.ncards, 4);
	/* a module that fails to start leaves a card that says why, and Home goes on */
	CHECK(h.cards[0].inst != NULL);
	CHECK(h.cards[1].inst == NULL && h.cards[1].mod && strstr(h.cards[1].fail, "no display for this"));
	CHECK(h.cards[2].inst == NULL && strstr(h.cards[2].fail, "no ghm_module_entry"));
	CHECK(h.cards[3].inst == NULL && strstr(h.cards[3].fail, "version 2"));
	char d[512];
	/* a tap is handed to the module; its answer "changed" redraws that card and no other */
	CHECK(find_hit(&h, A_MODULE, 0, NULL) >= 0);
	CHECK(find_hit(&h, A_MODULE, 1, NULL) < 0);
	CHECK(act(&h, A_MODULE, 0, d, sizeof d));
	CHECK_STR(d, "card0");
	/* the module's own wake (an interval, a file, Home appearing) says it changed: one partial paint */
	home_appear(&h);
	loop(&h, true, 1500, -1, NULL);
	CHECK(h.cards[0].inst != NULL);
	home_free(&h);
	setenv("GLASSINE_HOME_MODULES", old_mods, 1);
	reset();
}


/* ---- the size of the interface (GlassineOS/shell spec 012) --------------------------- */

/* Home on a panel of 1404 x 1872 device px, 157 x 209 mm, at each interface size, in every
 * voice and both orientations: the canvas is the window's device px; the grid fills the
 * logical size (a smaller size gives the same pages more room, a larger one less); a tap
 * target is never under 7 mm; renders home.size-STEP-VOICE-ORIENT.png. */
static void sizes(struct zygote *z)
{
	static const char *const voices[] = { "white", "editorial", "stationery", "scrapbook" };
	static const int steps[] = { 80, 90, 100, 120 };
	const double density = 1404 / 157.0;
	char tf[1024];
	CHECK(ui_text_size_file(tf, sizeof tf));
	for (int v = 0; v < 4; v++)
		for (int l = 0; l < 2; l++) {
			double area_prev = 1e18;
			for (int k = 0; k < 4; k++) {
				const char *o = l ? "landscape" : "portrait";
				setenv("GLASSINE_HOME_VOICE", voices[v], 1);
				reset();
				struct home h;
				struct home_io io = { .commit = on_commit };
				home_init(&h, z, &io);
				ui_draw_init();
				double F = ui_factor(density, steps[k]);
				int dw = l ? 1872 : 1404, dh = l ? 1404 : 1768;
				home_resize_px(&h, dw, dh, F);
				home_output(&h, "EPD-1", "EPD-1", density);
				home_appear(&h);
				loop(&h, true, 0, -1, NULL);
				home_paint(&h, true);
				loop(&h, true, 0, -1, NULL);
				char name[32];
				snprintf(name, sizeof name, "size-%d", steps[k]);
				save(&h, voices[v], o, name);
				CHECK_INT(cairo_image_surface_get_width(h.cur), dw);
				CHECK_INT(cairo_image_surface_get_height(h.cur), dh);
				CHECK_INT(h.W, (int)lround(dw / F));
				if (steps[k] == 100)
					CHECK(F == 2);
				/* the page area shrinks as the interface grows, and every card sits inside it */
				struct rect pr = scene_page_rect(&h, h.W, h.H);
				CHECK(pr.w * pr.h <= area_prev);
				area_prev = pr.w * pr.h;
				for (int i = 0; i < h.nregions && !h.page_short; i++) /* short: every widget at its least, clipped */
					if (h.regions[i].kind == R_CARD) {
						const struct rect *c = &h.regions[i].r;
						CHECK(c->x >= pr.x - 1e-6 && c->y >= pr.y - 1e-6 && c->x + c->w <= pr.x + pr.w + 1e-6 &&
						      c->y + c->h <= pr.y + pr.h + 1e-6);
					}
				CHECK(fabs(h.mm_per_px - F / density) < 1e-9);
				CHECK(home_touch_min(&h) * h.mm_per_px >= UI_TAP_MM - 1e-9);
				home_free(&h);
			}
		}

	/* the tap minimum at densities from 3 to 25 px/mm, at every step */
	static const double dens[] = { 3, UI_FALLBACK_DENSITY, 8.943, 13, 25 };
	for (int d = 0; d < 5; d++)
		for (int k = 0; k < 4; k++) {
			setenv("GLASSINE_HOME_VOICE", "white", 1);
			reset();
			struct home h;
			struct home_io io = { .commit = on_commit };
			home_init(&h, z, &io);
			double F = ui_factor(dens[d], steps[k]);
			home_resize(&h, 702, 884, F);
			home_output(&h, "X", "X", dens[d]);
			CHECK(home_touch_min(&h) * h.mm_per_px >= UI_TAP_MM - 1e-9);
			home_free(&h);
		}

	/* the text size: read at the start and followed when the file changes; boxes that hold
	 * text grow; renders home.text-150-VOICE-portrait.png */
	sh("mkdir -p \"$(dirname '%s')\"", tf);
	put(tf, "150\n");
	for (int v = 0; v < 4; v++) {
		setenv("GLASSINE_HOME_VOICE", voices[v], 1);
		reset();
		struct home h;
		struct home_io io = { .commit = on_commit };
		home_init(&h, z, &io);
		ui_draw_init();
		home_resize(&h, 702, 884, 2);
		home_output(&h, "EPD-1", "EPD-1", density);
		CHECK(h.text == 1.5);
		home_appear(&h);
		loop(&h, true, 0, -1, NULL);
		home_paint(&h, true);
		loop(&h, true, 0, -1, NULL);
		save(&h, voices[v], "portrait", "text-150");
		if (v == 0) {
			put(tf, "100\n");
			loop(&h, true, 600, -1, NULL);
			CHECK(h.text == 1);
		}
		home_free(&h);
		put(tf, "150\n");
	}
	unlink(tf);

	/* the person's font (GlassineOS/ui spec 006): followed while Home runs (FR-045) */
	char ff[1024];
	CHECK(ui_font_file(ff, sizeof ff));
	unlink(ff);
	setenv("GLASSINE_HOME_VOICE", "white", 1);
	reset();
	struct home h;
	struct home_io io = { .commit = on_commit };
	home_init(&h, z, &io);
	home_resize(&h, 702, 884, 2);
	home_appear(&h);
	loop(&h, true, 0, -1, NULL);
	home_paint(&h, true);
	CHECK_INT(ui_font_get(), UI_FONT_VOICE);
	CHECK_INT(ui_font_write(NULL, UI_FONT_AUTOGRAPH), 0);
	loop(&h, true, 600, -1, NULL);
	home_paint(&h, true);
	CHECK_INT(ui_font_get(), UI_FONT_AUTOGRAPH);
	unlink(ff);
	loop(&h, true, 600, -1, NULL);
	home_paint(&h, true);
	CHECK_INT(ui_font_get(), UI_FONT_VOICE);
	home_free(&h);
}

int main(void)
{
	setup();
	/* the zygote first, before any thread (sandbox.h) */
	struct zygote z, z2; /* z2 for helper_gone, which kills it */
	if (!zygote_start(&z) || !zygote_start(&z2)) {
		perror("zygote");
		return 1;
	}
	static const char *const voices[] = { "white", "editorial", "stationery", "scrapbook" };
	for (int v = 0; v < 4; v++)
		for (int l = 0; l < 2; l++)
			boards(&z, voices[v], l);
	commands(&z);
	in_flight(&z);
	headers();
	image_limits();
	frames_busy();
	touch_targets(&z);
	one_page_no_marks(&z);
	sizes(&z);
	helper_gone(&z2);
	zygote_stop(&z2);
	arrange(&z);
	shared(&z);
	first_start(&z);
	conf_removed(&z);
	bad_start(&z);
	conf_conflicts(&z);
	conf_dir_gone(&z);
	module_cards(&z);
	board_rects();
	converted_pages_fit(&z);
	zygote_stop(&z);
	printf("renders in out/renders/\n");
	return t_done("home");
}
