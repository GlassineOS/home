/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The widget manifest: widget.toml beside widget.lua (and widget.edit.lua when the
 * widget has settings). It is data only; Home never runs code to list, describe or
 * add a widget. Format version 1, see docs/widgets.md.
 */
#ifndef GH_MANIFEST_H
#define GH_MANIFEST_H

#include <stdbool.h>
#include <stddef.h>

#include "value.h"

#define WIDGET_FORMAT 1
/* the shape a manifest's `sizes` names; the defaults of manifest_sizes follow it */
enum { SIZE_HALF = -1, SIZE_WIDE = -2 };
#define MAX_READS 16
#define MAX_PATH_LEN 1024
#define MIN_EVERY_S (15 * 60)

struct read_entry {
	char *path;  /* as written: absolute, or starting with "~/" or "{place}/" */
	bool dir;    /* written with a trailing '/': a directory prefix */
};

struct manifest {
	int format;
	char *name, *icon, *description;
	int sizes[2];          /* SIZE_HALF / SIZE_WIDE; sizes[0] is the shape the defaults follow (optional) */
	size_t nsizes;
	/* the layout sizes, design px (0: not declared, manifest_sizes gives the default) and weight */
	int min_w, pref_w, min_h, pref_h;
	int weight;            /* 1 to 9; 1 when not declared */
	bool grow;             /* takes leftover space */
	struct read_entry reads[MAX_READS];
	size_t nreads;
	bool on_change;        /* run when a file read in the last run changes */
	long every_s;          /* interval in seconds, 0 for none */
	struct value *props;   /* map of setting -> default (string, int, float or bool) */
	int order;             /* modules: where the gallery lists it (small first, then by name) */
	bool multiple;         /* modules: may be added more than once */
	bool has_edit;         /* widget.edit.lua exists (set by manifest_load) */
};

/* Parses widget.toml text. Returns false with a message ("line N: ..." or "key: ...") in err. */
bool manifest_parse(const char *text, size_t len, struct manifest *m, char *err, size_t errlen);

/* The same; module = a widget module's manifest: it may have rows and multiple, and needs no widget.lua. */
bool manifest_parse_ex(const char *text, size_t len, struct manifest *m, char *err, size_t errlen, bool module);
bool manifest_load_ex(const char *dir, struct manifest *m, char *err, size_t errlen, bool module);

/* Reads DIR/widget.toml (at most 64 KiB) and checks that DIR/widget.lua exists. */
bool manifest_load(const char *dir, struct manifest *m, char *err, size_t errlen);

void manifest_free(struct manifest *m);

/* What a widget declares for the layout (docs/widgets.md), with Home's defaults for what it didn't. */
struct wsizes { int min_w, pref_w, min_h, pref_h, weight; bool grow; };
void manifest_sizes(const struct manifest *m, bool module, struct wsizes *out);

/* A read path: absolute, "~/" or "{place}/", no empty, "." or ".." parts; a trailing '/' marks a directory. */
bool read_path_valid(const char *p, bool *dir);
/* Under /proc, /sys, /dev or /run: never readable for a widget, whatever a manifest or a place says. */
bool path_forbidden_root(const char *p);

/* "15m", "1h", "2h30m", "1d": seconds, or -1. */
long parse_duration(const char *s);

/* A folder name usable as a widget id: [a-z0-9][a-z0-9._-]{0,63}. */
bool widget_id_valid(const char *id);

/*
 * The settings a run gets: the manifest's defaults overlaid with saved values of the
 * same type (an integer is accepted for a float setting). Unknown keys are dropped.
 */
struct value *props_effective(const struct manifest *m, const struct value *saved);

/*
 * Applies a ui.set{...} from a settings script to props (in place). Every key must be a
 * declared setting and the value must have its type. Returns false with err on a mismatch,
 * leaving props unchanged.
 */
bool props_apply(const struct manifest *m, struct value *props, const struct value *set, char *err, size_t errlen);

#endif
