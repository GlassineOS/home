// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * The layout of Home's pages and Arrange (spec 001 FR-001 to FR-004, FR-030 to FR-033): each page is a
 * tree of rows and columns (conf.h's lnode) that GlassineOS/ui's fluid layout shares out
 * (glassine-ui-flex.h, spec 004); Arrange is that library's arranging on a page at a time.
 *
 * Arrange works on h->conf itself while it is open, with a snapshot (arr->saved) to go back to:
 * the trees of the pages (UiFlexNode, the library's plain tree) are changed by the library and
 * turned back into h->conf's pages after every operation, so the cards, their settings and the
 * sheets work on the layout as it is arranged. Nothing is written until Done (core.c's save_conf
 * stays shut while h->arr is set); Cancel puts the snapshot back.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "home.h"
#include "i18n.h"
#include "manifest.h"

#define MAX_PAGES 16

/* ---- the trees ----------------------------------------------------------------------- */

static const char *add_id(struct arrange *ar, const char *uuid)
{
	for (size_t i = 0; i < ar->nids; i++)
		if (!strcmp(ar->ids[i], uuid))
			return ar->ids[i];
	char **n = realloc(ar->ids, (ar->nids + 1) * sizeof *n);
	if (!n)
		abort();
	ar->ids = n;
	ar->ids[ar->nids] = strdup(uuid);
	return ar->ids[ar->nids++];
}

/* a page's tree as the library's plain tree; items point at the uuid (ar's own copy in Arrange) */
static UiFlexNode *flex_from(const struct lnode *n, struct arrange *ar)
{
	UiFlexNode *f = ui_flex_node_new(n->kind);
	if (!f)
		abort();
	f->land = n->kind == LN_ITEM ? LN_ITEM : n->land;
	f->weight = n->weight;
	f->grow = n->grow;
	if (n->kind == LN_ITEM) {
		f->item = (void *)(ar ? add_id(ar, n->uuid) : n->uuid);
		return f;
	}
	for (int i = 0; i < n->nc; i++)
		f->c[f->nc++] = flex_from(n->c[i], ar);
	return f;
}

static struct lnode *ln_from_flex(const UiFlexNode *f)
{
	if (f->kind == UI_FLEX_ITEM)
		return ln_item((const char *)f->item, (int)(f->weight > 0 ? f->weight : 1), f->grow);
	struct lnode *n = ln_new(f->kind);
	if (!n)
		abort();
	n->land = f->land;
	n->weight = (int)(f->weight > 0 ? f->weight : 1);
	n->grow = f->grow;
	for (int i = 0; i < f->nc; i++)
		n->c[n->nc++] = ln_from_flex(f->c[i]);
	return n;
}

UiFlexNode *arrange_page_tree(const struct home *h, int p)
{
	if (p < 0 || (size_t)p >= h->conf.npages)
		return NULL;
	return flex_from(h->conf.pages[p], NULL);
}

/* ---- sizes ------------------------------------------------------------------------------ */

void arrange_card_sizes(const struct home *h, int ci, bool land, double page_w, struct node_sizes *o)
{
	static const struct manifest none;
	const struct card *c = ci >= 0 && (size_t)ci < h->ncards ? &h->cards[ci] : NULL;
	struct wsizes s;
	manifest_sizes(c && c->m ? c->m : &none, c && c->mod, &s);
	double need_h = s.pref_h;
	if (c && c->mod && c->inst) {
		/* the width its card is likely to have: the page's, or a column of it when turned */
		double bw = (land ? page_w * 0.42 : page_w) - 24, bh;
		if (card_module_preferred(c, bw, &bh))
			need_h = scene_card_chrome(h, c) + bh;
	}
	if (need_h < s.min_h)
		need_h = s.min_h;
	*o = (struct node_sizes){ s.min_w, s.pref_w, s.min_h, need_h };
}

static void fill(const struct home *h, UiFlexNode *n, bool land, double pw)
{
	if (n->kind != UI_FLEX_ITEM) {
		for (int i = 0; i < n->nc; i++)
			fill(h, n->c[i], land, pw);
		return;
	}
	struct node_sizes s;
	arrange_card_sizes(h, conf_find(&h->conf, (const char *)n->item), land, pw, &s);
	n->min_w = s.min_w;
	n->need_w = s.need_w;
	n->min_h = s.min_h;
	n->need_h = s.need_h;
}

void arrange_solve(const struct home *h, UiFlexNode *root, double w, double hh, bool land, UiFlexGrid *out)
{
	UiFlexPlain plain = { root };
	fill(h, root, land, w);
	ui_flex_solve(&ui_flex_plain_ops, &plain, w, hh, land, NULL, out);
}

/* ---- the session ------------------------------------------------------------------------ */

static struct arrange *AR(const struct home *h)
{
	return h->arr;
}

static void set_page_tree(struct home *h, int p)
{
	struct arrange *ar = AR(h);
	ar->plain.root = ar->root[p];
	ui_flex_arrange_init(&ar->a, &ui_flex_plain_ops, &ar->plain);
}

bool arrange_open(struct home *h)
{
	if (h->arr)
		return true;
	struct arrange *ar = calloc(1, sizeof *ar);
	if (!ar)
		return false;
	conf_clone(&ar->saved, &h->conf);
	if (!h->conf.npages) { /* an empty Home has one empty page to ask for a widget on */
		struct lnode **np = realloc(h->conf.pages, sizeof *np);
		struct lnode *r = ln_new(LN_COL);
		if (!np || !r)
			abort();
		h->conf.pages = np;
		h->conf.pages[h->conf.npages++] = r;
	}
	ar->npages = h->conf.npages;
	ar->root = calloc(ar->npages, sizeof *ar->root);
	if (!ar->root)
		abort();
	for (size_t p = 0; p < ar->npages; p++)
		ar->root[p] = flex_from(h->conf.pages[p], ar);
	ar->bad_page = -1;
	h->arr = ar;
	h->edit = true;
	if (h->page >= (int)ar->npages)
		h->page = (int)ar->npages - 1;
	set_page_tree(h, h->page);
	return true;
}

static void arr_free(struct arrange *ar)
{
	for (size_t p = 0; p < ar->npages; p++)
		ui_flex_node_free(ar->root[p]);
	free(ar->root);
	for (size_t i = 0; i < ar->nids; i++)
		free(ar->ids[i]);
	free(ar->ids);
	conf_free(&ar->saved);
	free(ar);
}

/* the trees back into h->conf's pages; widgets that left every page go */
static void arr_sync(struct home *h)
{
	struct arrange *ar = AR(h);
	ar->root[h->page] = ar->plain.root;
	struct lnode **np = calloc(ar->npages ? ar->npages : 1, sizeof *np);
	if (!np)
		abort();
	for (size_t p = 0; p < ar->npages; p++)
		np[p] = ln_from_flex(ar->root[p]);
	for (size_t p = 0; p < h->conf.npages; p++)
		ln_free(h->conf.pages[p]);
	free(h->conf.pages);
	h->conf.pages = np;
	h->conf.npages = ar->npages;
	bool gone = false;
	for (size_t i = h->conf.n; i-- > 0;) {
		bool placed = false;
		for (size_t p = 0; p < ar->npages && !placed; p++)
			placed = ln_find(h->conf.pages[p], h->conf.w[i].uuid) != NULL;
		if (!placed) {
			conf_remove_instance(&h->conf, i);
			gone = true;
		}
	}
	if (gone)
		home_cards_sync(h);
}

void arrange_select_page(struct home *h, int p)
{
	struct arrange *ar = AR(h);
	if (!ar || p < 0 || (size_t)p >= ar->npages)
		return;
	ar->root[h->page] = ar->plain.root;
	ar->dirty |= ar->a.dirty != 0;
	h->page = p;
	set_page_tree(h, p);
	ar->notice[0] = 0;
}

void arrange_close(struct home *h, bool apply)
{
	struct arrange *ar = AR(h);
	if (!ar)
		return;
	bool pend = h->pending_outside;
	h->pending_outside = false;
	if (h->page >= 0 && (size_t)h->page < ar->npages)
		ar->root[h->page] = ar->plain.root; /* the library may have changed the root */
	if (apply) {
		arr_sync(h);
		h->arr = NULL;
		h->edit = false;
		conf_normalize(&h->conf); /* empty pages close up */
		arr_free(ar);
		home_cards_sync(h);
		home_save(h);
	} else {
		h->arr = NULL;
		h->edit = false;
		conf_take_widgets(&h->conf, &ar->saved);
		arr_free(ar);
		home_cards_sync(h);
		if (pend)
			home_outside(h);
	}
	h->sheet = SHEET_NONE;
	h->focus = -1;
	h->dragging = false;
	if (h->page >= (int)h->conf.npages)
		h->page = h->conf.npages ? (int)h->conf.npages - 1 : 0;
}

bool arrange_changed(const struct home *h)
{
	const struct arrange *ar = h->arr;
	return ar && (ar->dirty || ar->a.dirty);
}

int arrange_selected(const struct home *h)
{
	const struct arrange *ar = h->arr;
	if (!ar || !ar->a.sel || !ui_flex_is_item(&ar->a, ar->a.sel))
		return -1;
	return conf_find(&h->conf, (const char *)((UiFlexNode *)ar->a.sel)->item);
}

/* ---- the fit of every page, upright and turned (FR-031) ------------------------------------------ */

void arrange_fit(struct home *h)
{
	struct arrange *ar = AR(h);
	if (!ar)
		return;
	double tw, th;
	ui_flex_turned_size(h->W, h->H, SYS_BAR, &tw, &th);
	struct rect up = scene_page_rect(h, h->W, h->H), tu = scene_page_rect(h, (int)lround(tw), (int)lround(th));
	bool land = h->W > h->H;
	ar->bad_page = -1;
	ar->a.short_ = 0;
	ar->a.deficit = 0;
	ar->a.short_turned = 0;
	for (size_t p = 0; p < ar->npages; p++) {
		UiFlexNode *root = p == (size_t)h->page ? ar->plain.root : ar->root[p];
		UiFlexGrid g1, g2;
		arrange_solve(h, root, up.w, up.h, land, &g1);
		arrange_solve(h, root, tu.w, tu.h, !land, &g2);
		bool bad = g1.short_ || g2.short_;
		bool turned = !g1.short_ && g2.short_;
		double def = g1.short_ ? g1.deficit : g2.deficit;
		if (p == (size_t)h->page) {
			ar->a.short_ = bad;
			ar->a.deficit = def;
			ar->a.short_turned = turned;
		}
		if (bad && ar->bad_page < 0) {
			ar->bad_page = (int)p;
			ar->bad_deficit = def;
			ar->bad_turned = turned;
		}
	}
	/* the page shown is the one that says it; another page's is said in the foot's line */
	ar->bad_here = ar->bad_page == h->page;
}

/* ---- adding ------------------------------------------------------------------------------------- */

static bool add_widget(struct home *h, int row)
{
	struct arrange *ar = AR(h);
	struct value *props = NULL;
	const char *ref;
	const struct manifest *m;
	bool mod = false;
	if ((size_t)row < h->mods.n) {
		const struct module *mo = &h->mods.e[row];
		if (!mo->ok)
			return false;
		ref = mo->ref;
		m = &mo->m;
		mod = true;
		props = module_initial_props(h, mo);
	} else {
		size_t e = (size_t)row - h->mods.n;
		if (e >= h->cat.n || !h->cat.e[e].ok)
			return false;
		ref = h->cat.e[e].ref;
		m = &h->cat.e[e].m;
	}
	struct wsizes s;
	manifest_sizes(m, mod, &s);
	int k = conf_add_instance(&h->conf, ref, props);
	v_free(props);
	if (k < 0)
		return false;
	UiFlexNode *it = ui_flex_node_new(UI_FLEX_ITEM);
	if (!it) {
		conf_remove_instance(&h->conf, (size_t)k);
		return false;
	}
	it->item = (void *)add_id(ar, h->conf.w[k].uuid);
	it->weight = s.weight;
	it->grow = s.grow;
	if (!ui_flex_add(&ar->a, it)) {
		ui_flex_node_free(it);
		conf_remove_instance(&h->conf, (size_t)k);
		snprintf(ar->notice, sizeof ar->notice, "%s", _("This page holds no more widgets."));
		return false;
	}
	ar->a.dirty = 1;
	arr_sync(h);
	home_cards_sync(h);
	return true;
}

/* ---- operations --------------------------------------------------------------------------------- */

static void swap_pages(struct home *h, int dir)
{
	struct arrange *ar = AR(h);
	int a = h->page, b = h->page + dir;
	if (b < 0 || (size_t)b >= ar->npages)
		return;
	ar->root[a] = ar->plain.root;
	UiFlexNode *t = ar->root[a];
	ar->root[a] = ar->root[b];
	ar->root[b] = t;
	ar->dirty = true;
	h->page = b;
	set_page_tree(h, b);
	arr_sync(h);
}

static void new_page(struct home *h)
{
	struct arrange *ar = AR(h);
	if (ar->npages >= MAX_PAGES) {
		snprintf(ar->notice, sizeof ar->notice, "%s", _("That is as many pages as Home has."));
		return;
	}
	ar->root[h->page] = ar->plain.root;
	UiFlexNode **nr = realloc(ar->root, (ar->npages + 1) * sizeof *nr);
	UiFlexNode *r = ui_flex_node_new(UI_FLEX_COL);
	if (!nr || !r)
		abort();
	ar->root = nr;
	size_t at = (size_t)h->page + 1;
	memmove(&ar->root[at + 1], &ar->root[at], (ar->npages - at) * sizeof *ar->root);
	ar->root[at] = r;
	ar->npages++;
	ar->dirty = true;
	h->page = (int)at;
	set_page_tree(h, h->page);
	arr_sync(h);
}

bool arrange_act(struct home *h, int op, int arg)
{
	struct arrange *ar = AR(h);
	if (!ar)
		return false;
	h->dirty_now = true;
	switch (op) {
	case UI_FLEX_SELECT:
		ar->notice[0] = 0;
		ui_flex_act(&ar->a, op, arg);
		return true;
	case UI_FLEX_TURN:
	case UI_FLEX_GROW:
	case UI_FLEX_LAND:
	case UI_FLEX_DROP:
	case UI_FLEX_REMOVE: {
		ar->notice[0] = 0;
		if (op == UI_FLEX_REMOVE && ar->a.sel) {
			int ci = arrange_selected(h);
			char nb[128];
			if (ci >= 0)
				snprintf(ar->notice, sizeof ar->notice, _("Removed %s."), card_name(h, &h->cards[ci], nb, sizeof nb));
		}
		bool r = ui_flex_act(&ar->a, op, arg) != 0;
		if (r && op != UI_FLEX_TURN) {
			arr_sync(h);
			if (op == UI_FLEX_REMOVE)
				h->sheet = SHEET_NONE;
		} else if (!r) {
			ar->notice[0] = 0;
		}
		return true;
	}
	case UI_FLEX_SETTINGS: {
		int ci = arrange_selected(h);
		if (ci >= 0)
			home_open_settings(h, ci);
		return true;
	}
	case UI_FLEX_ADD:
		h->sheet = SHEET_GALLERY;
		h->sheet_page = 0;
		h->focus = -1;
		home_gallery_opened(h);
		return true;
	case UI_FLEX_CLOSE:
		if (ar->asking)
			ar->asking = false;
		else
			home_close_sheet(h);
		return true;
	case HO_PAGE:
		arrange_select_page(h, arg);
		return true;
	case HO_PAGE_SWAP:
		swap_pages(h, arg);
		return true;
	case HO_PAGE_NEW:
		new_page(h);
		return true;
	case HO_ADD_ROW:
		if (add_widget(h, arg)) {
			h->sheet = SHEET_NONE;
			int ci = arrange_selected(h);
			if (ci >= 0 && card_has_settings(h, &h->cards[ci]))
				home_open_settings(h, ci);
		}
		return true;
	case HO_DONE:
		if (ar->bad_page >= 0 || !ui_flex_done(&ar->a))
			return true; /* not until it fits */
		arrange_close(h, true);
		return true;
	case HO_CANCEL:
		h->sheet = SHEET_NONE;
		if (!ar->asking && (ui_flex_cancel(&ar->a, 0) || ar->dirty))
			ar->asking = true;
		else
			arrange_close(h, false);
		return true;
	case HO_DISCARD:
		arrange_close(h, false);
		return true;
	}
	return false;
}

/* ---- the drag by hand -------------------------------------------------------------------------------- */

int arrange_press(struct home *h, double x, double y)
{
	struct arrange *ar = AR(h);
	if (!ar || h->sheet != SHEET_NONE || ar->asking)
		return 0; /* a gap resizes with nothing selected; the selected widget moves */
	return ui_flex_press(&ar->a, &ar->grid, x, y, ar->ox, ar->oy);
}

bool arrange_motion(struct home *h, double x, double y)
{
	struct arrange *ar = AR(h);
	if (!ar || !ar->a.drag)
		return false;
	bool r = ui_flex_motion(&ar->a, &ar->grid, x, y, ar->ox, ar->oy) != 0;
	if (r)
		h->dirty_now = true;
	return r;
}

int arrange_release(struct home *h, double x, double y)
{
	struct arrange *ar = AR(h);
	if (!ar || !ar->a.drag)
		return 0;
	int r = ui_flex_release(&ar->a, &ar->grid, x, y, ar->ox, ar->oy);
	ar->a.drag = 0;
	if (r & UI_FLEX_R_APPLIED) {
		if (r & UI_FLEX_R_ACTED)
			ar->notice[0] = 0;
		arr_sync(h);
	}
	if (r)
		h->dirty_now = true;
	return r;
}
