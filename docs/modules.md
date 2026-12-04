# Widget modules (module interface 1)

<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

This is the module interface that `glassine-home` owns (spec 001, FR-060 to FR-068, Contracts). A
module is compiled code for a widget that needs more than the seven primitives of a script widget
(`docs/widgets.md`): its own drawing, or a tap that changes its own data. Favourite apps, All apps and
App category are modules. Script widgets are unchanged.

A module is trusted code of the system: it is not sandboxed. That is why it is installed in one place
only and loaded only when nobody but the administrator account can have changed it.

## Install

```
/usr/lib/glassine-home/modules/            the module folder (GLASSINE_HOME_MODULES overrides it)
  home/favourites/                         SOURCE/ID, as the layout file names the widget
    module.so
    widget.toml                            the manifest (data)
    widget.edit.lua                        optional: the settings sheet (script, sandboxed)
  module/planner-today/ ...                modules brought by other packages
```

`SOURCE` is `home` (Home's own) or `module` (any other package); the layout file's `widget` is
`SOURCE/ID` (`home/favourites`, `module/planner-today`). ID follows `docs/widgets.md`.

Home loads `module.so` only when it, its folder and every folder up to the module folder are owned by
root and not writable by group or others (checked with `lstat`; no links). A module that is refused, has
a broken manifest, an unknown interface version, no `ghm_module_entry` or lacks a required call stays in
the gallery with the reason and can't be added; a card that already uses it shows "Couldn't show this
widget" with the reason, and Home goes on. Nothing is loaded from a user's folder, an app's own folder or
the layout file.

The header and its pkg-config file are installed for other repositories:
`/usr/include/glassine-home/module.h`, `/usr/lib/pkgconfig/glassine-home-module.pc`
(`pkg-config --cflags glassine-home-module`). Link the module with `glassine-ui` as a shared library: its
text-size and density state is process-wide, and a second copy would draw differently from Home.

## Manifest

`widget.toml` as in `docs/widgets.md` (name, icon, description, the size keys, `reads`, `refresh`, `props`),
plus keys only a module's manifest may have. A module's size defaults differ: `min_width` 150, `min_height`
152, `preferred_width` 420 and `grow` true (an app widget takes the height a page has to spare); its
preferred height comes from the module (`preferred`, below), else `preferred_height`.

| key | meaning |
|---|---|
| `multiple` | may be added more than once (default false: the gallery's Add becomes a check) |
| `order` | where the gallery lists it, small first, then by ref (default 100) |

A script widget's manifest with these keys is refused (widget format 1 is unchanged). A module needs no
`widget.lua`. `reads` and `refresh` wake the module (below).

## The interface

`include/glassine-home/module.h`. The module exports `ghm_module_entry()`, which returns a `struct
ghm_module` with `abi_major` (Home refuses any other than 1), `abi_minor` (1 now: `preferred`), `size` and the calls. A newer
minor only adds fields at the end of the structs; `size` says what is there. All calls happen on Home's
main thread.

| call | |
|---|---|
| `init(host, err, errlen)` | required. Returns the instance, or NULL with a reason in `err` |
| `destroy(inst)` | required |
| `draw(inst, draw)` | required. Draw into `draw->card` (Home has drawn the frame); `head` is the header row (name at the left, room for pager buttons at the right), `body` the rest. In Arrange (`edit`) draw dimmed and report no areas |
| `tap(inst, x, y)` | required. A tap or Enter on an area reported by `draw`, given by its centre. Answers an action |
| `hold(inst, x, y)` | optional. A hold on an area reported with `GHM_HIT_HOLD` |
| `settings_changed(inst)` | optional. The card's settings changed |
| `preferred(inst, body_w, body_h)` | optional (ABI 1.1). The height of the body that shows everything at `body_w` wide; Home adds the header and sizes the card by it. Without it the manifest's `preferred_height` is used |
| `wake(inst, trigger)` | optional. 0: Home appeared, 1: a listed file changed, 2: the interval passed |
| `files(inst, paths, max)` | optional. Absolute paths that should wake it; needs `refresh = { on_change = true }` and a `reads` entry |
| `title(inst, buf, len)` | optional. The card's title instead of the manifest's name |
| `initial_settings(host, set, ud)` | optional. Settings of a new card (before it has an instance) |

Areas: `draw->hit(ctx, rect, radius, flags)` reports each area that answers a tap. Each is reachable with
Tab, in the order reported, and gets the keyboard focus ring of `radius`; Home widens touch areas to the
minimum tap size (FR-041). `GHM_HIT_HOLD` also answers a hold.

Actions: `GHM_OPEN_APP` (`app`, and `file` to open that file in the app), `GHM_SETTINGS_PAGE` (`page`),
`GHM_APP_MENU` (from `hold` only: Home shows the app menu for `app`), `GHM_CHANGED` (the module's content
changed: Home redraws, only the damaged part of the card goes to the panel), `GHM_NONE`. Strings in an
action stay valid until the next call into the module.

Host (`struct ghm_host`): the installed apps (`app_count`, `app_at`, `app_find`: A-Z by name), the
favourites, the module's own string settings (`setting_str`), its pager position (`page`, `set_page`,
reset to 0 when its settings or size change), the app whose menu is open, and `changed()` to say the
content changed outside a tap (the repaint waits until a second has passed since the last such paint,
FR-041). Strings from the host are valid until the call returns to Home.

A module can change its own data on a tap without Home knowing what it is: it does so in `tap` and
answers `GHM_CHANGED`.

## Settings

A module's settings are declared in the manifest's `[props]` with defaults and kept per card in the layout
file like a script widget's. The settings sheet is the optional `widget.edit.lua` (FR-026), which also gets
`ctx.apps` (`{ categories = { {name=, count=} } }`). After a change, `settings_changed` is called and the
card redraws.
