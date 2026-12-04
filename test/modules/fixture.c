// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Test modules, one source built with -DFIX=n:
 *   0 counter   a good module: its card shows a number that a tap raises
 *   1 major2    a module of an interface version Home doesn't know
 *   2 nosym     no ghm_module_entry
 *   3 nocall    the interface lacks a required call (draw)
 *   4 initfail  init refuses
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glassine-home/module.h>

struct inst { const struct ghm_host *host; int n; int wakes; char buf[16]; };

static void *m_init(const struct ghm_host *host, char *err, size_t errlen)
{
#if FIX == 4
	snprintf(err, errlen, "no display for this");
	return NULL;
#endif
	struct inst *in = calloc(1, sizeof *in);
	in->host = host;
	return in;
}

static void m_destroy(void *p)
{
	free(p);
}

static void m_draw(void *p, const struct ghm_draw *d)
{
	struct inst *in = p;
	char s[32];
	snprintf(s, sizeof s, "count %d", in->n);
	UiFont f = ui_font_px(&d->voice->dateFont, 18);
	ui_text(d->gc, &f, s, d->body.x, d->body.y, 0, d->body.w, d->voice->ink, NULL);
	if (!d->edit)
		d->hit(d->hit_ctx, d->body, 8, 0);
}

static struct ghm_action m_tap(void *p, double x, double y)
{
	struct inst *in = p;
	in->n++;
	/* a tap in the left half opens an app, in the right half says the content changed */
	if (x < 100)
		return (struct ghm_action){ GHM_OPEN_APP, "test.app", "/tmp/a file", NULL };
	return (struct ghm_action){ GHM_CHANGED, NULL, NULL, NULL };
}

static void m_wake(void *p, unsigned trigger)
{
	struct inst *in = p;
	in->wakes++;
	in->n += 100; /* the card shows it */
	in->host->changed(in->host->ctx);
}

static const struct ghm_module mod = {
#if FIX == 1
	.abi_major = 2,
#else
	.abi_major = GHM_ABI_MAJOR,
#endif
	.abi_minor = 0,
	.size = sizeof(struct ghm_module),
	.init = m_init,
	.destroy = m_destroy,
#if FIX != 3
	.draw = m_draw,
#endif
	.tap = m_tap,
	.wake = m_wake,
};

#if FIX == 2
__attribute__((visibility("default"))) const struct ghm_module *ghm_module_entry_not_this(void)
#else
__attribute__((visibility("default"))) const struct ghm_module *ghm_module_entry(void)
#endif
{
	return &mod;
}
