/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Home's layout file, ~/.config/glassine/home.conf ($XDG_CONFIG_HOME respected):
 * the widgets, each with its instance id, widget, weight and settings, the pages (one
 * tree of rows and columns each, the shared fluid layout of GlassineOS/ui) and the
 * favourite apps.
 *
 *   version = 2
 *   favourites = ["org.example.App"]
 *
 *   [[widget]]          # or widget = [] for a layout emptied on purpose
 *   uuid = "0f6d3c1e-...-..."
 *   widget = "builtin/reading"     # source/id: builtin, system, user, or home (native)
 *   weight = 2                     # 1 to 9, optional; grow = true: takes leftover space
 *   props = { category = "Games" }
 *
 *   [[node]]            # a row or column; its kids are node ids or widget uuids
 *   id = "n1"
 *   kind = "col"        # land = "row": the kind when the screen is turned
 *   kids = ["0f6d3c1e-...-..."]
 *
 *   [[page]]
 *   root = "n1"
 *
 * A file of version 1 (pages packed on a fixed grid, a size per widget) is read and its pages
 * turned into trees (conf.converted); the next write is version 2.
 *
 * The format and the rules for sharing the file (Settings edits favourites) are in
 * docs/home-conf.md. Every write goes to home.conf.tmp in the same directory, is synced,
 * then renamed over the file, under an exclusive flock on home.conf.lock.
 */
#ifndef GH_CONF_H
#define GH_CONF_H

#include <stdbool.h>
#include <stddef.h>

#include "value.h"

#define CONF_VERSION 2
#define CONF_MAX_WIDGETS 256
#define LAYOUT_KIDS 8     /* children of one row or column (GlassineOS/ui's plain tree) */
#define LAYOUT_ITEMS 32   /* widgets on one page */

enum { LN_ROW, LN_COL, LN_ITEM };

/* A node of a page's tree: a row or column, or an item (a widget instance, by uuid). */
struct lnode {
	int kind;
	int land;            /* a row or column: its kind when the screen is turned (same as kind: none) */
	int weight;          /* 1 to 9 */
	bool grow;           /* takes leftover space */
	struct lnode *c[LAYOUT_KIDS];
	int nc;
	char uuid[37];       /* LN_ITEM */
};

struct instance {
	char uuid[37];
	char *widget;
	struct value *props; /* map of saved settings */
};

struct home_conf {
	struct instance *w;
	size_t n;
	struct lnode **pages;   /* the pages' roots, in order */
	size_t npages;
	bool converted;      /* read from an older version: the next write makes it the current one */
	char **favourites;
	size_t nfav;
	bool read_only;      /* written by a newer Home, or unreadable: never overwrite it */
	bool has_widgets;    /* the file has a widget key ([[widget]] tables or widget = []) */
};

/* $XDG_CONFIG_HOME/glassine/home.conf or $HOME/.config/glassine/home.conf */
bool conf_default_path(char *out, size_t len);

/*
 * Loads the file. A missing file is an empty layout. A file that can't be read, or a newer
 * version, loads nothing and marks the layout read-only: the file is left where it is and
 * is not written over (FR-043); err says why.
 */
bool conf_load(const char *path, struct home_conf *c, char *err, size_t errlen);
/*
 * Writes the caller's layout under the lock (waiting for it as long as it takes), without
 * reading what is on disk first. Test-only: Home writes through core.c's save_conf, which
 * merges with Settings' changes. A new writer must re-read under the lock too.
 */
bool conf_save(const char *path, const struct home_conf *c, char *err, size_t errlen);
void conf_free(struct home_conf *c);

/*
 * The file without side effects: its bytes (NULL when missing or unreadable), and when
 * they parse (CONF_OK) the layout in c. Nothing is renamed or locked; writers rename a
 * whole file into place, so a read needs no lock.
 */
enum conf_state { CONF_OK, CONF_MISSING, CONF_UNREADABLE, CONF_BROKEN, CONF_NEWER };
char *conf_read(const char *path, size_t *len, enum conf_state *state, struct home_conf *c, char *err, size_t errlen);
/* Parses a file's text; on failure c is empty (read_only set for a newer version). */
bool conf_parse(const char *text, size_t len, struct home_conf *c, char *err, size_t errlen);
/* The file's text as Home writes it; NULL (err) if a setting can't be written. */
char *conf_format(const struct home_conf *c, size_t *len, char *err, size_t errlen);
/*
 * The lock every writer takes: an exclusive flock on PATH.lock (created if missing,
 * never deleted). timeout_ms < 0 waits as long as it takes; 0 tries once. Returns the fd to pass to
 * conf_unlock, or -1 (errno EWOULDBLOCK when the wait ran out).
 */
int conf_lock(const char *path, int timeout_ms);
void conf_unlock(int fd);
/* PATH.tmp, fsync, rename over PATH, fsync the directory. The caller holds the lock. */
bool conf_write_text(const char *path, const char *text, size_t len, char *err, size_t errlen);

bool conf_favourites_equal(const struct home_conf *a, const struct home_conf *b);
bool conf_widgets_equal(const struct home_conf *a, const struct home_conf *b);
bool conf_instance_equal(const struct instance *a, const struct instance *b);
/* Moves src's favourites (or widgets) into dst, freeing dst's. */
void conf_take_favourites(struct home_conf *dst, struct home_conf *src);
void conf_take_widgets(struct home_conf *dst, struct home_conf *src);

/* "builtin/reading", "user/my-clock", "home/all-apps" */
bool conf_widget_ref_valid(const char *ref);

/*
 * Appends a widget at the end of the last page (a new page when that page's root or the page is
 * full); props may be NULL. Returns its index or -1.
 */
int conf_add(struct home_conf *c, const char *widget, const struct value *props);
/* A widget without a place (the caller puts its item in a tree, then conf_place_check). */
int conf_add_instance(struct home_conf *c, const char *widget, const struct value *props);
/* Removes widget i and its item from its page; empty rows and columns and empty pages go. */
bool conf_remove(struct home_conf *c, size_t i);
/* The instance alone (its item stays in the trees: the caller takes it out, or tidies). */
void conf_remove_instance(struct home_conf *c, size_t i);
int conf_find(const struct home_conf *c, const char *uuid);
/* A copy of the whole layout (widgets, pages, favourites). */
bool conf_clone(struct home_conf *dst, const struct home_conf *src);
/*
 * Makes the pages consistent after the caller changed them: rows and columns left with one child give
 * way to it, empty ones go, empty pages close up, a widget on no page goes at the end of the last, an
 * item for no widget goes. Returns false when a page has more than LAYOUT_ITEMS items.
 */
bool conf_normalize(struct home_conf *c);

/* The tree */
struct lnode *ln_new(int kind);
struct lnode *ln_item(const char *uuid, int weight, bool grow);
void ln_free(struct lnode *n);
struct lnode *ln_clone(const struct lnode *n);
bool ln_equal(const struct lnode *a, const struct lnode *b);
int ln_items(const struct lnode *n);
/* The item with this uuid under n (NULL: none). */
struct lnode *ln_find(struct lnode *n, const char *uuid);

/* A random version 4 UUID. */
bool uuid_v4(char out[37]);

#endif
