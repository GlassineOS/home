// SPDX-License-Identifier: GPL-2.0-or-later
/* The choice of the first frame's size (src/winsize.h): the size sway configured, else the
 * output's logical size, else (no output known) the last-resort size. */
#include "../src/winsize.h"
#include "t.h"

static void pick(int cw, int ch, int ow, int oh, int ew, int eh)
{
	int w, h;
	win_size(cw, ch, ow, oh, &w, &h);
	CHECK_INT(w, ew);
	CHECK_INT(h, eh);
}

static void out(int lw, int lh, int mw, int mh, int tr, double s, int ew, int eh)
{
	int w, h;
	win_output_logical(lw, lh, mw, mh, tr, s, &w, &h);
	CHECK_INT(w, ew);
	CHECK_INT(h, eh);
}

int main(void)
{
	/* configure WxH: the first buffer is WxH, whatever the output is (the tile at 1.608) */
	pick(872, 1111, 873, 1164, 872, 1111);
	pick(872, 1111, 0, 0, 872, 1111);
	/* configure 0x0: the output's logical size */
	pick(0, 0, 873, 1164, 873, 1164);
	/* one axis only */
	pick(500, 0, 873, 1164, 500, 1164);
	pick(0, 600, 873, 1164, 873, 600);
	/* no configure size, no output: the last resort */
	pick(0, 0, 0, 0, WIN_FALLBACK_W, WIN_FALLBACK_H);

	/* the output's logical size: xdg-output's wins */
	out(873, 1164, 1404, 1872, 0, 2, 873, 1164);
	/* else the mode over the scale, whole or fractional */
	out(0, 0, 1404, 1872, 0, 2, 702, 936);
	out(0, 0, 1404, 1872, 0, 1.608, 873, 1164);
	out(0, 0, 1404, 1872, 0, 0, 1404, 1872);
	/* a quarter turn swaps the axes */
	out(0, 0, 1404, 1872, 1, 2, 936, 702);
	out(0, 0, 1404, 1872, 3, 2, 936, 702);
	out(0, 0, 1404, 1872, 2, 2, 702, 936);
	/* nothing known */
	out(0, 0, 0, 0, 0, 2, 0, 0);
	{ /* the two together: 0x0 on the device's output at 1.608 */
		int ow, oh, w, h;
		win_output_logical(0, 0, 1404, 1872, 0, 1.608, &ow, &oh);
		win_size(0, 0, ow, oh, &w, &h);
		CHECK_INT(w, 873);
		CHECK_INT(h, 1164);
	}
	return t_done("winsize");
}
