/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Termination signals (SIGTERM, SIGINT) for a program that sleeps in poll().
 *
 * A handler that only sets a flag does not end a poll entered after the flag was last read,
 * and does nothing at all when the signal is blocked in the inherited mask (the session that
 * starts Home may block it). term_install unblocks both signals, installs handlers that also
 * write a byte to a pipe, and returns the pipe's read end for the poll set: the signal wakes
 * the poll whenever it arrives and whichever thread takes it.
 */
#ifndef GH_TERM_H
#define GH_TERM_H
#include <stdbool.h>

/* Returns the fd to poll for POLLIN, or -1 (no pipe; the handlers still set the flag). */
int term_install(void);
/* True once SIGTERM or SIGINT arrived. */
bool term_requested(void);
#endif
