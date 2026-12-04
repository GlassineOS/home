// SPDX-License-Identifier: GPL-2.0-or-later
// SIGTERM and SIGINT end an idle Home at once, the zygote with it. The "Home" here is the same
// main-loop shape as src/wl.c's (a poll with a long timeout on the term fd) around the real
// zygote_start/zygote_stop, started with the two signals blocked, as a session may leave them.
#include "../src/sandbox.h"
#include "../src/term.h"
#include "t.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static void idle_home(int report_fd, bool pre_signalled)
{
	sigset_t s;
	sigemptyset(&s);
	sigaddset(&s, SIGTERM);
	sigaddset(&s, SIGINT);
	sigprocmask(SIG_BLOCK, &s, NULL); /* inherited from the session */
	struct zygote z;
	if (!zygote_start(&z))
		_exit(2);
	int tfd = term_install();
	if (tfd < 0)
		_exit(3);
	if (write(report_fd, &z.pid, sizeof z.pid) != sizeof z.pid)
		_exit(4);
	if (pre_signalled)
		sleep(1); /* the signal arrives between two polls, while nothing sleeps */
	while (!term_requested()) {
		struct pollfd p = { tfd, POLLIN, 0 };
		poll(&p, 1, 60000);
	}
	zygote_stop(&z);
	_exit(0);
}

// Runs one idle Home, signals it, and returns the ms until it exited (-1: it did not within 2 s).
static long run(int sig, bool pre_signalled, int *status, pid_t *zpid)
{
	int rp[2];
	if (pipe(rp))
		exit(2);
	pid_t pid = fork();
	if (pid == 0) {
		close(rp[0]);
		idle_home(rp[1], pre_signalled);
	}
	close(rp[1]);
	if (read(rp[0], zpid, sizeof *zpid) != sizeof *zpid)
		*zpid = 0;
	close(rp[0]);
	if (!pre_signalled)
		usleep(300 * 1000); /* idle in poll */
	long t0 = now_ms();
	kill(pid, sig);
	for (;;) {
		pid_t r = waitpid(pid, status, WNOHANG);
		if (r == pid)
			return now_ms() - t0;
		if (now_ms() - t0 > 2000) {
			kill(pid, SIGKILL);
			waitpid(pid, status, 0);
			return -1;
		}
		usleep(5000);
	}
}

static bool gone(pid_t p)
{
	for (int i = 0; i < 100; i++) {
		if (kill(p, 0) && errno == ESRCH)
			return true;
		usleep(20000);
	}
	return false;
}

int main(void)
{
	struct { int sig; bool pre; } cases[] = { { SIGTERM, false }, { SIGINT, false }, { SIGTERM, true } };
	for (int i = 0; i < 3; i++) {
		int st = 0;
		pid_t zp = 0;
		long ms = run(cases[i].sig, cases[i].pre, &st, &zp);
		CHECK(ms >= 0 && ms < 2000);
		CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
		CHECK(zp > 0 && gone(zp)); /* the zygote exits with Home */
	}
	return t_done("term");
}
