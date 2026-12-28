# SPDX-License-Identifier: GPL-2.0-or-later
# glassine-home: the Home screen and its widget runtime.
# Needs a C11 compiler, Lua 5.4 (lua5.4-dev), pkg-config and the Linux UAPI headers for the
# runtime; cairo, pango, librsvg, glib, gdk-pixbuf and GlassineOS/ui for the drawing; and
# wayland-client, wayland-protocols and xkbcommon for the program itself.
#
# GlassineOS/ui: test/ui.sh finds a checkout ($GLASSINE_UI, ../ui, else a clone); it is
# built and installed into out/ui-stage. UI_SYSTEM=1 uses an installed glassine-ui instead.

CC ?= cc
PKG_CONFIG ?= pkg-config
LUA_PC ?= lua5.4
LUA_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(LUA_PC))
LUA_LIBS := $(shell $(PKG_CONFIG) --libs $(LUA_PC))
CFLAGS ?= -O2 -g
CFLAGS += -Iinclude -std=c11 -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter -Werror=implicit-function-declaration
LDLIBS += -lm -ldl
PREFIX ?= /usr
MODULE_ABI := 1.1
DESTDIR ?=

O := out
CORE := i18n value toml manifest desc broker sched conf catalog places term
CORE_OBJ := $(CORE:%=$(O)/%.o)
# the sandbox; tests link a build of the child with test-only payloads
SANDBOX := zygote seccomp run
SANDBOX_OBJ := $(SANDBOX:%=$(O)/%.o) $(O)/child.o
SANDBOX_TEST_OBJ := $(SANDBOX:%=$(O)/%.o) $(O)/child-hooks.o
TESTS := i18n apps value manifest desc sched conf catalog places sandbox module term winsize

# the screen: model, scene, images (drawn with GlassineOS/ui), and the frames wl.c commits
SCREEN := apps core scene arrange images frames modreg modhost
SCREEN_OBJ := $(SCREEN:%=$(O)/%.o)
# book covers from the system's thumbnailers (src/thumb.c): confinement in seccomp.o, PNG checks with cairo
SCREEN_OBJ += $(O)/thumb.o

ifeq ($(UI_SYSTEM),1)
UI_STAGE :=
UI_DEP :=
UI_ENV :=
UI_RPATH :=
else
UI_DIR = $(shell sh test/ui.sh)
UI_STAGE := $(CURDIR)/$(O)/ui-stage
UI_DEP := $(UI_STAGE)/lib/pkgconfig/glassine-ui.pc
UI_ENV := PKG_CONFIG_PATH=$(UI_STAGE)/lib/pkgconfig
UI_RPATH := -Wl,-rpath,$(UI_STAGE)/lib
endif
SCREEN_PKGS := glassine-ui pangocairo gdk-pixbuf-2.0 glib-2.0 gio-2.0
SCREEN_CFLAGS = $(shell $(UI_ENV) $(PKG_CONFIG) --cflags $(SCREEN_PKGS))
SCREEN_LIBS = $(shell $(UI_ENV) $(PKG_CONFIG) --libs $(SCREEN_PKGS)) -lpthread

WL_PROTO := $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols 2>/dev/null)
WL_PKGS := wayland-client xkbcommon
ifneq ($(WL_PROTO),)
HOME_BIN := $(O)/glassine-home
HOME_TEST_BIN := $(O)/glassine-home-test
endif

# Home's own widget modules (modules/): one source, built once per widget, with each manifest
MODS := favourites:0 all-apps:1 app-category:2
MOD_SO := $(foreach m,$(MODS),$(O)/modules/home/$(word 1,$(subst :, ,$(m)))/module.so)
MOD_CFLAGS := -fPIC -fvisibility=hidden -shared -Wl,-z,defs

define MODRULE
$(O)/modules/home/$(1)/module.so: modules/launchers.c src/i18n.c src/i18n.h modules/home/$(1)/widget.toml include/glassine-home/module.h $(UI_DEP) | $(O)
	mkdir -p $(O)/modules/home/$(1)
	cp modules/home/$(1)/* $(O)/modules/home/$(1)/
	$(CC) $(CFLAGS) $(MOD_CFLAGS) -DLAUNCH_MODE=$(2) $$(SCREEN_CFLAGS) -o $$@ modules/launchers.c src/i18n.c $$(SCREEN_LIBS) -lm $(UI_RPATH)
endef
$(foreach m,$(MODS),$(eval $(call MODRULE,$(word 1,$(subst :, ,$(m))),$(word 2,$(subst :, ,$(m))))))

# test modules (test/modules/fixture.c): a good one and the ways a module can be wrong
TESTMODS := counter:0 major2:1 nosym:2 nocall:3 initfail:4
TESTMOD_SO := $(foreach m,$(TESTMODS),$(O)/testmod/module/$(word 1,$(subst :, ,$(m)))/module.so)

define TESTMODRULE
$(O)/testmod/module/$(1)/module.so: test/modules/fixture.c include/glassine-home/module.h $(UI_DEP) | $(O)
	mkdir -p $(O)/testmod/module/$(1)
	printf 'name = "%s"\nicon = "widgets"\nsizes = ["wide"]\nrows = 1\nrefresh = { every = "15m" }\n' $(1) > $(O)/testmod/module/$(1)/widget.toml
	$(CC) $(CFLAGS) $(MOD_CFLAGS) -DFIX=$(2) $$(SCREEN_CFLAGS) -o $$@ test/modules/fixture.c $$(SCREEN_LIBS) -lm $(UI_RPATH)
endef
$(foreach m,$(TESTMODS),$(eval $(call TESTMODRULE,$(word 1,$(subst :, ,$(m))),$(word 2,$(subst :, ,$(m))))))

# the thumbnailers Home's covers need (thumbnailers/): an EPUB one (libzip, libjpeg) and a PDF one (a
# script around pdftoppm); installed apart from Home, as glassine-home-thumbnailers
ifeq ($(shell $(PKG_CONFIG) --exists libzip libjpeg && echo yes),yes)
EPUB_BIN := $(O)/glassine-epub-thumbnailer
endif
THUMB_PKGS := libzip libjpeg glib-2.0 cairo

all: $(O)/glassine-home-run $(HOME_BIN) $(MOD_SO) $(EPUB_BIN)

$(O)/glassine-epub-thumbnailer: thumbnailers/glassine-epub-thumbnailer.c | $(O)
	$(CC) $(CFLAGS) $(shell $(PKG_CONFIG) --cflags $(THUMB_PKGS)) -o $@ $< $(shell $(PKG_CONFIG) --libs $(THUMB_PKGS))

# test helpers: the books (generated), a thumbnailer that misbehaves on request
$(O)/mkbooks: test/mkbooks.c | $(O)
	$(CC) $(CFLAGS) $(shell $(PKG_CONFIG) --cflags $(THUMB_PKGS) cairo) -o $@ $< $(shell $(PKG_CONFIG) --libs $(THUMB_PKGS) cairo)
$(O)/fake-thumbnailer: test/fake-thumbnailer.c | $(O)
	$(CC) $(CFLAGS) $(shell $(PKG_CONFIG) --cflags cairo) -o $@ $< $(shell $(PKG_CONFIG) --libs cairo)
$(O)/test_thumb: test/test_thumb.c $(O)/thumb.o $(O)/seccomp.o test/t.h | $(O)
	$(CC) $(CFLAGS) $(shell $(PKG_CONFIG) --cflags glib-2.0 gio-2.0 cairo) -o $@ $< $(O)/thumb.o $(O)/seccomp.o \
	    $(shell $(PKG_CONFIG) --libs glib-2.0 gio-2.0 cairo) $(LDLIBS)
$(O)/test_covers: test/test_covers.c test/test_home.c $(SCREEN_OBJ) $(CORE_OBJ) $(SANDBOX_OBJ) test/t.h | $(O)
	$(CC) $(CFLAGS) $(LUA_CFLAGS) $(SCREEN_CFLAGS) -o $@ $< $(SCREEN_OBJ) $(CORE_OBJ) $(SANDBOX_OBJ) \
	    $(SCREEN_LIBS) $(LUA_LIBS) $(LDLIBS) $(UI_RPATH)
check-covers: $(O)/test_covers $(O)/mkbooks $(O)/glassine-epub-thumbnailer $(O)/fake-thumbnailer
	@FONTCONFIG_FILE=$$(sh test/fonts.sh) ./$(O)/test_covers
check-thumb: $(O)/test_thumb $(O)/fake-thumbnailer $(EPUB_BIN:%=$(O)/mkbooks)
	./$(O)/test_thumb

$(O)/%.o: src/%.c src/*.h | $(O)
	$(CC) $(CFLAGS) $(LUA_CFLAGS) -c -o $@ $<

$(SCREEN_OBJ): $(O)/%.o: src/%.c src/*.h $(UI_DEP) | $(O)
	$(CC) $(CFLAGS) $(LUA_CFLAGS) $(SCREEN_CFLAGS) -c -o $@ $<

$(O)/child-hooks.o: src/child.c src/*.h | $(O)
	$(CC) $(CFLAGS) $(LUA_CFLAGS) -DGH_TEST_HOOKS -c -o $@ $<

$(O)/glassine-home-run: src/cli/run.c $(CORE_OBJ) $(SANDBOX_OBJ) | $(O)
	$(CC) $(CFLAGS) -o $@ $< $(CORE_OBJ) $(SANDBOX_OBJ) $(LUA_LIBS) $(LDLIBS)

# GlassineOS/ui, staged
$(CURDIR)/$(O)/ui-stage/lib/pkgconfig/glassine-ui.pc:
	$(MAKE) -s -C "$(UI_DIR)" install O=$(CURDIR)/$(O)/ui-build PREFIX=$(CURDIR)/$(O)/ui-stage >/dev/null

# the program: xdg-shell, fractional-scale and viewporter from wayland-protocols
PROTOS := stable/xdg-shell/xdg-shell.xml staging/fractional-scale/fractional-scale-v1.xml stable/viewporter/viewporter.xml unstable/xdg-output/xdg-output-unstable-v1.xml
PROTO_NAMES := $(basename $(notdir $(PROTOS)))
PROTO_H := $(PROTO_NAMES:%=$(O)/proto/%-client-protocol.h)
PROTO_C := $(PROTO_NAMES:%=$(O)/proto/%-protocol.c)
$(PROTO_H) $(PROTO_C) &: | $(O)
	mkdir -p $(O)/proto
	for x in $(PROTOS); do n=$$(basename $$x .xml); \
	    wayland-scanner client-header $(WL_PROTO)/$$x $(O)/proto/$$n-client-protocol.h && \
	    wayland-scanner private-code $(WL_PROTO)/$$x $(O)/proto/$$n-protocol.c || exit 1; done

# ... and the ink protocol (protocols/, a copy of GlassineOS/protocols'): what a commit is
INK_H := $(O)/proto/glassine-ink-v1-client-protocol.h
INK_C := $(O)/proto/glassine-ink-v1-protocol.c
$(INK_H) $(INK_C) &: protocols/glassine-ink-v1.xml | $(O)
	mkdir -p $(O)/proto
	wayland-scanner client-header protocols/glassine-ink-v1.xml $(INK_H)
	wayland-scanner private-code protocols/glassine-ink-v1.xml $(INK_C)

$(O)/wl.o: src/wl.c src/*.h $(PROTO_H) $(INK_H) $(UI_DEP) | $(O)
	$(CC) $(CFLAGS) $(LUA_CFLAGS) $(SCREEN_CFLAGS) -I$(O)/proto $(shell $(PKG_CONFIG) --cflags $(WL_PKGS)) -c -o $@ $<

$(O)/glassine-home: src/cli/home.c $(O)/wl.o $(PROTO_C) $(INK_C) $(SCREEN_OBJ) $(CORE_OBJ) $(SANDBOX_OBJ) | $(O)
	$(CC) $(CFLAGS) $(SCREEN_CFLAGS) -I$(O)/proto -o $@ src/cli/home.c $(O)/wl.o $(PROTO_C) $(INK_C) $(SCREEN_OBJ) \
	    $(CORE_OBJ) $(SANDBOX_OBJ) $(SCREEN_LIBS) $(shell $(PKG_CONFIG) --libs $(WL_PKGS)) $(LUA_LIBS) $(LDLIBS) $(UI_RPATH)

# the same program for the sway scripts: it trusts modules of the user running it
$(O)/glassine-home-test: src/cli/home.c $(O)/wl.o $(PROTO_C) $(INK_C) $(SCREEN_OBJ) $(CORE_OBJ) $(SANDBOX_OBJ) | $(O)
	$(CC) $(CFLAGS) $(SCREEN_CFLAGS) -DGH_TEST_HOOKS -I$(O)/proto -o $@ src/cli/home.c $(O)/wl.o $(PROTO_C) $(INK_C) $(SCREEN_OBJ) \
	    $(CORE_OBJ) $(SANDBOX_OBJ) $(SCREEN_LIBS) $(shell $(PKG_CONFIG) --libs $(WL_PKGS)) $(LUA_LIBS) $(LDLIBS) $(UI_RPATH)

$(O)/test_home: test/test_home.c $(MOD_SO) $(SCREEN_OBJ) $(CORE_OBJ) $(SANDBOX_OBJ) test/t.h | $(O)
	$(CC) $(CFLAGS) $(LUA_CFLAGS) $(SCREEN_CFLAGS) -o $@ $< $(SCREEN_OBJ) $(CORE_OBJ) $(SANDBOX_OBJ) \
	    $(SCREEN_LIBS) $(LUA_LIBS) $(LDLIBS) $(UI_RPATH)

$(O)/test_module: test/test_module.c $(TESTMOD_SO) $(O)/modreg.o $(CORE_OBJ) $(SANDBOX_TEST_OBJ) test/t.h | $(O)
	$(CC) $(CFLAGS) $(LUA_CFLAGS) $(SCREEN_CFLAGS) -o $@ $< $(O)/modreg.o $(CORE_OBJ) $(SANDBOX_TEST_OBJ) $(LUA_LIBS) $(LDLIBS) $(UI_RPATH)

# (holds src/i18n.c itself)
$(O)/test_i18n: test/test_i18n.c src/i18n.c src/i18n.h test/t.h | $(O)
	$(CC) $(CFLAGS) -o $@ $<

$(O)/test_apps: test/test_apps.c $(O)/apps.o $(CORE_OBJ) $(SANDBOX_TEST_OBJ) test/t.h | $(O)
	$(CC) $(CFLAGS) $(LUA_CFLAGS) -o $@ $< $(O)/apps.o $(CORE_OBJ) $(SANDBOX_TEST_OBJ) $(LUA_LIBS) $(LDLIBS)

$(O)/test_%: test/test_%.c $(CORE_OBJ) $(SANDBOX_TEST_OBJ) test/t.h | $(O)
	$(CC) $(CFLAGS) $(LUA_CFLAGS) -o $@ $< $(CORE_OBJ) $(SANDBOX_TEST_OBJ) $(LUA_LIBS) $(LDLIBS)

$(O):
	mkdir -p $@

# test_home renders every Home board into out/renders (see test/test_home.c)
check: $(TESTS:%=$(O)/test_%) $(O)/test_home all $(HOME_TEST_BIN) check-thumb check-covers
	python3 tools/i18n check
	@set -e; for t in $(TESTS); do ./$(O)/test_$$t; done; sh test/reading.sh; sh test/resize.sh; sh test/scale.sh; sh test/seat-caps.sh; sh test/content.sh
	@FONTCONFIG_FILE=$$(sh test/fonts.sh) ./$(O)/test_home
	@# ... and in German: the same taps on the same things
	@mkdir -p $(O)/renders-en && mv $(O)/renders/* $(O)/renders-en/ && FONTCONFIG_FILE=$$(sh test/fonts.sh) LANG=de_DE.UTF-8 GLASSINE_LOCALEDIR=$(CURDIR)/$(O)/locale ./$(O)/test_home && \
	    mkdir -p $(O)/renders-de && mv $(O)/renders/* $(O)/renders-de/ && mv $(O)/renders-en/* $(O)/renders/

install: all
	python3 tools/i18n compile $(DESTDIR)$(PREFIX)/share/locale
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/share/glassine-home/widgets \
	    $(DESTDIR)$(PREFIX)/lib/glassine-home/modules
	install -m 755 $(O)/glassine-home-run $(DESTDIR)$(PREFIX)/bin/
	$(if $(HOME_BIN),install -m 755 $(HOME_BIN) $(DESTDIR)$(PREFIX)/bin/)
	cp -R widgets/. $(DESTDIR)$(PREFIX)/share/glassine-home/widgets/
	cp -R $(O)/modules/. $(DESTDIR)$(PREFIX)/lib/glassine-home/modules/
	install -d $(DESTDIR)$(PREFIX)/include/glassine-home $(DESTDIR)$(PREFIX)/lib/pkgconfig
	install -m 644 include/glassine-home/module.h $(DESTDIR)$(PREFIX)/include/glassine-home/
	sed -e 's|@PREFIX@|$(PREFIX)|' -e 's|@VERSION@|$(MODULE_ABI)|' include/glassine-home/glassine-home-module.pc.in \
	    > $(DESTDIR)$(PREFIX)/lib/pkgconfig/glassine-home-module.pc

# the thumbnailers and their .thumbnailer files, for the glassine-home-thumbnailers package
install-thumbnailers: all
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/share/thumbnailers
	install -m 755 thumbnailers/glassine-pdf-thumbnailer $(DESTDIR)$(PREFIX)/bin/
	install -m 644 thumbnailers/glassine-pdf.thumbnailer $(DESTDIR)$(PREFIX)/share/thumbnailers/
	$(if $(EPUB_BIN),install -m 755 $(EPUB_BIN) $(DESTDIR)$(PREFIX)/bin/)
	$(if $(EPUB_BIN),install -m 644 thumbnailers/glassine-epub.thumbnailer $(DESTDIR)$(PREFIX)/share/thumbnailers/)

clean:
	rm -rf $(O)

.PHONY: all check check-thumb check-covers install install-thumbnailers clean
