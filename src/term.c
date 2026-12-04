/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "term.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t got;
static int wfd = -1;

static void on_term(int sig)
{
	int e = errno;
	got = 1;
	if (wfd >= 0) {
		char c = 1;
		ssize_t r = write(wfd, &c, 1); /* a full pipe already holds a wake-up */
		(void)r;
	}
	errno = e;
}

int term_install(void)
{
	int p[2];
	int rfd = -1;
	if (pipe2(p, O_CLOEXEC | O_NONBLOCK) == 0) {
		rfd = p[0];
		wfd = p[1];
	}
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_term; /* no SA_RESTART */
	sigemptyset(&sa.sa_mask);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigset_t s;
	sigemptyset(&s);
	sigaddset(&s, SIGTERM);
	sigaddset(&s, SIGINT);
	pthread_sigmask(SIG_UNBLOCK, &s, NULL);
	return rfd;
}

bool term_requested(void)
{
	return got;
}
