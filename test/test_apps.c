// SPDX-License-Identifier: GPL-2.0-or-later
/* what the app drawer leaves out: by the desktop file's own word and by the lists */
#include "../src/apps.h"
#include "t.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static char top[] = "/tmp/glassine-apps-XXXXXX";

static void put(const char *rel, const char *text)
{
	char p[1024];
	snprintf(p, sizeof p, "%s/%s", top, rel);
	FILE *f = fopen(p, "w");
	fputs(text, f);
	fclose(f);
}

static void dir(const char *rel)
{
	char p[1024];
	snprintf(p, sizeof p, "%s/%s", top, rel);
	mkdir(p, 0755);
}

#define ENTRY(name, more) "[Desktop Entry]\nType=Application\nName=" name "\nExec=x\n" more

int main(void)
{
	char v[1024];
	if (!mkdtemp(top))
		return 1;
	dir(".config");
	dir(".config/glassine");
	dir("share");
	dir("share/applications");
	setenv("HOME", top, 1);
	unsetenv("GLASSINE_HOME_APPS");
	unsetenv("XDG_DATA_HOME");
	snprintf(v, sizeof v, "%s/share", top);
	setenv("XDG_DATA_DIRS", v, 1);
	put("share/applications/t-term.desktop", ENTRY("Term", ""));
	put("share/applications/t-term-server.desktop", ENTRY("Term server", ""));
	put("share/applications/t-tool.desktop", ENTRY("Tool", "NoDisplay=true\n"));
	put("share/applications/t-other.desktop", ENTRY("Other", "OnlyShowIn=XFCE;\n"));

	struct apps l = { 0 };
	apps_load(&l);
	CHECK(l.n == 2 && apps_find(&l, "t-term") && apps_find(&l, "t-term-server"));
	put(".config/glassine/grid-hidden", "# not an app\nt-term-server\n#t-term\nt-term-\n");
	apps_load(&l);
	CHECK(l.n == 1 && apps_find(&l, "t-term"));
	apps_free(&l);
	snprintf(v, sizeof v, "rm -r '%s'", top);
	if (system(v))
		return 1;
	return t_done("apps");
}
