/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Widget modules (docs/modules.md): found in the system module folder, one folder per
 * module, ROOT/SOURCE/ID/{module.so, widget.toml, widget.edit.lua}, SOURCE "home" or
 * "module". A module is loaded (dlopen) only when it, its folder and every folder up
 * to ROOT belong to the trusted user (root) and nobody else can write to them.
 * A module that is refused or broken stays in the list with its error.
 */
#ifndef GH_MODREG_H
#define GH_MODREG_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <glassine-home/module.h>

#include "manifest.h"

struct module {
	char ref[80];          /* "home/favourites", as home.conf stores it */
	char *dir;
	bool ok;
	char err[256];
	struct manifest m;     /* valid when the manifest loaded (m.name != NULL) */
	void *dl;
	const struct ghm_module *api; /* valid when ok */
};

struct modreg {
	struct module *e;
	size_t n;
	char *root;
};

/*
 * The user that must own modules: 0 (root). Only tests set another (the one running
 * them): there is no environment variable or option for it.
 */
extern uid_t gh_module_trusted_uid;

/* Is a file or folder with this stat trusted: owned by uid and not writable by group or others? */
bool module_stat_trusted(const struct stat *st, uid_t uid, char *err, size_t errlen);
/* The interface the module returned: major, size, required calls. */
bool module_api_ok(const struct ghm_module *api, char *err, size_t errlen);
/* Loads DIR/module.so (trust checks up to root, then dlopen, then module_api_ok). */
bool module_load(struct module *m, const char *root, const char *dir, uid_t trusted);

void modreg_scan(struct modreg *r, const char *root);
void modreg_free(struct modreg *r);
const struct module *modreg_find(const struct modreg *r, const char *ref);

#endif
