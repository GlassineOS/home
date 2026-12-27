// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * The scene: Home's header, the page of cards, Arrange's frame, peeks and buttons,
 * and the sheets (app menu, gallery, a widget's settings), painted with
 * GlassineOS/ui in the current voice. Geometry follows the design's Home screen
 * (logical px); every tappable thing is recorded as a hit, every part that can
 * change on its own as a region (home.h).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <dirent.h>

#include "home.h"
#include "i18n.h"

#define PAD_X 16
#define PAD_TOP 12
#define PAD_BOTTOM 14
#define HEAD_H 52
#define GAP 10
#define TEXT_LH 1.3 /* a line's height over its font size, for boxes that grow with their text */

static UiGc G;
static struct home *H;
static ui_col INK, SUB, PAPER;
static double TAP; /* the least size of a tap target, design px (0: unknown) */
static UiGc LG;    /* the same canvas for the layout pass of the library's chrome: it reports targets, draws nothing */
static UiFlexLook LK;
static UiFlexWords WORDS;

/* ---- small helpers ------------------------------------------------------------- */

static struct hit *hit_add(struct rect r, enum act act, int a, int b, const char *id, bool focus, double radius)
{
	if (H->nhits >= MAX_HITS)
		return NULL;
	struct hit *t = &H->hits[H->nhits++];
	memset(t, 0, sizeof *t);
	t->r = r;
	t->act = act;
	t->a = a;
	t->b = b;
	t->focus = focus;
	t->radius = radius;
	if (id)
		snprintf(t->id, sizeof t->id, "%s", id);
	return t;
}

static void region_add(struct rect r, enum region_kind k, int card)
{
	if (H->nregions < MAX_REGIONS)
		H->regions[H->nregions++] = (struct region){ r, k, card };
}

static UiFont fpx(const UiFont *f, float px)
{
	return ui_font_px(f, px);
}

static double text_h(const UiFont *f)
{
	double h = 0;
	ui_text_w(&G, f, "Ag", &h);
	return h;
}

/* a control's size: the design's, or the least a tap target may be */
static double tap(double d)
{
	return d < TAP ? TAP : d;
}

/* a box of height h that holds a line in f, once the text has grown (the text size, a minimum) */
static double grow(double h, const UiFont *f)
{
	return ui_grow(h, f, 1, TEXT_LH);
}

/* a square control of size d, its right edge at xr, centred on cy */
static struct rect sq(double xr, double cy, double d)
{
	return (struct rect){ xr - d, cy - d / 2, d, d };
}

/* a widget's button: one line of the title style */
static double wbtn_h(void)
{
	return tap(grow(36, &H->v->titleFont));
}

static double btn_r(void)
{
	return H->v->btn.r[0] == UI_HALF ? 22 : H->v->btn.r[0];
}

/* A widget action Home can carry out now: an open whose app is installed (Settings always is). */
static bool action_available(const struct value *a)
{
	const struct value *k = a ? v_map_get(a, "a") : NULL, *app = a ? v_map_get(a, "app") : NULL;
	if (!k || k->t != V_STR || strcmp(k->u.s.p, "open"))
		return true;
	return app && app->t == V_STR && apps_resolve(&H->apps, app->u.s.p);
}

/* a square or pill button of the voice (design: btnBg + btnSh + btnR) */
static void button_box(struct rect r, bool selected)
{
	ui_box(&G, r.x, r.y, r.w, r.h, selected ? &H->v->sel : &H->v->btn);
}

static void icon_button(struct rect r, const char *icon, double px, ui_col fg, bool selected, enum act act, int a, int b,
			bool enabled)
{
	button_box(r, selected);
	ui_icon_material(&G, icon, px, r.x + r.w / 2, r.y + r.h / 2, enabled ? fg : H->v->rule);
	if (enabled)
		hit_add(r, act, a, b, NULL, true, btn_r());
}

/* how an edge is drawn: solid, or by hand in the voice whose cards are (ui_stroke_rrect's) */
static int edge_style(void)
{
	return H->v->card.dashed == 2 ? 2 : 0;
}

/* an outlined control (Arrange's card buttons: 1.5 px border in the colour, no fill) */
static void ctl_button(struct rect r, const char *icon, bool enabled, enum act act, int a)
{
	ui_col c = enabled ? INK : H->v->rule;
	ui_stroke_rrect(&G, r.x, r.y, r.w, r.h, btn_r() > r.h / 2 ? r.h / 2 : btn_r(), 1.5, c, edge_style());
	ui_icon_material(&G, icon, 20, r.x + r.w / 2, r.y + r.h / 2, c);
	if (enabled)
		hit_add(r, act, a, 0, NULL, true, btn_r());
}

static void rounded_clip(cairo_t *cr, struct rect r, double rad)
{
	double x = r.x, y = r.y, w = r.w, h = r.h;
	if (rad > w / 2)
		rad = w / 2;
	if (rad > h / 2)
		rad = h / 2;
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - rad, y + rad, rad, -M_PI / 2, 0);
	cairo_arc(cr, x + w - rad, y + h - rad, rad, 0, M_PI / 2);
	cairo_arc(cr, x + rad, y + h - rad, rad, M_PI / 2, M_PI);
	cairo_arc(cr, x + rad, y + rad, rad, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
	cairo_clip(cr);
}

/* ---- names ----------------------------------------------------------------------- */

/* a widget shipped with Home: its words are Home's, in the device's language */
static bool ours(const struct card *c)
{
	return c->ce ? !strncmp(c->ce->ref, "builtin/", 8) : c->mod && !strncmp(c->mod->ref, "home/", 5);
}

/* the words those widgets write (widgets/, modules/home/) */
static const char *const WIDGET_WORDS[] = {
	N_("Continue reading"), N_("Nothing read yet"), N_("Continue"), N_("Read"), N_("Show apps from"), N_("No apps installed"),
};
static const char *said(const struct card *c, const char *s)
{
	if (!s || !ours(c))
		return s;
	for (size_t i = 0; i < sizeof WIDGET_WORDS / sizeof *WIDGET_WORDS; i++)
		if (!strcmp(s, WIDGET_WORDS[i]))
			return tr(s);
	return s;
}

const char *card_name(const struct home *h, const struct card *c, char *buf, size_t len)
{
	if (card_module_title(c, buf, len))
		return ours(c) ? tr(buf) : buf;
	return c->m ? ours(c) ? tr(c->m->name) : c->m->name : _("Missing widget");
}

static const char *card_icon(const struct card *c)
{
	return c->m && c->m->icon ? c->m->icon : "widgets";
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

/* ---- the header -------------------------------------------------------------------- */

void home_status(const struct home *h, char *title, size_t tlen, char *sub, size_t slen)
{
	time_t t = (time_t)home_now(h);
	struct tm tm;
	localtime_r(&t, &tm);
	i18n_date(title, tlen, _("%A %-d %B"), &tm);
	char hm[16];
	strftime(hm, sizeof hm, "%H:%M", &tm);
	int bat = -1;
	const char *dir = getenv("GLASSINE_HOME_POWER");
	if (!dir || !*dir)
		dir = "/sys/class/power_supply";
	DIR *d = opendir(dir);
	struct dirent *e;
	while (d && bat < 0 && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		char p[1024], ty[32] = "";
		snprintf(p, sizeof p, "%s/%s/type", dir, e->d_name);
		FILE *f = fopen(p, "re");
		if (!f)
			continue;
		if (!fgets(ty, sizeof ty, f))
			ty[0] = 0;
		fclose(f);
		if (strncmp(ty, "Battery", 7))
			continue;
		/* a peripheral's (a gamepad's): its reads ask it over Bluetooth and block */
		snprintf(p, sizeof p, "%s/%s/scope", dir, e->d_name);
		f = fopen(p, "re");
		ty[0] = 0;
		if (f) {
			if (!fgets(ty, sizeof ty, f))
				ty[0] = 0;
			fclose(f);
		}
		if (!strncmp(ty, "Device", 6))
			continue;
		snprintf(p, sizeof p, "%s/%s/capacity", dir, e->d_name);
		f = fopen(p, "re");
		if (f) {
			if (fscanf(f, "%d", &bat) != 1)
				bat = -1;
			fclose(f);
		}
	}
	if (d)
		closedir(d);
	if (bat >= 0)
		snprintf(sub, slen, _("%s · battery %d %%"), hm, bat);
	else
		snprintf(sub, slen, "%s", hm);
}

/* ---- the library's chrome: its targets in a layout pass, then its drawing ---------------- */

static void flex_hit(void *ud, double x, double y, double w, double h, int op, int arg)
{
	struct rect r = { x, y, w, h };
	if (op == HO_ARRANGE)
		hit_add(r, A_ARRANGE, -1, 0, NULL, true, btn_r());
	else if (op == HO_PAGE && !H->edit)
		hit_add(r, A_PAGE_GOTO, arg, 0, NULL, true, btn_r());
	else
		hit_add(r, A_FLEX, op, arg, NULL, true, btn_r());
}

static const UiFlexSink SINK = { flex_hit, NULL };

/* the tap target of Home's rule (48 px, and the least tap size) on the library's controls */
static double touch(void)
{
	return TAP > TOUCH_MIN ? TAP : TOUCH_MIN;
}

static void flex_setup(void)
{
	ui_flex_look(H->v, &LK);
	LK.tag_pitch = LK.tag_h = LK.btn_h = touch();
	LG = G;
	LG.paint = 0;
}

/* a button of the library's: its target (layout pass), then its drawing; its width */
static double fbtn(double x, double y, const char *label, const char *icon, int style, int op, int arg, int align)
{
	ui_flex_btn(&LG, &LK, x, y, label, icon, style, style == 1 ? H->v->accent : INK, style == 1 ? H->v->onAccent : PAPER, op, arg, align, &SINK);
	return ui_flex_btn(&G, &LK, x, y, label, icon, style, style == 1 ? H->v->accent : INK, style == 1 ? H->v->onAccent : PAPER, op, arg, align, NULL);
}

/* the design's icons (home2.js IC), as the library draws icon paths */
#define IC_APP "M4 4h7v7H4z M13 4h7v7h-7z M4 13h7v7H4z M13 16.5h7 M16.5 13v7"
#define IC_CHEV_L "M15 5l-7 7 7 7"
#define IC_CHEV_R "M9 5l7 7-7 7"
#define IC_SWAP_L "M20 12H5 M10 6l-6 6 6 6"
#define IC_SWAP_R "M4 12h15 M14 6l6 6-6 6"
#define IC_PLUS "M12 5v14 M5 12h14"
#define IC_TRASH_P "M5 7h14 M9 7V4h6v3 M7 7l1 13h8l1-13"
#define IC_ROTATE_P "M5 12a7 7 0 107-7 M5 4v5h5"
#define IC_CHECK "M5 13l4 4 10-10"

/* ---- the geometry of the page -------------------------------------------------------------- */

static double header_h(void)
{
	const UiVoice *v = H->v;
	UiFont df = fpx(&v->dateFont, 13);
	return tap(grow(grow(HEAD_H, &v->headFont), &df));
}

/* below the page: only a margin. Arrange's controls are in the header, so the page is the same in browse and Arrange */
static double foot_h(const struct home *h)
{
	return 12;
}

struct rect scene_page_rect(const struct home *h, int W, int Hh)
{
	struct home *sv = H;
	if (!H)
		H = (struct home *)h;
	ui_metrics_voice(h->v, h->mm_per_px, h->text);
	double tp = ui_min_tap();
	double save = TAP;
	TAP = tp;
	double top = PAD_TOP + header_h() + 8 + h->v->headRuleW + 12;
	double bottom = foot_h(h);
	TAP = save;
	H = sv;
	return (struct rect){ PAD_X, top, W - 2 * PAD_X, Hh - top - bottom };
}

double scene_card_chrome(const struct home *h, const struct card *c)
{
	struct home *sv = H;
	if (!H)
		H = (struct home *)h;
	ui_metrics_voice(h->v, h->mm_per_px, h->text);
	double save = TAP;
	TAP = ui_min_tap();
	bool tall = c->mod != NULL;
	double hh = tall ? tap(grow(40, &h->v->lbl)) : grow(24, &h->v->lbl);
	TAP = save;
	H = sv;
	return 16 + hh + 6;
}

/* ‹ 1 2 3 › right-aligned at xr in the header; nothing with fewer than two pages. Returns the width taken (with its gap). */
static const char *other_notice(char *buf, size_t len);
static void foot_sq(struct rect r, const char *icon_path, const char *label, bool here, bool dashed, enum act act, int a,
		    int b);
static double header_pager(double xr, double by)
{
	int np = (int)H->conf.npages;
	H->npages = np < 1 ? 1 : np;
	if (np < 2)
		return 0;
	double d = touch(), total = np * (d + 6) - 6 + 2 * (d + 6), x = xr - total;
	double x0 = x;
	if (H->page > 0)
		foot_sq((struct rect){ x, by, d, d }, IC_CHEV_L, NULL, false, false, A_PAGE_PREV, -1, 0);
	else
		ui_stroke_rrect(&G, x, by, d, d, 8, 1.5, H->v->rule, 1);
	x += d + 6;
	for (int i = 0; i < np; i++, x += d + 6) {
		char l[8];
		snprintf(l, sizeof l, "%d", i + 1);
		foot_sq((struct rect){ x, by, d, d }, NULL, l, i == H->page, false, A_PAGE_GOTO, i, 0);
	}
	if (H->page + 1 < np)
		foot_sq((struct rect){ x, by, d, d }, IC_CHEV_R, NULL, false, false, A_PAGE_NEXT, -1, 0);
	else
		ui_stroke_rrect(&G, x, by, d, d, 8, 1.5, H->v->rule, 1);
	return xr - x0 + 12;
}

/* Arrange's page controls in the header: swap with the page before, the marks, a new page, swap with the page after.
 * room is the width they may take: when the marks don't fit they collapse to ‹ 2/3 › */
static double arrange_pager(double xr, double by, double room)
{
	struct arrange *ar = H->arr;
	int np = (int)ar->npages;
	if (np < 1)
		np = 1;
	H->npages = np;
	double d = touch(), full = (np + 3) * (d + 6) - 6;
	bool collapsed = full > room;
	double total = collapsed ? 5 * (d + 6) + 60 : full, x = xr - total, x0 = x;
	if (H->page > 0)
		foot_sq((struct rect){ x, by, d, d }, IC_SWAP_L, NULL, false, false, A_FLEX, HO_PAGE_SWAP, -1);
	else
		ui_stroke_rrect(&G, x, by, d, d, 8, 1.5, H->v->rule, 1);
	x += d + 6;
	if (collapsed) {
		if (H->page > 0)
			foot_sq((struct rect){ x, by, d, d }, IC_CHEV_L, NULL, false, false, A_FLEX, HO_PAGE, H->page - 1);
		else
			ui_stroke_rrect(&G, x, by, d, d, 8, 1.5, H->v->rule, 1);
		x += d + 6;
		char l[24];
		snprintf(l, sizeof l, "%d/%d", H->page + 1, np);
		UiFont f = fpx(&H->v->pageFont, 15);
		ui_text(&G, &f, l, x + 24, by + (d - text_h(&f)) / 2, 1, 0, INK, NULL);
		x += 48;
		if (H->page + 1 < np)
			foot_sq((struct rect){ x, by, d, d }, IC_CHEV_R, NULL, false, false, A_FLEX, HO_PAGE, H->page + 1);
		else
			ui_stroke_rrect(&G, x, by, d, d, 8, 1.5, H->v->rule, 1);
		x += d + 6;
	} else {
		for (int i = 0; i < np; i++, x += d + 6) {
			char l[8];
			snprintf(l, sizeof l, "%d", i + 1);
			foot_sq((struct rect){ x, by, d, d }, NULL, l, i == H->page, false, A_FLEX, HO_PAGE, i);
		}
	}
	foot_sq((struct rect){ x, by, d, d }, IC_PLUS, NULL, false, true, A_FLEX, HO_PAGE_NEW, 0);
	x += d + 6;
	if (H->page + 1 < np)
		foot_sq((struct rect){ x, by, d, d }, IC_SWAP_R, NULL, false, false, A_FLEX, HO_PAGE_SWAP, 1);
	else
		ui_stroke_rrect(&G, x, by, d, d, 8, 1.5, H->v->rule, 1);
	return xr - x0 + 12;
}

static double paint_header(void)
{
	const UiVoice *v = H->v;
	UiFont df = fpx(&v->dateFont, 13);
	double hd = header_h(), cy = PAD_TOP + hd / 2.0, xr = H->W - PAD_X;
	double by = cy - touch() / 2;
	struct arrange *ar = H->arr;
	if (ar) {
		/* Done applies, Cancel asks first when something changed (FR-031); Done is off while it doesn't fit */
		xr -= fbtn(xr, by, _("Done"), IC_CHECK, ar->bad_page >= 0 ? 2 : 1, HO_DONE, 0, 2) + 8;
		xr -= fbtn(xr, by, _("Cancel"), NULL, 3, HO_CANCEL, 0, 2) + 12;
		/* Turned, Remove and Add widget as icon buttons (what they do is their name for a screen reader / the tooltip) */
		xr -= fbtn(xr, by, "", IC_ROTATE_P, 0, UI_FLEX_TURN, 0, 2) + 8;
		xr -= fbtn(xr, by, "", IC_TRASH_P, ar->a.sel ? 0 : 2, UI_FLEX_REMOVE, 0, 2) + 8;
		xr -= fbtn(xr, by, "", IC_PLUS, 0, UI_FLEX_ADD, 0, 2) + 12;
		xr -= arrange_pager(xr, by, xr - PAD_X - 150);
	} else {
		xr -= fbtn(xr, by, _("Arrange"), IC_APP, 0, HO_ARRANGE, 0, 2) + 12;
		xr -= header_pager(xr, by);
	}
	char title[96], sub[160];
	if (ar) {
		snprintf(title, sizeof title, "%s", _("Arrange Home"));
		snprintf(sub, sizeof sub, _("Page %d of %zu"), H->page + 1, ar->npages);
	} else {
		home_status(H, title, sizeof title, sub, sizeof sub);
	}
	double h1 = text_h(&v->headFont), h2 = text_h(&df), top = cy - (h1 + 2 + h2) / 2, mw = xr - PAD_X;
	if (mw > 90) {
		double tw = ui_text(&G, &v->headFont, title, PAD_X, top, 0, mw, INK, NULL);
		double sw = ui_text(&G, &df, sub, PAD_X, top + h1 + 2, 0, mw, SUB, NULL), dw, dh;
		/* a small sticker of the voice's after them where it fits, the page's own (FR-046); none in Arrange */
		double x = PAD_X + (tw > sw ? tw : sw) + 14;
		if (!ar && ui_decoration_size(v, UI_ACCENT_SMALL, (unsigned)H->page, &dw, &dh) && x + dw <= xr)
			ui_decoration(&G, UI_ACCENT_SMALL, (unsigned)H->page, x, cy - dh / 2);
	}
	double ry = PAD_TOP + hd + 8;
	ui_hline(&G, PAD_X, ry, H->W - 2 * PAD_X, v->headRuleW, v->headRuleC, v->headRuleDashed);
	region_add((struct rect){ 0, 0, H->W, ry + v->headRuleW }, R_HEADER, -1);
	return ry + v->headRuleW;
}

/* Arrange's notice ("doesn't fit", ...) as a small chip over the page's top edge */
static void paint_notice_chip(struct rect pr)
{
	struct arrange *ar = H->arr;
	if (!ar)
		return;
	char nb[200];
	const char *n = other_notice(nb, sizeof nb);
	if (!n || !n[0])
		return;
	UiFont f = fpx(&H->v->dateFont, 13);
	double w = ui_text_w(&G, &f, n, NULL) + 24, maxw = pr.w - 16;
	if (w > maxw)
		w = maxw;
	double h = text_h(&f) + 12, x = pr.x + (pr.w - w) / 2, y = pr.y + 4;
	ui_rrect(&G, x, y, w, h, h / 2, PAPER);
	ui_stroke_rrect(&G, x, y, w, h, h / 2, 1.5, INK, edge_style());
	ui_text(&G, &f, n, x + 12, y + 6, 0, w - 24, INK, NULL);
	region_add((struct rect){ x, y, w, h }, R_HINT, -1);
}

/* ---- image slots ----------------------------------------------------------------------- */

static void paint_slot(struct card *c, int k, const struct value *it, struct rect r)
{
	bool whole = H->S == floor(H->S);
	int iw, ih;
	if (whole) {
		iw = (int)lround(r.w) * (int)H->S;
		ih = (int)lround(r.h) * (int)H->S;
	} else {
		/* at a factor that isn't whole the slot sits on whole device px: its picture is shown as prepared */
		double x1 = ui_snap_x(G.cr, r.x + r.w), y1 = ui_snap_y(G.cr, r.y + r.h);
		r.x = ui_snap_x(G.cr, r.x);
		r.y = ui_snap_y(G.cr, r.y);
		r.w = x1 - r.x;
		r.h = y1 - r.y;
		iw = ui_device_px(r.w, H->S);
		ih = ui_device_px(r.h, H->S);
	}
	region_add(r, R_SLOT, (int)(c - H->cards));
	img_request(H, c, k, it, iw, ih);
	const struct img *im = &c->img[k];
	if (im->surf) {
		cairo_t *cr = G.cr;
		if (G.paint) {
			cairo_save(cr);
			rounded_clip(cr, r, 4);
			cairo_translate(cr, r.x, r.y);
			cairo_scale(cr, 1.0 / H->S, 1.0 / H->S);
			cairo_set_source_surface(cr, im->surf, 0, 0);
			if (!whole)
				cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
			cairo_paint(cr);
			cairo_restore(cr);
		}
		ui_stroke_rrect(&G, r.x, r.y, r.w, r.h, 4, 1.5, INK, edge_style());
		return;
	}
	ui_stroke_rrect(&G, r.x, r.y, r.w, r.h, 4, 1.5, SUB, 1);
	const struct value *alt = v_map_get(it, "alt");
	if (alt && r.w > 16 && r.h > 12) {
		UiFont f = fpx(&H->v->dateFont, 11);
		int lines = (int)((r.h - 8) / (ui_text_px(&f) * 1.25)) + 1;
		double th = ui_text_wrap(&G, &f, alt->u.s.p, 0, 0, r.w - 8, lines, 0, 0);
		if (th > r.h - 8)
			th = r.h - 8;
		cairo_save(G.cr);
		cairo_rectangle(G.cr, r.x + 2, r.y + 2, r.w - 4, r.h - 4);
		cairo_clip(G.cr);
		ui_text_wrap(&G, &f, alt->u.s.p, r.x + 4, r.y + (r.h - th) / 2, r.w - 8, lines, 0, SUB);
		cairo_restore(G.cr);
	}
}

/* ---- a script widget's body ----------------------------------------------------------- */

static const char *str_of(const struct value *m, const char *k)
{
	const struct value *v = m ? v_map_get(m, k) : NULL;
	return v && v->t == V_STR ? v->u.s.p : NULL;
}

static void ago(long long then, long long now, char *out, size_t len)
{
	long long d = now - then;
	if (d < 60)
		snprintf(out, len, "%s", _("just now"));
	else if (d < 3600)
		snprintf(out, len, _("%lld min ago"), d / 60);
	else if (d < 86400)
		snprintf(out, len, _("%lld h ago"), d / 3600);
	else if (d < 60 * 86400)
		snprintf(out, len, P_(d / 86400, "%lld day ago", "%lld days ago"), d / 86400);
	else if (d < 730 * 86400)
		snprintf(out, len, _("%lld months ago"), d / (30 * 86400));
	else
		snprintf(out, len, _("%lld years ago"), d / (365 * 86400));
}

static void source_label(const struct card *c, char *out, size_t len)
{
	if (!c->ce) {
		snprintf(out, len, "%s", _("Built into Home"));
		return;
	}
	const char *id = strchr(c->ce->ref, '/') + 1;
	if (!strncmp(c->ce->ref, "builtin/", 8))
		snprintf(out, len, _("Built in · %s"), id);
	else if (!strncmp(c->ce->ref, "system/", 7))
		snprintf(out, len, _("From an app · %s"), id);
	else
		snprintf(out, len, _("Your widget · %s"), id);
}

/* an item's height in the body, as paint_script lays it out (with the gap after it) */
static double item_h(const struct value *it, const struct value *side, const UiFont *tf, const UiFont *nf)
{
	const char *t = str_of(it, "t");
	double hh;
	if (!strcmp(t, "image")) {
		if (it == side)
			return 0;
		hh = (double)v_map_get(it, "h")->u.i;
	} else if (!strcmp(t, "title")) {
		hh = text_h(&H->v->nameFont);
	} else if (!strcmp(t, "text")) {
		hh = text_h(tf);
	} else if (!strcmp(t, "progress")) {
		hh = text_h(nf) > 8 ? text_h(nf) : 8;
	} else if (!strcmp(t, "list")) {
		const struct value *rows = v_map_get(it, "rows");
		hh = rows ? rows->u.a.n * (text_h(tf) + 6) : 0;
	} else if (!strcmp(t, "button")) {
		hh = wbtn_h();
	} else {
		return 0;
	}
	return hh + 4;
}

static void paint_script(struct card *c, int ci, struct rect in)
{
	const UiVoice *v = H->v;
	UiFont mf = fpx(&v->dateFont, 11.5), tf = fpx(&v->dateFont, 14), lf = fpx(&v->dateFont, 12), nf = fpx(&v->numFont, 13);
	char meta[300] = "";
	bool own_meta = false; /* the widget's, not Home's (the source in Arrange, a failure) */
	const struct value *d = c->desc;
	if (H->edit) {
		source_label(c, meta, sizeof meta);
	} else if (c->st.paused) {
		snprintf(meta, sizeof meta, _("Paused after %d failures · open Add widget to retry"), PAUSE_AFTER_FAILURES);
	} else if (c->fail[0] && d) {
		snprintf(meta, sizeof meta, _("Not updated: %s"), c->fail);
	} else {
		own_meta = true;
		for (size_t i = 0; d && d->t == V_ARR && i < d->u.a.n; i++) {
			const struct value *it = d->u.a.v[i];
			if (strcmp(str_of(it, "t"), "meta"))
				continue;
			const struct value *tm = v_map_get(it, "time");
			char a[40] = "";
			if (tm && tm->t == V_INT)
				ago(tm->u.i, home_now(H), a, sizeof a);
			snprintf(meta, sizeof meta, "%s%s%s", said(c, str_of(it, "text")), a[0] ? " " : "", a);
		}
	}
	/* a side image */
	int side_k = -1;
	const struct value *side = NULL;
	for (size_t i = 0, k = 0; d && d->t == V_ARR && i < d->u.a.n; i++) {
		const struct value *it = d->u.a.v[i];
		if (strcmp(str_of(it, "t"), "image"))
			continue;
		if (str_of(it, "side")) {
			side = it;
			side_k = (int)k;
			break;
		}
		k++;
	}
	/* what fits: when the items are taller than the body, plain text lines go first, from
	 * the last up, then the meta line, so a button isn't cut off; the rest is clipped */
	double mh = meta[0] ? text_h(&mf) + 6 : 0;
	bool skip[DESC_MAX_ITEMS + 1] = { false };
	if (d && d->t == V_ARR) {
		double total = 0, sh = side ? (double)v_map_get(side, "h")->u.i : 0;
		for (size_t i = 0; i < d->u.a.n && i <= DESC_MAX_ITEMS; i++)
			total += item_h(d->u.a.v[i], side, &tf, &nf);
		total -= 4;
		for (size_t i = d->u.a.n; total > in.h - mh && i-- > 0;)
			if (i <= DESC_MAX_ITEMS && !strcmp(str_of(d->u.a.v[i], "t"), "text")) {
				skip[i] = true;
				total -= item_h(d->u.a.v[i], side, &tf, &nf);
			}
		if (own_meta && total > in.h - mh && mh > 0 && total <= in.h && sh <= in.h)
			mh = 0, meta[0] = 0;
	}
	double bottom = in.y + in.h;
	if (meta[0]) {
		ui_text(&G, &mf, meta, in.x, bottom - text_h(&mf), 0, in.w, SUB, NULL);
		bottom -= mh;
	}
	struct rect body = { in.x, in.y, in.w, bottom - in.y };
	if (body.h <= 0)
		return;
	cairo_save(G.cr);
	/* the clip leaves room for a button's shadow */
	cairo_rectangle(G.cr, body.x - 4, body.y, body.w + 8, body.h + 4);
	cairo_clip(G.cr);
	if (!d) {
		if (!c->m) {
			char ref[100];
			snprintf(ref, sizeof ref, "%s", H->conf.w[ci].widget);
			ui_text(&G, &v->nameFont, _("Widget not found"), body.x, body.y, 0, body.w, INK, NULL);
			ui_text(&G, &tf, ref, body.x, body.y + text_h(&v->nameFont) + 4, 0, body.w, SUB, NULL);
		} else if (c->fail[0]) {
			ui_text(&G, &tf, _("Couldn't show this widget"), body.x, body.y, 0, body.w, INK, NULL);
			ui_text(&G, &tf, c->fail, body.x, body.y + text_h(&tf) + 4, 0, body.w, SUB, NULL);
		}
		cairo_restore(G.cr);
		return;
	}
	double cx = body.x, cw = body.w;
	if (side) {
		double w = (double)v_map_get(side, "w")->u.i, hh = (double)v_map_get(side, "h")->u.i;
		if (w > body.w / 2)
			w = floor(body.w / 2);
		if (hh > body.h)
			hh = body.h;
		bool right = !strcmp(str_of(side, "side"), "right");
		struct rect r = { right ? body.x + body.w - w : body.x, body.y, w, hh };
		paint_slot(c, side_k, side, r);
		cw = body.w - w - 12;
		if (!right)
			cx = body.x + w + 12;
	}
	double y = body.y;
	int img_k = 0;
	for (size_t i = 0; i < d->u.a.n; i++) {
		const struct value *it = d->u.a.v[i];
		const char *t = str_of(it, "t");
		double hh = 0;
		if (i <= DESC_MAX_ITEMS && skip[i])
			continue;
		if (!strcmp(t, "image")) {
			int my_k = img_k++;
			if (it == side)
				continue;
			hh = (double)v_map_get(it, "h")->u.i;
			if (hh > body.y + body.h - y)
				hh = body.y + body.h - y;
			if (hh < 4)
				continue;
			paint_slot(c, my_k, it, (struct rect){ cx, y, cw, hh });
		} else if (!strcmp(t, "title")) {
			ui_text(&G, &v->nameFont, said(c, str_of(it, "text")), cx, y, 0, cw, INK, &hh);
		} else if (!strcmp(t, "text")) {
			const struct value *soft = v_map_get(it, "soft");
			ui_text(&G, &tf, said(c, str_of(it, "text")), cx, y, 0, cw, soft ? SUB : INK, &hh);
		} else if (!strcmp(t, "progress")) {
			const char *label = str_of(it, "label");
			long long pm = v_map_get(it, "permille")->u.i;
			double lw = 0, lh = text_h(&nf);
			if (label)
				lw = ui_text_w(&G, &nf, label, NULL);
			hh = lh > 8 ? lh : 8;
			double bw = cw - (label ? lw + 10 : 0), by = y + (hh - 8) / 2;
			if (bw > 8) {
				ui_rrect(&G, cx, by, bw * pm / 1000.0, 8, 4, H->v->accent);
				ui_stroke_rrect(&G, cx, by, bw, 8, 4, 1.5, INK, edge_style());
			}
			if (label)
				ui_text(&G, &nf, label, cx + cw, y + (hh - lh) / 2, 2, 0, INK, NULL);
		} else if (!strcmp(t, "list")) {
			const struct value *rows = v_map_get(it, "rows");
			double lh = text_h(&tf);
			for (size_t r = 0; rows && r < rows->u.a.n; r++) {
				const struct value *row = rows->u.a.v[r];
				const char *m = str_of(row, "meta");
				double mw = m ? ui_text_w(&G, &lf, m, NULL) : 0;
				ui_text(&G, &tf, str_of(row, "label"), cx, y + hh + 3, 0, cw - (m ? mw + 8 : 0), INK, NULL);
				if (m)
					ui_text(&G, &lf, m, cx + cw, y + hh + 3 + (lh - text_h(&lf)) * 0.75, 2, 0, SUB, NULL);
				hh += lh + 6;
				ui_hline(&G, cx, y + hh - 1, cw, 1, H->v->rule, 2);
			}
		} else if (!strcmp(t, "button")) {
			double bh = wbtn_h();
			if (y + bh > body.y + body.h + 4) /* the clip's room below */
				break; /* a button shows whole or not at all (Arrange's smaller cards) */
			const char *label = said(c, str_of(it, "label")), *icon = str_of(it, "icon");
			double lw = ui_text_w(&G, &v->titleFont, label, NULL);
			double bw = tap(12 + (icon ? 26 : 0) + lw + 12);
			if (bw > cw)
				bw = cw;
			/* an app that isn't installed: the button shows, greyed, says so, and does nothing */
			bool off = !action_available(v_map_get(it, "action"));
			const char *why = _("Not installed");
			double ww = off ? 8 + ui_text_w(&G, &lf, why, NULL) : 0;
			if (bw + ww > cw)
				bw = cw - ww > 0 ? cw - ww : cw;
			struct rect b = { cx, y, bw, bh };
			bool sel = !off && v_map_get(it, "selected") != NULL;
			button_box(b, sel);
			ui_col fg = off ? H->v->rule : sel ? v->selFg : INK;
			double tx = cx + 12;
			if (icon) {
				ui_icon_material(&G, icon, 20, tx + 10, y + bh / 2, fg);
				tx += 26;
			}
			ui_text(&G, &v->titleFont, label, tx, y + (bh - text_h(&v->titleFont)) / 2, 0, cx + bw - 12 - tx, fg, NULL);
			if (off && cx + bw + ww <= cx + cw)
				ui_text(&G, &lf, why, cx + bw + 8, y + (bh - text_h(&lf)) / 2, 0, cw - bw - 8, SUB, NULL);
			if (!H->edit && !off)
				hit_add(b, A_WBUTTON, ci, (int)i, NULL, true, btn_r());
			hh = bh;
		} else {
			continue; /* meta: drawn at the bottom */
		}
		y += hh + 4;
	}
	cairo_restore(G.cr);
}

/* ---- a module's body ---------------------------------------------------------------- */

static int CUR_CARD;

static void module_hit(void *ctx, struct ghm_rect r, double radius, unsigned flags)
{
	struct hit *t = hit_add((struct rect){ r.x, r.y, r.w, r.h }, A_MODULE, CUR_CARD, 0, NULL, true, radius);
	if (t)
		t->hold = flags & GHM_HIT_HOLD;
}

static void paint_module(struct card *c, int ci, struct rect in, double card_h, struct rect head, struct rect card)
{
	struct ghm_draw d = {
		.size = sizeof d, .gc = &G, .voice = H->v,
		.card = { card.x, card.y, card.w, card.h },
		.head = { head.x, head.y, head.w, head.h },
		.body = { in.x, in.y, in.w, in.h },
		.edit = H->edit, .tap_min = TAP, .hit = module_hit,
	};
	CUR_CARD = ci;
	c->mod->api->draw(c->inst, &d);
}

/* ---- a card ------------------------------------------------------------------------- */

/* mark: the voice's watermark in its corner, behind what it shows */
static void paint_card(int ci, struct rect r, bool mark)
{
	const UiVoice *v = H->v;
	struct card *c = &H->cards[ci];
	region_add(r, R_CARD, ci);
	UiBox box = { .bg = v->card.bg ? v->card.bg : PAPER, .bw = 1.5, .bc = INK, .dashed = edge_style() };
	for (int i = 0; i < 4; i++)
		box.r[i] = (float)btn_r();
	ui_box(&G, r.x, r.y, r.w, r.h, &box);
	if (mark)
		ui_underlay(&G, UI_UNDERLAY_CORNER, (unsigned)H->page, r.x + 3, r.y + 3, r.w - 6, r.h - 6, btn_r());
	struct rect in = { r.x + 12, r.y + 8, r.w - 24, r.h - 16 };
	char nb[128];
	const char *name = card_name(H, c, nb, sizeof nb);
	/* the header row: icon, name, then an app widget's pager. The same in Arrange (the page doesn't move). */
	double tc = tap(40);
	double hh = c->mod ? tap(grow(40, &v->lbl)) : grow(24, &v->lbl), cy = in.y + hh / 2, xr = in.x + in.w;
	struct rect head = { in.x, in.y, in.w, hh };
	if (c->mod)
		xr -= tc + 8 + 30 + 4 + tc + 6; /* room for the pager (painted with the apps) */
	ui_icon_material(&G, card_icon(c), 18, in.x + 9, cy, INK);
	double lh = text_h(&v->lbl);
	ui_text(&G, &v->lbl, name, in.x + 24, cy - lh / 2, 0, xr - in.x - 24, v->lblC, NULL);
	struct rect bodyr = { in.x, in.y + hh + 6, in.w, in.h - hh - 6 };
	if (c->mod && c->inst)
		paint_module(c, ci, bodyr, r.h, head, r);
	else
		paint_script(c, ci, bodyr);
}

/* ---- the page ------------------------------------------------------------------------ */

static const char *item_title(const void *item, void *ud)
{
	static char nb[128];
	int ci = conf_find(&H->conf, (const char *)((const UiFlexNode *)item)->item);
	return ci >= 0 ? card_name(H, &H->cards[ci], nb, sizeof nb) : _("Missing widget");
}

/* the tag's settings control only for a widget that has a settings sheet */
static int item_options(const void *item, void *ud)
{
	int ci = conf_find(&H->conf, (const char *)((const UiFlexNode *)item)->item);
	return ci >= 0 && card_has_settings(H, &H->cards[ci]);
}


static void words_setup(void)
{
	WORDS = ui_flex_words_default;
	WORDS.add = _("Add widget");
	WORDS.remove = _("Remove"), WORDS.turned = _("Turned"), WORDS.upright = _("Upright"), WORDS.close = _("Close");
	WORDS.note_empty = _("empty: Add widget puts the first one in");
	WORDS.note_drop = _("release over a widget\xe2\x80\x99s edge to put it there");
	WORDS.note_gap = _("release to set the sizes where the divider is");
	WORDS.note_turned = _("previewing turned");
	WORDS.fit = _("These widgets need %.0f px more than the page has%s.");
	WORDS.fit_turned = _(" when the screen is turned");
	WORDS.note_idle = "";
	WORDS.empty = _("This page is empty: Add widget puts the first one here.");
	WORDS.fit_sub = _("Every widget keeps its smallest size, so this page can\xe2\x80\x99t be kept like this: remove a widget or put two side by side.");
}

/* the message that another page doesn't fit (the page shown says its own, FR-031) */
static const char *other_notice(char *buf, size_t len)
{
	struct arrange *ar = H->arr;
	if (ar->asking || ar->bad_page < 0 || ar->bad_here) {
		if (ar->notice[0])
			return ar->notice;
		return NULL;
	}
	snprintf(buf, len, ar->bad_turned == (H->W > H->H) ? _("Page %d doesn't fit upright: its widgets need %.0f px more.")
							   : _("Page %d doesn't fit turned: its widgets need %.0f px more."),
		 ar->bad_page + 1, ar->bad_deficit);
	return buf;
}

/* the page's cards in browse or Arrange; returns the laid-out grid */
static void paint_page(struct rect pr)
{
	struct arrange *ar = H->arr;
	bool land = (H->W > H->H) ^ (ar && ar->a.turned);
	UiFlexNode *tree = ar ? ar->plain.root : arrange_page_tree(H, H->page);
	UiFlexGrid g;
	memset(&g, 0, sizeof g);
	if (tree)
		arrange_solve(H, tree, pr.w, pr.h, land, &g);
	H->page_short = g.short_;
	region_add((struct rect){ 0, pr.y - GAP, H->W, pr.h + 2 * GAP }, R_PAGE, -1);
	if (ar) {
		ar->grid = g;
		ar->ox = pr.x;
		ar->oy = pr.y;
		hit_add(pr, A_FLEX, UI_FLEX_SELECT, -1, NULL, false, 0); /* a tap on no widget selects none */
		for (int i = 0; i < g.n; i++)
			hit_add((struct rect){ pr.x + g.p[i].x, pr.y + g.p[i].y, g.p[i].w, g.p[i].h }, A_FLEX, UI_FLEX_SELECT, i, NULL,
				true, btn_r());
	}
	cairo_save(G.cr);
	cairo_rectangle(G.cr, pr.x - 2, pr.y - 2, pr.w + 4, pr.h + 4);
	cairo_clip(G.cr);
	int big = 0; /* the page's largest widget has the watermark (FR-046) */
	for (int i = 1; i < g.n; i++)
		if (g.p[i].w * g.p[i].h > g.p[big].w * g.p[big].h)
			big = i;
	for (int i = 0; i < g.n; i++) {
		const char *u = (const char *)((const UiFlexNode *)g.p[i].n)->item;
		int ci = conf_find(&H->conf, u);
		if (ci >= 0)
			paint_card(ci, (struct rect){ pr.x + g.p[i].x, pr.y + g.p[i].y, g.p[i].w, g.p[i].h }, i == big);
	}
	cairo_restore(G.cr);
	if (ar) {
		/* the selection, its tag, the drop marker, the empty page and the message that it doesn't fit */
		ui_flex_marks(&LG, &LK, &WORDS, &ar->a, &g, pr.x, pr.y, H->W, item_title, item_options, NULL, &SINK);
		ui_flex_marks(&G, &LK, &WORDS, &ar->a, &g, pr.x, pr.y, H->W, item_title, item_options, NULL, NULL);
	} else if (g.short_) {
		/* browse: every widget at its least, clipped, and the message Arrange gives (FR-004) */
		char t[200];
		snprintf(t, sizeof t, WORDS.fit, g.deficit, "");
		UiFont bf = fpx(&H->v->titleFont, 14), sf = fpx(&H->v->dateFont, 14);
		double ww = pr.w, tx = pr.x + 42;
		double th = ui_text_wrap(&G, &bf, t, 0, 0, ww - 54, 2, 1.35, 0), sh = ui_text_wrap(&G, &sf, WORDS.fit_sub, 0, 0, ww - 54, 3, 1.35, 0);
		double bh = 10 + th + sh + 10;
		ui_rrect(&G, pr.x, pr.y, ww, bh, btn_r(), PAPER);
		ui_stroke_rrect(&G, pr.x, pr.y, ww, bh, btn_r(), 2.5, INK, edge_style());
		ui_icon_material(&G, "info", 20, pr.x + 22, pr.y + 20, INK);
		ui_text_wrap(&G, &bf, t, tx, pr.y + 10, ww - 54, 2, 1.35, INK);
		ui_text_wrap(&G, &sf, WORDS.fit_sub, tx, pr.y + 10 + th, ww - 54, 3, 1.35, INK);
	}
	if (!ar && tree)
		ui_flex_node_free(tree);
}

/* a square 48 px button of the foot: the page marks, the swaps, the new page */
static void foot_sq(struct rect r, const char *icon_path, const char *label, bool here, bool dashed, enum act act, int a,
		    int b)
{
	const UiVoice *v = H->v;
	double rad = H->v->btn.r[0] == UI_HALF ? r.h / 2 : H->v->btn.r[0];
	if (here)
		ui_rrect(&G, r.x, r.y, r.w, r.h, rad, v->accent);
	else
		ui_stroke_rrect(&G, r.x, r.y, r.w, r.h, rad, 1.5, dashed ? SUB : INK, dashed ? 1 : edge_style());
	ui_col fg = here ? v->onAccent : dashed ? SUB : INK;
	if (icon_path) {
		if (G.paint)
			ui_icon_path(G.cr, icon_path, r.x + r.w / 2 - 10, r.y + r.h / 2 - 10, 20, fg, 1.6);
	} else {
		UiFont f = fpx(&v->pageFont, 15);
		ui_text(&G, &f, label, r.x + r.w / 2, r.y + (r.h - text_h(&f)) / 2, 1, 0, fg, NULL);
	}
	hit_add(r, act, a, b, NULL, true, rad);
}

/* ---- sheets ----------------------------------------------------------------------------- */

struct srow {
	const char *icon;          /* material */
	const char *app_icon;      /* or an app's icon */
	char name[160];
	char sub[400];
	const char *btn_icon;      /* NULL: no button */
	bool btn_dim, selected;
	enum act act;              /* the row's action (A_NONE: none) */
	int a, b;
	bool act_on_button;        /* only the button is the target */
};

static double sheet_row_h(const struct srow *r, double w, int clamp, double minh, const UiFont *sf)
{
	double nh = text_h(&H->v->titleFont);
	double tb = tap(44);
	double tw = w - 28 - 12 - (r->btn_icon ? tb + 12 : 0);
	double sh = r->sub[0] ? ui_text_wrap(&G, sf, r->sub, 0, 0, tw, clamp, 1.35, 0) : 0;
	double h = 6 + nh + (r->sub[0] ? 2 + sh : 0) + 6;
	if (r->btn_icon && h < tb + 12)
		h = tb + 12;
	return tap(h < minh ? minh : h);
}

static void paint_sheet_row(const struct srow *r, struct rect box, int clamp, const UiFont *sf)
{
	const UiVoice *v = H->v;
	double nh = text_h(&v->titleFont);
	double tb = tap(44);
	double tw = box.w - 28 - 12 - (r->btn_icon ? tb + 12 : 0);
	double sh = r->sub[0] ? ui_text_wrap(&G, sf, r->sub, 0, 0, tw, clamp, 1.35, 0) : 0;
	double th = nh + (r->sub[0] ? 2 + sh : 0), ty = box.y + (box.h - th) / 2, cy = box.y + box.h / 2;
	if (r->app_icon && ui_icon(&G, r->app_icon, 24, box.x + 14, cy, INK))
		;
	else if (r->icon)
		ui_icon_material(&G, r->icon, 24, box.x + 14, cy, INK);
	ui_text(&G, &v->titleFont, r->name, box.x + 40, ty, 0, tw, INK, NULL);
	if (r->sub[0])
		ui_text_wrap(&G, sf, r->sub, box.x + 40, ty + nh + 2, tw, clamp, 1.35, SUB);
	ui_hline(&G, box.x, box.y + box.h - v->sepSoftW, box.w, v->sepSoftW, v->sepSoftC, v->sepSoftDashed);
	if (r->btn_icon) {
		struct rect b = sq(box.x + box.w, cy, tb);
		button_box(b, r->selected);
		ui_icon_material(&G, r->btn_icon, 22, b.x + tb / 2, b.y + tb / 2, r->btn_dim ? SUB : r->selected ? v->selFg : INK);
		if (r->act != A_NONE && r->act_on_button)
			hit_add(b, r->act, r->a, r->b, NULL, true, btn_r());
	}
	if (r->act != A_NONE && !r->act_on_button)
		hit_add(box, r->act, r->a, r->b, NULL, true, 4);
}

static void refresh_text(const struct manifest *m, char *out, size_t len)
{
	char every[64] = "";
	if (m->every_s) {
		long s = m->every_s;
		if (s % 86400 == 0)
			snprintf(every, sizeof every, P_(s / 86400, "every day", "every %ld days"), s / 86400);
		else if (s % 3600 == 0)
			snprintf(every, sizeof every, P_(s / 3600, "every hour", "every %ld hours"), s / 3600);
		else if (s < 3600)
			snprintf(every, sizeof every, _("every %ld minutes"), s / 60);
		else
			snprintf(every, sizeof every, _("every %ld h %ld min"), s / 3600, s % 3600 / 60);
	}
	if (m->on_change && every[0])
		snprintf(out, len, _("when its files change and %s"), every);
	else if (m->on_change)
		snprintf(out, len, "%s", _("when its files change"));
	else if (every[0])
		snprintf(out, len, "%s", every);
	else
		snprintf(out, len, "%s", _("when Home appears"));
}

static bool on_home(const char *ref)
{
	for (size_t i = 0; i < H->conf.n; i++)
		if (!strcmp(H->conf.w[i].widget, ref))
			return true;
	return false;
}

/* ---- the Add widget sheet (board home2.add): groups of tiles ------------------------------------ */

struct gtile {
	const char *icon;
	char name[100], shows[300], size[160];
	bool has, broken;
	int row, group;
};

static const char *const GROUPS[3][2] = {
	{ N_("Built in"), N_("Home's own widgets, shipped with Home") },
	{ N_("From your apps"), N_("Widgets apps bring, and modules installed with them") },
	{ N_("Your widgets"), N_("Script widgets in your own folder") },
};

static int gallery_tiles(struct gtile *t, int max)
{
	int n = 0;
	for (size_t i = 0; i < H->mods.n && n < max; i++, n++) {
		const struct module *mo = &H->mods.e[i];
		struct gtile *g = &t[n];
		memset(g, 0, sizeof *g);
		g->row = (int)i;
		g->group = !strncmp(mo->ref, "home/", 5) ? 0 : 1;
		if (!mo->ok) {
			g->icon = "error";
			g->broken = true;
			snprintf(g->name, sizeof g->name, "%s", mo->m.name ? (g->group ? mo->m.name : tr(mo->m.name)) : strchr(mo->ref, '/') + 1);
			snprintf(g->shows, sizeof g->shows, _("can't be added: %s"), mo->err);
			continue;
		}
		struct wsizes z;
		manifest_sizes(&mo->m, true, &z);
		g->icon = mo->m.icon;
		g->has = !mo->m.multiple && on_home(mo->ref);
		snprintf(g->name, sizeof g->name, "%s", g->group ? mo->m.name : tr(mo->m.name));
		snprintf(g->shows, sizeof g->shows, "%s", !mo->m.description ? "" : g->group ? mo->m.description : tr(mo->m.description));
		snprintf(g->size, sizeof g->size, _("smallest %d \xc3\x97 %d \xc2\xb7 prefers %d wide"), z.min_w, z.min_h, z.pref_w);
	}
	for (size_t e = 0; e < H->cat.n && n < max; e++, n++) {
		const struct catalog_entry *ce = &H->cat.e[e];
		struct gtile *g = &t[n];
		memset(g, 0, sizeof *g);
		g->row = (int)(H->mods.n + e);
		g->group = !strncmp(ce->ref, "builtin/", 8) ? 0 : !strncmp(ce->ref, "system/", 7) ? 1 : 2;
		const char *id = strchr(ce->ref, '/') + 1;
		if (!ce->ok) {
			g->icon = "error";
			g->broken = true;
			snprintf(g->name, sizeof g->name, "%s", id);
			snprintf(g->shows, sizeof g->shows, _("can't be added: %s"), ce->err);
			continue;
		}
		const struct manifest *m = &ce->m;
		struct wsizes z;
		manifest_sizes(m, false, &z);
		char when[96];
		refresh_text(m, when, sizeof when);
		const char *ds = !m->description ? "" : g->group ? m->description : tr(m->description);
		int dl = (int)strlen(ds);
		if (dl > 0 && ds[dl - 1] == '.')
			dl--;
		g->icon = m->icon;
		g->has = on_home(ce->ref);
		snprintf(g->name, sizeof g->name, "%s", g->group ? m->name : tr(m->name));
		int at = snprintf(g->shows, sizeof g->shows, "%.*s%s", dl, ds, dl ? " \xc2\xb7 " : "");
		if (at < (int)sizeof g->shows)
			snprintf(g->shows + at, sizeof g->shows - at, _("refreshes %s"), when);
		snprintf(g->size, sizeof g->size, _("smallest %d \xc3\x97 %d \xc2\xb7 prefers %d wide"), z.min_w, z.min_h, z.pref_w);
	}
	/* by group, then as listed */
	for (int a = 1; a < n; a++)
		for (int b = a; b > 0 && t[b - 1].group > t[b].group; b--) {
			struct gtile x = t[b];
			t[b] = t[b - 1];
			t[b - 1] = x;
		}
	return n;
}

static int menu_rows(struct srow *rows, const struct app *a, bool fav)
{
	static const struct { const char *icon, *name, *sub; enum act act; } m[4] = {
		{ "add_to_queue", N_("Open on a new screen"), N_("The same as a tap"), A_MENU_NEW },
		{ "splitscreen", N_("Open on this screen"), N_("Beside the apps already there; not when it has four"), A_MENU_HERE },
		{ "star", "", N_("Favourite apps shows them in your order"), A_MENU_FAV },
		{ "tune", N_("Configure"), "", A_MENU_CONF },
	};
	for (int i = 0; i < 4; i++) {
		struct srow *r = &rows[i];
		memset(r, 0, sizeof *r);
		r->icon = i == 2 && !fav ? "star_outline" : m[i].icon;
		snprintf(r->name, sizeof r->name, "%s", i == 2 ? (fav ? _("Remove from favourites") : _("Add to favourites")) : tr(m[i].name));
		if (i == 3)
			snprintf(r->sub, sizeof r->sub, _("Settings › Apps › %s"), a ? a->name : H->menu_app);
		else
			snprintf(r->sub, sizeof r->sub, "%s", tr(m[i].sub));
		r->btn_icon = "arrow_forward";
		r->act = m[i].act;
	}
	return 4;
}

/* the settings sheet: the settings script's description as rows and notes */
static int settings_rows(const struct card *c, struct srow *rows, int max, const struct value *d, char *title, size_t tlen,
			 char notes[][300], int *nnotes)
{
	int n = 0;
	*nnotes = 0;
	for (size_t i = 0; d && d->t == V_ARR && i < d->u.a.n; i++) {
		const struct value *it = d->u.a.v[i];
		const char *t = str_of(it, "t");
		if (!strcmp(t, "title")) {
			snprintf(title, tlen, "%s", said(c, str_of(it, "text")));
		} else if (!strcmp(t, "list")) {
			const struct value *rs = v_map_get(it, "rows");
			for (size_t k = 0; rs && k < rs->u.a.n && n < max; k++) {
				const struct value *row = rs->u.a.v[k];
				struct srow *r = &rows[n++];
				memset(r, 0, sizeof *r);
				bool sel = v_map_get(row, "selected") != NULL, act = v_map_get(row, "action") != NULL;
				r->icon = act || sel ? (sel ? "radio_button_checked" : "radio_button_unchecked") : NULL;
				/* (App category's: a category and "12 apps") */
				const char *lb = str_of(row, "label"), *me = str_of(row, "meta");
				int apps = 0, end = 0;
				snprintf(r->name, sizeof r->name, "%s", !lb ? "" : ours(c) ? tr(lb) : lb);
				if (me && ours(c) && sscanf(me, "%d app%n", &apps, &end) == 1 && end)
					snprintf(r->sub, sizeof r->sub, P_(apps, "%d app", "%d apps"), apps);
				else
					snprintf(r->sub, sizeof r->sub, "%s", me ? me : "");
				r->act = act ? A_SET_ROW : A_NONE;
				r->a = (int)i;
				r->b = (int)k;
			}
		} else if (!strcmp(t, "button") && n < max) {
			struct srow *r = &rows[n++];
			memset(r, 0, sizeof *r);
			r->icon = str_of(it, "icon");
			snprintf(r->name, sizeof r->name, "%s", str_of(it, "label"));
			r->btn_icon = "arrow_forward";
			r->selected = v_map_get(it, "selected") != NULL;
			r->act = A_SET_BUTTON;
			r->a = (int)i;
			r->act_on_button = true;
		} else if ((!strcmp(t, "text") || !strcmp(t, "meta")) && *nnotes < 4) {
			snprintf(notes[(*nnotes)++], 300, "%s", said(c, str_of(it, "text")));
		} else if (!strcmp(t, "progress") && *nnotes < 4) {
			const char *l = str_of(it, "label");
			snprintf(notes[(*nnotes)++], 300, "%s", l ? l : "");
		}
	}
	return n;
}

/* the sheets of Arrange (Add widget, a widget's settings): the library's bottom sheet above the bar */
static void paint_bottom_sheet(void)
{
	const UiVoice *v = H->v;
	bool gal = H->sheet == SHEET_GALLERY;
	double bar = ui_flex_bar_h(&LK), W = H->W, d = touch();
	double top = PAD_TOP + header_h() + 8;
	double sh = round((H->H - top - bar) * (gal ? 0.8 : 0.62));
	char title[160] = "", lead[400] = "", notes[4][300];
	struct srow rows[CATALOG_MAX + 8];
	int nrows = 0, nnotes = 0;
	struct gtile tiles[CATALOG_MAX + 16];
	int nt = 0;
	if (gal) {
		snprintf(title, sizeof title, "%s", _("Add widget"));
		snprintf(lead, sizeof lead, "%s", _("Each widget needs at least its smallest size; Home says so if the page can't give it. "
					     "It joins the selected widget's row or column."));
		nt = gallery_tiles(tiles, CATALOG_MAX + 16);
	} else {
		struct card *c = &H->cards[H->sheet_card];
		char nb[128];
		snprintf(title, sizeof title, _("%s \xc2\xb7 settings"), card_name(H, c, nb, sizeof nb));
		source_label(c, lead, sizeof lead);
		char t2[160];
		nrows = settings_rows(c, rows, CATALOG_MAX + 8, c->edit_desc, t2, sizeof t2, notes, &nnotes);
		if (!c->edit_desc && c->fail[0])
			snprintf(notes[nnotes++], 300, _("Couldn't show the settings: %s"), c->fail);
	}
	/* everything outside closes the sheet; the sheet itself takes its taps */
	hit_add((struct rect){ 0, 0, H->W, H->H }, A_SHEET_OUTSIDE, -1, 0, NULL, false, 0);
	double y0 = H->H - bar - sh;
	hit_add((struct rect){ 0, y0, W, sh }, A_NONE, 0, 0, NULL, false, 0);
	region_add((struct rect){ 0, y0 - 2, W, sh + 4 }, R_SHEET, -1);
	/* its frame, title, Close and lead (layout pass for the targets, then the drawing) */
	ui_flex_sheet(&LG, &LK, &WORDS, W, H->H, sh, title, lead, &SINK);
	double cy = ui_flex_sheet(&G, &LK, &WORDS, W, H->H, sh, title, lead, NULL);
	UiFont sf = fpx(&v->dateFont, 12.5);
	double yb = H->H - bar - 8;
	if (!gal) {
		double y = cy, inner = W - 32;
		cairo_save(G.cr);
		cairo_rectangle(G.cr, 0, cy, W, yb - cy);
		cairo_clip(G.cr);
		for (int k = 0; k < nrows; k++) {
			double rh = sheet_row_h(&rows[k], inner, 1, 56, &sf);
			paint_sheet_row(&rows[k], (struct rect){ 16, y, inner, rh }, 1, &sf);
			y += rh;
		}
		cairo_restore(G.cr);
		for (int k = 0; k < nnotes && y < yb; k++)
			y += ui_text_wrap(&G, &sf, notes[k], 16, y + 6, inner, 4, 0, SUB) + 12;
		return;
	}
	/* Add widget: the groups and their tiles in two columns, in pages */
	double colw = (W - 32 - 8) / 2;
	UiFont nf = fpx(&v->titleFont, 15), tf = fpx(&v->dateFont, 11);
	struct line { int group; int a, b; double h; } lines[CATALOG_MAX * 2 + 8];
	int nl = 0;
	for (int g = 0; g < 3; g++) {
		int first = -1;
		for (int k = 0; k < nt; k++)
			if (tiles[k].group == g && first < 0)
				first = k;
		if (first < 0)
			continue;
		lines[nl++] = (struct line){ g, -1, -1, 8 + text_h(&v->lbl) + 2 + text_h(&tf) + 4 };
		int prev = -1;
		for (int k = first; k < nt && tiles[k].group == g; k++) {
			if (prev < 0) {
				prev = k;
				continue;
			}
			lines[nl++] = (struct line){ g, prev, k, 0 };
			prev = -1;
		}
		if (prev >= 0)
			lines[nl++] = (struct line){ g, prev, -1, 0 };
	}
	for (int k = 0; k < nl; k++) {
		if (lines[k].a < 0)
			continue;
		double h = 0;
		for (int m = 0; m < 2; m++) {
			int t = m ? lines[k].b : lines[k].a;
			if (t < 0)
				continue;
			double th = 8 + text_h(&nf) + 2 + (tiles[t].shows[0] ? ui_text_wrap(&G, &tf, tiles[t].shows, 0, 0, colw - 20 - 22 - d, 2, 1.35, 0) + 2 : 0) +
				    (tiles[t].size[0] ? text_h(&tf) + 2 : 0) + 8;
			h = th > h ? th : h;
		}
		lines[k].h = h < 64 ? 64 : h;
		lines[k].h = tap(lines[k].h) + 8;
	}
	/* the pages: lines that fit; a heading stays with its first tiles */
	double avail = yb - cy;
	int pg_first[16], np = 0, k = 0;
	while (k < nl && np < 16) {
		double used = 0;
		pg_first[np++] = k;
		while (k < nl) {
			double need = lines[k].h + (lines[k].a < 0 && k + 1 < nl ? lines[k + 1].h : 0);
			if (used + need > avail && used > 0)
				break;
			used += lines[k].h;
			k++;
		}
	}
	if (!np)
		pg_first[np++] = 0;
	H->sheet_pages = np;
	if (H->sheet_page >= np)
		H->sheet_page = np - 1;
	int from = pg_first[H->sheet_page], to = H->sheet_page + 1 < np ? pg_first[H->sheet_page + 1] : nl;
	/* the pager, left of Close */
	if (np > 1) {
		double cw = ui_text_w(&G, &LK.btn, WORDS.close, NULL) + 28, cyh = H->H - bar - sh + 14 + d / 2;
		double xr = W - 16 - cw - 12;
		char lbl[16];
		snprintf(lbl, sizeof lbl, "%d / %d", H->sheet_page + 1, np);
		struct rect nx = sq(xr, cyh, d);
		icon_button(nx, "chevron_right", 24, INK, false, A_SHEET_NEXT, -1, 0, H->sheet_page + 1 < np);
		double lw = ui_text_w(&G, &v->pageFont, lbl, NULL);
		ui_text(&G, &v->pageFont, lbl, nx.x - 6 - lw / 2, cyh - text_h(&v->pageFont) / 2, 1, 0, SUB, NULL);
		struct rect pv = sq(nx.x - 12 - lw, cyh, d);
		icon_button(pv, "chevron_left", 24, INK, false, A_SHEET_PREV, -1, 0, H->sheet_page > 0);
	}
	double y = cy;
	for (int li = from; li < to; li++) {
		const struct line *ln = &lines[li];
		if (ln->a < 0) {
			UiFont gh = fpx(&v->lbl, 12);
			ui_text(&G, &v->lbl, tr(GROUPS[ln->group][0]), 16, y + 8, 0, W - 32, INK, NULL);
			ui_text(&G, &tf, tr(GROUPS[ln->group][1]), 16, y + 8 + text_h(&v->lbl) + 2, 0, W - 32, SUB, NULL);
			(void)gh;
			y += ln->h;
			continue;
		}
		for (int m = 0; m < 2; m++) {
			int t = m ? ln->b : ln->a;
			if (t < 0)
				continue;
			const struct gtile *g = &tiles[t];
			struct rect r = { 16 + m * (colw + 8), y, colw, ln->h - 8 };
			ui_stroke_rrect(&G, r.x, r.y, r.w, r.h, btn_r(), g->has ? 3 : 1.5, INK, g->broken ? 1 : edge_style());
			ui_icon_material(&G, g->icon ? g->icon : "widgets", 22, r.x + 22, r.y + 8 + 13, INK);
			double tx = r.x + 42, tw = r.w - 42 - 10 - d, ty = r.y + 8;
			ui_text(&G, &nf, g->name, tx, ty, 0, tw, INK, NULL);
			ty += text_h(&nf) + 2;
			if (g->shows[0])
				ty += ui_text_wrap(&G, &tf, g->shows, tx, ty, tw, 2, 1.35, SUB) + 2;
			if (g->size[0])
				ui_text(&G, &tf, g->size, tx, ty, 0, tw, SUB, NULL);
			/* the icon-only Add button, a check once the widget is on Home (FR-032) */
			if (!g->broken) {
				struct rect b = sq(r.x + r.w - 6, r.y + r.h / 2, d - 8);
				button_box(b, false);
				ui_icon_material(&G, g->has ? "check" : "add", 20, b.x + b.w / 2, b.y + b.h / 2, g->has ? SUB : INK);
			}
			if (!g->broken && !g->has)
				hit_add(r, A_FLEX, HO_ADD_ROW, g->row, NULL, true, btn_r());
		}
		y += ln->h;
	}
}

static void paint_sheet(void)
{
	if (H->sheet != SHEET_MENU) {
		paint_bottom_sheet();
		return;
	}
	const UiVoice *v = H->v;
	struct srow rows[CATALOG_MAX + 8];
	int nrows = 0, cols = 1, clamp = 1, nnotes = 0;
	double minh = 56;
	char title[160] = "", sub[200] = "", notes[4][300];
	const char *icon = "tune", *app_icon = NULL;
	double sw = H->orient == ORIENT_LANDSCAPE ? 600 : 560;
	if (H->sheet == SHEET_MENU) {
		const struct app *a = apps_find(&H->apps, H->menu_app);
		bool fav = home_is_fav(H, H->menu_app);
		nrows = menu_rows(rows, a, fav);
		snprintf(title, sizeof title, "%s", a ? a->name : H->menu_app);
		snprintf(sub, sizeof sub, "%s%s%s", fav ? _("Favourite") : _("App"), a && a->origin[0] ? " · " : "", a ? a->origin : "");
		icon = a ? cat_icon(a->cat) : "apps";
		app_icon = a && a->icon[0] ? a->icon : NULL;
	}
	if (sw > H->W - 24)
		sw = H->W - 24;
	/* everything outside closes the sheet */
	hit_add((struct rect){ 0, 0, H->W, H->H }, A_SHEET_OUTSIDE, -1, 0, NULL, false, 0);
	UiFont sf = fpx(&v->dateFont, 12.5), hsf = fpx(&v->dateFont, 13);
	double inner = sw - 36, colw = cols == 2 ? (inner - 22) / 2 : inner;
	double tb = tap(44), headh = tap(grow(grow(44, &v->nameFont), &hsf)), maxh = H->H - 24;
	double noteh = 0;
	for (int i = 0; i < nnotes; i++)
		noteh += ui_text_wrap(&G, &sf, notes[i], 0, 0, inner, 6, 0, 0) + 10;
	double avail = maxh - 32 - headh - 8 - v->headRuleW - 10 - noteh;
	/* pages of rows when they don't fit */
	int per_page[64], np = 0, i = 0;
	while (i < nrows && np < 64) {
		double used = 0;
		int start = i;
		while (i < nrows) {
			double rh = sheet_row_h(&rows[i], colw, clamp, minh, &sf);
			if (cols == 2 && i + 1 < nrows) {
				double r2 = sheet_row_h(&rows[i + 1], colw, clamp, minh, &sf);
				rh = rh > r2 ? rh : r2;
			}
			if (used + rh > avail && i > start)
				break;
			used += rh;
			i += cols;
		}
		if (i > nrows)
			i = nrows;
		per_page[np++] = i - start;
	}
	if (!np)
		per_page[np++] = 0;
	H->sheet_pages = np;
	if (H->sheet_page >= np)
		H->sheet_page = np - 1;
	int first = 0;
	for (int p = 0; p < H->sheet_page; p++)
		first += per_page[p];
	int count = per_page[H->sheet_page];
	double bodyh = 0;
	for (int k = 0; k < count; k += cols) {
		double rh = sheet_row_h(&rows[first + k], colw, clamp, minh, &sf);
		if (cols == 2 && k + 1 < count) {
			double r2 = sheet_row_h(&rows[first + k + 1], colw, clamp, minh, &sf);
			rh = rh > r2 ? rh : r2;
		}
		bodyh += rh;
	}
	double shh = 16 + headh + 8 + v->headRuleW + 10 + bodyh + noteh + 16;
	if (shh > maxh)
		shh = maxh;
	struct rect s = { (H->W - sw) / 2, (H->H - shh) / 2, sw, shh };
	region_add((struct rect){ s.x - 12, s.y - 12, s.w + 24, s.h + 24 }, R_SHEET, -1);
	ui_box(&G, s.x, s.y, s.w, s.h, &v->card);
	double x = s.x + 18, y = s.y + 16, cy = y + headh / 2;
	if (!(app_icon && ui_icon(&G, app_icon, 30, x + 15, cy, INK)))
		ui_icon_material(&G, icon, 30, x + 15, cy, INK);
	struct rect cl = sq(s.x + s.w - 18, cy, tb);
	icon_button(cl, "close", 22, INK, false, A_SHEET_CLOSE, -1, 0, true);
	double xr = cl.x - 12;
	if (np > 1) {
		char lbl[16];
		snprintf(lbl, sizeof lbl, "%d/%d", H->sheet_page + 1, np);
		struct rect nx = sq(xr, cy, tb);
		icon_button(nx, "chevron_right", 24, INK, false, A_SHEET_NEXT, -1, 0, H->sheet_page + 1 < np);
		double lw = ui_text_w(&G, &v->pageFont, lbl, NULL);
		lw = lw < 34 ? 34 : lw;
		ui_text(&G, &v->pageFont, lbl, nx.x - 4 - lw / 2, cy - text_h(&v->pageFont) / 2, 1, 0, INK, NULL);
		struct rect pv = sq(nx.x - 8 - lw, cy, tb);
		icon_button(pv, "chevron_left", 24, INK, false, A_SHEET_PREV, -1, 0, H->sheet_page > 0);
		xr = pv.x - 12;
	}
	double h1 = text_h(&v->nameFont), h2 = text_h(&hsf), ty = cy - (h1 + 2 + h2) / 2;
	ui_text(&G, &v->nameFont, title, x + 42, ty, 0, xr - x - 42, INK, NULL);
	ui_text(&G, &hsf, sub, x + 42, ty + h1 + 2, 0, xr - x - 42, SUB, NULL);
	y += headh + 8;
	ui_hline(&G, x, y, inner, v->headRuleW, v->headRuleC, v->headRuleDashed);
	y += v->headRuleW + 10;
	cairo_save(G.cr);
	cairo_rectangle(G.cr, s.x, y, s.w, s.y + s.h - 16 - noteh - y);
	cairo_clip(G.cr);
	for (int k = 0; k < count; k += cols) {
		double rh = sheet_row_h(&rows[first + k], colw, clamp, minh, &sf);
		if (cols == 2 && k + 1 < count) {
			double r2 = sheet_row_h(&rows[first + k + 1], colw, clamp, minh, &sf);
			rh = rh > r2 ? rh : r2;
		}
		paint_sheet_row(&rows[first + k], (struct rect){ x, y, colw, rh }, clamp, &sf);
		if (cols == 2 && k + 1 < count)
			paint_sheet_row(&rows[first + k + 1], (struct rect){ x + colw + 22, y, colw, rh }, clamp, &sf);
		y += rh;
	}
	cairo_restore(G.cr);
	y = s.y + s.h - 16 - noteh + 10;
	for (int k = 0; k < nnotes; k++)
		y += ui_text_wrap(&G, &sf, notes[k], x, y, inner, 6, 0, SUB) + 10;
}

/* "Discard your changes?" (FR-031): Discard changes, Keep editing */
static void paint_discard(void)
{
	const UiVoice *v = H->v;
	double w = H->W - 2 * PAD_X > 520 ? 520 : H->W - 2 * PAD_X, d = touch();
	UiFont tf = fpx(&v->titleFont, 18), sf = fpx(&v->dateFont, 14);
	const char *q = _("Discard the changes?"), *sub = _("The page goes back to how it was when you opened Arrange.");
	double sh = ui_text_wrap(&G, &sf, sub, 0, 0, w - 32, 3, 1.4, 0);
	double h = 16 + text_h(&tf) + 8 + sh + 16 + d + 16, x = (H->W - w) / 2, y = (H->H - h) / 2;
	hit_add((struct rect){ 0, 0, H->W, H->H }, A_NONE, 0, 0, NULL, false, 0); /* modal */
	region_add((struct rect){ x - 4, y - 4, w + 8, h + 8 }, R_SHEET, -1);
	ui_rrect(&G, x, y, w, h, btn_r(), PAPER);
	ui_stroke_rrect(&G, x, y, w, h, btn_r(), 2.5, INK, 0);
	ui_text(&G, &tf, q, x + 16, y + 16, 0, w - 32, INK, NULL);
	ui_text_wrap(&G, &sf, sub, x + 16, y + 16 + text_h(&tf) + 8, w - 32, 3, 1.4, SUB);
	double by = y + h - 16 - d, xr = x + w - 16;
	xr -= fbtn(xr, by, _("Discard changes"), NULL, 1, HO_DISCARD, 0, 2) + 8;
	fbtn(xr, by, _("Keep editing"), NULL, 0, UI_FLEX_CLOSE, 0, 2);
}

/* ---- the scene ------------------------------------------------------------------------ */

void scene_paint(struct home *h, cairo_t *cr)
{
	H = h;
	G = (UiGc){ cr, 1, h->v };
	ui_metrics_voice(h->v, h->mm_per_px, h->text);
	TAP = ui_min_tap();
	INK = h->v->ink;
	SUB = h->v->sub;
	PAPER = h->v->screenBg;
	h->nhits = 0;
	h->nregions = 0;
	flex_setup();
	words_setup();
	ui_fill_rect(&G, 0, 0, h->W, h->H, PAPER);
	struct rect pr = scene_page_rect(h, h->W, h->H);
	if (h->arr)
		arrange_fit(h); /* every page, upright and turned: Done and the message follow */
	paint_header();
	paint_page(pr);
	paint_notice_chip(pr);
	if (h->sheet != SHEET_NONE) {
		for (int i = 0; i < h->nhits; i++)
			h->hits[i].focus = false;
		paint_sheet();
	} else if (h->arr && h->arr->asking) {
		for (int i = 0; i < h->nhits; i++)
			h->hits[i].focus = false;
		paint_discard();
	}
	/* the keyboard's ring: 2 px, 2 px out */
	if (h->focus >= 0) {
		int k = 0;
		for (int i = 0; i < h->nhits; i++)
			if (h->hits[i].focus && k++ == h->focus) {
				const struct rect *r = &h->hits[i].r;
				ui_stroke_rrect(&G, r->x - 4, r->y - 4, r->w + 8, r->h + 8, h->hits[i].radius + 4, 2, INK, 0);
				break;
			}
	}
}
