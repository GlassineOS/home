// SPDX-License-Identifier: GPL-2.0-or-later
/* The module loader: what is refused (owner, writable, version, symbol, calls), and the calls of a good one. */
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/modreg.h"
#include "t.h"

static const char *const ROOT = "out/testmod";

static void load(const char *id, uid_t trusted, struct module *m, bool *ok)
{
	char dir[256], root[512], cwd[256];
	snprintf(dir, sizeof dir, "%s/module/%s", ROOT, id);
	if (!getcwd(cwd, sizeof cwd))
		exit(1);
	snprintf(root, sizeof root, "%s/%s", cwd, ROOT);
	snprintf(dir, sizeof dir, "%s/%s/module/%s", cwd, ROOT, id);
	memset(m, 0, sizeof *m);
	*ok = module_load(m, root, dir, trusted);
}

static void host_chmod(const char *rel, mode_t mode)
{
	char p[512], cwd[256];
	if (!getcwd(cwd, sizeof cwd))
		exit(1);
	snprintf(p, sizeof p, "%s/%s/%s", cwd, ROOT, rel);
	if (chmod(p, mode))
		exit(1);
}

int main(void)
{
	/* the predicate, on made-up stats: it doesn't depend on who runs the test */
	struct stat st;
	char err[256];
	memset(&st, 0, sizeof st);
	st.st_uid = 0;
	st.st_mode = S_IFREG | 0755;
	CHECK(module_stat_trusted(&st, 0, err, sizeof err));
	CHECK(!module_stat_trusted(&st, 1000, err, sizeof err) && strstr(err, "not owned"));
	st.st_uid = 1000;
	CHECK(!module_stat_trusted(&st, 0, err, sizeof err));
	st.st_uid = 0;
	st.st_mode = S_IFREG | 0775;
	CHECK(!module_stat_trusted(&st, 0, err, sizeof err) && strstr(err, "writable"));
	st.st_mode = S_IFREG | 0757;
	CHECK(!module_stat_trusted(&st, 0, err, sizeof err));
	st.st_mode = S_IFDIR | 0700;
	CHECK(module_stat_trusted(&st, 0, err, sizeof err));

	/* the interface check */
	struct ghm_module a = { .abi_major = GHM_ABI_MAJOR, .size = sizeof a };
	CHECK(!module_api_ok(NULL, err, sizeof err));
	CHECK(!module_api_ok(&a, err, sizeof err) && strstr(err, "required"));
	a.abi_major = GHM_ABI_MAJOR + 1;
	CHECK(!module_api_ok(&a, err, sizeof err) && strstr(err, "isn't one this Home knows"));

	uid_t me = geteuid();
	struct module m;
	bool ok;

	/* a good module, from the build the user of this test owns */
	load("counter", me, &m, &ok);
	CHECK(ok && m.api);
	/* owned by somebody else than the trusted user: both as root and not */
	load("counter", me + 1, &m, &ok);
	CHECK(!ok && strstr(m.err, "not owned"));
	/* its file, then its folder, writable by group or others */
	host_chmod("module/counter/module.so", 0775);
	load("counter", me, &m, &ok);
	CHECK(!ok && strstr(m.err, "writable"));
	host_chmod("module/counter/module.so", 0755);
	host_chmod("module/counter", 0757);
	load("counter", me, &m, &ok);
	CHECK(!ok && strstr(m.err, "writable"));
	host_chmod("module/counter", 0755);
	host_chmod("module", 0775);
	load("counter", me, &m, &ok);
	CHECK(!ok && strstr(m.err, "writable"));
	host_chmod("module", 0755);
	load("counter", me, &m, &ok);
	CHECK(ok);

	load("major2", me, &m, &ok);
	CHECK(!ok && strstr(m.err, "version 2"));
	load("nosym", me, &m, &ok);
	CHECK(!ok && strstr(m.err, "no ghm_module_entry"));
	load("nocall", me, &m, &ok);
	CHECK(!ok && strstr(m.err, "required call"));
	load("missing", me, &m, &ok);
	CHECK(!ok);

	/* the calls: init, tap -> action, destroy */
	load("counter", me, &m, &ok);
	struct ghm_host host = { .size = sizeof host };
	char e[64] = "";
	void *inst = ok ? m.api->init(&host, e, sizeof e) : NULL;
	CHECK(inst != NULL);
	if (inst) {
		struct ghm_action act = m.api->tap(inst, 10, 10);
		CHECK_INT(act.kind, GHM_OPEN_APP);
		CHECK_STR(act.app, "test.app");
		CHECK_STR(act.file, "/tmp/a file");
		act = m.api->tap(inst, 500, 10);
		CHECK_INT(act.kind, GHM_CHANGED);
		m.api->destroy(inst);
	}

	/* a module whose init refuses says why and gives no instance */
	load("initfail", me, &m, &ok);
	CHECK(ok);
	inst = ok ? m.api->init(&host, e, sizeof e) : NULL;
	CHECK(inst == NULL);
	CHECK_STR(e, "no display for this");

	/* the folder scan: every module, the good with its manifest, the refused with its error */
	struct modreg r;
	char root[512], cwd[256];
	if (!getcwd(cwd, sizeof cwd))
		return 1;
	snprintf(root, sizeof root, "%s/%s/", cwd, ROOT); /* a trailing slash is fine */
	gh_module_trusted_uid = me;
	modreg_scan(&r, root);
	CHECK_INT(r.n, 5);
	const struct module *c = modreg_find(&r, "module/counter");
	CHECK(c && c->ok && c->m.name && !strcmp(c->m.name, "counter"));
	const struct module *n = modreg_find(&r, "module/nosym");
	CHECK(n && !n->ok && n->m.name);
	modreg_free(&r);
	return t_done("module");
}
