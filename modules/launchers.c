// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Home's own app widgets as modules, through the public interface only
 * (glassine-home/module.h): Favourite apps (LAUNCH_FAV), All apps (LAUNCH_ALL) and
 * App category (LAUNCH_CAT). The same source is built three times, one per widget.
 *
 * Each shows as many apps as its card holds (as many to a row as the width allows),
 * pages the rest with its own pager (in the card's header), opens an app on a tap and
 * asks for the app menu on a hold.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/i18n.h"
#include <glassine-home/module.h>

#define LAUNCH_FAV 0
#define LAUNCH_ALL 1
#define LAUNCH_CAT 2
#ifndef LAUNCH_MODE
#error "build with -DLAUNCH_MODE=0 (favourites), 1 (all apps) or 2 (app category)"
#endif

#define TILE_W 88 /* a tile's width with its gap, design px */

struct tile { struct ghm_rect r; char id[256]; };

/* the tiles of a row in a body of this width */
static int columns(double body_w)
{
	int c = (int)floor((body_w + 8) / TILE_W);
	return c < 1 ? 1 : c;
}

struct inst {
	const struct ghm_host *host;
	struct tile *tiles;
	size_t ntiles, cap;
	struct ghm_rect prev, next;
	bool has_prev, has_next;
	char id[256]; /* the answer's string, until the next call */
};

static double text_h(UiGc *g, const UiFont *f)
{
	double h = 0;
	ui_text_w(g, f, "Ag", &h);
	return h;
}

static double btn_r(const UiVoice *v)
{
	return v->btn.r[0] == UI_HALF ? 22 : v->btn.r[0];
}

static const char *cat_icon(const char *cat)
{
	static const struct { const char *c, *i; } m[] = {
		{ "Reading", "menu_book" }, { "Office", "description" }, { "Education", "school" },
		{ "Games", "sports_esports" }, { "Multimedia", "music_note" }, { "Internet", "public" },
		{ "System", "settings" },
	};
	for (size_t i = 0; i < sizeof m / sizeof *m; i++)
		if (!strcmp(m[i].c, cat))
			return m[i].i;
	return "apps";
}

/* the apps this widget shows */
static size_t card_apps(struct inst *in, struct ghm_app *out, size_t max)
{
	const struct ghm_host *h = in->host;
	size_t n = 0;
#if LAUNCH_MODE == LAUNCH_FAV
	for (size_t i = 0, nf = h->favourite_count(h->ctx); i < nf && n < max; i++) {
		struct ghm_app a;
		const char *id = h->favourite_at(h->ctx, i);
		if (id && h->app_find(h->ctx, id, &a))
			out[n++] = a;
	}
#else
	const char *cat = LAUNCH_MODE == LAUNCH_CAT ? h->setting_str(h->ctx, "category") : NULL;
	for (size_t i = 0, na = h->app_count(h->ctx); i < na && n < max; i++) {
		struct ghm_app a;
		if (h->app_at(h->ctx, i, &a) && (LAUNCH_MODE == LAUNCH_ALL || (cat && !strcmp(a.category, cat))))
			out[n++] = a;
	}
#endif
	return n;
}

static void add_tile(struct inst *in, struct ghm_rect r, const char *id)
{
	if (in->ntiles == in->cap) {
		size_t nc = in->cap ? in->cap * 2 : 32;
		struct tile *t = realloc(in->tiles, nc * sizeof *t);
		if (!t)
			return;
		in->tiles = t;
		in->cap = nc;
	}
	struct tile *t = &in->tiles[in->ntiles++];
	t->r = r;
	snprintf(t->id, sizeof t->id, "%s", id);
}

static void icon_button(const struct ghm_draw *d, struct ghm_rect r, const char *icon, bool enabled)
{
	const UiVoice *v = d->voice;
	ui_box(d->gc, r.x, r.y, r.w, r.h, &v->btn);
	ui_icon_material(d->gc, icon, 22, r.x + r.w / 2, r.y + r.h / 2, enabled ? v->ink : v->rule);
	if (enabled)
		d->hit(d->hit_ctx, r, btn_r(v), 0);
}

static void *m_init(const struct ghm_host *host, char *err, size_t errlen)
{
	struct inst *in = calloc(1, sizeof *in);
	if (!in) {
		snprintf(err, errlen, "out of memory");
		return NULL;
	}
	in->host = host;
	return in;
}

static void m_destroy(void *p)
{
	struct inst *in = p;
	free(in->tiles);
	free(in);
}

static void m_draw(void *p, const struct ghm_draw *d)
{
	struct inst *in = p;
	const struct ghm_host *host = in->host;
	const UiVoice *v = d->voice;
	UiGc *g = d->gc;
	ui_col ink = v->ink, sub = v->sub;
	struct ghm_rect head = d->head, body = d->body;
	double tap_min = d->tap_min;
	in->ntiles = 0;
	in->has_prev = in->has_next = false;
	size_t cap = host->app_count(host->ctx) + 1;
	struct ghm_app *list = malloc(cap * sizeof *list);
	if (!list)
		return;
	size_t n = card_apps(in, list, cap);
	UiFont nf = ui_font_px(&v->appNameFont, 13);
	int rows = (int)floor((d->card.h - 20 - head.h) / ui_grow(94, &nf, 1, 1.3));
	if (rows < 1)
		rows = 1;
	int cols = columns(body.w);
	int per = rows * cols, npg = n ? (int)((n + per - 1) / per) : 1;
	int page = host->page(host->ctx);
	int cl = page >= npg ? npg - 1 : page;
	if (cl < 0)
		cl = 0;
	if (cl != page)
		host->set_page(host->ctx, cl);
	page = cl;
	/* its own pager, in its header */
	if (!d->edit && npg > 1) {
		double cy = head.y + head.h / 2, xr = head.x + head.w;
		double bs = 40 < tap_min ? tap_min : 40;
		char lbl[24];
		snprintf(lbl, sizeof lbl, "%d/%d", page + 1, npg);
		UiFont pf = ui_font_px(&v->pageFont, 13);
		double lw = ui_text_w(g, &pf, lbl, NULL);
		if (lw < 30)
			lw = 30;
		struct ghm_rect nx = { xr - bs, cy - bs / 2, bs, bs };
		icon_button(d, nx, "chevron_right", page + 1 < npg);
		in->next = nx;
		in->has_next = page + 1 < npg;
		ui_text(g, &pf, lbl, nx.x - 4 - lw / 2, cy - text_h(g, &pf) / 2, 1, 0, ink, NULL);
		struct ghm_rect pv = { nx.x - 8 - lw - bs, cy - bs / 2, bs, bs };
		icon_button(d, pv, "chevron_left", page > 0);
		in->prev = pv;
		in->has_prev = page > 0;
	}
	if (!n) {
		UiFont tf = ui_font_px(&v->dateFont, 14);
		const char *msg = LAUNCH_MODE == LAUNCH_FAV ? _("Hold an app and add it to your favourites")
				: LAUNCH_MODE == LAUNCH_CAT ? _("No apps in this category") : _("No apps installed");
		ui_text(g, &tf, msg, body.x, body.y, 0, body.w, sub, NULL);
		free(list);
		return;
	}
	cairo_t *cr = g->cr;
	if (d->edit && g->paint)
		cairo_push_group(cr);
	double tw = (body.w - (cols - 1) * 4) / cols, th = (body.h - (rows - 1) * 4) / rows;
	double nh = text_h(g, &nf), oh = text_h(g, &v->appCatFont);
	const char *menu = host->menu_app(host->ctx);
	for (int k = 0; k < per && (size_t)(page * per + k) < n; k++) {
		const struct ghm_app *a = &list[page * per + k];
		struct ghm_rect t = { body.x + (k % cols) * (tw + 4), body.y + (k / cols) * (th + 4), tw, th };
		bool origin = a->twin && th >= 48 + 5 + nh + oh;
		double block = 48 + 5 + nh + (origin ? oh : 0), top = t.y + (th - block) / 2;
		struct ghm_rect ib = { t.x + (tw - 48) / 2, top, 48, 48 };
		ui_box(g, ib.x, ib.y, 48, 48, &v->btn);
		if (!(a->icon[0] && ui_icon(g, a->icon, 32, ib.x + 24, ib.y + 24, ink)))
			ui_icon_material(g, cat_icon(a->category), 26, ib.x + 24, ib.y + 24, ink);
		ui_text(g, &nf, a->name, t.x + tw / 2, top + 53, 1, tw, ink, NULL);
		if (origin)
			ui_text(g, &v->appCatFont, a->origin[0] ? a->origin : _("Package"), t.x + tw / 2, top + 53 + nh, 1, tw, sub,
				NULL);
		if (menu && !strcmp(menu, a->id))
			ui_stroke_rrect(g, t.x, t.y, t.w, t.h, btn_r(v), 2, ink, 0);
		if (!d->edit) {
			d->hit(d->hit_ctx, t, btn_r(v), GHM_HIT_HOLD);
			add_tile(in, t, a->id);
		}
	}
	if (d->edit && g->paint) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.35);
	}
	free(list);
}

/* the height the body prefers: every app shown, in rows of as many as the width holds */
static bool m_preferred(void *p, double body_w, double *body_h)
{
	struct inst *in = p;
	size_t cap = in->host->app_count(in->host->ctx) + 1;
	struct ghm_app *list = malloc(cap * sizeof *list);
	if (!list)
		return false;
	size_t n = card_apps(in, list, cap);
	free(list);
	int cols = columns(body_w), rows = n ? (int)((n + cols - 1) / cols) : 1;
	*body_h = rows * 94 + (rows - 1) * 4;
	return true;
}

static bool inside(struct ghm_rect r, double x, double y)
{
	return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static struct ghm_action m_tap(void *p, double x, double y)
{
	struct inst *in = p;
	struct ghm_action none = { GHM_NONE, NULL, NULL, NULL };
	for (size_t i = 0; i < in->ntiles; i++)
		if (inside(in->tiles[i].r, x, y)) {
			snprintf(in->id, sizeof in->id, "%s", in->tiles[i].id);
			return (struct ghm_action){ GHM_OPEN_APP, in->id, NULL, NULL };
		}
	int page = in->host->page(in->host->ctx);
	if (in->has_prev && inside(in->prev, x, y)) {
		in->host->set_page(in->host->ctx, page - 1);
		return (struct ghm_action){ GHM_CHANGED, NULL, NULL, NULL };
	}
	if (in->has_next && inside(in->next, x, y)) {
		in->host->set_page(in->host->ctx, page + 1); /* draw clamps */
		return (struct ghm_action){ GHM_CHANGED, NULL, NULL, NULL };
	}
	return none;
}

static struct ghm_action m_hold(void *p, double x, double y)
{
	struct inst *in = p;
	for (size_t i = 0; i < in->ntiles; i++)
		if (inside(in->tiles[i].r, x, y)) {
			snprintf(in->id, sizeof in->id, "%s", in->tiles[i].id);
			return (struct ghm_action){ GHM_APP_MENU, in->id, NULL, NULL };
		}
	return (struct ghm_action){ GHM_NONE, NULL, NULL, NULL };
}

#if LAUNCH_MODE == LAUNCH_CAT
/* the card is named after its category */
static bool m_title(void *p, char *buf, size_t len)
{
	struct inst *in = p;
	const char *c = in->host->setting_str(in->host->ctx, "category");
	if (!c || !*c)
		return false;
	snprintf(buf, len, "%s", c);
	return true;
}

/* a new App category card starts on the first category (A-Z) that has apps */
static void m_initial(const struct ghm_host *h, ghm_set_fn set, void *ud)
{
	const char *best = NULL;
	char keep[64] = "";
	for (size_t i = 0, n = h->app_count(h->ctx); i < n; i++) {
		struct ghm_app a;
		if (h->app_at(h->ctx, i, &a) && a.category && (!best || strcmp(a.category, keep) < 0)) {
			snprintf(keep, sizeof keep, "%s", a.category);
			best = keep;
		}
	}
	if (best)
		set(ud, "category", best);
}
#endif

static const struct ghm_module mod = {
	.abi_major = GHM_ABI_MAJOR,
	.abi_minor = GHM_ABI_MINOR,
	.size = sizeof(struct ghm_module),
	.init = m_init,
	.destroy = m_destroy,
	.draw = m_draw,
	.tap = m_tap,
	.hold = m_hold,
	.preferred = m_preferred,
#if LAUNCH_MODE == LAUNCH_CAT
	.title = m_title,
	.initial_settings = m_initial,
#endif
};

__attribute__((visibility("default"))) const struct ghm_module *ghm_module_entry(void)
{
	return &mod;
}
