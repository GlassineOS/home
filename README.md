# GlassineOS/home

`glassine-home`, the Home screen: pages of widgets, each one a tree of rows and columns that share the screen between them. Apps are one kind of widget; anyone
can write more. A widget only describes what to show, from seven primitives; Home draws it in the
current voice and decides when it runs, so a widget can't animate, flash the panel or keep the CPU
awake. Widget scripts are Lua 5.4, sandboxed; a widget's manifest is a data file beside its script.

Home is an ordinary app. The session keeps the home app in sway's scratchpad and shows it over the
current screen (`GlassineOS/shell`), so another app can take its place.

**Status:** implemented with host tests (`make check`), not yet run on a device: the widget runtime
(the sandbox, the manifest, the description format, refresh scheduling, the layout file), page
layout (GlassineOS/ui's fluid layout), the built-in Continue reading widget, and the screen itself, `glassine-home`: a Wayland app
(app_id `glassine-home`) drawn with `GlassineOS/ui`, with the app widgets, the widgets' cards and
image slots, Arrange (the shared arranging of GlassineOS/ui, applied on Done), the Add widget gallery and widget settings. Writing a widget: `docs/widgets.md`.

GlassineOS is a hobby project, written largely with AI coding agents and not reviewed by subsystem
experts.

## Build and test

Needs a C11 compiler, Lua 5.4 (`lua5.4-dev`), `pkgconf` and the Linux UAPI headers
(`linux-headers`) for the runtime; cairo, pango, librsvg, glib and gdk-pixbuf plus `GlassineOS/ui`
for the drawing (`glassine-ui` 1.6 or later, with `glassine-ui-flex.h`); `wayland-dev`, `wayland-protocols` and `libxkbcommon-dev` for the program. CI builds
in `alpine:3.24` (the apk list is in `.github/workflows/build.yml`).

`GlassineOS/ui` is found as `test/ui.sh` says: `$GLASSINE_UI`, else `../ui`, else a clone at
`$GLASSINE_UI_REF` (default `main`); it is built into `out/ui-stage`. `UI_SYSTEM=1` uses an installed
one instead.

```
make check                 # host tests; the screen's boards land in out/renders/*.png
out/glassine-home-run widgets/reading     # run one widget in the sandbox
out/glassine-home          # the screen, in a Wayland session
```

`out/renders/home.<board>-<voice>-<orientation>.png` are the design's `home.*` boards (screen,
page-2, page-3, images, edit, edit-focus, app-menu, widget-settings, add-widget) in the three
voices, portrait and landscape, drawn offscreen from the fixtures in `test/screen/`.
`test/resize.sh` (in `make check` when `sway` and `grim` are installed, else skipped) runs Home in a
headless sway and checks that it follows every size its floating window is given; `test/scale.sh`
(with `sway`) that it commits at the output's fractional or whole scale, also when the scale changes
and on a second output. `home.size-STEP-*` renders Home at each interface size on a 1404 × 1872 px,
157 × 209 mm panel, `home.text-150-*` at a text size of 150 %.
`test/content.sh` (in `make check` when `sway-glassine` and the wlr-protocols XML are installed, else
skipped) taps Home in a headless sway-glassine and checks that each tap's paint is said to be a page,
on the first commit after the tap.

### Languages

The source text is English and is the key of its translation: `_("…")`, `P_`, `C_` and `N_` in C
(`src/i18n.h`), and the names and descriptions of Home's own widgets. `tools/i18n update` brings
`po/*.po` up to the source after a change of a text, `tools/i18n check` (in `make check`) fails when
one has no translation, `make install` writes `share/locale/LANG/LC_MESSAGES/glassine-home.mo`. The
language is the device's (`/etc/profile.d/glassine-locale.sh`, GlassineOS/shell spec 028), else the
environment's; it is read when Home starts. A script widget from Home (`widgets/`) writes English;
its fixed words stand in `WIDGET_WORDS` (`src/scene.c`). `make check` runs the screen's tests in
English and in German (`out/renders-de`).

### How the screen behaves

- Opens apps only through `glassine-shell launch DESKTOP-ID new|here` (a tap: new; the app menu's
  "Open on this screen": here). A widget's file or a Settings page goes as a third word (the app menu's Configure: `app:DESKTOP-ID`); the shell
  doesn't take it yet. Hides itself only with `glassine-swayd home hide` (Escape). Both commands
  can be replaced through the environment (`src/cli/home.c` lists it).
- The size of the interface (GlassineOS/shell spec 012): a design px is a logical px, so the window
  is its configured size in design px, drawn at the factor the compositor gives the surface
  (`wp_fractional_scale_v1` with `wp_viewporter`, else the output's whole scale). A page is the
  window's width and the height between header and the bottom margin: a larger interface gives the same
  widgets less room (a page that no longer fits says so), a smaller one more. Text follows
  `~/.config/glassine/text-size`; the minimums (7 mm tap targets, 2.0/2.8 mm text) use the density of
  the output Home is on, from the session's `$XDG_RUNTIME_DIR/glassine/output-scale` or the size the
  output reports. Both files are watched.
- One surface, one commit per paint; nothing animates. The commit that brings a tap's answer is
  said to be a page (the ink protocol's `set_content`, version 4, where the compositor offers it;
  the rule is GlassineOS/ui's `UiContent`), so an e-ink panel shows it at once in one exact refresh;
  other commits say nothing. `GLASSINE_HOME_CONTENT=off`: nothing is said. Input paints at once; widget output,
  images and the clock wait until a second has passed since the last such paint. A paint that
  changes nothing commits nothing; a changed card damages only its rectangle, an image filling in
  only its slot.
- Widget runs go one at a time through the sandbox on the event loop (`run_start`/`run_step`),
  re-run on file changes (inotify, debounced) and on the shared 15-minute grid.
- Image slots are loaded, scaled and greyed on a worker thread (gdk-pixbuf), dithered only when the
  panel's dithering is on (`/etc/glassine/eink.conf`), and cached by source, its date and size, the
  slot size and the dithering, in memory and in `~/.cache/glassine-home/images`. Until then the
  slot is a dashed frame with its alt text. Sources are still PNG, JPEG, WebP or GIF, measured from
  their header before decoding; another format, an animation, or over 20 MB or 40 million pixels
  keeps the frame. A `cover:` book with no thumbnail in the shared cache gets one made by the
  system's thumbnailer for its type (`src/thumb.c`, `thumbnailers/`; confined with Landlock and
  seccomp, see `docs/widgets.md`), in the same worker, outside the widget's run.
- Built-in script widgets are installed in `/usr/share/glassine-home/widgets`; widget modules (Home's own
  app widgets, and any a package brings) in `/usr/lib/glassine-home/modules`, root-owned only: `docs/modules.md`. Favourites live in the layout file; the shell's old
  `~/.config/glassine-shell/favourites` is imported once, when Home starts without a layout file.
- The layout file, `~/.config/glassine/home.conf`, is shared with Settings, which edits its
  favourites: its format and the rules for writing it (a lock, temp + fsync + rename) are in
  `docs/home-conf.md`. Home writes under the same lock and reloads the file when it changes
  outside; a file it can't read is left alone.

The seccomp filter supports x86_64 and aarch64.

## Licence

GPL-2.0-or-later (`LICENSE`).
