/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * glassine-home's core: the model (layout file, catalog, apps, widget runs), the
 * scene (painted with GlassineOS/ui into an offscreen canvas), input and the
 * decisions when to paint. The Wayland side (wl.c) and the tests only feed it sizes,
 * input and time, and get back damage rectangles to commit.
 *
 * Painting: every paint draws the whole scene into a fresh canvas and compares it
 * with the last one in tiles. Changed tiles are grouped by the smallest region that
 * holds them (an image slot, a card, the header, ...) and that region's rectangle is
 * damaged, so a changed card is one rectangle and an image filling in is only its
 * slot. Nothing changed = no commit. All damage of one paint goes in one commit.
 *
 * When: input paints at once; everything else (widget output, images, the clock,
 * apps or the voice changing) waits until at least a second has passed since the
 * last background paint. Nothing animates.
 */
#ifndef GH_HOME_H
#define GH_HOME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cairo.h>
#include <glassine-ui.h>
#include <glassine-ui-flex.h>

#include "apps.h"
#include "catalog.h"
#include "conf.h"
#include "desc.h"
#include "modreg.h"
#include "sandbox.h"
#include "sched.h"

#define HOLD_MS 550
#define BG_PAINT_MS 1000
#define DEBOUNCE_QUIET_MS 500
#define DEBOUNCE_MAX_MS 3000
#define MAX_HITS 512
#define MAX_REGIONS 128
#define MAX_DAMAGE 64
/* FR-041: a press counts this far around a smaller control (hit_at), in design px; and never
 * less than the smallest tap target in millimetres (ui_min_tap, home_touch_min) */
#define TOUCH_MIN 48
/* the design's system bar, which stays on top when the screen is turned (GlassineOS/ui ui_flex_turned_size) */
#define SYS_BAR 40
#define IMAGE_MAX_BYTES (20 * 1024 * 1024)
/* sources over this many pixels aren't decoded (dashed frame): memory follows the pixels, not the bytes */
#define IMAGE_MAX_SOURCE_PX (40LL * 1000 * 1000)
/*
 * An action that saves waits this long for home.conf.lock on the UI loop, then keeps the
 * change and home_tick retries without waiting. Settings holds the lock for the length of
 * one write, so a longer wait only freezes input behind a stalled holder.
 */
#define CONF_LOCK_WAIT_MS 100
#define CONF_RETRY_MS 1000       /* after a failed write (a full disk, say), the next try */

struct rect { double x, y, w, h; };

enum orient { ORIENT_PORTRAIT, ORIENT_LANDSCAPE };

enum act {
	A_NONE,
	A_PAGE_PREV, A_PAGE_NEXT, A_PAGE_GOTO /* a: page */, A_ARRANGE,
	A_FLEX,           /* a: the library's operation or Home's (enum home_op), b: its argument */
	A_MODULE,         /* a: card; a tap on an area a widget module reported (hold: hit.hold) */
	A_WBUTTON,        /* a: card, b: button index in its description */
	A_SHEET_CLOSE, A_SHEET_OUTSIDE, A_SHEET_PREV, A_SHEET_NEXT,
	A_MENU_NEW, A_MENU_HERE, A_MENU_FAV, A_MENU_CONF,
	A_SET_ROW,        /* a: item, b: row of a list in the settings description */
	A_SET_BUTTON,     /* a: item */
};

struct hit {
	struct rect r;
	enum act act;
	int a, b;
	char id[APP_ID_MAX];
	bool focus;       /* reachable with Tab */
	bool hold;        /* a hold answers too (a module's area: GHM_HIT_HOLD) */
	double radius;    /* of the focus ring's shape */
};

enum region_kind { R_HEADER, R_PAGE, R_CARD, R_SLOT, R_HINT, R_SHEET };
struct region { struct rect r; enum region_kind kind; int card; };

/* An image slot's picture, prepared off the main thread (images.c). */
struct img {
	char key[64];          /* hash of source, its date, slot size, fit and dithering */
	int w, h;              /* device px */
	cairo_surface_t *surf; /* NULL until ready */
	bool failed, queued;
};

struct card {
	char uuid[37];
	const struct module *mod;      /* a widget module's card (modreg.h); NULL for a script widget */
	void *inst;                    /* its instance; NULL when it failed to start (fail says why) */
	struct modctx *mctx;           /* what the module's host calls find the card by */
	const struct catalog_entry *ce; /* script widgets; NULL when the widget is gone */
	const struct manifest *m;      /* the widget's manifest, or the native one's (settings); NULL for none */
	const char *dir;
	struct value *props;           /* effective settings */
	struct value *desc;            /* last good output */
	struct value *edit_desc;       /* the settings sheet's description */
	struct widget_state st;
	char fail[200];                /* why the last run failed */
	char *files[BROKER_MAX_FILES];
	size_t nfiles;
	struct debounce db;
	bool want_run, want_edit;
	enum trigger trig;
	int apage;                     /* a module's own pager position */
	struct img img[DESC_MAX_IMAGES];
};

/* Home's own arranging operations, after the library's (UI_FLEX_APP on) */
enum home_op {
	HO_DONE = UI_FLEX_APP, HO_CANCEL, HO_DISCARD, HO_PAGE /* arg: page */, HO_PAGE_SWAP /* arg: -1 before, 1 after */,
	HO_PAGE_NEW, HO_ADD_ROW /* arg: the gallery's row */, HO_ARRANGE, HO_NOOP,
};

/* What Arrange works on (arrange.c): the layout as a copy that lives in h->conf until Done */
struct arrange {
	struct home_conf saved;        /* the layout as it was when Arrange opened (Cancel puts it back) */
	UiFlexNode **root;             /* one tree per page, in step with h->conf.pages after every operation */
	size_t npages;
	char **ids;                    /* the items' widget uuids (the trees point at them) */
	size_t nids;
	UiFlexPlain plain;             /* the page being arranged */
	UiFlexArrange a;
	bool dirty;                    /* Home's own changes (pages, settings); the library's is a.dirty */
	bool asking;                   /* the question: discard the changes? */
	char notice[200];              /* what the last action said (the foot's line) */
	int bad_page;                  /* the first page that doesn't fit (-1: all do), set by the paint */
	double bad_deficit;
	bool bad_turned;
	bool bad_here;                 /* it is the page shown */
	UiFlexGrid grid;               /* the page as last painted, and where its origin was (the drag by hand) */
	double ox, oy;
};

enum sheet { SHEET_NONE, SHEET_MENU, SHEET_GALLERY, SHEET_SETTINGS };

/* What the outside does for Home. */
struct home_io {
	/* the damage of one paint, in canvas device px; one commit */
	void (*commit)(void *ud, const struct rect *r, int n);
	void *ud;
};

/* A file Home reads again when it changes: its folder is watched, or, while that is missing, the nearest one above it. */
struct fwatch { char path[1024]; char dir[1024]; int wd; };

struct home {
	/*
	 * size: the window in design px (its logical size: the compositor's scale is the
	 * factor), the canvas in device px, and the factor, device px per design px (whole
	 * or not). The grid follows the size: more rows and lanes in a larger window.
	 */
	int W, H;
	int dw, dh;
	double S;
	enum orient orient;
	/*
	 * The text size (1.0 to 1.5, ~/.config/glassine/text-size) and the millimetres of
	 * a design px on the glass (0: unknown, no minimum sizes): the factor over the
	 * density of the output Home is on, from the session's output-scale file, else
	 * from the size the output reports.
	 */
	double text, mm_per_px;
	char out_key[256], out_name[64]; /* the output Home is on: its key and its connector */
	double out_density;              /* from the size it reports; 0: none or not plausible */
	struct fwatch fw_text, fw_scale, fw_font;
	const UiVoice *v;
	char voice_name[32];
	bool voice_fixed;              /* GLASSINE_HOME_VOICE */

	char conf_path[1024];
	struct home_conf conf;
	char *disk_text;               /* the file as Home last read or wrote it (NULL: none) */
	size_t disk_len;
	bool save_pending;             /* the lock was busy or the write failed: write again from home_tick */
	long long save_retry_ms;       /* not before this (mono_ms), after a failed write; 0: it didn't fail */
	int reloads, conf_refused;     /* outside changes taken; files left alone (tests, logs) */
	uint64_t refused_hash;         /* the file Home last refused to load, logged once */
	struct catalog cat;
	char builtin_root[1024], system_root[1024], module_root[1024];
	struct modreg mods;            /* widget modules (FR-060) */
	struct apps apps;
	struct card *cards;
	size_t ncards;

	struct zygote *z;
	struct run *run;
	struct run_result rr;
	int run_card;
	bool run_edit;

	/* view */
	int page, npages;
	bool edit;
	struct arrange *arr;           /* Arrange (edit) */
	bool pending_outside;          /* the file's widgets changed outside while Arrange was open */
	bool dragging;                 /* a drag by hand began on the selection */
	bool page_short;               /* the page shown doesn't fit: every widget at its least, clipped */
	enum sheet sheet;
	int sheet_card;
	char menu_app[APP_ID_MAX];
	int sheet_page, sheet_pages;
	int focus;                     /* index among the focusable hits, -1 none */

	/* the last paint */
	struct hit hits[MAX_HITS];
	int nhits;
	struct region regions[MAX_REGIONS];
	int nregions;
	cairo_surface_t *cur;
	int commits;                   /* counts commits (tests) */
	bool dirty_now, dirty_bg;
	long long last_bg_ms;

	/* a press */
	bool pressing, held;
	int press_hit;
	long long press_ms;
	double px, py;

	/* watching files */
	int ino;
	struct { int wd; char *dir; } watch[64];
	int nwatch;
	int wd_apps[16], wd_cat[3], wd_shellconf, wd_eink, wd_conf;

	/* images */
	struct imgq *iq;
	bool dither;
	char dither_pattern[16];

	long long now_s;               /* GLASSINE_HOME_NOW (tests), else 0 = the clock */
	long minute;                   /* the clock's minute as last painted */
	char launch_cmd[512], hide_cmd[512];
	struct home_io io;
};

/* Sets up everything but the zygote (started by main before any thread). */
bool home_init(struct home *h, struct zygote *z, const struct home_io *io);
void home_free(struct home *h);
/*
 * The window is W x H design px at S device px per design px; the canvas is that in
 * device px, rounded (ui_device_px), as a surface's buffer is at a fractional scale.
 */
void home_resize(struct home *h, int W, int H, double S);
/* The same for a canvas of a given size in device px: the window is that over S, rounded. */
void home_resize_px(struct home *h, int dw, int dh, double S);
/*
 * The output Home is on: its key (the session's, as in the output-scale file; NULL or
 * "": unknown), its connector name, and its density from the size it reports (px per
 * mm; 0: none). Sets the millimetres of a design px, and paints if they changed.
 */
void home_output(struct home *h, const char *key, const char *name, double density);
/* The touch area's least size in design px: TOUCH_MIN, or the smallest tap target if that is more. */
double home_touch_min(const struct home *h);
/* Home appears: run every widget once. */
void home_appear(struct home *h);

/* The event loop: fds to poll (POLLIN), what to do when they are ready or time passes. */
int home_fds(struct home *h, int *fds, int max);
void home_ready(struct home *h, int fd);
/* Runs due work and paints when it should; returns ms until it wants to be called again. */
int home_tick(struct home *h);
/*
 * The zygote is gone (killed, out of memory): no widget runs again in this process, and
 * it can't be forked anew (Home has threads by now). The loop then exits non-zero, and
 * the session starts Home again with a fresh one.
 */
bool home_helper_gone(const struct home *h);

/* Input, in logical px. */
void home_press(struct home *h, double x, double y);
void home_release(struct home *h, double x, double y);
void home_cancel(struct home *h);
enum key { K_TAB, K_BACKTAB, K_ENTER, K_SPACE, K_ESCAPE };
void home_key(struct home *h, enum key k);

/* Paints now if anything changed (tests: also after background changes). */
void home_paint(struct home *h, bool background_too);

/* scene.c */
void scene_paint(struct home *h, cairo_t *cr);
/* The page's area in a window of W x H design px (the same in browse and in Arrange). */
struct rect scene_page_rect(const struct home *h, int W, int Hh);
/* The height of a card's own header and padding above and below its body. */
double scene_card_chrome(const struct home *h, const struct card *c);

/* arrange.c: the layout of a page and Arrange (the shared arranging of GlassineOS/ui, spec 004) */
struct node_sizes { double min_w, need_w, min_h, need_h; };
void arrange_card_sizes(const struct home *h, int ci, bool land, double page_w, struct node_sizes *out);
/* The tree of page p of the layout (items point at the widgets' uuids in h->conf), for browse; free with ui_flex_node_free. */
UiFlexNode *arrange_page_tree(const struct home *h, int p);
/* Fills the sizes the widgets declare, then lays the tree out in a w x h area. */
void arrange_solve(const struct home *h, UiFlexNode *root, double w, double hh, bool land, UiFlexGrid *out);
bool arrange_open(struct home *h);
/* Closes Arrange: apply = keep the layout (Done), else put the saved one back (Cancel). */
void arrange_close(struct home *h, bool apply);
/* One operation (the library's, or Home's); true when something changed on screen. */
bool arrange_act(struct home *h, int op, int arg);
void arrange_select_page(struct home *h, int p);
/* After the paint's layout: the fit of every page, upright and turned (sets bad_*, a.short_). */
void arrange_fit(struct home *h);
/* The widget that is selected: its index in conf.w, or -1. */
int arrange_selected(const struct home *h);
bool arrange_changed(const struct home *h);
/* The drag by hand (the library's), in logical px; returns UI_FLEX_R_* flags for the release. */
int arrange_press(struct home *h, double x, double y);
bool arrange_motion(struct home *h, double x, double y);
int arrange_release(struct home *h, double x, double y);
/* The paint's window as laid out by the last scene (arrange.c needs it for the fit). */
void home_cards_sync(struct home *h);
void home_save(struct home *h);
void home_outside(struct home *h);                  /* the layout file changed: read it again */
void home_open_settings(struct home *h, int ci);
void home_gallery_opened(struct home *h);
void home_close_sheet(struct home *h);
void home_motion(struct home *h, double x, double y);
const char *card_name(const struct home *h, const struct card *c, char *buf, size_t len);
bool card_has_settings(const struct home *h, const struct card *c);
long long home_now(const struct home *h);
bool home_is_fav(const struct home *h, const char *id);
void home_status(const struct home *h, char *title, size_t tlen, char *sub, size_t slen);

/* modhost.c: what widget modules get from Home, and their instances */
void card_module_start(struct home *h, struct card *c);
void card_module_stop(struct card *c);
/* The module's answer to a tap (hold: false) or a hold on the area r; applied by core.c */
struct ghm_action card_module_act(struct card *c, bool hold, const struct rect *r);
/* The card's title when its module has one */
bool card_module_title(const struct card *c, char *buf, size_t len);
/* The height the module's body prefers for a body this wide (module interface 1.1) */
bool card_module_preferred(const struct card *c, double body_w, double *body_h);
/* A new card's settings from its module (a map; NULL when none) */
struct value *module_initial_props(struct home *h, const struct module *m);

/*
 * frames.c: the bookkeeping behind wl.c's commits. A paint's damage goes to every
 * buffer (each copies what changed since it was last shown) and to the surface (what
 * changed since the last commit). A paint while both buffers are with the compositor
 * isn't committed then: it is owed, and committed when a buffer comes back.
 */
#define FRAME_BUFFERS 2
struct frames {
	struct { bool busy; struct rect dmg[MAX_DAMAGE]; int ndmg; bool all; } b[FRAME_BUFFERS];
	struct rect sdmg[MAX_DAMAGE];
	int nsdmg;
	bool sall;
	bool owed;
	int cw, ch; /* the canvas the lists are in */
};
void frames_init(struct frames *f);
/*
 * The canvas is w x h. After a change of size every buffer copies it whole and the
 * surface damages all of it: a list from the old size doesn't fit the new one.
 */
void frames_canvas(struct frames *f, int w, int h);
void frames_damage(struct frames *f, const struct rect *r, int n);
/* r within a w x h buffer, as whole pixels [x0, x1) x [y0, y1); false when nothing is left */
bool frames_clip(const struct rect *r, int w, int h, int *x0, int *y0, int *x1, int *y1);
/* A free buffer, or -1: then the frame is owed. */
int frames_pick(struct frames *f);
/* Buffer i was committed: it is busy, and nothing is left to copy or damage. */
void frames_shown(struct frames *f, int i);
void frames_released(struct frames *f, int i);

/* images.c: a worker thread that prepares image slots */
struct imgq *imgq_start(void);
void imgq_stop(struct imgq *q);
int imgq_fd(struct imgq *q);
/* Requests slot i of card c (source, slot size in device px); fills c->img[i] when ready. */
void img_request(struct home *h, struct card *c, int i, const struct value *item, int w, int hh);
/* Collects finished images; returns true when one arrived. */
bool imgq_collect(struct home *h);
void img_clear(struct img *im);
/* The book's freedesktop thumbnail (large first), for cover: sources. */
bool img_cover_path(const char *book, char *out, size_t len);
/*
 * The size a sw x sh source is decoded at for a w x h slot: shrunk to the fit (cover or
 * contain) when that is smaller, else the source's own size, never larger. Cover is
 * cropped from it afterwards, so a long thin source never decodes to slot x aspect.
 * False for a source over max_px pixels (IMAGE_MAX_SOURCE_PX; tests pass less).
 */
bool img_decode_size(int sw, int sh, int w, int h, bool contain, long long max_px, int *tw, int *th);
/*
 * A source's format (a MIME type) and size, from its header alone: PNG, JPEG, WebP or GIF.
 * NULL for any other format, for an animation (APNG, an animated WebP, a GIF of more than
 * one image) and for a header that doesn't give the size.
 */
const char *img_measure(const unsigned char *d, size_t n, int *w, int *h);
/* The worker's job for one slot: w x h greys (0 = black), or NULL (not measured, broken, too large). */
unsigned char *img_prepare(int fd, int w, int h, bool contain, int dmode, long long max_px);

#endif
