/* SPDX-License-Identifier: GPL-2.0-or-later
 * The words of the interface in the device's language. The source text is English and is the
 * key; the catalogues are gettext's (.mo), made from po/ by tools/i18n, which finds the texts
 * by these names:
 *   _("Restart")                     the text in the device's language
 *   N_("Reading")                    marks a constant's text; tr(TEXT) shows it later
 *   P_(n, "%d app", "%d apps")       the form for n
 *   C_("menu", "App")                where one English word needs two translations
 * What a person, an app or a widget of theirs named is never passed to these. */
#ifndef GLASSINE_HOME_I18N_H
#define GLASSINE_HOME_I18N_H
#include <stddef.h>
#include <time.h>

#define _(s) tr(s)
#define N_(s) s
#define P_(n, one, many) tr((n) == 1 ? one : many)
#define C_(ctx, s) i18n_ctx(ctx "\004" s, s)

const char *tr(const char *s);
const char *i18n_ctx(const char *key, const char *s);
/* how well a .desktop key's "[de]" fits the language: 0 not, 1 no language, 2 the language, 3 the country's too */
int i18n_fits(const char *key);
/* strftime, with the days' and months' names in the interface's language */
void i18n_date(char *out, size_t n, const char *fmt, const struct tm *tm);
#endif
