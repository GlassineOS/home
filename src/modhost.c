// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * What Home gives a widget module (include/glassine-home/module.h): the host table,
 * and the module's instance of a card. A host call finds its card by the card's uuid,
 * because cards[] is rebuilt (and moves) when the layout changes.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "home.h"

struct modctx {
	struct home *h;
	char uuid[37];
	struct ghm_host host;
};

static struct card *ctx_card(void *ctx)
{
	struct modctx *m = ctx;
	for (size_t i = 0; i < m->h->ncards; i++)
		if (m->uuid[0] && !strcmp(m->h->cards[i].uuid, m->uuid))
			return &m->h->cards[i];
	return NULL;
}

static void fill_app(const struct app *a, struct ghm_app *out)
{
	out->id = a->id;
	out->name = a->name;
	out->icon = a->icon;
	out->category = a->cat;
	out->origin = a->origin;
	out->twin = a->twin;
}

static size_t h_app_count(void *ctx)
{
	return ((struct modctx *)ctx)->h->apps.n;
}

static bool h_app_at(void *ctx, size_t i, struct ghm_app *out)
{
	const struct apps *l = &((struct modctx *)ctx)->h->apps;
	if (i >= l->n)
		return false;
	fill_app(&l->a[i], out);
	return true;
}

static bool h_app_find(void *ctx, const char *id, struct ghm_app *out)
{
	const struct app *a = apps_find(&((struct modctx *)ctx)->h->apps, id);
	if (!a)
		return false;
	fill_app(a, out);
	return true;
}

static size_t h_fav_count(void *ctx)
{
	return ((struct modctx *)ctx)->h->conf.nfav;
}

static const char *h_fav_at(void *ctx, size_t i)
{
	const struct home *h = ((struct modctx *)ctx)->h;
	return i < h->conf.nfav ? h->conf.favourites[i] : NULL;
}

static const char *h_setting_str(void *ctx, const char *key)
{
	struct card *c = ctx_card(ctx);
	const struct value *v = c && c->props ? v_map_get(c->props, key) : NULL;
	return v && v->t == V_STR ? v->u.s.p : NULL;
}

static int h_page(void *ctx)
{
	struct card *c = ctx_card(ctx);
	return c ? c->apage : 0;
}

static void h_set_page(void *ctx, int page)
{
	struct card *c = ctx_card(ctx);
	if (c)
		c->apage = page < 0 ? 0 : page;
}

static const char *h_menu_app(void *ctx)
{
	const struct home *h = ((struct modctx *)ctx)->h;
	return h->sheet == SHEET_MENU ? h->menu_app : NULL;
}

static void h_changed(void *ctx)
{
	((struct modctx *)ctx)->h->dirty_bg = true;
}

static void host_fill(struct modctx *m)
{
	m->host = (struct ghm_host){
		.size = sizeof m->host, .ctx = m,
		.app_count = h_app_count, .app_at = h_app_at, .app_find = h_app_find,
		.favourite_count = h_fav_count, .favourite_at = h_fav_at,
		.setting_str = h_setting_str, .page = h_page, .set_page = h_set_page,
		.menu_app = h_menu_app, .changed = h_changed,
	};
}

void card_module_start(struct home *h, struct card *c)
{
	if (!c->mod || c->inst || !c->mod->ok)
		return;
	if (!c->mctx) {
		c->mctx = calloc(1, sizeof *c->mctx);
		if (!c->mctx)
			return;
		c->mctx->h = h;
		snprintf(c->mctx->uuid, sizeof c->mctx->uuid, "%s", c->uuid);
		host_fill(c->mctx);
	}
	char err[200] = "";
	c->inst = c->mod->api->init(&c->mctx->host, err, sizeof err);
	if (!c->inst) {
		snprintf(c->fail, sizeof c->fail, "%s", err[0] ? err : "the module did not start");
		fprintf(stderr, "glassine-home: %s: %s\n", c->mod->ref, c->fail);
	}
}

void card_module_stop(struct card *c)
{
	if (c->inst && c->mod)
		c->mod->api->destroy(c->inst);
	c->inst = NULL;
	free(c->mctx);
	c->mctx = NULL;
}

struct ghm_action card_module_act(struct card *c, bool hold, const struct rect *r)
{
	struct ghm_action none = { GHM_NONE, NULL, NULL, NULL };
	if (!c->inst || !c->mod)
		return none;
	double x = r->x + r->w / 2, y = r->y + r->h / 2;
	if (hold)
		return c->mod->api->hold ? c->mod->api->hold(c->inst, x, y) : none;
	return c->mod->api->tap(c->inst, x, y);
}

bool card_module_title(const struct card *c, char *buf, size_t len)
{
	return c->inst && c->mod && c->mod->api->title && c->mod->api->title(c->inst, buf, len);
}

bool card_module_preferred(const struct card *c, double body_w, double *body_h)
{
	const struct ghm_module *api = c->mod ? c->mod->api : NULL;
	return c->inst && api && api->size >= offsetof(struct ghm_module, preferred) + sizeof api->preferred &&
	       api->preferred && api->preferred(c->inst, body_w, body_h);
}

struct init_ud { struct value *props; };

static void initial_set(void *ud, const char *key, const char *value)
{
	struct init_ud *u = ud;
	if (!u->props)
		u->props = v_map();
	v_map_set(u->props, key, v_str(value));
}

struct value *module_initial_props(struct home *h, const struct module *m)
{
	if (!m->ok || !m->api->initial_settings)
		return NULL;
	struct modctx tmp = { .h = h };
	host_fill(&tmp);
	struct init_ud u = { NULL };
	m->api->initial_settings(&tmp.host, initial_set, &u);
	return u.props;
}
