// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * glassine-home on Wayland: one xdg_toplevel (app_id glassine-home), shared-memory
 * buffers, touch, pointer and keyboard. The session (GlassineOS/shell's swayd) keeps
 * it in sway's scratchpad and shows it floating over the work area; Home never
 * fullscreens itself and hides only through `glassine-swayd home hide`.
 *
 * Every paint of the core ends in at most one commit: the damaged rectangles are
 * copied from the core's canvas into a free buffer (which also gets what changed
 * since it was last used) and committed together. With both buffers still with the
 * compositor, the paint is owed (frames.c) and committed from the main loop once one
 * is released: commit never dispatches events, so no handler runs in a paint.
 *
 * A commit that answers a tap is said to be a page (the ink protocol's set_content,
 * where the compositor has it), so an e-ink panel shows it at once in one exact
 * refresh; the rule is GlassineOS/ui's (UiContent). What widgets repaint by themselves
 * says nothing. GLASSINE_HOME_CONTENT=off: nothing is said.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "home.h"
#include "term.h"
#include "winsize.h"
#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "glassine-ink-v1-client-protocol.h"

struct buffer {
	struct wl_buffer *b;
	void *data;
	int w, h, stride;
	size_t size;
};

/* an output: what it says of itself; the one the surface is on gives Home its density */
struct out {
	struct wl_output *o;
	uint32_t id;
	char name[64], make[64], model[64];
	int mode_w, mode_h, mm_w, mm_h, scale, transform;
	struct zxdg_output_v1 *xo;
	int lw, lh;              /* xdg-output's logical size (0: not said) */
};
#define MAX_OUTS 8

static struct {
	struct wl_display *d;
	struct wl_compositor *comp;
	struct wl_shm *shm;
	struct xdg_wm_base *wm;
	struct wl_seat *seat;
	struct out outs[MAX_OUTS];
	int nouts, on;           /* on: the output the surface entered last (-1: none yet) */
	/* the surface's preferred scale in 120ths (0: none said): device px per design px
	 * (shell spec 012), a buffer of that many px shown at the configured size */
	struct wp_fractional_scale_manager_v1 *fsman;
	struct wp_viewporter *vpr;
	struct wp_viewport *vp;
	struct zxdg_output_manager_v1 *xom;
	uint32_t frac;
	struct wl_surface *surf;
	struct glassine_ink_manager_v1 *inkman;
	struct glassine_ink_surface_v1 *inks;
	uint32_t ink_ver;
	UiContent said;          /* what the next commit is */
	bool tap;                /* a tap changed something: the next paint answers it */
	unsigned paints;         /* paints of the core, counted to see whether that paint came */
	struct xdg_surface *xs;
	struct xdg_toplevel *top;
	struct wl_pointer *ptr;
	struct wl_touch *touch;
	struct wl_keyboard *kbd;
	struct xkb_context *xkb;
	struct xkb_keymap *km;
	struct xkb_state *ks;
	int cw, ch;              /* configured size, logical px (= design px) */
	bool configured, activated, running;
	double px, py;
	int touch_id;
	struct buffer buf[FRAME_BUFFERS];
	struct frames f;         /* which buffer is free, what each copies and the surface damages */
	struct home *h;
} W = { .on = -1, .touch_id = -1, .running = true };

/* ---- buffers ----------------------------------------------------------------------- */

static void buf_release(void *data, struct wl_buffer *b)
{
	frames_released(&W.f, (int)((struct buffer *)data - W.buf));
}
static const struct wl_buffer_listener buf_listener = { buf_release };

static void wlbuf_free(struct buffer *b)
{
	if (b->b)
		wl_buffer_destroy(b->b);
	if (b->data)
		munmap(b->data, b->size);
	memset(b, 0, sizeof *b);
}

static bool buf_make(struct buffer *b, int w, int h)
{
	wlbuf_free(b);
	b->w = w;
	b->h = h;
	b->stride = w * 4;
	b->size = (size_t)b->stride * h;
	int fd = memfd_create("glassine-home", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, (off_t)b->size)) {
		if (fd >= 0)
			close(fd);
		return false;
	}
	b->data = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (b->data == MAP_FAILED) {
		b->data = NULL;
		close(fd);
		return false;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(W.shm, fd, (int)b->size);
	b->b = wl_shm_pool_create_buffer(pool, 0, w, h, b->stride, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_buffer_add_listener(b->b, &buf_listener, b);
	return true;
}

/* the canvas is the buffer's size here (present), so a rect clipped to one fits both */
static void copy_rect(struct buffer *b, const unsigned char *src, int sstride, const struct rect *r)
{
	int x0, y0, x1, y1;
	if (!frames_clip(r, b->w, b->h, &x0, &y0, &x1, &y1))
		return;
	for (int y = y0; y < y1; y++)
		memcpy((char *)b->data + (size_t)y * b->stride + x0 * 4, src + (size_t)y * sstride + x0 * 4, (size_t)(x1 - x0) * 4);
}

/* Commits the canvas as it is now into a free buffer; with none free, the frame stays owed. */
static void present(void)
{
	struct home *h = W.h;
	if (!W.configured || !h->cur)
		return; /* a new canvas is coming, and its paint damages everything */
	int dw = cairo_image_surface_get_width(h->cur), dh = cairo_image_surface_get_height(h->cur);
	frames_canvas(&W.f, dw, dh);
	int i = frames_pick(&W.f);
	if (i < 0)
		return;
	struct buffer *b = &W.buf[i];
	if (b->w != dw || b->h != dh) {
		if (!buf_make(b, dw, dh))
			return;
		W.f.b[i].all = true;
	}
	const unsigned char *src = cairo_image_surface_get_data(h->cur);
	int sstride = cairo_image_surface_get_stride(h->cur);
	struct rect full = { 0, 0, dw, dh };
	if (W.f.b[i].all) {
		copy_rect(b, src, sstride, &full);
	} else {
		for (int k = 0; k < W.f.b[i].ndmg; k++)
			copy_rect(b, src, sstride, &W.f.b[i].dmg[k]);
	}
	wl_surface_attach(W.surf, b->b, 0, 0);
	const struct rect *sd = W.f.sall ? &full : W.f.sdmg;
	int nsd = W.f.sall ? 1 : W.f.nsdmg;
	for (int k = 0; k < nsd; k++)
		wl_surface_damage_buffer(W.surf, (int)sd[k].x, (int)sd[k].y, (int)ceil(sd[k].w), (int)ceil(sd[k].h));
	frames_shown(&W.f, i);
	int said = ui_content_frame(&W.said, 1);
	if (said != UI_CONTENT_NONE && W.inks)
		glassine_ink_surface_v1_set_content(W.inks, (uint32_t)said);
	wl_surface_commit(W.surf);
}

static void commit(void *ud, const struct rect *r, int n)
{
	if (!W.configured || !W.h->cur)
		return;
	W.paints++;
	frames_damage(&W.f, r, n);
	present();
}

/* ---- size ------------------------------------------------------------------------------- */

/* the outputs' whole scale: the one the surface is on, else the largest (as a compositor
 * without fractional scales has it) */
static int whole_scale(void)
{
	if (W.on >= 0)
		return W.outs[W.on].scale < 1 ? 1 : W.outs[W.on].scale;
	int s = 1;
	for (int i = 0; i < W.nouts; i++)
		if (W.outs[i].scale > s)
			s = W.outs[i].scale;
	return s;
}

/* device px per design px (shell spec 012): the factor the compositor gives the surface, as a
 * fractional scale, else as the outputs' whole one. GLASSINE_HOME_SCALE overrides both. */
static double scale(void)
{
	const char *e = getenv("GLASSINE_HOME_SCALE");
	if (e && atof(e) > 0)
		return atof(e);
	if (W.frac && W.vp)
		return W.frac / 120.0;
	return whole_scale();
}

static bool fractional(double S)
{
	return W.vp && fabs(S - lround(S)) > 1e-9;
}

/* The size of the frame in design px: the configured one, per axis, else the logical size of
 * the output the surface is on (before it has entered one, the first output that said its
 * mode: the surface is not on any output until it has a buffer), else the last resort. */
static void frame_size(double S, int *w, int *h)
{
	int ow = 0, oh = 0;
	int i = W.on;
	for (int k = 0; i < 0 && k < W.nouts; k++)
		if (W.outs[k].mode_w > 0 || W.outs[k].lw > 0)
			i = k;
	if (i >= 0) {
		const struct out *o = &W.outs[i];
		win_output_logical(o->lw, o->lh, o->mode_w, o->mode_h, o->transform, S, &ow, &oh);
	}
	win_size(W.cw, W.ch, ow, oh, w, h);
}

/* The window is the configured size in design px; the canvas that times the factor in device
 * px, shown at the configured size: through the viewport at a fractional factor, else at a
 * whole buffer scale (byte for byte what a whole scale always gave). */
static void apply_size(void)
{
	double S = scale();
	int lw, lh;
	frame_size(S, &lw, &lh);
	if (fractional(S)) {
		wl_surface_set_buffer_scale(W.surf, 1);
		wp_viewport_set_destination(W.vp, lw, lh);
	} else {
		if (W.vp)
			wp_viewport_set_destination(W.vp, -1, -1);
		wl_surface_set_buffer_scale(W.surf, (int)lround(S));
	}
	home_resize(W.h, lw, lh, S);
}

/* The output the surface is on: its key (spec 011: make, model and serial; wl_output has no
 * serial, so the key's start), its connector and the density of the size it reports. */
static void tell_output(void)
{
	if (W.on < 0)
		return;
	const struct out *o = &W.outs[W.on];
	char key[256];
	ui_output_key(o->make, o->model, NULL, o->name, key, sizeof key);
	double d = 0;
	if (o->mode_w > 0 && ui_size_plausible(o->mode_w, o->mode_h, o->mm_w, o->mm_h))
		d = o->mode_w / (double)o->mm_w;
	home_output(W.h, key, o->name, d);
}

/* ---- xdg ------------------------------------------------------------------------------- */

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial)
{
	xdg_wm_base_pong(wm, serial);
}
static const struct xdg_wm_base_listener wm_listener = { wm_ping };

static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial)
{
	xdg_surface_ack_configure(xs, serial);
	W.configured = true;
	apply_size();
	W.h->dirty_now = true;
}
static const struct xdg_surface_listener xs_listener = { xs_configure };

static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states)
{
	if (w > 0)
		W.cw = w;
	if (h > 0)
		W.ch = h;
	bool act = false;
	uint32_t *s;
	wl_array_for_each(s, states)
		if (*s == XDG_TOPLEVEL_STATE_ACTIVATED)
			act = true;
	if (act && !W.activated)
		home_appear(W.h); /* shown: run every widget once */
	W.activated = act;
}

static void top_close(void *d, struct xdg_toplevel *t)
{
	W.running = false;
}

static void top_bounds(void *d, struct xdg_toplevel *t, int32_t w, int32_t h) {}
static void top_caps(void *d, struct xdg_toplevel *t, struct wl_array *c) {}
static const struct xdg_toplevel_listener top_listener = { top_configure, top_close, top_bounds, top_caps };

/* ---- input --------------------------------------------------------------------------- */

/* surface coordinates are logical px, which are design px */
static double lx(double v)
{
	return v;
}

/* The finger or the button lifts: a tap. The core marks what it changed for the next
 * paint (home_tick, from the main loop): that paint's commit is the tap's answer, a page. */
static void release(void)
{
	home_release(W.h, W.px, W.py);
	if (W.h->dirty_now)
		W.tap = true;
}

static void p_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y)
{
	W.px = lx(wl_fixed_to_double(x));
	W.py = lx(wl_fixed_to_double(y));
}
static void p_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf)
{
	home_cancel(W.h);
}
static void p_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y)
{
	W.px = lx(wl_fixed_to_double(x));
	W.py = lx(wl_fixed_to_double(y));
	home_motion(W.h, W.px, W.py);
}
static void p_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t b, uint32_t st)
{
	if (b != BTN_LEFT)
		return;
	if (st == WL_POINTER_BUTTON_STATE_PRESSED)
		home_press(W.h, W.px, W.py);
	else
		release();
}
static void p_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {}
static void p_frame(void *d, struct wl_pointer *p) {}
static void p_axis_source(void *d, struct wl_pointer *p, uint32_t s) {}
static void p_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) {}
static void p_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) {}
/* seat version 5: the later events are never sent */
static const struct wl_pointer_listener ptr_listener = {
	.enter = p_enter, .leave = p_leave, .motion = p_motion, .button = p_button, .axis = p_axis,
	.frame = p_frame, .axis_source = p_axis_source, .axis_stop = p_axis_stop, .axis_discrete = p_axis_discrete,
};

static void t_down(void *d, struct wl_touch *t, uint32_t s, uint32_t tm, struct wl_surface *sf, int32_t id, wl_fixed_t x,
		   wl_fixed_t y)
{
	if (W.touch_id >= 0)
		return; /* one finger */
	W.touch_id = id;
	W.px = lx(wl_fixed_to_double(x));
	W.py = lx(wl_fixed_to_double(y));
	home_press(W.h, W.px, W.py);
}
static void t_up(void *d, struct wl_touch *t, uint32_t s, uint32_t tm, int32_t id)
{
	if (id != W.touch_id)
		return;
	W.touch_id = -1;
	release();
}
static void t_motion(void *d, struct wl_touch *t, uint32_t tm, int32_t id, wl_fixed_t x, wl_fixed_t y)
{
	if (id != W.touch_id)
		return;
	W.px = lx(wl_fixed_to_double(x));
	W.py = lx(wl_fixed_to_double(y));
	home_motion(W.h, W.px, W.py);
}
static void t_frame(void *d, struct wl_touch *t) {}
static void t_cancel(void *d, struct wl_touch *t)
{
	W.touch_id = -1;
	home_cancel(W.h);
}
static void t_shape(void *d, struct wl_touch *t, int32_t id, wl_fixed_t a, wl_fixed_t b) {}
static void t_orient(void *d, struct wl_touch *t, int32_t id, wl_fixed_t o) {}
static const struct wl_touch_listener touch_listener = { t_down, t_up, t_motion, t_frame, t_cancel, t_shape, t_orient };

static void k_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int32_t fd, uint32_t size)
{
	if (fmt != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		close(fd);
		return;
	}
	char *m = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (m == MAP_FAILED)
		return;
	if (W.ks)
		xkb_state_unref(W.ks);
	if (W.km)
		xkb_keymap_unref(W.km);
	W.km = xkb_keymap_new_from_string(W.xkb, m, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
	munmap(m, size);
	W.ks = W.km ? xkb_state_new(W.km) : NULL;
}
static void k_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) {}
static void k_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) {}
static void k_key(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t, uint32_t key, uint32_t state)
{
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !W.ks)
		return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(W.ks, key + 8);
	bool shift = xkb_state_mod_name_is_active(W.ks, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
	switch (sym) {
	case XKB_KEY_Tab:
		home_key(W.h, shift ? K_BACKTAB : K_TAB);
		break;
	case XKB_KEY_ISO_Left_Tab:
		home_key(W.h, K_BACKTAB);
		break;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		home_key(W.h, K_ENTER);
		break;
	case XKB_KEY_space:
		home_key(W.h, K_SPACE);
		break;
	case XKB_KEY_Escape:
		home_key(W.h, K_ESCAPE);
		break;
	default:
		break;
	}
}
static void k_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp)
{
	if (W.ks)
		xkb_state_update_mask(W.ks, dep, lat, lock, 0, 0, grp);
}
static void k_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay) {}
static const struct wl_keyboard_listener kbd_listener = { k_keymap, k_enter, k_leave, k_key, k_mods, k_repeat };

/* A device the seat loses (the touchscreen across a suspend, a Bluetooth
 * keyboard) leaves its object inert: the compositor sends it nothing again,
 * even when the device comes back. So a lost capability releases the object
 * (and ends a touch or press in progress), and a capability that comes back
 * gets a new one. */
static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps)
{
	bool rel = wl_seat_get_version(seat) >= WL_POINTER_RELEASE_SINCE_VERSION;

	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !W.ptr) {
		W.ptr = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(W.ptr, &ptr_listener, NULL);
	} else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && W.ptr) {
		if (W.h)
			home_cancel(W.h);
		if (rel)
			wl_pointer_release(W.ptr);
		else
			wl_pointer_destroy(W.ptr);
		W.ptr = NULL;
	}
	if ((caps & WL_SEAT_CAPABILITY_TOUCH) && !W.touch) {
		W.touch = wl_seat_get_touch(seat);
		wl_touch_add_listener(W.touch, &touch_listener, NULL);
	} else if (!(caps & WL_SEAT_CAPABILITY_TOUCH) && W.touch) {
		if (W.touch_id >= 0) {
			W.touch_id = -1;
			if (W.h)
				home_cancel(W.h);
		}
		if (rel)
			wl_touch_release(W.touch);
		else
			wl_touch_destroy(W.touch);
		W.touch = NULL;
	}
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !W.kbd) {
		W.kbd = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(W.kbd, &kbd_listener, NULL);
	} else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && W.kbd) {
		if (rel)
			wl_keyboard_release(W.kbd);
		else
			wl_keyboard_destroy(W.kbd);
		W.kbd = NULL;
	}
}
static void seat_name(void *d, struct wl_seat *s, const char *n) {}
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

static void o_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sp,
		       const char *mk, const char *md, int32_t tr)
{
	struct out *u = d;
	u->mm_w = pw;
	u->mm_h = ph;
	u->transform = tr;
	snprintf(u->make, sizeof u->make, "%s", mk ? mk : "");
	snprintf(u->model, sizeof u->model, "%s", md ? md : "");
}
static void o_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t r)
{
	struct out *u = d;
	if (flags & WL_OUTPUT_MODE_CURRENT) {
		u->mode_w = w;
		u->mode_h = h;
	}
}
static void o_done(void *d, struct wl_output *o)
{
	struct out *u = d;
	if (W.on >= 0 && u == &W.outs[W.on])
		tell_output();
	if (W.surf && W.configured) {
		apply_size();
		W.h->dirty_now = true;
	}
}
static void o_scale(void *d, struct wl_output *o, int32_t f)
{
	((struct out *)d)->scale = f;
}
static void o_name(void *d, struct wl_output *o, const char *n)
{
	struct out *u = d;
	snprintf(u->name, sizeof u->name, "%s", n ? n : "");
}
static void o_desc(void *d, struct wl_output *o, const char *n) {}
static void xo_pos(void *d, struct zxdg_output_v1 *x, int32_t px, int32_t py) {}
static void xo_size(void *d, struct zxdg_output_v1 *x, int32_t w, int32_t h)
{
	struct out *u = d;
	u->lw = w;
	u->lh = h;
	if (W.surf && W.configured && !W.cw && !W.ch) {
		apply_size();
		W.h->dirty_now = true;
	}
}
static void xo_done(void *d, struct zxdg_output_v1 *x) {}
static void xo_name(void *d, struct zxdg_output_v1 *x, const char *n) {}
static void xo_desc(void *d, struct zxdg_output_v1 *x, const char *n) {}
static const struct zxdg_output_v1_listener xo_listener = { xo_pos, xo_size, xo_done, xo_name, xo_desc };

/* the logical size of every output that has none yet (the manager may come after the outputs) */
static void xdg_outputs(void)
{
	if (!W.xom)
		return;
	for (int i = 0; i < W.nouts; i++)
		if (!W.outs[i].xo) {
			W.outs[i].xo = zxdg_output_manager_v1_get_xdg_output(W.xom, W.outs[i].o);
			zxdg_output_v1_add_listener(W.outs[i].xo, &xo_listener, &W.outs[i]);
		}
}

static const struct wl_output_listener out_listener = {
	.geometry = o_geometry, .mode = o_mode, .done = o_done, .scale = o_scale, .name = o_name, .description = o_desc,
};

static void s_enter(void *d, struct wl_surface *sf, struct wl_output *o)
{
	for (int i = 0; i < W.nouts; i++)
		if (W.outs[i].o == o && W.on != i) {
			W.on = i;
			tell_output();
			if (W.configured) {
				apply_size();
				W.h->dirty_now = true;
			}
		}
}
static void s_leave(void *d, struct wl_surface *sf, struct wl_output *o) {}
static const struct wl_surface_listener surf_listener = { .enter = s_enter, .leave = s_leave };

/* the compositor's factor for the surface: Home lays out and draws again at it */
static void fs_scale(void *d, struct wp_fractional_scale_v1 *f, uint32_t s)
{
	if (s == W.frac)
		return;
	W.frac = s;
	if (W.configured) {
		apply_size();
		W.h->dirty_now = true;
	}
}
static const struct wp_fractional_scale_v1_listener fs_listener = { fs_scale };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver)
{
	if (!strcmp(iface, wl_compositor_interface.name))
		W.comp = wl_registry_bind(r, name, &wl_compositor_interface, ver < 4 ? ver : 4);
	else if (!strcmp(iface, wl_shm_interface.name))
		W.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) {
		W.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, ver < 4 ? ver : 4);
		xdg_wm_base_add_listener(W.wm, &wm_listener, NULL);
	} else if (!strcmp(iface, wl_seat_interface.name) && !W.seat) {
		W.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5);
		wl_seat_add_listener(W.seat, &seat_listener, NULL);
	} else if (!strcmp(iface, glassine_ink_manager_v1_interface.name) && ver >= GLASSINE_INK_SURFACE_V1_SET_CONTENT_SINCE_VERSION &&
		   !W.inkman) {
		const char *e = getenv("GLASSINE_HOME_CONTENT");
		if (!e || strcmp(e, "off")) {
			W.ink_ver = GLASSINE_INK_SURFACE_V1_SET_CONTENT_SINCE_VERSION;
			W.inkman = wl_registry_bind(r, name, &glassine_ink_manager_v1_interface, W.ink_ver);
		}
	} else if (!strcmp(iface, wl_output_interface.name) && W.nouts < MAX_OUTS) {
		struct out *u = &W.outs[W.nouts++];
		memset(u, 0, sizeof *u);
		u->id = name;
		u->scale = 1;
		u->o = wl_registry_bind(r, name, &wl_output_interface, ver < 4 ? ver : 4);
		wl_output_add_listener(u->o, &out_listener, u);
		xdg_outputs(); /* (an output after the manager) */
	} else if (!strcmp(iface, zxdg_output_manager_v1_interface.name))
		W.xom = wl_registry_bind(r, name, &zxdg_output_manager_v1_interface, ver < 3 ? ver : 3);
	else if (!strcmp(iface, wp_fractional_scale_manager_v1_interface.name))
		W.fsman = wl_registry_bind(r, name, &wp_fractional_scale_manager_v1_interface, 1);
	else if (!strcmp(iface, wp_viewporter_interface.name))
		W.vpr = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
}
/* an output gone: the surface leaves it (its slot is kept free of events) */
static void reg_remove(void *d, struct wl_registry *r, uint32_t name)
{
	for (int i = 0; i < W.nouts; i++)
		if (W.outs[i].id == name) {
			if (wl_output_get_version(W.outs[i].o) >= WL_OUTPUT_RELEASE_SINCE_VERSION)
				wl_output_release(W.outs[i].o);
			else
				wl_output_destroy(W.outs[i].o);
			if (W.outs[i].xo)
				zxdg_output_v1_destroy(W.outs[i].xo);
			W.outs[i] = W.outs[--W.nouts];
			if (W.on == i)
				W.on = -1;
			else if (W.on == W.nouts)
				W.on = i;
			if (i < W.nouts) {
				wl_output_set_user_data(W.outs[i].o, &W.outs[i]);
				if (W.outs[i].xo)
					zxdg_output_v1_set_user_data(W.outs[i].xo, &W.outs[i]);
			}
			return;
		}
}
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int home_wayland_main(struct zygote *z)
{
	static struct home h;
	struct home_io io = { .commit = commit };
	W.d = wl_display_connect(NULL);
	if (!W.d) {
		fprintf(stderr, "glassine-home: no Wayland display\n");
		return 1;
	}
	W.h = &h;
	frames_init(&W.f);
	home_init(&h, z, &io);
	ui_draw_init();
	W.xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct wl_registry *reg = wl_display_get_registry(W.d);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(W.d);
	xdg_outputs(); /* the outputs' logical sizes, for a first frame the configure leaves open */
	wl_display_roundtrip(W.d);
	if (!W.comp || !W.shm || !W.wm) {
		fprintf(stderr, "glassine-home: the compositor lacks wl_compositor, wl_shm or xdg_wm_base\n");
		return 1;
	}
	W.surf = wl_compositor_create_surface(W.comp);
	wl_surface_add_listener(W.surf, &surf_listener, NULL);
	if (W.fsman && W.vpr) {
		W.vp = wp_viewporter_get_viewport(W.vpr, W.surf);
		wp_fractional_scale_v1_add_listener(wp_fractional_scale_manager_v1_get_fractional_scale(W.fsman, W.surf),
						    &fs_listener, NULL);
	}
	if (W.inkman) /* (an ink object without areas changes nothing about the pen's ink) */
		W.inks = glassine_ink_manager_v1_get_ink_surface(W.inkman, W.surf);
	W.xs = xdg_wm_base_get_xdg_surface(W.wm, W.surf);
	xdg_surface_add_listener(W.xs, &xs_listener, NULL);
	W.top = xdg_surface_get_toplevel(W.xs);
	xdg_toplevel_add_listener(W.top, &top_listener, NULL);
	const char *id = getenv("GLASSINE_HOME_APP_ID");
	xdg_toplevel_set_app_id(W.top, id && *id ? id : "glassine-home");
	xdg_toplevel_set_title(W.top, "Home");
	wl_surface_commit(W.surf);
	int tfd = term_install();
	signal(SIGPIPE, SIG_IGN);
	home_appear(&h);

	int status = 0;
	while (W.running && !term_requested()) {
		/* a tap's paint is a page (with both buffers busy, the owed commit that brings it);
		 * a tick that paints nothing for it drops it, so no later commit carries it */
		if (W.tap)
			ui_content_page(&W.said);
		unsigned paints = W.paints;
		int wait = home_tick(&h);
		if (W.tap && W.paints == paints)
			ui_content_frame(&W.said, 0);
		W.tap = false;
		wl_display_flush(W.d);
		struct pollfd p[8];
		int fds[6], nf = home_fds(&h, fds, 6);
		p[0] = (struct pollfd){ wl_display_get_fd(W.d), POLLIN, 0 };
		for (int i = 0; i < nf; i++)
			p[1 + i] = (struct pollfd){ fds[i], POLLIN, 0 };
		p[1 + nf] = (struct pollfd){ tfd, POLLIN, 0 }; /* SIGTERM, SIGINT (a negative fd is ignored) */
		while (wl_display_prepare_read(W.d) != 0)
			wl_display_dispatch_pending(W.d);
		wl_display_flush(W.d);
		int r = poll(p, 2 + nf, wait);
		if (r > 0 && (p[0].revents & POLLIN))
			wl_display_read_events(W.d);
		else
			wl_display_cancel_read(W.d);
		if (wl_display_dispatch_pending(W.d) < 0)
			break;
		if (p[0].revents & (POLLHUP | POLLERR))
			break;
		if (W.f.owed)
			present(); /* a buffer may be back: commit the paint that waited for one */
		for (int i = 0; r > 0 && i < nf; i++)
			if (p[1 + i].revents)
				home_ready(&h, p[1 + i].fd);
		if (home_helper_gone(&h)) {
			fprintf(stderr, "glassine-home: the widget helper stopped; exiting, for the session to start Home again\n");
			status = 1;
			break;
		}
	}
	home_free(&h);
	for (int i = 0; i < FRAME_BUFFERS; i++)
		wlbuf_free(&W.buf[i]);
	wl_display_disconnect(W.d);
	return status;
}
