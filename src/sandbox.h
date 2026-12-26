/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Running widget scripts.
 *
 * Home's main process never runs widget code. At startup, before anything else, it
 * forks a zygote; for every run the zygote forks a child that gets one socket and
 * nothing else. The child caps its memory, CPU time and address space, enters a
 * seccomp allowlist, runs one script in a fresh Lua state and sends back the
 * description as canonical JSON. File access goes through the socket: the child asks,
 * Home checks the manifest's reads and passes an open fd (broker.h).
 */
#ifndef GH_SANDBOX_H
#define GH_SANDBOX_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

#include "broker.h"
#include "manifest.h"
#include "value.h"

#define RUN_CPU_MS 200
#define RUN_MEM_BYTES (4 * 1024 * 1024)
/* only for a run that waits or gets no processor: RUN_CPU_MS ends a busy one. Long, because
 * at a slow device's session start a run may wait seconds for its turn */
#define RUN_WALL_MS 10000
#define RUN_MAX_SCRIPT (128 * 1024)
#define RUN_MAX_LOG 50

/* Test-only payloads, honoured only by a child built with GH_TEST_HOOKS. */
enum {
	HOOK_SOCKET = 1, /* call socket() after the filter is in place */
	HOOK_EXEC = 2,   /* execve /bin/sh */
	HOOK_OPEN = 3,   /* open() a file */
	HOOK_BLOCK = 4,  /* block in recvmsg on the socket: only the wall backstop ends it */
	HOOK_FORK = 5,   /* fork() */
	HOOK_FLOOD = 6,  /* ask for files without reading the answers, then wait without using CPU */
	HOOK_OOM = 7,    /* an allocation in value.c fails */
	/* raw messages to Home, in place of a run's output (Home's side of the boundary) */
	HOOK_RAW_JSON = 8,   /* a D message that isn't JSON */
	HOOK_RAW_DESC = 9,   /* a D message that is JSON but no description */
	HOOK_RAW_BIG = 10,   /* a D message of valid JSON padded past Home's buffer */
	HOOK_MMAP_EXEC = 11, /* map executable memory */
};

struct zygote {
	pid_t pid;
	int fd;
	/* exit statuses that arrived while waiting for something else */
	struct { pid_t pid; int status; } done[16];
	int ndone;
	/*
	 * Its socket hung up (killed, out of memory): a run in flight ends as a crash and
	 * no run starts again. It isn't forked anew: Home has threads by then (sandbox.h's
	 * rule for zygote_start), so glassine-home exits non-zero and the session starts it
	 * again (home_helper_gone).
	 */
	bool gone;
};

/* Forks the zygote. Call first thing in main(), before threads or large allocations. */
bool zygote_start(struct zygote *z);
void zygote_stop(struct zygote *z);

enum run_status {
	RUN_OK,
	RUN_ERROR,      /* the script raised an error or returned an invalid description */
	RUN_TIME,       /* over the CPU budget */
	RUN_MEMORY,     /* over the memory budget */
	RUN_TIMEOUT,    /* the wall-clock backstop killed it */
	RUN_BLOCKED,    /* the seccomp filter killed it (a forbidden system call) */
	RUN_CRASH,      /* died some other way, or stopped reading Home's answers */
};

struct run_opts {
	bool edit;               /* run widget.edit.lua (ui.set and selected allowed) */
	long long now;           /* ctx.now, seconds */
	const struct value *apps;/* ctx.apps data, may be NULL */
	int cpu_ms, wall_ms;     /* 0 = defaults */
	long mem_bytes;          /* 0 = default */
	int test_hook;           /* HOOK_*, test builds only */
	const char *home;        /* expands "~/" in reads; NULL = $HOME */
	bool force_fallback;     /* tests: no openat2 */
};

struct run_result {
	enum run_status status;
	char msg[512];
	struct buf json;         /* canonical description (RUN_OK) */
	uint64_t hash;           /* hash64 of json */
	struct value *desc;      /* normalized description (RUN_OK) */
	char *files[BROKER_MAX_FILES]; /* files the run asked for, for on-change watching */
	size_t nfiles;
	char *log[RUN_MAX_LOG];  /* print() lines */
	size_t nlog;
};

/*
 * A run on Home's event loop, one step at a time:
 *
 *   struct run *run = run_start(z, dir, m, props, &o, &result);
 *   while (!run_step(run))   // poll run_fd(run) for POLLIN, at most run_timeout_ms(run)
 *       ...;
 *   run_free(run);           // result stays in `result`
 *
 * run_start sends the request and returns at once; while the child runs, run_fd is its
 * socket (file requests are served in run_step), afterwards the zygote's socket until
 * the exit status arrives. run_timeout_ms is the time to the wall-clock backstop (or
 * the reaping deadline): call run_step then even without input. One run at a time per
 * zygote. run_start fails only on out-of-memory (NULL, message in result); other
 * failures to start give a run that is already done.
 */
struct run;
struct run *run_start(struct zygote *z, const char *dir, const struct manifest *m, const struct value *props,
		      const struct run_opts *o, struct run_result *r);
int run_fd(const struct run *run);
int run_timeout_ms(const struct run *run);
bool run_step(struct run *run);
bool run_done(const struct run *run);
void run_free(struct run *run);

/*
 * Runs DIR/widget.lua (or widget.edit.lua) once with the given settings. Blocks until
 * the run ends; at most wall_ms plus a moment (run_start + run_step).
 */
void run_widget(struct zygote *z, const char *dir, const struct manifest *m, const struct value *props,
		const struct run_opts *o, struct run_result *r);
void run_result_free(struct run_result *r);
const char *run_status_name(enum run_status s);

/* ---- internal: the wire format between Home, the zygote and the child ---- */

#define REQ_MAGIC 0x676877u /* "ghw" */

struct run_req {
	uint32_t magic;
	uint32_t edit;
	uint32_t hook;
	uint32_t cpu_ms;
	uint64_t mem_bytes;
	int64_t now;
	uint32_t script_len, props_len, apps_len, name_len;
	/* followed by script, props JSON, apps JSON, chunk name */
};

/* child -> Home */
enum { MSG_OPEN = 'O', MSG_PRINT = 'P', MSG_DONE = 'D', MSG_ERROR = 'E' };
/* MSG_ERROR's second byte */
enum { ERR_SCRIPT = 'e', ERR_TIME = 't', ERR_MEMORY = 'm' };
/* Home -> child */
enum { MSG_FD = 'F', MSG_NOFD = 'N' };
/* zygote -> Home */
enum { MSG_SPAWNED = 'S', MSG_EXITED = 'X' };

/* The child's entry point (child.c); never returns. */
void child_main(int sock, const struct run_req *req, size_t len, uint64_t as_limit) __attribute__((noreturn));

/* Installs the seccomp allowlist for a child whose only socket is fd `sock` (seccomp.c). */
bool seccomp_install(int sock);


/*
 * The profile of a confined external program (a thumbnailer, thumb.c), installed just before
 * execve: no sockets of any kind, no io_uring, no ptrace, no mounts, no keyrings, no bpf. The
 * calls fail with EPERM, they don't kill. Inherited across exec. Files are Landlock's job.
 */
bool seccomp_install_confined(void);

#endif
