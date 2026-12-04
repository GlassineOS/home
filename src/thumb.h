/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Book covers from the system's thumbnailers (spec 001 FR-027).
 *
 * Home keeps no knowledge of ebook formats. A cover is the book's thumbnail in the shared
 * cache (freedesktop Thumbnail Managing Standard, $XDG_CACHE_HOME/thumbnails). On a miss
 * thumb_make() finds the .thumbnailer file the system has installed for the book's MIME type
 * (the thumbnailers folder of the XDG data dirs), runs its Exec line confined, checks the
 * PNG it wrote and stores it in the cache with the convention's Thumb::URI and Thumb::MTime
 * keys. A failed run is recorded in the convention's fail folder, so the book isn't tried
 * again until it changes.
 *
 * The confinement (Landlock for files, a seccomp denylist for the network, limits, a process
 * group killed at the time limit) is set up between fork and exec. Without Landlock nothing
 * runs (THUMB_UNSAFE): a book is never read by an unconfined program.
 */
#ifndef GH_THUMB_H
#define GH_THUMB_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

/* the folder name under thumbnails/fail/ (application name and version) */
#define THUMB_FAIL_APP "glassine-home-1"
#define THUMB_TIMEOUT_MS 10000
#define THUMB_MAX_PNG (8 * 1024 * 1024)    /* what a thumbnailer may write, and Home reads */
#define THUMB_MAX_PX (4 * 1000 * 1000)     /* of the PNG it made */
#define THUMB_MEM_BYTES (1536L * 1024 * 1024) /* address space of the run */

struct thumb_cfg {
	const char *cache_home;   /* NULL: $XDG_CACHE_HOME, else $HOME/.cache */
	const char *data_dirs;    /* colon separated; NULL: $XDG_DATA_HOME and $XDG_DATA_DIRS */
	const char *mime;         /* NULL: guessed from the file name */
	int timeout_ms;           /* 0: THUMB_TIMEOUT_MS */
	long max_png;             /* 0: THUMB_MAX_PNG */
	bool test_no_landlock;    /* tests only: run unconfined where the kernel has no Landlock */
};

enum thumb_status {
	THUMB_OK,           /* the thumbnail is in the cache, its path in out */
	THUMB_NONE,         /* no thumbnailer installed for the type: nothing recorded */
	THUMB_UNSAFE,       /* can't confine a program here: nothing runs, nothing recorded */
	THUMB_FAILED,       /* the run failed or its output was refused: recorded as failed */
	THUMB_KNOWN_FAILED, /* recorded as failed for this version of the book earlier */
	THUMB_ERROR,        /* the book or the cache can't be used (nothing recorded) */
};

/* The smallest standard size (128, 256, 512, 1024) holding a w x h slot. */
int thumb_size_for(int w, int h);

/*
 * The book's thumbnail already in the cache (largest size first, as Home draws from the
 * largest): a PNG whose Thumb::MTime, when it has one, is the book's. have_mtime false: the book
 * isn't there to compare, the first thumbnail is taken. Writes its path to out.
 */
bool thumb_find(const char *book, bool have_mtime, long long mtime, const struct thumb_cfg *cfg,
		char *out, size_t outlen);

/* Makes the thumbnail of a regular file, of that standard size (128, 256, 512 or 1024). */
enum thumb_status thumb_make(const char *book, int size, const struct thumb_cfg *cfg, char *out, size_t outlen);

/* Whether this kernel can confine a thumbnailer. */
bool thumb_confinement_available(void);

/* ---- PNG helpers, shared with tests ---- */

/* True if the file is a well-formed PNG (checksums, chunk order, IEND last); its size in w, h. */
bool png_check(const unsigned char *d, size_t n, unsigned *w, unsigned *h);
/* The tEXt value of a keyword before the image data; false if there is none. */
bool png_text_get(const unsigned char *d, size_t n, const char *key, char *out, size_t outlen);
/* A copy of the PNG with its Thumb::* text replaced by Thumb::URI and Thumb::MTime; NULL on failure. */
unsigned char *png_with_thumb(const unsigned char *d, size_t n, const char *uri, long long mtime, size_t *outn);

#endif
