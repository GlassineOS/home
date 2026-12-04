// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Book covers from the system's thumbnailers. See thumb.h for the rules; this file holds
 * the cache convention, the .thumbnailer lookup, the confined run and the PNG checks.
 * Home knows nothing about any book format here: the file type's thumbnailer does.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <linux/landlock.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <cairo.h>

#include "sandbox.h"
#include "thumb.h"

/* ---- PNG: checksums, text chunks ----------------------------------------------------- */

static uint32_t crc_table[256];

static void crc_init(void)
{
	static bool done;
	if (done)
		return;
	for (uint32_t n = 0; n < 256; n++) {
		uint32_t c = n;
		for (int k = 0; k < 8; k++)
			c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
		crc_table[n] = c;
	}
	done = true;
}

static uint32_t crc_update(uint32_t c, const unsigned char *p, size_t n)
{
	crc_init();
	for (size_t i = 0; i < n; i++)
		c = crc_table[(c ^ p[i]) & 255] ^ (c >> 8);
	return c;
}

static uint32_t rd32(const unsigned char *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void wr32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static const unsigned char PNG_SIG[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };

/* The next chunk at *pos: its type and data; false at the end or on a chunk that doesn't fit. */
static bool chunk_next(const unsigned char *d, size_t n, size_t *pos, const unsigned char **type,
		       const unsigned char **data, uint32_t *len)
{
	size_t p = *pos;
	if (p > n || n - p < 12)
		return false;
	uint32_t l = rd32(d + p);
	if (l > 0x7fffffffu || (size_t)l > n - p - 12)
		return false;
	*type = d + p + 4;
	*data = d + p + 8;
	*len = l;
	*pos = p + 12 + l;
	return true;
}

bool png_check(const unsigned char *d, size_t n, unsigned *w, unsigned *h)
{
	if (n < 8 + 25 || memcmp(d, PNG_SIG, 8))
		return false;
	size_t pos = 8;
	const unsigned char *t, *dat;
	uint32_t len;
	bool first = true, idat = false, iend = false;
	while (chunk_next(d, n, &pos, &t, &dat, &len)) {
		uint32_t want = rd32(dat + len);
		uint32_t c = crc_update(0xffffffffu, t, 4);
		c = crc_update(c, dat, len) ^ 0xffffffffu;
		if (c != want || iend)
			return false;
		if (first) {
			if (memcmp(t, "IHDR", 4) || len != 13)
				return false;
			*w = rd32(dat);
			*h = rd32(dat + 4);
			if (!*w || !*h || *w > 0x7fffffffu || *h > 0x7fffffffu)
				return false;
			first = false;
		} else if (!memcmp(t, "IHDR", 4)) {
			return false;
		} else if (!memcmp(t, "IDAT", 4)) {
			idat = true;
		} else if (!memcmp(t, "IEND", 4)) {
			if (len)
				return false;
			iend = true;
		}
	}
	return !first && idat && iend && pos == n;
}

bool png_text_get(const unsigned char *d, size_t n, const char *key, char *out, size_t outlen)
{
	if (n < 8 || memcmp(d, PNG_SIG, 8))
		return false;
	size_t pos = 8;
	const unsigned char *t, *dat;
	uint32_t len;
	size_t kl = strlen(key);
	while (chunk_next(d, n, &pos, &t, &dat, &len)) {
		if (!memcmp(t, "IDAT", 4) || !memcmp(t, "IEND", 4))
			break;
		if (memcmp(t, "tEXt", 4) || len < kl + 1 || memcmp(dat, key, kl) || dat[kl])
			continue;
		size_t vl = len - kl - 1;
		if (vl >= outlen)
			return false;
		memcpy(out, dat + kl + 1, vl);
		out[vl] = 0;
		return true;
	}
	return false;
}

/* a chunk of the given type and data, appended to out; false when the length doesn't fit */
static void chunk_put(unsigned char **o, const char *type, const unsigned char *a, size_t al,
		      const unsigned char *b, size_t bl)
{
	unsigned char *p = *o;
	wr32(p, (uint32_t)(al + bl));
	memcpy(p + 4, type, 4);
	if (al)
		memcpy(p + 8, a, al);
	if (bl)
		memcpy(p + 8 + al, b, bl);
	uint32_t c = crc_update(0xffffffffu, p + 4, 4 + al + bl) ^ 0xffffffffu;
	wr32(p + 8 + al + bl, c);
	*o = p + 12 + al + bl;
}

unsigned char *png_with_thumb(const unsigned char *d, size_t n, const char *uri, long long mtime, size_t *outn)
{
	unsigned w, h;
	if (!png_check(d, n, &w, &h))
		return NULL;
	char mt[32];
	snprintf(mt, sizeof mt, "%lld", mtime);
	size_t ul = strlen(uri), ml = strlen(mt);
	unsigned char *out = malloc(n + 12 + 11 + ul + 12 + 12 + ml + 16), *o = out;
	if (!out)
		return NULL;
	memcpy(o, PNG_SIG, 8);
	o += 8;
	size_t pos = 8;
	const unsigned char *t, *dat;
	uint32_t len;
	bool put = false;
	while (chunk_next(d, n, &pos, &t, &dat, &len)) {
		bool ours = (!memcmp(t, "tEXt", 4) || !memcmp(t, "zTXt", 4) || !memcmp(t, "iTXt", 4)) && len >= 7 &&
			    !memcmp(dat, "Thumb::", 7);
		if (!ours)
			chunk_put(&o, (const char *)t, dat, len, NULL, 0);
		if (!put) { /* right after IHDR */
			unsigned char k[16];
			memcpy(k, "Thumb::URI", 11);
			chunk_put(&o, "tEXt", k, 11, (const unsigned char *)uri, ul);
			memcpy(k, "Thumb::MTime", 13);
			chunk_put(&o, "tEXt", k, 13, (const unsigned char *)mt, ml);
			put = true;
		}
	}
	*outn = (size_t)(o - out);
	return out;
}

/* ---- the cache ------------------------------------------------------------------------ */

static const char *const SIZE_DIRS[] = { "xx-large", "x-large", "large", "normal" };
static const int SIZE_PX[] = { 1024, 512, 256, 128 };

int thumb_size_for(int w, int h)
{
	int m = w > h ? w : h;
	for (int i = 3; i >= 0; i--)
		if (m <= SIZE_PX[i])
			return SIZE_PX[i];
	return 1024;
}

static bool cache_base(const struct thumb_cfg *cfg, char *out, size_t len)
{
	const char *x = cfg && cfg->cache_home ? cfg->cache_home : getenv("XDG_CACHE_HOME");
	const char *hm = getenv("HOME");
	if (x && x[0] == '/')
		snprintf(out, len, "%s/thumbnails", x);
	else if (hm && hm[0] == '/')
		snprintf(out, len, "%s/.cache/thumbnails", hm);
	else
		return false;
	return true;
}

static void mkdirs(const char *p, mode_t mode)
{
	char b[1200];
	snprintf(b, sizeof b, "%s", p);
	for (char *s = b + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(b, mode);
			*s = '/';
		}
	mkdir(b, mode);
}

static bool name_md5(const char *book, char *md5, char **uri)
{
	*uri = g_filename_to_uri(book, NULL, NULL);
	if (!*uri)
		return false;
	gchar *m = g_compute_checksum_for_string(G_CHECKSUM_MD5, *uri, -1);
	snprintf(md5, 33, "%s", m);
	g_free(m);
	return true;
}

/* the first bytes of a file: enough for the chunks before the image data */
static size_t head_read(const char *path, unsigned char *buf, size_t max)
{
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return 0;
	struct stat st;
	size_t got = 0;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
		ssize_t r;
		while (got < max && (r = read(fd, buf + got, max - got)) > 0)
			got += (size_t)r;
	}
	close(fd);
	return got;
}

/* A thumbnail or a failed marker belongs to this version of the book. No MTime in it: it does. */
static bool mtime_matches(const char *path, bool have, long long mtime, bool must_have)
{
	unsigned char buf[16384];
	size_t n = head_read(path, buf, sizeof buf);
	if (n < 8 || memcmp(buf, PNG_SIG, 8))
		return false;
	char v[32];
	if (!png_text_get(buf, n, "Thumb::MTime", v, sizeof v))
		return !must_have;
	char *end;
	long long m = strtoll(v, &end, 10);
	if (*end || end == v)
		return false;
	return !have || m == mtime;
}

bool thumb_find(const char *book, bool have_mtime, long long mtime, const struct thumb_cfg *cfg,
		char *out, size_t outlen)
{
	char base[1024], md5[33], *uri;
	if (!cache_base(cfg, base, sizeof base) || !name_md5(book, md5, &uri))
		return false;
	g_free(uri);
	for (int i = 0; i < 4; i++) {
		snprintf(out, outlen, "%s/%s/%s.png", base, SIZE_DIRS[i], md5);
		struct stat st;
		if (lstat(out, &st) == 0 && S_ISREG(st.st_mode) && st.st_size <= THUMB_MAX_PNG &&
		    mtime_matches(out, have_mtime, mtime, false))
			return true;
	}
	return false;
}

static void fail_path(const char *base, const char *md5, char *out, size_t len)
{
	snprintf(out, len, "%s/fail/%s/%s.png", base, THUMB_FAIL_APP, md5);
}

/* Writes a PNG to dir/name.png with the convention's mode: temp file, then rename. */
static bool store_png(const char *dir, const char *final, const unsigned char *d, size_t n)
{
	mkdirs(dir, 0700);
	char tmp[1400];
	snprintf(tmp, sizeof tmp, "%s.%d.tmp", final, (int)getpid());
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0)
		return false;
	bool ok = true;
	for (size_t off = 0; ok && off < n;) {
		ssize_t w = write(fd, d + off, n - off);
		if (w <= 0)
			ok = false;
		else
			off += (size_t)w;
	}
	ok = close(fd) == 0 && ok;
	if (!ok || rename(tmp, final)) {
		unlink(tmp);
		return false;
	}
	return true;
}

static cairo_status_t png_collect(void *c, const unsigned char *d, unsigned len)
{
	g_byte_array_append(c, d, len);
	return CAIRO_STATUS_SUCCESS;
}

static void mark_failed(const char *base, const char *md5, const char *uri, long long mtime)
{
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1, 1);
	GByteArray *ba = g_byte_array_new();
	cairo_surface_write_to_png_stream(s, png_collect, ba);
	cairo_surface_destroy(s);
	size_t n;
	unsigned char *png = png_with_thumb(ba->data, ba->len, uri, mtime, &n);
	g_byte_array_free(ba, TRUE);
	if (!png)
		return;
	char dir[1100], p[1200];
	snprintf(dir, sizeof dir, "%s/fail/%s", base, THUMB_FAIL_APP);
	fail_path(base, md5, p, sizeof p);
	store_png(dir, p, png, n);
	free(png);
}

/* ---- .thumbnailer files --------------------------------------------------------------- */

struct thumbnailer {
	char **argv;      /* absolute program first; the codes still in */
	int argc;
};

static bool find_exe(const char *name, char *out, size_t len)
{
	if (strchr(name, '/')) {
		if (name[0] != '/' || access(name, X_OK))
			return false;
		snprintf(out, len, "%s", name);
		return true;
	}
	/* the system's places, not the user's PATH */
	static const char *const dirs[] = { "/usr/local/bin", "/usr/bin", "/bin" };
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
		snprintf(out, len, "%s/%s", dirs[i], name);
		if (access(out, X_OK) == 0)
			return true;
	}
	return false;
}

static int cmp_names(gconstpointer a, gconstpointer b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static char **data_dirs(const struct thumb_cfg *cfg)
{
	GPtrArray *a = g_ptr_array_new();
	if (cfg && cfg->data_dirs) {
		gchar **v = g_strsplit(cfg->data_dirs, ":", -1);
		for (int i = 0; v[i]; i++)
			if (v[i][0] == '/')
				g_ptr_array_add(a, g_strdup(v[i]));
		g_strfreev(v);
	} else {
		const char *dh = getenv("XDG_DATA_HOME"), *hm = getenv("HOME"), *dd = getenv("XDG_DATA_DIRS");
		if (dh && dh[0] == '/')
			g_ptr_array_add(a, g_strdup(dh));
		else if (hm && hm[0] == '/')
			g_ptr_array_add(a, g_strdup_printf("%s/.local/share", hm));
		gchar **v = g_strsplit(dd && dd[0] ? dd : "/usr/local/share:/usr/share", ":", -1);
		for (int i = 0; v[i]; i++)
			if (v[i][0] == '/')
				g_ptr_array_add(a, g_strdup(v[i]));
		g_strfreev(v);
	}
	g_ptr_array_add(a, NULL);
	return (char **)g_ptr_array_free(a, FALSE);
}

/* The first installed thumbnailer for a type: the data dirs in order, the files of one by name. */
static bool find_thumbnailer(const char *mime, const struct thumb_cfg *cfg, struct thumbnailer *tn)
{
	char **dirs = data_dirs(cfg);
	bool found = false;
	for (int d = 0; dirs[d] && !found; d++) {
		char *dir = g_strdup_printf("%s/thumbnailers", dirs[d]);
		DIR *dp = opendir(dir);
		GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
		struct dirent *e;
		while (dp && (e = readdir(dp)))
			if (g_str_has_suffix(e->d_name, ".thumbnailer"))
				g_ptr_array_add(names, g_strdup(e->d_name));
		if (dp)
			closedir(dp);
		g_ptr_array_sort(names, cmp_names);
		for (guint i = 0; i < names->len && !found; i++) {
			char *p = g_strdup_printf("%s/%s", dir, (char *)g_ptr_array_index(names, i));
			GKeyFile *kf = g_key_file_new();
			if (g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL)) {
				gsize nm = 0;
				gchar **types = g_key_file_get_string_list(kf, "Thumbnailer Entry", "MimeType", &nm, NULL);
				gchar *exec = g_key_file_get_string(kf, "Thumbnailer Entry", "Exec", NULL);
				gchar *try = g_key_file_get_string(kf, "Thumbnailer Entry", "TryExec", NULL);
				bool match = false;
				for (gsize k = 0; types && k < nm; k++)
					if (!strcmp(types[k], mime))
						match = true;
				char exe[1100];
				gint argc = 0;
				gchar **argv = NULL;
				if (match && exec && g_shell_parse_argv(exec, &argc, &argv, NULL) && argc > 0 &&
				    (!try || find_exe(try, exe, sizeof exe)) && find_exe(argv[0], exe, sizeof exe)) {
					bool out_code = false;
					for (int k = 1; k < argc; k++)
						if (strstr(argv[k], "%o"))
							out_code = true;
					if (out_code) {
						g_free(argv[0]);
						argv[0] = g_strdup(exe);
						tn->argv = argv;
						tn->argc = argc;
						argv = NULL;
						found = true;
					}
				}
				g_strfreev(argv);
				g_strfreev(types);
				g_free(exec);
				g_free(try);
			}
			g_key_file_free(kf);
			g_free(p);
		}
		g_ptr_array_free(names, TRUE);
		g_free(dir);
	}
	g_strfreev(dirs);
	return found;
}

/* %i the file, %u its URI, %o the output, %s the size, %% a percent sign; one argument stays one */
static char *expand_arg(const char *a, const char *in, const char *uri, const char *outp, int size)
{
	GString *s = g_string_new(NULL);
	for (; *a; a++) {
		if (*a != '%' || !a[1]) {
			g_string_append_c(s, *a);
			continue;
		}
		a++;
		switch (*a) {
		case 'i': g_string_append(s, in); break;
		case 'u': g_string_append(s, uri); break;
		case 'o': g_string_append(s, outp); break;
		case 's': g_string_append_printf(s, "%d", size); break;
		case '%': g_string_append_c(s, '%'); break;
		default: g_string_append_c(s, '%'); g_string_append_c(s, *a); break;
		}
	}
	return g_string_free(s, FALSE);
}

/* ---- Landlock and the confined run ---------------------------------------------------- */

#ifndef LANDLOCK_ACCESS_FS_REFER
#define LANDLOCK_ACCESS_FS_REFER (1ULL << 13)
#endif
#ifndef LANDLOCK_ACCESS_FS_TRUNCATE
#define LANDLOCK_ACCESS_FS_TRUNCATE (1ULL << 14)
#endif
#ifndef LANDLOCK_CREATE_RULESET_VERSION
#define LANDLOCK_CREATE_RULESET_VERSION (1U << 0)
#endif
#ifndef LANDLOCK_RULE_PATH_BENEATH
#define LANDLOCK_RULE_PATH_BENEATH 1
#endif

/* the ruleset attribute as of ABI 4 (the TCP rights), sized down for older kernels */
struct ll_attr { uint64_t fs; uint64_t net; };
struct ll_beneath { uint64_t allowed; int32_t parent_fd; } __attribute__((packed));

static int ll_version(void)
{
	return (int)syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
}

bool thumb_confinement_available(void)
{
	return ll_version() >= 1;
}

#define NRULES 24
struct rule { int fd; uint64_t access; };

struct spawn {
	char **argv;
	char **envp;
	struct rule rules[NRULES];
	int nrules;
	uint64_t handled;
	int abi;
	int cpu_s;
	long fsize;
	bool unconfined;
	int devnull;
};

/* the files a program may read to run: the system, not the user's */
static const char *const SYS_DIRS[] = { "/usr", "/bin", "/sbin", "/lib", "/lib64", "/etc", "/var/cache", "/opt" };

static void rule_add(struct spawn *sp, const char *path, uint64_t dir_access, uint64_t file_access, bool must)
{
	if (sp->nrules >= NRULES)
		return;
	int fd = open(path, O_PATH | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return;
	struct stat st;
	if (fstat(fd, &st)) {
		close(fd);
		return;
	}
	uint64_t a = (S_ISDIR(st.st_mode) ? dir_access : file_access) & sp->handled;
	(void)must;
	if (!a) {
		close(fd);
		return;
	}
	sp->rules[sp->nrules].fd = fd;
	sp->rules[sp->nrules].access = a;
	sp->nrules++;
}

/* between fork and exec: raw system calls, nothing that allocates; any failure exits 125 */
static void child_run(const struct spawn *sp)
{
	setpgid(0, 0);
	struct rlimit rl;
	rl.rlim_cur = rl.rlim_max = (rlim_t)sp->cpu_s;
	setrlimit(RLIMIT_CPU, &rl);
	rl.rlim_cur = rl.rlim_max = THUMB_MEM_BYTES;
	setrlimit(RLIMIT_AS, &rl);
	rl.rlim_cur = rl.rlim_max = (rlim_t)sp->fsize;
	setrlimit(RLIMIT_FSIZE, &rl);
	rl.rlim_cur = rl.rlim_max = 64;
	setrlimit(RLIMIT_NOFILE, &rl);
	rl.rlim_cur = rl.rlim_max = 0;
	setrlimit(RLIMIT_CORE, &rl);
	signal(SIGPIPE, SIG_DFL);

	if (!sp->unconfined) {
		struct ll_attr at = { sp->handled, 0 };
		size_t asz = sp->abi >= 4 ? sizeof at : sizeof at.fs;
		if (sp->abi >= 4)
			at.net = 3; /* no TCP bind or connect (seccomp has no sockets at all, too) */
		int rs = (int)syscall(SYS_landlock_create_ruleset, &at, asz, 0);
		if (rs < 0)
			_exit(125);
		for (int i = 0; i < sp->nrules; i++) {
			struct ll_beneath pb = { sp->rules[i].access, sp->rules[i].fd };
			if (syscall(SYS_landlock_add_rule, rs, LANDLOCK_RULE_PATH_BENEATH, &pb, 0))
				_exit(125);
		}
		if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))
			_exit(125);
		if (syscall(SYS_landlock_restrict_self, rs, 0))
			_exit(125);
	} else if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) {
		_exit(125);
	}
	if (!seccomp_install_confined())
		_exit(125);
	if (dup2(sp->devnull, 0) < 0 || dup2(sp->devnull, 1) < 0 || dup2(sp->devnull, 2) < 0)
		_exit(125);
#ifdef SYS_close_range
	syscall(SYS_close_range, 3, ~0U, 0);
#endif
	execve(sp->argv[0], sp->argv, sp->envp);
	_exit(127);
}

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

enum run_end { END_OK, END_FAIL, END_TIMEOUT, END_UNSAFE, END_NOEXEC };

static enum run_end spawn_wait(const struct spawn *sp, int timeout_ms)
{
	pid_t pid = fork();
	if (pid < 0)
		return END_UNSAFE;
	if (pid == 0)
		child_run(sp);
	setpgid(pid, pid); /* also here: whichever runs first */
	long long end = now_ms() + timeout_ms;
	int status = 0;
	enum run_end r;
	bool timed_out = false;
	for (;;) {
		siginfo_t si;
		si.si_pid = 0;
		if (waitid(P_PID, (id_t)pid, &si, WEXITED | WNOHANG | WNOWAIT) == 0 && si.si_pid == pid)
			break;
		if (errno == ECHILD)
			return END_FAIL;
		if (now_ms() >= end) {
			timed_out = true;
			break;
		}
		struct timespec ts = { 0, 5 * 1000 * 1000 };
		nanosleep(&ts, NULL);
	}
	/* not reaped yet, so its process group number can't belong to anything else */
	kill(-pid, SIGKILL);
	kill(pid, SIGKILL);
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	if (timed_out)
		return END_TIMEOUT;
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
		r = END_OK;
	else if (WIFEXITED(status) && WEXITSTATUS(status) == 125)
		r = END_UNSAFE;
	else if (WIFEXITED(status) && WEXITSTATUS(status) == 127)
		r = END_NOEXEC;
	else
		r = END_FAIL;
	return r;
}

static void rm_tree_flat(const char *dir)
{
	DIR *dp = opendir(dir);
	struct dirent *e;
	while (dp && (e = readdir(dp))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		char p[1400];
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		unlink(p);
	}
	if (dp)
		closedir(dp);
	rmdir(dir);
}

/* what the thumbnailer wrote: read it without following a link, whole, within the limit */
static unsigned char *read_output(const char *path, long max, size_t *n)
{
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return NULL;
	struct stat st;
	unsigned char *buf = NULL;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= max) {
		buf = malloc((size_t)st.st_size);
		size_t got = 0;
		while (buf && got < (size_t)st.st_size) {
			ssize_t r = read(fd, buf + got, (size_t)st.st_size - got);
			if (r <= 0)
				break;
			got += (size_t)r;
		}
		if (buf && got != (size_t)st.st_size) {
			free(buf);
			buf = NULL;
		}
		*n = got;
	}
	close(fd);
	return buf;
}

/* cairo reads from a memory block: the PNG is decoded once, to be sure it decodes */
struct mem { const unsigned char *d; size_t n, pos; };
static cairo_status_t mem_read(void *c, unsigned char *out, unsigned len)
{
	struct mem *m = c;
	if (m->n - m->pos < len)
		return CAIRO_STATUS_READ_ERROR;
	memcpy(out, m->d + m->pos, len);
	m->pos += len;
	return CAIRO_STATUS_SUCCESS;
}

static bool png_decodes(const unsigned char *d, size_t n)
{
	struct mem m = { d, n, 0 };
	cairo_surface_t *s = cairo_image_surface_create_from_png_stream(mem_read, &m);
	bool ok = cairo_surface_status(s) == CAIRO_STATUS_SUCCESS;
	cairo_surface_destroy(s);
	return ok;
}

static const char *guess_mime(const char *book, const struct thumb_cfg *cfg, char *buf, size_t len)
{
	if (cfg && cfg->mime)
		return cfg->mime;
	gboolean unc = FALSE;
	gchar *t = g_content_type_guess(book, NULL, 0, &unc);
	snprintf(buf, len, "%s", t ? t : "");
	g_free(t);
	return buf;
}

enum thumb_status thumb_make(const char *book, int size, const struct thumb_cfg *cfg, char *out, size_t outlen)
{
	struct thumb_cfg none = { 0 };
	if (!cfg)
		cfg = &none;
	int si = -1;
	for (int i = 0; i < 4; i++)
		if (SIZE_PX[i] == size)
			si = i;
	struct stat bs;
	char base[1024], md5[33], *uri = NULL;
	if (si < 0 || !book || book[0] != '/' || lstat(book, &bs) || !S_ISREG(bs.st_mode) ||
	    !cache_base(cfg, base, sizeof base) || !name_md5(book, md5, &uri))
		return THUMB_ERROR;
	long long mtime = (long long)bs.st_mtime;
	enum thumb_status res = THUMB_ERROR;
	struct thumbnailer tn = { 0 };
	char fp[1200], tmpdir[1200] = "";
	fail_path(base, md5, fp, sizeof fp);
	if (access(fp, F_OK) == 0 && mtime_matches(fp, true, mtime, true)) {
		res = THUMB_KNOWN_FAILED;
		goto done;
	}
	char mb[256];
	const char *mime = guess_mime(book, cfg, mb, sizeof mb);
	if (!mime[0] || !strcmp(mime, "application/octet-stream") || !find_thumbnailer(mime, cfg, &tn)) {
		res = THUMB_NONE;
		goto done;
	}
	bool have_ll = thumb_confinement_available();
	if (!have_ll && !cfg->test_no_landlock) {
		res = THUMB_UNSAFE;
		goto done;
	}

	/* the scratch folder: the only place the program may write */
	mkdirs(base, 0700);
	snprintf(tmpdir, sizeof tmpdir, "%s/.glassine-home-XXXXXX", base);
	if (!mkdtemp(tmpdir)) {
		tmpdir[0] = 0;
		goto done;
	}
	char outp[1300];
	snprintf(outp, sizeof outp, "%s/cover.png", tmpdir);

	struct spawn sp = { 0 };
	sp.argv = g_new0(char *, tn.argc + 1);
	for (int i = 0; sp.argv && i < tn.argc; i++)
		sp.argv[i] = i ? expand_arg(tn.argv[i], book, uri, outp, size) : g_strdup(tn.argv[0]);
	char *envp[8];
	char e_home[1300], e_cache[1300], e_tmp[1300];
	snprintf(e_home, sizeof e_home, "HOME=%s", tmpdir);
	snprintf(e_cache, sizeof e_cache, "XDG_CACHE_HOME=%s", tmpdir);
	snprintf(e_tmp, sizeof e_tmp, "TMPDIR=%s", tmpdir);
	envp[0] = (char *)"PATH=/usr/local/bin:/usr/bin:/bin";
	envp[1] = e_home;
	envp[2] = e_cache;
	envp[3] = e_tmp;
	envp[4] = (char *)"LANG=C.UTF-8";
	envp[5] = NULL;
	sp.envp = envp;
	sp.devnull = open("/dev/null", O_RDWR | O_CLOEXEC);
	int to = cfg->timeout_ms > 0 ? cfg->timeout_ms : THUMB_TIMEOUT_MS;
	long maxpng = cfg->max_png > 0 ? cfg->max_png : THUMB_MAX_PNG;
	sp.cpu_s = to / 1000 + 2;
	sp.fsize = maxpng;
	sp.unconfined = !have_ll;
	sp.abi = have_ll ? ll_version() : 0;
	uint64_t h = 0x1fffULL; /* the rights of ABI 1: EXECUTE ... MAKE_SYM */
	if (sp.abi >= 2)
		h |= LANDLOCK_ACCESS_FS_REFER;
	if (sp.abi >= 3)
		h |= LANDLOCK_ACCESS_FS_TRUNCATE;
	sp.handled = h;
	uint64_t rd = LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR | LANDLOCK_ACCESS_FS_EXECUTE;
	uint64_t rf = LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_EXECUTE;
	for (size_t i = 0; i < sizeof SYS_DIRS / sizeof *SYS_DIRS; i++)
		rule_add(&sp, SYS_DIRS[i], rd, rf, false);
	rule_add(&sp, "/dev/null", 0, LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_WRITE_FILE, false);
	rule_add(&sp, "/dev/urandom", 0, LANDLOCK_ACCESS_FS_READ_FILE, false);
	rule_add(&sp, "/dev/zero", 0, LANDLOCK_ACCESS_FS_READ_FILE, false);
	rule_add(&sp, sp.argv ? sp.argv[0] : "/", rd, rf, true); /* the program itself, wherever it lives */
	rule_add(&sp, book, 0, LANDLOCK_ACCESS_FS_READ_FILE, true);
	rule_add(&sp, tmpdir, LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_READ_DIR |
			      LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_REMOVE_FILE | LANDLOCK_ACCESS_FS_TRUNCATE,
		 0, true);

	enum run_end e = sp.argv && sp.devnull >= 0 ? spawn_wait(&sp, to) : END_UNSAFE;
	for (int i = 0; i < sp.nrules; i++)
		close(sp.rules[i].fd);
	if (sp.devnull >= 0)
		close(sp.devnull);
	g_strfreev(sp.argv);

	if (e == END_UNSAFE) {
		res = THUMB_UNSAFE;
		goto done;
	}
	if (e == END_NOEXEC) {
		res = THUMB_NONE;
		goto done;
	}
	unsigned char *png = NULL, *tagged = NULL;
	size_t pn = 0, tn_ = 0;
	unsigned pw = 0, ph = 0;
	bool good = false;
	if (e == END_OK) {
		png = read_output(outp, maxpng, &pn);
		good = png && png_check(png, pn, &pw, &ph) && (unsigned long long)pw * ph <= THUMB_MAX_PX &&
		       pw <= (unsigned)size * 2 && ph <= (unsigned)size * 2 && png_decodes(png, pn) &&
		       (tagged = png_with_thumb(png, pn, uri, mtime, &tn_));
	}
	free(png);
	if (good) {
		char dir[1100];
		snprintf(dir, sizeof dir, "%s/%s", base, SIZE_DIRS[si]);
		snprintf(out, outlen, "%s/%s.png", dir, md5);
		res = store_png(dir, out, tagged, tn_) ? THUMB_OK : THUMB_ERROR;
	} else {
		mark_failed(base, md5, uri, mtime);
		res = THUMB_FAILED;
	}
	free(tagged);
done:
	if (tmpdir[0])
		rm_tree_flat(tmpdir);
	if (tn.argv)
		g_strfreev(tn.argv);
	g_free(uri);
	return res;
}
