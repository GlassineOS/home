# Feature Specification: Home screen and widgets

**Feature Branch**: `spec-home-screen`
**Created**: 2026-11-06
**Status**: Draft
**Input**: The "Glassine OS Shell" design canvas, Home screen page (boards `home.*`, `shell.home`,
`shell.home.empty`) and its "Home · fluid grid" page (boards `home2.page`, `home2.arrange`, `home2.add`), the
shell spec's "Home screen" section, and GlassineOS/ui spec 004 (fluid layout and arranging). User decisions
2026-11-06: widget scripts are Lua 5.4; a widget's manifest is a data file beside its script, never code.
User decisions 2026-12-04: Home's pages are the shared fluid layout, arranged with the same gestures as the
planner's templates; targets are 48 px; Arrange applies on Done and can be cancelled; every page is exactly
one screen wide.

## Context

The old launcher was a panel of the shell. Home replaces it as an app of its own: pages of widgets laid out
like a planner template (rows and columns that share the screen), where apps are one kind of widget and
anyone can write more. A widget only describes what to show; Home
draws it in the current voice and decides when it runs, so a widget can't animate, flash the panel or keep the
CPU awake. Which app is the home app, and how it is shown and hidden, belongs to the session (`GlassineOS/shell` spec 001,
FR-030, FR-031, FR-040). Home is one app that fills that role; any other app may.

## User scenarios

### Scenario 1 – Open an app (Priority: P1)

**Given** Home with Favourite apps on page 1,
**When** I tap KOReader,
**Then** it opens on a new screen (or fills the empty screen Home sits on) and Home hides.
**When** I hold it instead,
**Then** the app menu offers Open on a new screen, Open on this screen (not with four windows there), Add to
or remove from favourites, and Configure (Settings › Apps › the app: Settings opens on the page `app:` and the app's desktop id, FR-045 of the shell's spec).

### Scenario 2 – Turn pages (Priority: P1)

**Given** two pages,
**When** I tap › in the header (or the mark of page 2),
**Then** page 2 shows and its mark is the marked one between ‹ and › in the header. Every page is exactly one screen wide:
nothing scrolls, and a page looks the same whichever page I came from. An app widget with more apps than it
holds pages them in its own header.

### Scenario 3 – Arrange (Priority: P1)

**When** I tap Arrange,
**Then** the page keeps its size and place (nothing zooms), the header offers Cancel and Done, and the page is
arranged as a planner template is: a tap selects a widget (heavy edge, bars on its edges, a tag with its name
and weight); the tag moves it before or after its neighbour, gives it less or more weight and opens its
settings (only if it has any); dragging the widget onto another widget's edge moves it there, dragging its own
edge changes its weight; Add widget puts a new one next to the selected widget, Remove takes the selected one
out, Turned shows the page as it will look when the screen is turned; the page marks turn to another page, a
button at each side swaps the whole page with the one before or after it (I stay on the page I moved) and a
button after the marks adds a page.
**When** I tap Done,
**Then** the arrangement is applied and saved in one refresh. **When** I tap Cancel after a change,
**Then** I am asked once before the changes are dropped; with no change it closes at once. Nothing is saved
before Done.
**Given** an arrangement in which a widget can't get its smallest size,
**Then** the page says by how much and in which orientation, and Done is off until it fits.

### Scenario 4 – Add a widget (Priority: P2)

**When** I tap Add widget,
**Then** a sheet lists built-in widgets, widgets apps bring and my own, each with where it comes from, what
it shows, its smallest size and the width it prefers, and when it refreshes; Add puts it into the row or
column of the selected widget, after it (with nothing selected, at the end of the page), and selects it; a
widget with settings opens them right away.

### Scenario 5 – A widget with settings (Priority: P2)

**Given** an App category widget showing Games,
**When** I open its settings and tap Office,
**Then** the row is marked as the current choice and the widget behind the sheet shows Office apps at once;
a second App category widget keeps its own choice.

### Scenario 6 – Continue reading (Priority: P2)

**Given** I read a book in KOReader,
**When** Home appears,
**Then** the Continue reading widget shows the book's cover, title, author, progress and a Continue button that
opens the book in KOReader.

### Scenario 7 – Images arrive late (Priority: P3)

**Given** a widget with a cover image not yet prepared,
**When** Home appears,
**Then** the card shows a dashed frame with the image's alt text in the image's place, and the image fills in
later with one partial refresh of that rectangle only; nothing else moves.

## Requirements

**Pages and layout**
- **FR-001**: Home is pages of widgets. A page is one tree of rows and columns whose leaves are widgets, laid
  out by the shared fluid layout (`GlassineOS/ui` spec 004, FR-001 to FR-006): each widget gets at least its
  smallest size, then grows towards the size it prefers by weight, then what is left goes to the widgets that
  take it. A page is one screen wide and as high as the screen allows below the header and above the bottom margin; the
  area is the same in browse and in Arrange, and the layout of a page depends on nothing but its tree, the sizes
  its widgets declare and that area (not on which page is shown, nor how it was reached).
- **FR-002**: A row or column of a page may be the other kind when the screen is turned, so one tree serves
  portrait and landscape. Home follows the window's shape.
- **FR-003**: A widget declares the least size it is given and the size its content prefers (width and height
  each), and has a weight (1 when not set; 1 to 9) and whether it takes leftover space. Widgets without a
  declaration have Home's defaults: Continue reading, the app widgets and script widgets of each size have
  their own (`docs/widgets.md`). A page holds at most 32 widgets and a row or column at most 8 children; a new
  widget goes where Arrange puts it (FR-030) or, from the gallery with no selection, at the end of the last
  page, or a new page when that page is full; adding never shrinks others below their least.
- **FR-004**: The header carries the date and status, the page marks, and Arrange. The page marks are ‹ and › to
  turn to the page before and after and one mark per page, the marked one is the page shown; they show only when
  there are two pages or more, and with one page the header has no marks. The page is directly under the header and
  runs to the bottom margin; there is no foot, no reserved band and no help text, in browse or in Arrange. In Arrange
  the header carries Cancel and Done, Add widget, Remove and Turned as icon buttons, and the page controls (the
  swap buttons, the marks, a new page; the marks collapse to ‹ 2/3 › when the width is short); a notice ("doesn't
  fit", an empty page) shows as a small chip over the page's top edge. The page's area is the same in browse and
  in Arrange. When a page's widgets
  can't all get their smallest size in browse (a smaller window, a larger text size, a widget with a larger
  least than the one added), Home shows the page with every widget at its least, clipped to the page, and says
  so with the message Arrange uses, naming how much is missing.

**App widgets (Home's own widget modules, FR-060)**
- **FR-010**: Favourite apps (in the user's order), All apps (A–Z), App category (one category chosen in its
  settings; may be added any number of times). Every widget can be removed, All apps included. Each shows as many
  apps as its card holds (as many to a row as its width allows) and pages the rest with its own pager.
- **FR-011**: Tap an app: open it on a new screen, or fill the empty screen Home sits on
  (`GlassineOS/shell` spec 001 FR-040).
  Hold: the app menu of Scenario 1.
- **FR-012**: When an app exists twice (a Flatpak and a package), both appear with their origin; Home opens
  the one opened last.

**Widgets**
- **FR-020**: A widget is a folder holding a manifest (data) and a render script; optionally a settings script.
  Home never runs code to list, describe or add a widget.
- **FR-021**: The manifest declares name, icon, its sizes (the least it is given and the size it prefers, in
  design px, and its weight), the files it reads (fixed
  paths, or paths inside a named place, FR-028), when it
  refreshes (when a listed file changes and/or an interval of at
  least 15 minutes) and its settings with their defaults.
- **FR-022**: The render script returns a description built from seven primitives only: title (one line, at most
  one), text (one line, optionally soft), progress (0–1 with its number), list (up to 4 rows, more are cut),
  button (at most 2; it can only open an app, a file in an app, or a Settings page), meta (the bottom line), image
  slot (at most 2). Never pixels, colours, fonts or layout.
  A button whose app isn't installed shows greyed with "Not installed" beside it and does nothing; it works
  again as soon as the app is installed.
- **FR-023**: Home runs a widget when a listed file changes, on its interval, and once when Home appears. It
  compares the output and redraws only cards whose output changed, together, as one partial refresh.
- **FR-024**: A run gets 200 ms and 4 MB. It can read only the files its manifest lists (and a KOReader book's
  metadata beside a listed book). Widgets have no network access at all. Data files are read as data: a data
  file can't run code or reach anything. Over the limits or on an error, Home keeps the last good output and the
  meta line says so; three failures in a row pause the widget until the gallery is opened.
- **FR-025**: Widgets come from three places: built into Home, brought by apps (system-wide), and the user's own
  (per user, one folder each). Home picks up a new folder without a restart.
- **FR-026**: Settings: a widget with settings has a settings script with the same primitives, limits and
  lifecycle. Both scripts get the widget's settings; settings start from the manifest's defaults and are kept
  per widget instance. In the settings script, list rows and buttons may set settings and mark the current
  choice; after every change both scripts run again, so the widget behind the sheet updates at once. Built-in
  widgets use the same mechanism.
- **FR-027**: Image slots: a widget declares source, width, height (fixed, clamped to the card), side (left, right
  or none = full width), fit (cover or contain) and alt text. Home lays the card out at once, then outside the
  run's budget loads the source, scales it to exactly the slot, turns it grey and dithers it with the E-ink
  dithering setting, in the background, starting right after the run even while Home is hidden. A slot not yet
  ready shows a dashed frame with its alt text. Results are cached by source, its date or ETag, slot size and
  dithering. Sources are local only: a listed file, an ebook's cover, an app's icon. Over 20 MB or
  broken: the frame and alt text stay.
  An ebook's cover comes from the system's shared thumbnail cache. When it isn't there (or is out of date
  for the book), and the book is inside the widget's reads, Home has it made by the thumbnailer the system
  has installed for the book's file type, in the background and outside the run's budget; Home itself knows
  no ebook format. The thumbnailer runs with no network, with none of the user's files readable but that
  book, with writing allowed only to one private scratch folder, and with a time limit and limits on its
  memory and output size; Home checks what it made before it enters the cache. No thumbnailer for the type,
  a system that can't confine one, or a failed, over-time or invalid run: the frame and alt text stay. The
  cover is stored where the shared thumbnail convention puts it, so other programs find it too; a book whose
  thumbnailer failed is recorded there in the convention's failed-thumbnail place, so it isn't tried again on
  every appearance until the book changes. Nothing is recorded when there is no thumbnailer or no
  confinement, so installing one later helps at once.
- **FR-028**: Places: a read may start with a named place instead of a fixed folder. The one place so far is
  the user's books folder (`{books}`), a user setting that defaults to `~/Books`; a widget may read all of it
  (KOReader's book metadata lives beside the books). Home resolves the place from the setting before it checks
  the reads, and the same rules apply inside it (no links followed, nothing outside it). An unknown place name
  makes the manifest invalid. When the place is unset, missing, a link, or points into the system's own areas,
  reads inside it fail; Home never falls back to a wider folder. The built-in Continue reading widget reads
  `{books}/`.

**Arranging**
- **FR-030**: Arrange is the shared arranging of `GlassineOS/ui` spec 004 (FR-010 to FR-020, FR-030 to FR-034) on the
  page shown, in Home's words (Add widget, Remove, Turned, Upright; Cancel and Done in the header) and with
  48 px targets throughout. Beyond what the shared arranging does, Home's own: the page marks turn to another
  page, keeping the selection of no page; a button on each side of the marks swaps the whole page shown with
  the one before or after it, and the page shown is the moved one; a button after the marks adds an empty page
  after the page shown (an empty page asks to add a widget, as the shared empty page does).
- **FR-031**: Arrange works on a copy of the whole layout (every page, each widget's settings). The saved layout
  is changed only by Done, in one write and one refresh; Done applies the pages as arranged and closes pages
  left empty. Done is off while any page's widgets can't all get their smallest size, upright or turned (the
  message says which page, in which orientation and by how much). Cancel closes at once when nothing changed
  since Arrange opened, else asks once (Discard changes, Keep editing); a second Cancel while asked closes. A
  change to a widget's settings made in Arrange is part of the copy and dropped by Cancel. Escape is Cancel.
  While Arrange is open, an outside change of the layout file's favourites applies (they are not part of
  Arrange); an outside change of its widgets or pages waits until Arrange closes (on Done the arrangement wins,
  FR-043; on Cancel the outside one is taken). Hiding Home leaves Arrange open; Home exiting drops it.
- **FR-032**: Add widget as in Scenario 4; the Add button is icon-only and becomes a check once the widget is on
  Home (except App category, which can be added again). The widget added is part of the copy (FR-031).
- **FR-033**: The gap between two neighbouring widgets is the handle that resizes them, with nothing selected
  (`GlassineOS/ui` spec 004 FR-011/FR-012); there are no weight or move buttons, and the tag has the settings
  control only for a widget that has settings. A drag follows the finger without moving the layout under it: the
  divider (or, for a widget, a marker where it would land) shows, the page settles once, when the finger lifts
  (spec 004 FR-017). A hold during a drag is not a hold.

**General**
- **FR-040**: The layout, each widget's settings and favourites persist across restarts.
- **FR-041**: Touch targets ≥ 48 px (the shared chrome's tag, bar and sheet buttons too); Tab/Enter/Space/Escape as in `GlassineOS/shell` spec 001 FR-050; no animation; nothing redraws
  more than once a second; every voice; portrait and landscape.
- **FR-042**: A built-in Continue reading widget for KOReader ships with Home (Scenario 6).
- **FR-043**: The layout file (`~/.config/glassine/home.conf`, FR-040) is Home's, and Settings may edit one key
  of it, `favourites`, keeping every other line as it is. It holds each page's tree (rows, columns, the widgets
  in them), each widget's weight, whether it takes leftover space, its settings, and a `version`; a layout file of
  an older version is read and rewritten in the current one, and its pages come out as pages Home can lay out
  (`docs/home-conf.md`). Every writer writes a temporary file in the same
  folder, syncs it and renames it over the file, holding an exclusive `flock` on
  `~/.config/glassine/home.conf.lock` while it does; Home takes the same lock when it writes and waits for it.
  A file with a newer `version` than the writer knows is not written. Nothing writes the file while Arrange is
  open except an outside writer's own change of favourites being merged. Home watches the file and reloads on an
  outside change, keeping the page and Arrange: a removed widget disappears, a changed favourites list redraws
  the Favourite apps card (and the cards its new height moves). A file from outside that Home can't read leaves Home as it was and is not
  overwritten; Home logs it.
- **FR-044**: Home is drawn in the voice's colours for the display it is on: greys on e-ink, the voice's paper, ink
  and accent on a colour screen (`GlassineOS/ui` spec 006). The accent marks the current page, how far a
  progress bar is and the one filled button.
- **FR-045**: Home's text is in the voice's font, or in Autograph, the person's own handwriting, when they chose it
  in Settings and it is installed. A change shows on the running Home without a restart.
- **FR-046**: The voice's ornaments have a place on Home: a small sticker after the date, where it fits (none in
  Arrange), and a faint watermark in the corner of the page's largest widget, behind what the widget shows. Each page
  has its own. A sticker never lies on text or a control; a voice without ornaments shows none.

**Widget modules**
- **FR-060**: A widget can also be a *module*: compiled code installed with the system, for widgets that need more
  than the seven primitives (their own drawing, a tap that changes their own data). Favourite apps, All apps and
  App category are modules; Home has no other way of drawing them. Script widgets (FR-020 to FR-028) draw their
  description in whatever size the layout gives them.
- **FR-061**: A module is installed in the system's module location only: never per user, never from an app's own
  folder, never from a layout file. Home loads a module only if the system's administrator account owns it (never an ordinary
  user) and nobody else can write to it or to the folders it sits in; anything else is refused and named in the
  gallery like a broken script widget.
- **FR-062**: A module has a data manifest beside it, like a script widget's: name, icon, its sizes and weight, the
  files it reads and when it refreshes, its settings with their defaults (FR-021, FR-026), and optionally a
  settings script. Home reads only the manifest to list, describe or add a module; it runs no module code for
  that. A module states whether it can be added more than once. A module whose content decides its height
  (apps in a row) may also say, once it runs, the height its content prefers for a width (FR-066).
- **FR-063**: Home draws the card of a module (frame, name, icon, Arrange's controls); the module draws into the card's
  rectangle in the current voice, in Arrange dimmed and not tappable. It reports each area that answers a tap, hold
  or the keyboard; touch targets and focus follow FR-041 as for any other control.
- **FR-064**: A tap (or Enter) on such an area is handed to the module, which answers with an action: open an app,
  open a file in an app, open a Settings page, open the app menu (on a hold), "my content changed" or nothing.
  A module that keeps its own data can change it on a tap without Home knowing what it is.
- **FR-065**: A module says when its content changed. Home redraws only that card, in the same one partial refresh
  as any other change (FR-023), never more than once a second (FR-041). A module is woken when a file its manifest
  lists changes and on its interval, as a script widget is run (FR-023), and once when Home appears.
- **FR-066**: A module gets what it needs from Home, not by reaching into it: the installed apps, the favourites, its
  own settings and its own pager position (reset when its settings or its card's size change); and, for the
  layout, the width its card is likely to have, so it can say the height its content prefers. A module has no sandbox: it is
  trusted code of the system, which is why FR-061 is strict.
- **FR-067**: A module that can't start (its code refuses, or its version isn't one Home knows) leaves a card that
  says why, as a script widget's failure does (FR-024); Home and the other widgets go on.
- **FR-068**: The module interface is versioned; Home refuses a module of a newer major version than it knows and
  an older minor version keeps working.
- **FR-069**: Home ends within two seconds of SIGTERM or SIGINT, however idle it is and whether or not the
  signal was blocked when Home started, and the widget runtime (the zygote and its children) ends with it. Exit
  status 0.
- **FR-070**: Home speaks the device's language where a translation exists, else English: its own words, its own
  widgets' and the dates. App names come from the apps in that language. What an app's or a person's widget says is
  shown as it is.

## Contracts

| Contract | Owned / consumed | Version | Spec location |
|---|---|---|---|
| Widget format (folder layout, manifest keys incl. the size keys, the seven primitives, actions, the context a script gets, limits) | owned | 1 | this repository, `docs/widgets.md` (written with the implementation) |
| The home-app rule (show, hide, fill the empty screen) and launching apps | consumed | 1 | `GlassineOS/shell` spec 001 |
| The voices' drawing library | consumed | 1 | `GlassineOS/ui` |
| Fluid layout and arranging (`glassine-ui-flex.h`: the layout, the arranging, the chrome; glassine-ui 1.7 or later) | consumed | 2 (`GLASSINE_UI_FLEX_API`) | `GlassineOS/ui` spec 004 |
| KOReader history and book metadata (read only) | consumed | KOReader's current format | KOReader |
| The E-ink dithering setting | consumed | as Settings writes it | spec of Settings › E-ink |
| Places (the user's books folder; a user-level setting Settings can later own) | owned | 1 | this repository, `docs/widgets.md` |
| The layout file `home.conf` (keys, the `[[widget]]`, `[[page]]` and `[[node]]` tables, `version`; Settings edits only `favourites`, under the lock of FR-043) | owned | 2 | this repository, `docs/home-conf.md` |
| Widget module interface (what a module is given and may answer, the manifest keys it adds, the install location, the trust rule) | owned | 1 (minor 1: the size call) | this repository, `docs/modules.md` |

## Device scope and risk

Device-neutral (the layout follows the screen's logical size). No device risk.

## Acceptance

- Host: the layout of every page of the boards (`home2.page`, `home2.arrange`) is the same places and sizes as the
  design's own layout, in both orientations; a page that can't fit says by how much.
- Host: a layout file of the older version is read and rewritten once as pages that fit, in both orientations, and
  keeps every widget, its settings and the favourites.
- Host: sandbox tests: a widget can't read an unlisted file, follow a link out of its reads, run code from a
  data file, reach the network, exceed 200 ms or 4 MB; three failures pause it.
- Host: places: the default, a set folder, an unset or missing one, an unknown name, a place that is a link or
  points into system areas (refused); Continue reading with a library outside `~/Books`.
- Host: renders of every `home2.*` board state (page, arrange selected, weight, drag in progress, dropped, edge
  drag, widget settings, Add, doesn't fit, page swap) in three voices and both orientations.
- Host: in a headless sway, Home floating as the session shows it follows every size it is given (portrait and
  landscape, smaller and larger, and a size given while it is hidden, once shown): the buffer it commits is the
  window's size and its paper reaches the window's far corner.
- Host: Arrange by taps, keys and drag steps: select, before and after, weight, drag onto an edge, edge drag, page
  marks, page swap, new page, remove (All apps included), Add widget (built in, from an app, the user's own),
  widget settings; Done and Cancel (asked once; nothing in the file before Done, also with an outside write of
  favourites meanwhile), Done off while it doesn't fit; one commit per action, damage only where the screen
  changed.
- Host: the layout file shared: an outside change of favourites (with the lock held and without) reloads and
  redraws the Favourite apps card (and the cards its new height moves); Home's write waits for the lock and is tried again when it can't have it
  or fails; a broken or newer file, at start or from outside, is neither loaded nor overwritten (and never renamed).
- Host: book covers: a cover already in the shared cache is used without running anything; a miss runs the
  installed thumbnailer for the file's type and the cover appears in its slot after one partial refresh of that
  slot; the result sits in the shared cache with the convention's URI and modification-time keys, and a book
  changed since is made again; a failing thumbnailer is recorded as failed and not run again for that book
  until it changes; no thumbnailer (or none for the type) leaves the frame and records nothing; a thumbnailer
  that tries the network, reads another file, writes outside its scratch folder, runs too long or writes too
  much is stopped; a book outside the widget's reads gets no thumbnailer run. The thumbnailers shipped with
  Home are tested on generated books: a broken, hostile (compression bomb, paths out of the book, huge image)
  or coverless ebook gives no cover and no crash.
- Hardware (supervised): Home from the bar, open an app, Arrange, add a widget, Continue reading with a real book.

## Out of scope

- Network access of any kind for widgets: no HTTP fetch, no remote images (decided 2026-11-06).
- Android apps' own widgets.

## Success criteria

- **SC-001**: Home appears complete (no unfilled slot) in the common case, because image work starts while hidden.
- **SC-002**: A widget whose output didn't change causes no panel update.
- **SC-003**: Opening an app from Home is one tap; any app is at most two page turns away from page 1 in All apps.
