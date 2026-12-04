// SPDX-License-Identifier: GPL-2.0-or-later
#include "conf.h"

#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "manifest.h"
#include "toml.h"

#define MAX_CONF (1024 * 1024)

bool conf_default_path(char *out, size_t len)
{
	const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
	int n;
	if (x && x[0] == '/')
		n = snprintf(out, len, "%s/glassine/home.conf", x);
	else if (h && h[0] == '/')
		n = snprintf(out, len, "%s/.config/glassine/home.conf", h);
	else
		return false;
	return n > 0 && (size_t)n < len;
}

bool uuid_v4(char out[37])
{
	unsigned char b[16];
	if (getrandom(b, sizeof b, 0) != (ssize_t)sizeof b)
		return false;
	b[6] = (unsigned char)((b[6] & 0x0f) | 0x40);
	b[8] = (unsigned char)((b[8] & 0x3f) | 0x80);
	snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
		 b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
	return true;
}

static bool uuid_valid(const char *s)
{
	if (strlen(s) != 36)
		return false;
	for (int i = 0; i < 36; i++) {
		bool dash = i == 8 || i == 13 || i == 18 || i == 23;
		char c = s[i];
		if (dash ? c != '-' : !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
			return false;
	}
	return true;
}

bool conf_widget_ref_valid(const char *ref)
{
	static const char *const src[] = { "builtin/", "system/", "user/", "home/", "module/" };
	for (size_t i = 0; i < sizeof src / sizeof *src; i++) {
		size_t n = strlen(src[i]);
		if (!strncmp(ref, src[i], n))
			return widget_id_valid(ref + n);
	}
	return false;
}

void conf_free(struct home_conf *c)
{
	for (size_t i = 0; i < c->n; i++) {
		free(c->w[i].widget);
		v_free(c->w[i].props);
	}
	free(c->w);
	for (size_t i = 0; i < c->npages; i++)
		ln_free(c->pages[i]);
	free(c->pages);
	for (size_t i = 0; i < c->nfav; i++)
		free(c->favourites[i]);
	free(c->favourites);
	memset(c, 0, sizeof *c);
}

/* ---- the tree ------------------------------------------------------------------ */

struct lnode *ln_new(int kind)
{
	struct lnode *n = calloc(1, sizeof *n);
	if (n) {
		n->kind = n->land = kind;
		n->weight = 1;
	}
	return n;
}

struct lnode *ln_item(const char *uuid, int weight, bool grow)
{
	struct lnode *n = ln_new(LN_ITEM);
	if (n) {
		snprintf(n->uuid, sizeof n->uuid, "%s", uuid);
		n->weight = weight < 1 ? 1 : weight > 9 ? 9 : weight;
		n->grow = grow;
	}
	return n;
}

void ln_free(struct lnode *n)
{
	for (int i = 0; n && i < n->nc; i++)
		ln_free(n->c[i]);
	free(n);
}

struct lnode *ln_clone(const struct lnode *n)
{
	struct lnode *r = malloc(sizeof *r);
	if (!r)
		return NULL;
	*r = *n;
	for (int i = 0; i < n->nc; i++)
		r->c[i] = ln_clone(n->c[i]);
	return r;
}

bool ln_equal(const struct lnode *a, const struct lnode *b)
{
	if (a->kind != b->kind || a->land != b->land || a->weight != b->weight || a->grow != b->grow || a->nc != b->nc ||
	    strcmp(a->uuid, b->uuid))
		return false;
	for (int i = 0; i < a->nc; i++)
		if (!ln_equal(a->c[i], b->c[i]))
			return false;
	return true;
}

int ln_items(const struct lnode *n)
{
	if (n->kind == LN_ITEM)
		return 1;
	int r = 0;
	for (int i = 0; i < n->nc; i++)
		r += ln_items(n->c[i]);
	return r;
}

struct lnode *ln_find(struct lnode *n, const char *uuid)
{
	if (n->kind == LN_ITEM)
		return strcmp(n->uuid, uuid) ? NULL : n;
	for (int i = 0; i < n->nc; i++) {
		struct lnode *f = ln_find(n->c[i], uuid);
		if (f)
			return f;
	}
	return NULL;
}

/* takes uuid's item out of the tree under n; true if it was there */
static bool ln_take(struct lnode *n, const char *uuid)
{
	for (int i = 0; i < n->nc; i++) {
		struct lnode *k = n->c[i];
		if (k->kind == LN_ITEM ? !strcmp(k->uuid, uuid) : ln_take(k, uuid)) {
			if (k->kind == LN_ITEM) {
				ln_free(k);
				memmove(&n->c[i], &n->c[i + 1], (n->nc - i - 1) * sizeof *n->c);
				n->nc--;
			}
			return true;
		}
	}
	return false;
}

/*
 * Tidies a tree: a row or column with no child goes, one with a single child gives way to it (the
 * child keeps its own weight, but takes the node's: the space it had). Returns the new node (NULL: none).
 */
static struct lnode *ln_tidy(struct lnode *n, bool root)
{
	if (n->kind == LN_ITEM)
		return n;
	int j = 0;
	for (int i = 0; i < n->nc; i++) {
		struct lnode *k = ln_tidy(n->c[i], false);
		if (k)
			n->c[j++] = k;
	}
	n->nc = j;
	if (!n->nc && !root) {
		free(n);
		return NULL;
	}
	if (n->nc == 1 && !root) {
		struct lnode *k = n->c[0];
		k->weight = n->weight;
		k->grow = k->grow || n->grow;
		free(n);
		return k;
	}
	return n;
}

static void ln_prune(struct lnode *n, const struct home_conf *c, bool *placed)
{
	int j = 0;
	for (int i = 0; i < n->nc; i++) {
		struct lnode *k = n->c[i];
		if (k->kind == LN_ITEM) {
			int w = conf_find(c, k->uuid);
			if (w < 0 || placed[w]) {
				ln_free(k);
				continue;
			}
			placed[w] = true;
		} else {
			ln_prune(k, c, placed);
		}
		n->c[j++] = k;
	}
	n->nc = j;
}

bool conf_normalize(struct home_conf *c)
{
	/* items for no widget go; a widget on two places keeps its first */
	bool *placed = calloc(c->n ? c->n : 1, sizeof *placed);
	if (!placed)
		return false;
	for (size_t p = 0; p < c->npages; p++)
		ln_prune(c->pages[p], c, placed);
	free(placed);
	/* tidy */
	size_t np = 0;
	for (size_t p = 0; p < c->npages; p++) {
		struct lnode *r = ln_tidy(c->pages[p], true);
		if (r->nc)
			c->pages[np++] = r;
		else
			ln_free(r);
	}
	c->npages = np;
	/* widgets on no page: the end of the last */
	for (size_t w = 0; w < c->n; w++) {
		bool found = false;
		for (size_t p = 0; p < np && !found; p++)
			found = ln_find(c->pages[p], c->w[w].uuid) != NULL;
		if (found)
			continue;
		struct lnode *it = ln_item(c->w[w].uuid, 1, false);
		struct lnode *last = np ? c->pages[np - 1] : NULL;
		if (last && last->nc < LAYOUT_KIDS && ln_items(last) < LAYOUT_ITEMS) {
			last->c[last->nc++] = it;
		} else {
			struct lnode *r = ln_new(LN_COL);
			struct lnode **np2 = realloc(c->pages, (np + 1) * sizeof *np2);
			if (!r || !it || !np2)
				return false;
			c->pages = np2;
			r->c[r->nc++] = it;
			c->pages[np++] = r;
			c->npages = np;
		}
	}
	bool ok = true;
	for (size_t p = 0; p < np; p++)
		if (ln_items(c->pages[p]) > LAYOUT_ITEMS)
			ok = false;
	return ok;
}

/* ---- pages of an older version ----------------------------------------------------
 * Version 1 stored widgets in order with a size (half, wide, or rows of 1, 2, 3, 5) and packed
 * pages on a grid at read time: four columns, five rows in portrait. They become trees: one
 * group per row of the old page (two halves side by side, stacked when the screen is turned; an app widget as tall as
 * its rows with that weight), the groups in two blocks that sit side by side when the screen is turned
 * (as the old landscape lanes did). A page that wouldn't give every widget its least size
 * (the defaults of docs/widgets.md) at the design's size, upright or turned, is split. */
#define LEG_ROWS 5
#define LEG_GAP 10
#define LEG_PAGE_H 692     /* the design's page area, portrait */
#define LEG_BLOCK_H 458    /* ... and landscape */
#define LEG_MIN_SCRIPT 112 /* least heights of a script widget and of an app widget (modules) */
#define LEG_MIN_APPS 152
#define LEG_HALF (-1)
#define LEG_WIDE (-2)

struct lgroup {
	int it[2];
	int n, rows, min_h;
	bool half;
};

/* the least height of groups a to b-1 in a column; turned, two halves of a group stack (their row turns to a column) */
static int leg_blocks_h(const struct lgroup *g, int a, int b, bool turned)
{
	int h = 0;
	for (int i = a; i < b; i++)
		h += (turned && g[i].n == 2 ? 2 * g[i].min_h + LEG_GAP : g[i].min_h) + (i > a ? LEG_GAP : 0);
	return h;
}

static bool leg_fits(const struct lgroup *g, int k)
{
	if (leg_blocks_h(g, 0, k, false) > LEG_PAGE_H)
		return false;
	int h = (k + 1) / 2;
	return leg_blocks_h(g, 0, h, true) <= LEG_BLOCK_H && leg_blocks_h(g, h, k, true) <= LEG_BLOCK_H;
}

static struct lnode *leg_item(const struct home_conf *c, const int *sizes, int i)
{
	int s = sizes[i];
	return ln_item(c->w[i].uuid, s > 0 ? s : 1, s > 0);
}

static struct lnode *leg_group(const struct home_conf *c, const int *sizes, const struct lgroup *g)
{
	if (g->n == 1)
		return leg_item(c, sizes, g->it[0]);
	struct lnode *r = ln_new(LN_ROW);
	if (r)
		r->land = LN_COL; /* turned, the two halves stack: each block is half the width then */
	for (int i = 0; r && i < g->n; i++)
		r->c[r->nc++] = leg_item(c, sizes, g->it[i]);
	return r;
}

static void leg_flush(struct home_conf *c, const int *sizes, const struct lgroup *g, int k)
{
	struct lnode *root = ln_new(LN_COL);
	struct lnode **np = realloc(c->pages, (c->npages + 1) * sizeof *np);
	if (!root || !np || !k) {
		ln_free(root);
		return;
	}
	c->pages = np;
	if (k == 1) {
		root->c[root->nc++] = leg_group(c, sizes, &g[0]);
	} else {
		/* two blocks, as the two lanes of the old landscape: a column each, side by side when turned */
		root->land = LN_ROW;
		int h = (k + 1) / 2;
		for (int b = 0; b < 2; b++) {
			int a0 = b ? h : 0, a1 = b ? k : h, rows = 0;
			struct lnode *blk;
			if (a1 - a0 == 1) {
				blk = leg_group(c, sizes, &g[a0]);
			} else {
				blk = ln_new(LN_COL);
				for (int i = a0; i < a1; i++)
					blk->c[blk->nc++] = leg_group(c, sizes, &g[i]);
			}
			for (int i = a0; i < a1; i++)
				rows += g[i].rows;
			if (blk->kind != LN_ITEM)
				blk->weight = rows > 9 ? 9 : rows;
			root->c[root->nc++] = blk;
		}
	}
	c->pages[c->npages++] = root;
}

static void legacy_pages(struct home_conf *c, const int *sizes)
{
	struct lgroup g[LEG_ROWS + 1];
	int k = 0, rows_used = 0;
	for (size_t i = 0; i < c->n; i++) {
		int s = sizes[i];
		if (s == LEG_HALF) {
			int j = 0;
			while (j < k && !(g[j].half && g[j].n == 1))
				j++;
			if (j < k) {
				g[j].it[g[j].n++] = (int)i;
				continue;
			}
		}
		int rows = s > 0 ? s : 1;
		struct lgroup ng = { .it = { (int)i, 0 }, .n = 1, .rows = rows, .half = s == LEG_HALF,
				     .min_h = s > 0 ? LEG_MIN_APPS : LEG_MIN_SCRIPT };
		if (k && (rows_used + rows > LEG_ROWS || (g[k] = ng, !leg_fits(g, k + 1)))) {
			leg_flush(c, sizes, g, k);
			k = 0;
			rows_used = 0;
		}
		g[k++] = ng;
		rows_used += rows;
	}
	leg_flush(c, sizes, g, k);
}

/* ---- reading a file ------------------------------------------------------------------ */

static bool size_from(const struct value *v, int *size)
{
	if (v->t == V_STR && !strcmp(v->u.s.p, "half"))
		*size = LEG_HALF;
	else if (v->t == V_STR && !strcmp(v->u.s.p, "wide"))
		*size = LEG_WIDE;
	else if (v->t == V_INT && (v->u.i == 1 || v->u.i == 2 || v->u.i == 3 || v->u.i == 5))
		*size = (int)v->u.i;
	else
		return false;
	return true;
}

static bool props_ok(const struct value *p)
{
	if (p->t != V_MAP)
		return false;
	for (size_t i = 0; i < p->u.m.n; i++) {
		enum vtype t = p->u.m.v[i]->t;
		if (t != V_STR && t != V_INT && t != V_FLOAT && t != V_BOOL)
			return false;
	}
	return true;
}

static bool node_id_valid(const char *s)
{
	size_t n = strlen(s);
	if (!n || n > 16)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9')))
			return false;
	return true;
}

static const char *vstr(const struct value *m, const char *k)
{
	const struct value *v = m ? v_map_get(m, k) : NULL;
	return v && v->t == V_STR ? v->u.s.p : NULL;
}

/* builds node ids[i] (and its children); used[i] marks the nodes taken, placed[w] the widgets */
static struct lnode *build(const struct home_conf *c, const struct value *ns, size_t i, bool *used, bool *placed,
			   const int *weights, const bool *grows, int depth, bool *ok)
{
	const struct value *nd = ns->u.a.v[i];
	const char *kind = vstr(nd, "kind"), *land = vstr(nd, "land");
	const struct value *kids = v_map_get(nd, "kids"), *wt = v_map_get(nd, "weight"), *gr = v_map_get(nd, "grow");
	if (used[i] || depth > 8 || (kind && strcmp(kind, "row") && strcmp(kind, "col")) || !kind ||
	    (land && strcmp(land, "row") && strcmp(land, "col")) || !kids || kids->t != V_ARR ||
	    kids->u.a.n > LAYOUT_KIDS || (wt && (wt->t != V_INT || wt->u.i < 1 || wt->u.i > 9)) ||
	    (gr && gr->t != V_BOOL)) {
		*ok = false;
		return NULL;
	}
	used[i] = true;
	struct lnode *n = ln_new(!strcmp(kind, "row") ? LN_ROW : LN_COL);
	if (!n) {
		*ok = false;
		return NULL;
	}
	n->land = land ? (!strcmp(land, "row") ? LN_ROW : LN_COL) : n->kind;
	n->weight = wt ? (int)wt->u.i : 1;
	n->grow = gr && gr->u.b;
	for (size_t k = 0; *ok && k < kids->u.a.n; k++) {
		const struct value *kv = kids->u.a.v[k];
		if (kv->t != V_STR) {
			*ok = false;
			break;
		}
		int w = uuid_valid(kv->u.s.p) ? conf_find(c, kv->u.s.p) : -1;
		if (w >= 0) {
			if (placed[w]) {
				*ok = false;
				break;
			}
			placed[w] = true;
			n->c[n->nc++] = ln_item(kv->u.s.p, weights[w], grows[w]);
			continue;
		}
		size_t j;
		for (j = 0; j < ns->u.a.n; j++)
			if (!strcmp(vstr(ns->u.a.v[j], "id") ? vstr(ns->u.a.v[j], "id") : "", kv->u.s.p))
				break;
		if (j == ns->u.a.n) {
			*ok = false;
			break;
		}
		struct lnode *ch = build(c, ns, j, used, placed, weights, grows, depth + 1, ok);
		if (ch)
			n->c[n->nc++] = ch;
	}
	if (!*ok) {
		ln_free(n);
		return NULL;
	}
	return n;
}

static bool parse_pages(const struct value *root, struct home_conf *c, const int *weights, const bool *grows, char *err,
			size_t errlen)
{
	const struct value *ns = v_map_get(root, "node"), *ps = v_map_get(root, "page");
	size_t nn = ns && ns->t == V_ARR ? ns->u.a.n : 0, np = ps && ps->t == V_ARR ? ps->u.a.n : 0;
	if ((ns && ns->t != V_ARR) || (ps && ps->t != V_ARR) || nn > 256 || np > 64) {
		snprintf(err, errlen, "page, node: must be [[page]] and [[node]] tables");
		return false;
	}
	for (size_t i = 0; i < nn; i++) {
		const char *id = vstr(ns->u.a.v[i], "id");
		for (size_t j = 0; j < i; j++)
			if (id && vstr(ns->u.a.v[j], "id") && !strcmp(id, vstr(ns->u.a.v[j], "id")))
				id = NULL;
		if (ns->u.a.v[i]->t != V_MAP || !id || !node_id_valid(id)) {
			snprintf(err, errlen, "node %zu: needs a unique id of lower-case letters and digits", i + 1);
			return false;
		}
	}
	bool *used = calloc(nn ? nn : 1, sizeof *used), *placed = calloc(c->n ? c->n : 1, sizeof *placed);
	bool ok = used && placed;
	for (size_t p = 0; ok && p < np; p++) {
		const char *rid = vstr(ps->u.a.v[p], "root");
		size_t j = 0;
		while (rid && j < nn && strcmp(vstr(ns->u.a.v[j], "id"), rid))
			j++;
		struct lnode *r = rid && j < nn ? build(c, ns, j, used, placed, weights, grows, 0, &ok) : NULL;
		struct lnode **npg = r ? realloc(c->pages, (c->npages + 1) * sizeof *npg) : NULL;
		if (!r || !npg) {
			ln_free(r);
			ok = false;
			break;
		}
		c->pages = npg;
		c->pages[c->npages++] = r;
		if (ln_items(r) > LAYOUT_ITEMS)
			ok = false;
	}
	free(used);
	free(placed);
	if (!ok) {
		snprintf(err, errlen, "page: each [[page]] needs a root node, a tree of at most %d widgets and %d kids per node,"
			 " every widget once", LAYOUT_ITEMS, LAYOUT_KIDS);
		return false;
	}
	conf_normalize(c); /* a widget on no page goes at the end; empty nodes and pages go */
	return true;
}

static bool parse(const char *text, size_t len, struct home_conf *c, char *err, size_t errlen)
{
	struct value *root = toml_parse(text, len, err, errlen);
	if (!root)
		return false;
	bool ok = true;
	const struct value *ver = v_map_get(root, "version");
	if (!ver || ver->t != V_INT || ver->u.i < 1) {
		snprintf(err, errlen, "version: missing or not a version number");
		ok = false;
	} else if (ver->u.i > CONF_VERSION) {
		snprintf(err, errlen, "written by a newer Home (version %lld); not changing it", ver->u.i);
		c->read_only = true;
		ok = false;
	}
	const struct value *fav = ok ? v_map_get(root, "favourites") : NULL;
	if (fav) {
		if (fav->t != V_ARR) {
			snprintf(err, errlen, "favourites: must be a list of app ids");
			ok = false;
		}
		for (size_t i = 0; ok && i < fav->u.a.n; i++) {
			if (fav->u.a.v[i]->t != V_STR) {
				snprintf(err, errlen, "favourites: must be a list of app ids");
				ok = false;
				break;
			}
			char **nf = realloc(c->favourites, (c->nfav + 1) * sizeof *nf);
			if (!nf)
				abort();
			c->favourites = nf;
			c->favourites[c->nfav++] = strdup(fav->u.a.v[i]->u.s.p);
		}
	}
	const struct value *ws = ok ? v_map_get(root, "widget") : NULL;
	bool legacy = ok && ver->u.i < 2;
	c->has_widgets = ws != NULL;
	int *sizes = NULL;
	if (ws && (ws->t != V_ARR || ws->u.a.n > CONF_MAX_WIDGETS)) {
		snprintf(err, errlen, "widget: must be [[widget]] tables, at most %d", CONF_MAX_WIDGETS);
		ok = false;
	}
	if (ok && ws)
		sizes = calloc(ws->u.a.n ? ws->u.a.n : 1, sizeof *sizes);
	/* per widget: its weight and whether it grows (version 2) */
	int *weights = ws && ws->t == V_ARR ? calloc(ws->u.a.n ? ws->u.a.n : 1, sizeof *weights) : NULL;
	bool *grows = ws && ws->t == V_ARR ? calloc(ws->u.a.n ? ws->u.a.n : 1, sizeof *grows) : NULL;
	for (size_t i = 0; ok && ws && i < ws->u.a.n; i++) {
		const struct value *w = ws->u.a.v[i];
		const struct value *u = v_map_get(w, "uuid"), *id = v_map_get(w, "widget"), *sz = v_map_get(w, "size");
		const struct value *p = v_map_get(w, "props"), *wt = v_map_get(w, "weight"), *gr = v_map_get(w, "grow");
		int size = 0;
		bool bad = w->t != V_MAP || !u || u->t != V_STR || !uuid_valid(u->u.s.p) || conf_find(c, u->u.s.p) >= 0 ||
			   !id || id->t != V_STR || !conf_widget_ref_valid(id->u.s.p) || (p && !props_ok(p));
		if (legacy)
			bad = bad || !sz || !size_from(sz, &size);
		else
			bad = bad || (wt && (wt->t != V_INT || wt->u.i < 1 || wt->u.i > 9)) || (gr && gr->t != V_BOOL);
		if (bad) {
			snprintf(err, errlen, "widget %zu: needs a unique uuid, a widget (source/id), %s and flat props", i + 1,
				 legacy ? "a size" : "a weight of 1 to 9 (optional)");
			ok = false;
			break;
		}
		int k = conf_add_instance(c, id->u.s.p, p);
		if (k < 0) {
			ok = false;
			break;
		}
		memcpy(c->w[k].uuid, u->u.s.p, 37);
		if (sizes)
			sizes[k] = size;
		weights[k] = wt ? (int)wt->u.i : 1;
		grows[k] = gr && gr->u.b;
	}
	if (ok && ws && legacy) {
		legacy_pages(c, sizes);
		c->converted = true;
	} else if (ok && ws) {
		ok = parse_pages(root, c, weights, grows, err, errlen);
	}
	free(sizes);
	free(weights);
	free(grows);
	v_free(root);
	return ok;
}

/* The file's bytes; NULL with *missing for no file, NULL with an error otherwise. */
static char *read_text(const char *path, size_t *len, bool *missing, char *err, size_t errlen)
{
	*missing = false;
	*len = 0;
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0) {
		if (errno == ENOENT)
			*missing = true;
		else
			snprintf(err, errlen, "%s: %s", path, strerror(errno));
		return NULL;
	}
	struct stat st = { 0 };
	char *text = NULL;
	ssize_t n = -1;
	if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size <= MAX_CONF && (text = malloc((size_t)st.st_size + 1)))
		n = read(fd, text, (size_t)st.st_size);
	close(fd);
	if (n < 0 || n != st.st_size) {
		free(text);
		snprintf(err, errlen, "%s: can't read it", path);
		return NULL;
	}
	text[n] = 0;
	*len = (size_t)n;
	return text;
}

bool conf_parse(const char *text, size_t len, struct home_conf *c, char *err, size_t errlen)
{
	memset(c, 0, sizeof *c);
	err[0] = 0;
	if (parse(text, len, c, err, errlen))
		return true;
	bool ro = c->read_only;
	conf_free(c);
	c->read_only = ro;
	return false;
}

char *conf_read(const char *path, size_t *len, enum conf_state *state, struct home_conf *c, char *err, size_t errlen)
{
	memset(c, 0, sizeof *c);
	err[0] = 0;
	bool missing;
	char *text = read_text(path, len, &missing, err, errlen);
	if (!text) {
		*state = missing ? CONF_MISSING : CONF_UNREADABLE;
		return NULL;
	}
	if (parse(text, *len, c, err, errlen)) {
		*state = CONF_OK;
		return text;
	}
	*state = c->read_only ? CONF_NEWER : CONF_BROKEN;
	conf_free(c);
	return text;
}

bool conf_load(const char *path, struct home_conf *c, char *err, size_t errlen)
{
	size_t len;
	enum conf_state st;
	free(conf_read(path, &len, &st, c, err, errlen));
	if (st == CONF_OK || st == CONF_MISSING)
		return true;
	/* broken, newer or unreadable: the file stays where it is, untouched and not to be overwritten */
	c->read_only = true;
	return false;
}

static int count_nodes(const struct lnode *n)
{
	if (n->kind == LN_ITEM)
		return 0;
	int r = 1;
	for (int i = 0; i < n->nc; i++)
		r += count_nodes(n->c[i]);
	return r;
}

/* a node with id n<me> and, after it, its row and column children numbered in order */
static void fmt_node(struct buf *b, const struct lnode *n, int me)
{
	buf_addf(b, "\n[[node]]\nid = \"n%d\"\nkind = \"%s\"\n", me, n->kind == LN_ROW ? "row" : "col");
	if (n->land != n->kind)
		buf_addf(b, "land = \"%s\"\n", n->land == LN_ROW ? "row" : "col");
	if (n->weight != 1)
		buf_addf(b, "weight = %d\n", n->weight);
	if (n->grow)
		buf_adds(b, "grow = true\n");
	buf_adds(b, "kids = [");
	int next = me + 1;
	for (int i = 0; i < n->nc; i++) {
		const struct lnode *k = n->c[i];
		if (i)
			buf_adds(b, ", ");
		if (k->kind == LN_ITEM) {
			buf_addf(b, "\"%s\"", k->uuid);
		} else {
			buf_addf(b, "\"n%d\"", next);
			next += count_nodes(k);
		}
	}
	buf_adds(b, "]\n");
	next = me + 1;
	for (int i = 0; i < n->nc; i++)
		if (n->c[i]->kind != LN_ITEM) {
			fmt_node(b, n->c[i], next);
			next += count_nodes(n->c[i]);
		}
}

char *conf_format(const struct home_conf *c, size_t *len, char *err, size_t errlen)
{
	struct buf b = { 0 };
	buf_adds(&b, "# glassine-home: the widgets, and the pages as trees of rows and columns.\n");
	buf_addf(&b, "version = %d\n", CONF_VERSION);
	if (c->nfav) {
		buf_adds(&b, "favourites = [");
		for (size_t i = 0; i < c->nfav; i++) {
			struct value *s = v_str(c->favourites[i]);
			if (i)
				buf_adds(&b, ", ");
			toml_put_value(&b, s);
			v_free(s);
		}
		buf_adds(&b, "]\n");
	}
	if (!c->n)
		buf_adds(&b, "widget = []\n"); /* emptied on purpose; no widget key = never laid out */
	for (size_t i = 0; i < c->n; i++) {
		const struct instance *w = &c->w[i];
		struct value *id = v_str(w->widget);
		buf_addf(&b, "\n[[widget]]\nuuid = \"%s\"\nwidget = ", w->uuid);
		toml_put_value(&b, id);
		v_free(id);
		buf_adds(&b, "\n");
		struct lnode *it = NULL;
		for (size_t p = 0; p < c->npages && !it; p++)
			it = ln_find(c->pages[p], w->uuid);
		if (it && it->weight != 1)
			buf_addf(&b, "weight = %d\n", it->weight);
		if (it && it->grow)
			buf_adds(&b, "grow = true\n");
		if (w->props && w->props->u.m.n) {
			buf_adds(&b, "props = ");
			if (!toml_put_value(&b, w->props)) {
				snprintf(err, errlen, "widget %zu: settings can't be written", i + 1);
				buf_free(&b);
				return NULL;
			}
			buf_adds(&b, "\n");
		}
	}
	int id = 1;
	for (size_t p = 0; p < c->npages; p++) {
		fmt_node(&b, c->pages[p], id);
		id += count_nodes(c->pages[p]);
	}
	id = 1;
	for (size_t p = 0; p < c->npages; p++) {
		buf_addf(&b, "\n[[page]]\nroot = \"n%d\"\n", id);
		id += count_nodes(c->pages[p]);
	}
	buf_add(&b, "", 1);
	*len = b.len - 1;
	return b.p;
}

/* the config directories, if new (~/.config, then glassine) */
static void make_dirs(const char *path)
{
	char dirbuf[4096], parent[4096];
	snprintf(dirbuf, sizeof dirbuf, "%s", path);
	char *dir = dirname(dirbuf);
	snprintf(parent, sizeof parent, "%s", dir);
	mkdir(dirname(parent), 0700);
	mkdir(dir, 0700);
}

int conf_lock(const char *path, int timeout_ms)
{
	char lp[4200];
	snprintf(lp, sizeof lp, "%s.lock", path);
	make_dirs(path);
	int fd = open(lp, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0)
		return -1;
	if (timeout_ms < 0) {
		while (flock(fd, LOCK_EX) < 0)
			if (errno != EINTR) {
				close(fd);
				return -1;
			}
		return fd;
	}
	struct timespec t0, now;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (;;) {
		if (!flock(fd, LOCK_EX | LOCK_NB))
			return fd;
		if (errno != EWOULDBLOCK && errno != EINTR)
			break;
		clock_gettime(CLOCK_MONOTONIC, &now);
		if ((now.tv_sec - t0.tv_sec) * 1000L + (now.tv_nsec - t0.tv_nsec) / 1000000L >= timeout_ms)
			break;
		struct timespec ts = { 0, 5 * 1000000L };
		nanosleep(&ts, NULL);
	}
	close(fd);
	errno = EWOULDBLOCK;
	return -1;
}

void conf_unlock(int fd)
{
	if (fd >= 0)
		close(fd); /* closing the last descriptor releases the lock */
}

bool conf_write_text(const char *path, const char *text, size_t len, char *err, size_t errlen)
{
	char dirbuf[4096], tmp[4200];
	snprintf(dirbuf, sizeof dirbuf, "%s", path);
	char *dir = dirname(dirbuf);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	make_dirs(path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
	bool ok = fd >= 0;
	size_t off = 0;
	while (ok && off < len) {
		ssize_t w = write(fd, text + off, len - off);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			ok = false;
		else
			off += (size_t)w;
	}
	if (ok && fsync(fd))
		ok = false;
	if (fd >= 0 && close(fd))
		ok = false;
	if (ok && rename(tmp, path))
		ok = false;
	if (!ok) {
		snprintf(err, errlen, "%s: %s", path, strerror(errno));
		unlink(tmp);
	} else {
		int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (dfd >= 0) {
			fsync(dfd);
			close(dfd);
		}
	}
	return ok;
}

bool conf_save(const char *path, const struct home_conf *c, char *err, size_t errlen)
{
	if (c->read_only) {
		snprintf(err, errlen, "the layout was written by a newer Home; not overwriting it");
		return false;
	}
	size_t len;
	char *text = conf_format(c, &len, err, errlen);
	if (!text)
		return false;
	int lk = conf_lock(path, -1);
	if (lk < 0) {
		snprintf(err, errlen, "%s.lock: %s", path, strerror(errno));
		free(text);
		return false;
	}
	bool ok = conf_write_text(path, text, len, err, errlen);
	conf_unlock(lk);
	free(text);
	return ok;
}

bool conf_favourites_equal(const struct home_conf *a, const struct home_conf *b)
{
	if (a->nfav != b->nfav)
		return false;
	for (size_t i = 0; i < a->nfav; i++)
		if (strcmp(a->favourites[i], b->favourites[i]))
			return false;
	return true;
}

static bool props_equal(const struct value *a, const struct value *b)
{
	size_t na = a ? a->u.m.n : 0, nb = b ? b->u.m.n : 0;
	if (!na || !nb)
		return na == nb;
	return v_equal(a, b);
}

bool conf_instance_equal(const struct instance *a, const struct instance *b)
{
	return !strcmp(a->uuid, b->uuid) && !strcmp(a->widget, b->widget) && props_equal(a->props, b->props);
}

bool conf_widgets_equal(const struct home_conf *a, const struct home_conf *b)
{
	if (a->n != b->n || a->npages != b->npages)
		return false;
	for (size_t i = 0; i < a->n; i++)
		if (!conf_instance_equal(&a->w[i], &b->w[i]))
			return false;
	for (size_t i = 0; i < a->npages; i++)
		if (!ln_equal(a->pages[i], b->pages[i]))
			return false;
	return true;
}

void conf_take_favourites(struct home_conf *dst, struct home_conf *src)
{
	for (size_t i = 0; i < dst->nfav; i++)
		free(dst->favourites[i]);
	free(dst->favourites);
	dst->favourites = src->favourites;
	dst->nfav = src->nfav;
	src->favourites = NULL;
	src->nfav = 0;
}

void conf_take_widgets(struct home_conf *dst, struct home_conf *src)
{
	for (size_t i = 0; i < dst->n; i++) {
		free(dst->w[i].widget);
		v_free(dst->w[i].props);
	}
	free(dst->w);
	for (size_t i = 0; i < dst->npages; i++)
		ln_free(dst->pages[i]);
	free(dst->pages);
	dst->w = src->w;
	dst->n = src->n;
	dst->pages = src->pages;
	dst->npages = src->npages;
	src->w = NULL;
	src->n = 0;
	src->pages = NULL;
	src->npages = 0;
}

bool conf_clone(struct home_conf *dst, const struct home_conf *src)
{
	memset(dst, 0, sizeof *dst);
	dst->read_only = src->read_only;
	dst->has_widgets = src->has_widgets;
	dst->converted = src->converted;
	dst->w = calloc(src->n ? src->n : 1, sizeof *dst->w);
	dst->pages = calloc(src->npages ? src->npages : 1, sizeof *dst->pages);
	dst->favourites = calloc(src->nfav ? src->nfav : 1, sizeof *dst->favourites);
	if (!dst->w || !dst->pages || !dst->favourites)
		abort();
	for (size_t i = 0; i < src->n; i++) {
		memcpy(dst->w[i].uuid, src->w[i].uuid, 37);
		dst->w[i].widget = strdup(src->w[i].widget);
		dst->w[i].props = src->w[i].props ? v_dup(src->w[i].props) : v_map();
	}
	dst->n = src->n;
	for (size_t i = 0; i < src->npages; i++)
		dst->pages[i] = ln_clone(src->pages[i]);
	dst->npages = src->npages;
	for (size_t i = 0; i < src->nfav; i++)
		dst->favourites[i] = strdup(src->favourites[i]);
	dst->nfav = src->nfav;
	return true;
}

int conf_find(const struct home_conf *c, const char *uuid)
{
	for (size_t i = 0; i < c->n; i++)
		if (!strcmp(c->w[i].uuid, uuid))
			return (int)i;
	return -1;
}

int conf_add_instance(struct home_conf *c, const char *widget, const struct value *props)
{
	if (c->n >= CONF_MAX_WIDGETS || !conf_widget_ref_valid(widget))
		return -1;
	struct instance *nw = realloc(c->w, (c->n + 1) * sizeof *nw);
	if (!nw)
		return -1;
	c->w = nw;
	struct instance *w = &c->w[c->n];
	memset(w, 0, sizeof *w);
	if (!uuid_v4(w->uuid))
		return -1;
	w->widget = strdup(widget);
	w->props = props ? v_dup(props) : v_map();
	return (int)c->n++;
}

int conf_add(struct home_conf *c, const char *widget, const struct value *props)
{
	int k = conf_add_instance(c, widget, props);
	if (k < 0)
		return -1;
	if (!conf_normalize(c)) { /* the end of the last page, else a page of its own */
		conf_remove(c, (size_t)k);
		return -1;
	}
	return k;
}

void conf_remove_instance(struct home_conf *c, size_t i)
{
	free(c->w[i].widget);
	v_free(c->w[i].props);
	memmove(&c->w[i], &c->w[i + 1], (c->n - i - 1) * sizeof *c->w);
	c->n--;
}

bool conf_remove(struct home_conf *c, size_t i)
{
	if (i >= c->n)
		return false;
	for (size_t p = 0; p < c->npages; p++)
		if (ln_take(c->pages[p], c->w[i].uuid))
			break;
	conf_remove_instance(c, i);
	conf_normalize(c);
	return true;
}
