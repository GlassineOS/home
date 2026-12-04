/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * glassine-home widget module interface, version 1.1 (spec 001 FR-060 to FR-068,
 * docs/modules.md).
 *
 * A module is a shared object installed in Home's system module folder, with a data
 * manifest beside it. It exports one symbol, ghm_module_entry(), which returns a
 * static struct ghm_module. Every call, on both sides, happens on Home's main thread;
 * nothing here is thread safe. Strings Home hands out (struct ghm_app, setting_str,
 * favourite_at) stay valid only until the call returns to Home: copy what you keep.
 * Strings a module hands back (struct ghm_action) must stay valid until the next call
 * into the module.
 *
 * Link a module against the shared libglassine-ui, not a static copy: the metrics
 * (text size, density) are that library's process-wide state.
 *
 * Compatibility: Home refuses a module whose abi_major differs from GHM_ABI_MAJOR. A
 * newer minor adds fields at the end of the structs; sizes tell what is there.
 */
#ifndef GLASSINE_HOME_MODULE_H
#define GLASSINE_HOME_MODULE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <glassine-ui.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GHM_ABI_MAJOR 1
#define GHM_ABI_MINOR 1

struct ghm_rect { double x, y, w, h; };

/* What a module answers to a tap or a hold. */
enum ghm_action_kind {
	GHM_NONE = 0,
	GHM_OPEN_APP,      /* app (desktop id), and file when it should open in that app */
	GHM_SETTINGS_PAGE, /* page: a Settings page ("apps/ID") */
	GHM_APP_MENU,      /* app: Home shows its app menu (open here, favourite, configure) */
	GHM_CHANGED,       /* the module's content changed: redraw the card */
};
struct ghm_action {
	uint32_t kind;
	const char *app, *file, *page;
};

/* An installed app, from Home's catalog. */
struct ghm_app {
	const char *id, *name, *icon, *category, *origin; /* origin: "Flatpak" or "" */
	bool twin;                                        /* another app has the same name */
};

/* The set of an initial setting (ghm_module.initial_settings). */
typedef void (*ghm_set_fn)(void *ud, const char *key, const char *value);

/* What Home gives a module. ctx is passed as the first argument of every call. */
struct ghm_host {
	uint32_t size;       /* sizeof, for the version that built Home */
	void *ctx;
	size_t (*app_count)(void *ctx);                       /* apps sorted A-Z by name */
	bool (*app_at)(void *ctx, size_t i, struct ghm_app *out);
	bool (*app_find)(void *ctx, const char *id, struct ghm_app *out);
	size_t (*favourite_count)(void *ctx);                 /* in the user's order */
	const char *(*favourite_at)(void *ctx, size_t i);
	/* the module's own setting (string settings only); NULL when unset or not a string */
	const char *(*setting_str)(void *ctx, const char *key);
	/* the module's pager position; Home resets it to 0 when settings or size change */
	int (*page)(void *ctx);
	void (*set_page)(void *ctx, int page);
	/* the app whose menu is open, or NULL */
	const char *(*menu_app)(void *ctx);
	/* the content changed: redraw this card (and nothing else) */
	void (*changed)(void *ctx);
};

enum { GHM_HIT_HOLD = 1 }; /* the area also answers a hold (GHM_APP_MENU) */

/* Where, and what, the module draws. All rectangles are in logical (design) px. */
struct ghm_draw {
	uint32_t size;
	UiGc *gc;                  /* gc->t is the voice */
	const UiVoice *voice;
	struct ghm_rect card;      /* the whole card; Home has drawn its frame */
	struct ghm_rect head;      /* its header row: name at the left, room for pager buttons at the right */
	struct ghm_rect body;      /* below the header */
	bool edit;                 /* Arrange: draw dimmed, report no areas */
	double tap_min;            /* the least size of a tap target (0: none) */
	void *hit_ctx;
	/* report a tap area; focusable by Tab; radius of its focus ring's shape. Order = Tab order. */
	void (*hit)(void *hit_ctx, struct ghm_rect r, double radius, unsigned flags);
};

struct ghm_module {
	uint32_t abi_major, abi_minor;
	uint32_t size;             /* sizeof(struct ghm_module) the module was built with */

	/* required */
	void *(*init)(const struct ghm_host *host, char *err, size_t errlen); /* NULL + err: failed */
	void (*destroy)(void *inst);
	void (*draw)(void *inst, const struct ghm_draw *d);
	/* a tap on a reported area, given by its centre (a touch or Enter) */
	struct ghm_action (*tap)(void *inst, double x, double y);

	/* optional (NULL = not used) */
	struct ghm_action (*hold)(void *inst, double x, double y);
	void (*settings_changed)(void *inst);
	/* wake: a listed file changed or the interval passed; trigger 0 = Home appeared, 1 = file, 2 = interval */
	void (*wake)(void *inst, unsigned trigger);
	/* absolute paths of files that should wake it (on_change in its manifest); at most max */
	size_t (*files)(void *inst, const char **paths, size_t max);
	/* a title for the card instead of the manifest's name; false: use the name */
	bool (*title)(void *inst, char *buf, size_t len);
	/* settings of a new card, before it has an instance (set once per setting) */
	void (*initial_settings)(const struct ghm_host *host, ghm_set_fn set, void *ud);
	/*
	 * Minor 1 (check `size`): the height the module's body prefers, in design px, for a body
	 * body_w wide (the card's header and padding are Home's). Home asks while it lays a page
	 * out; false or no such call: the manifest's preferred_height. Home never gives the card
	 * less than its manifest's min_height.
	 */
	bool (*preferred)(void *inst, double body_w, double *body_h);
};

#define GHM_ENTRY_SYMBOL "ghm_module_entry"
const struct ghm_module *ghm_module_entry(void);

#ifdef __cplusplus
}
#endif
#endif
