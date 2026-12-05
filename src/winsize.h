/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The size of the window's frame, in logical px (= design px), when the compositor has told
 * it, and when it has not (xdg-shell: a configure of 0x0 leaves the size to the client).
 * Pure functions, no Wayland: wl.c feeds them what the events said, test/test_winsize.c
 * checks the choice.
 *
 * The first frame has the size sway configured. When the configure says 0 (an axis, or both),
 * that axis is the output's logical size: what xdg-output says, else the mode over the scale
 * (the whole one, or the fractional one when it is known). Only with no output known at all
 * is it the last-resort size, which is a portrait tile at output scale 2. */
#ifndef GH_WINSIZE_H
#define GH_WINSIZE_H

#include <math.h>

#define WIN_FALLBACK_W 702
#define WIN_FALLBACK_H 884

/* an output's logical size: xdg-output's if it said one (lw, lh > 0), else its current mode
 * (mode_w x mode_h device px; transform = wl_output.transform, odd = turned a quarter) over
 * the scale s (< 1 counts as 1). 0 x 0: nothing known. */
static inline void win_output_logical(int lw, int lh, int mode_w, int mode_h, int transform, double s, int *w, int *h)
{
	if (lw > 0 && lh > 0) {
		*w = lw, *h = lh;
		return;
	}
	if (mode_w <= 0 || mode_h <= 0) {
		*w = *h = 0;
		return;
	}
	if (!(s >= 1))
		s = 1;
	int mw = transform & 1 ? mode_h : mode_w, mh = transform & 1 ? mode_w : mode_h;
	*w = (int)lround(mw / s);
	*h = (int)lround(mh / s);
}

/* the frame's size: the configured one per axis, else the output's logical one (ow x oh,
 * 0 = unknown), else the last-resort size */
static inline void win_size(int cfg_w, int cfg_h, int ow, int oh, int *w, int *h)
{
	*w = cfg_w > 0 ? cfg_w : ow > 0 ? ow : WIN_FALLBACK_W;
	*h = cfg_h > 0 ? cfg_h : oh > 0 ? oh : WIN_FALLBACK_H;
}

#endif
