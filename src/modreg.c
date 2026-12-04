// SPDX-License-Identifier: GPL-2.0-or-later
#include "modreg.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

uid_t gh_module_trusted_uid = 0;

bool module_stat_trusted(const struct stat *st, uid_t uid, char *err, size_t errlen)
{
	if (st->st_uid != uid) {
		snprintf(err, errlen, "refused: not owned by the system's administrator account");
		return false;
	}
	if (st->st_mode & (S_IWGRP | S_IWOTH)) {
		snprintf(err, errlen, "refused: writable by its group or by others");
		return false;
	}
	return true;
}

bool module_api_ok(const struct ghm_module *api, char *err, size_t errlen)
{
	if (!api) {
		snprintf(err, errlen, "no interface returned");
		return false;
	}
	if (api->abi_major != GHM_ABI_MAJOR) {
		snprintf(err, errlen, "module interface version %u isn't one this Home knows (%u)",
			 (unsigned)api->abi_major, GHM_ABI_MAJOR);
		return false;
	}
	if (api->size < offsetof(struct ghm_module, tap) + sizeof api->tap || !api->init || !api->destroy ||
	    !api->draw || !api->tap) {
		snprintf(err, errlen, "the module lacks a required call (init, destroy, draw, tap)");
		return false;
	}
	return true;
}

/* path and each folder above it up to and including root must be trusted */
static bool chain_trusted(const char *root, const char *path, uid_t uid, char *err, size_t errlen)
{
	char p[1024];
	snprintf(p, sizeof p, "%s", path);
	bool first = true;
	for (;;) {
		struct stat st;
		if (lstat(p, &st)) {
			snprintf(err, errlen, "%s: %s", p, strerror(errno));
			return false;
		}
		if (first ? !S_ISREG(st.st_mode) : !S_ISDIR(st.st_mode)) {
			snprintf(err, errlen, "refused: %s is not a %s", p, first ? "regular file" : "folder");
			return false;
		}
		if (!module_stat_trusted(&st, uid, err, errlen))
			return false;
		first = false;
		if (!strcmp(p, root))
			return true;
		char *sl = strrchr(p, '/');
		if (!sl || sl == p)
			return false;
		*sl = 0;
		if (strlen(p) < strlen(root)) {
			snprintf(err, errlen, "refused: not under the module folder");
			return false;
		}
	}
}

bool module_load(struct module *m, const char *root, const char *dir, uid_t trusted)
{
	char so[1024];
	snprintf(so, sizeof so, "%s/module.so", dir);
	if (!chain_trusted(root, so, trusted, m->err, sizeof m->err))
		return false;
	m->dl = dlopen(so, RTLD_NOW | RTLD_LOCAL);
	if (!m->dl) {
		snprintf(m->err, sizeof m->err, "module.so: %s", dlerror());
		return false;
	}
	const struct ghm_module *(*entry)(void);
	*(void **)&entry = dlsym(m->dl, GHM_ENTRY_SYMBOL);
	if (!entry) {
		snprintf(m->err, sizeof m->err, "module.so has no %s", GHM_ENTRY_SYMBOL);
		return false;
	}
	m->api = entry();
	if (!module_api_ok(m->api, m->err, sizeof m->err)) {
		m->api = NULL;
		return false;
	}
	return true;
}

static void add_module(struct modreg *r, const char *source, const char *id)
{
	if (!widget_id_valid(id) || r->n >= 64)
		return;
	struct module *t = realloc(r->e, (r->n + 1) * sizeof *t);
	if (!t)
		return;
	r->e = t;
	struct module *m = &r->e[r->n++];
	memset(m, 0, sizeof *m);
	snprintf(m->ref, sizeof m->ref, "%s/%s", source, id);
	char dir[1024];
	snprintf(dir, sizeof dir, "%s/%s/%s", r->root, source, id);
	m->dir = strdup(dir);
	if (!m->dir)
		return;
	if (!manifest_load_ex(dir, &m->m, m->err, sizeof m->err, true))
		return;
	m->ok = module_load(m, r->root, dir, gh_module_trusted_uid);
	if (!m->ok && m->dl) {
		dlclose(m->dl);
		m->dl = NULL;
	}
}

static int by_ref(const void *a, const void *b)
{
	const struct module *x = a, *y = b;
	int ox = x->m.name ? x->m.order : 1001, oy = y->m.name ? y->m.order : 1001;
	return ox != oy ? ox - oy : strcmp(x->ref, y->ref);
}

void modreg_scan(struct modreg *r, const char *root)
{
	memset(r, 0, sizeof *r);
	r->root = strdup(root ? root : "");
	if (!root || !*root || !r->root)
		return;
	for (size_t n = strlen(r->root); n > 1 && r->root[n - 1] == '/'; n--)
		r->root[n - 1] = 0;
	root = r->root;
	static const char *const sources[] = { "home", "module" };
	for (size_t s = 0; s < 2; s++) {
		char d[1024];
		snprintf(d, sizeof d, "%s/%s", root, sources[s]);
		DIR *dp = opendir(d);
		struct dirent *e;
		while (dp && (e = readdir(dp)))
			if (e->d_name[0] != '.')
				add_module(r, sources[s], e->d_name);
		if (dp)
			closedir(dp);
	}
	qsort(r->e, r->n, sizeof *r->e, by_ref);
}

void modreg_free(struct modreg *r)
{
	for (size_t i = 0; i < r->n; i++) {
		struct module *m = &r->e[i];
		if (m->m.name)
			manifest_free(&m->m);
		/* no dlclose: modules are small and stay for the process's life */
		free(m->dir);
	}
	free(r->e);
	free(r->root);
	memset(r, 0, sizeof *r);
}

const struct module *modreg_find(const struct modreg *r, const char *ref)
{
	for (size_t i = 0; i < r->n; i++)
		if (!strcmp(r->e[i].ref, ref))
			return &r->e[i];
	return NULL;
}
