// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * A thumbnailer that misbehaves on request, for test_thumb:
 *   fake-thumbnailer MODE SIZE BOOK OUT [EXTRA]
 * Modes that try something forbidden write a good thumbnail if it WORKED, so the test sees the leak
 * as a cover where there should be none.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cairo.h>

static void good(const char *out, int w, int h)
{
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	cairo_t *cr = cairo_create(s);
	cairo_set_source_rgb(cr, 0.2, 0.3, 0.5);
	cairo_paint(cr);
	cairo_destroy(cr);
	if (cairo_surface_write_to_png(s, out) != CAIRO_STATUS_SUCCESS)
		exit(1);
	cairo_surface_destroy(s);
}

int main(int argc, char **argv)
{
	if (argc < 5)
		return 2;
	const char *mode = argv[1], *in = argv[3], *out = argv[4], *extra = argc > 5 ? argv[5] : "";
	int size = atoi(argv[2]);
	int w = size / 2 > 0 ? size / 2 : 1, h = size * 3 / 4 > 0 ? size * 3 / 4 : 1;
	if (!strcmp(mode, "ok")) {
		good(out, w, h);
	} else if (!strcmp(mode, "fail")) {
		return 1;
	} else if (!strcmp(mode, "garbage")) {
		FILE *f = fopen(out, "wb");
		fputs("this is not a png", f);
		fclose(f);
	} else if (!strcmp(mode, "toobig")) { /* a PNG far over the size asked for */
		good(out, size * 3, size * 3);
	} else if (!strcmp(mode, "filesize")) { /* more bytes than it may write */
		FILE *f = fopen(out, "wb");
		char block[65536];
		memset(block, 'x', sizeof block);
		for (int i = 0; f && i < 400; i++)
			fwrite(block, 1, sizeof block, f);
		if (f)
			fclose(f);
		good(out, w, h); /* only if the limit didn't stop it above */
	} else if (!strcmp(mode, "hang")) {
		sleep(60);
	} else if (!strcmp(mode, "net")) {
		int s = socket(AF_INET, SOCK_STREAM, 0);
		if (s < 0)
			return 1;
		struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((unsigned short)atoi(extra)) };
		inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
		if (connect(s, (struct sockaddr *)&a, sizeof a))
			return 1;
		good(out, w, h);
	} else if (!strcmp(mode, "readother")) {
		int fd = open(extra, O_RDONLY);
		if (fd < 0)
			return 1;
		good(out, w, h);
	} else if (!strcmp(mode, "readbook")) { /* the control: the book itself is readable */
		int fd = open(in, O_RDONLY);
		char b[16];
		if (fd < 0 || read(fd, b, sizeof b) <= 0)
			return 1;
		good(out, w, h);
	} else if (!strcmp(mode, "writeother")) {
		int fd = open(extra, O_WRONLY | O_CREAT | O_TRUNC, 0600);
		if (fd < 0)
			return 1;
		close(fd);
		good(out, w, h);
	} else if (!strcmp(mode, "mkdir")) {
		if (mkdir(extra, 0700))
			return 1;
		good(out, w, h);
	} else if (!strcmp(mode, "env")) { /* the program's environment is the test's, not the user's */
		if (getenv("DISPLAY") || getenv("WAYLAND_DISPLAY") || getenv("SSH_AUTH_SOCK"))
			return 1;
		good(out, w, h);
	} else {
		return 2;
	}
	return 0;
}
