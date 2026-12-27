// SPDX-License-Identifier: GPL-2.0-or-later
// The interface's words (src/i18n.c): a catalogue made by tools/i18n, the language's names, a damaged file.
#include "../src/i18n.c"
#include "../src/i18n.h"
#include "t.h"
#include <sys/stat.h>

static void lang(const char *l)
{
	setenv("LC_ALL", "", 1);
	setenv("LC_MESSAGES", "", 1);
	setenv("LANG", l, 1);
	loaded = false;
}

int main(void)
{
	char s[80];
	struct tm tm = { .tm_mday = 6, .tm_mon = 10, .tm_year = 126, .tm_wday = 5 };
	setenv("GLASSINE_LOCALE_FILE", "/nonexistent", 1);
	setenv("GLASSINE_LOCALEDIR", "out/locale", 1);
	CHECK(system("python3 tools/i18n compile out/locale") == 0);
	lang("en_GB.UTF-8");
	CHECK(!strcmp(_("Cancel"), "Cancel") && !strcmp(P_(2, "%d app", "%d apps"), "%d apps"));
	i18n_date(s, sizeof s, _("%A %-d %B"), &tm);
	CHECK(!strcmp(s, "Friday 6 November"));
	CHECK(i18n_fits("") == 1 && i18n_fits("[en]") == 2 && i18n_fits("[en_GB]") == 3 && i18n_fits("[de]") == 0 && i18n_fits("X") == 0);
	lang("de_DE.UTF-8");
	CHECK(!strcmp(_("Cancel"), "Abbrechen") && !strcmp(tr("a name"), "a name") && !*tr(""));
	i18n_date(s, sizeof s, _("%A %-d %B"), &tm);
	CHECK(!strcmp(s, "Freitag, 6. November"));
	CHECK(i18n_fits("[de]") == 2 && i18n_fits("[de_DE]") == 3 && i18n_fits("[de_AT]") == 0);
	/* the device's language goes before the environment */
	FILE *f = fopen("out/locale/lang.sh", "w");
	CHECK(f != NULL);
	fputs("export LANG=en_GB.UTF-8\nexport LC_TIME=de_DE.UTF-8\n", f);
	fclose(f);
	setenv("GLASSINE_LOCALE_FILE", "out/locale/lang.sh", 1);
	lang("de_DE.UTF-8");
	CHECK(!strcmp(_("Cancel"), "Cancel"));
	setenv("GLASSINE_LOCALE_FILE", "/nonexistent", 1);
	/* cut short anywhere, the catalogue is no danger */
	setenv("GLASSINE_LOCALEDIR", "out/locale-bad", 1);
	CHECK(system("mkdir -p out/locale-bad/de/LC_MESSAGES") == 0);
	for (int n = 0; n < 6000; n += 97) {
		char c[200];
		snprintf(c, sizeof c, "head -c %d out/locale/de/LC_MESSAGES/glassine-home.mo > out/locale-bad/de/LC_MESSAGES/glassine-home.mo", n);
		CHECK(system(c) == 0);
		lang("de_DE.UTF-8");
		const char *t = _("Cancel");
		CHECK(!strcmp(t, "Cancel") || !strcmp(t, "Abbrechen"));
	}
	return t_done("i18n");
}
