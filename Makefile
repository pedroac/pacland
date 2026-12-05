# The code shared by the pac tools (config_file, fontfind, ...)
# The code shared by the pac tools: the ./pacommon submodule, else a pacommon next to this tool.
PACOMMON ?= $(patsubst %/pac.mk,%,$(firstword $(wildcard pacommon/pac.mk ../pacommon/pac.mk)))
ifeq ($(wildcard $(PACOMMON)/pac.mk),)
$(error pacommon not found: run `git submodule update --init`, clone it next to this tool, or set PACOMMON=path/to/pacommon)
endif
include $(PACOMMON)/pac.mk

CC ?= gcc
PKG_CONFIG ?= pkg-config
WLROOTS ?= pacwl-0.21            # the one place that names the wlroots library and its version
# pacwl, a fork of wlroots, installs in /usr/local: pkg-config is told to look there too
# (after PKG_CONFIG_PATH), and a library outside the system folders is recorded in the program (RUNPATH), since
# the loader of some distributions (Arch) does not search /usr/local/lib.
WLROOTS_PREFIX ?= /usr/local
WLR_PKG_CONFIG = PKG_CONFIG_PATH="$$PKG_CONFIG_PATH:$(WLROOTS_PREFIX)/lib/pkgconfig" $(PKG_CONFIG)
WLROOTS_LIBDIR := $(shell $(WLR_PKG_CONFIG) --variable=libdir $(WLROOTS))
WLROOTS_RPATH = $(addprefix -Wl$(comma)-rpath$(comma),$(filter-out /usr/lib /usr/lib64,$(WLROOTS_LIBDIR)))
PKGS = $(WLROOTS) wayland-server xkbcommon libinput cairo freetype2
CFLAGS ?= -Os -fno-plt -fno-semantic-interposition -Wall -Wextra -Wshadow -Wvla -Wformat-security
# I18N=0 builds an English-only binary: no gettext calls and no catalogs.
I18N ?= 1
# SVG=0 compiles out SVG icons (drawn by the optional rsvg-convert tool, run beside the event loop)
SVG ?= 1
# XWAYLAND=0 compiles out X11 support (Xwayland is started when the first X11 program connects, see docs/decisions.md)
XWAYLAND ?= 1
LDFLAGS ?= -s -Wl,-O1
# Hardening: fortified libc calls, stack protector, PIE, full RELRO and immediate binding.
# Control-flow protection only exists on x86 compilers, so ask the compiler.
CET_CFLAGS := $(shell echo 'int main(void){return 0;}' | $(CC) -x c - -fcf-protection=full \
                -o /dev/null 2>/dev/null && echo -fcf-protection=full)
SYSCONFDIR ?= /etc
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
MANDIR ?= $(PREFIX)/share/man
LOCALEDIR ?= $(PREFIX)/share/locale
DOCDIR ?= $(PREFIX)/share/doc/pacland
SESSIONDIR ?= /usr/share/wayland-sessions
VERSION = 0.1.0

ALL_CFLAGS := $(CFLAGS) -ffunction-sections -fdata-sections -std=gnu11 -D_GNU_SOURCE \
              -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fstack-clash-protection $(CET_CFLAGS) -fPIE -DWLR_USE_UNSTABLE -DVERSION='"$(VERSION)"' \
              -DSYSCONFDIR='"$(SYSCONFDIR)"' -DLOCALEDIR='"$(LOCALEDIR)"' $(if $(filter 0,$(I18N)),-DNO_I18N) -MMD -MP -Ibuild -I$(PACOMMON)/src -Isrc $(shell $(WLR_PKG_CONFIG) --cflags $(PKGS))
ifeq ($(SVG),0)
ALL_CFLAGS += -DNO_SVG
endif
ifeq ($(XWAYLAND),0)
ALL_CFLAGS += -DNO_XWAYLAND
else
ifneq ($(shell $(WLR_PKG_CONFIG) --variable=have_xwayland $(WLROOTS)),true)
$(error $(WLROOTS) was built without Xwayland support: build with XWAYLAND=0)
endif
# only the headers of xcb are used (wlroots' Xwayland header includes them)
ALL_CFLAGS += $(shell $(PKG_CONFIG) --cflags xcb xcb-icccm xcb-ewmh)
endif
ALL_LDFLAGS := $(LDFLAGS) -Wl,--as-needed -Wl,--gc-sections -pie -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack $(WLROOTS_RPATH)
ALL_LIBS := $(LDLIBS) $(shell $(WLR_PKG_CONFIG) --libs $(PKGS)) -lm

WL_PROTOCOLS = $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
PROTOCOLS = $(PACOMMON)/protocol/wlr-layer-shell-unstable-v1.xml $(PACOMMON)/protocol/pac-drop-zones-v1.xml $(PACOMMON)/protocol/pac-window-workspaces-v1.xml $(PACOMMON)/protocol/wlr-foreign-toplevel-management-unstable-v1.xml $(WL_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml
PROTO_NAMES = $(basename $(notdir $(PROTOCOLS)))
PROTO_HEADERS = $(PROTO_NAMES:%=build/%-protocol.h)
PROTO_OBJS = $(PROTO_NAMES:%=build/%-protocol.o)

SRCS = $(wildcard src/*.c)
COMMON_SRCS = $(PACOMMON)/src/config_file.c $(PACOMMON)/src/language.c $(PACOMMON)/src/atomic_file.c $(PACOMMON)/src/palette.c $(PACOMMON)/src/utf8.c
COMMON_OBJS = $(COMMON_SRCS:$(PACOMMON)/src/%.c=build/pacommon_%.o)
OBJS = $(SRCS:src/%.c=build/%.o) $(PROTO_OBJS) $(COMMON_OBJS)
TARGET = pacland

# Translations (gettext): po/LANG.po, compiled to LOCALEDIR/LANG/LC_MESSAGES/pacland.mo.
# `make pot` rewrites po/pacland.pot from the sources and merges it into every po/*.po.
POS = $(if $(filter 0,$(I18N)),,$(wildcard po/*.po))
MOS = $(POS:po/%.po=build/locale/%/LC_MESSAGES/pacland.mo)

all: $(TARGET) $(MOS)

$(TARGET): $(OBJS)
	$(CC) $(ALL_LDFLAGS) $^ -o $@ $(ALL_LIBS)

build/pacommon_%.o: $(PACOMMON)/src/%.c | $(PROTO_HEADERS)
	$(CC) $(ALL_CFLAGS) -DPACOMMON_I18N='"i18n.h"' -c $< -o $@

build/%.o: src/%.c | $(PROTO_HEADERS)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

build/%-protocol.o: build/%-protocol.c
	$(CC) $(ALL_CFLAGS) -c $< -o $@

vpath %.xml $(PACOMMON)/protocol $(WL_PROTOCOLS)/stable/xdg-shell

build/%-protocol.h: %.xml | build
	wayland-scanner server-header $< $@

build/%-protocol.c: %.xml | build
	wayland-scanner private-code $< $@

build:
	mkdir -p build

# Unit tests of the parts that do not need Wayland.
build/test_config: tests/test_config.c src/config.c src/tablet.c $(PACOMMON)/src/config_file.c $(PACOMMON)/src/palette.c | build
	$(CC) $(CFLAGS) -std=gnu11 -D_GNU_SOURCE -DSYSCONFDIR='"/nonexistent"' -Isrc -I$(PACOMMON)/src $^ -o $@ -lxkbcommon -lm
build/test_layout: tests/test_layout.c src/layout.c | build
	$(CC) $(CFLAGS) -std=gnu11 -D_GNU_SOURCE -Isrc $^ -o $@ -lm

build/test_tree: tests/test_tree.c src/tree.c src/layout.c | build
	$(CC) $(CFLAGS) -std=gnu11 -D_GNU_SOURCE -Isrc $^ -o $@ -lm

build/test_magnify: tests/test_magnify.c src/magnify.c | build
	$(CC) $(CFLAGS) -std=gnu11 -D_GNU_SOURCE -Isrc $^ -o $@ -lm

build/test_barlogic: tests/test_barlogic.c src/barlogic.c $(PACOMMON)/src/utf8.c | build
	$(CC) $(CFLAGS) -std=gnu11 -D_GNU_SOURCE -Isrc -I$(PACOMMON)/src $^ -o $@ -lm

build/test_tablet: tests/test_tablet.c src/tablet.c | build
	$(CC) $(CFLAGS) -std=gnu11 -D_GNU_SOURCE -Isrc $^ -o $@ -lm

build/test_keyfilter: tests/test_keyfilter.c src/keyfilter.c | build
	$(CC) $(CFLAGS) -std=gnu11 -D_GNU_SOURCE -Isrc $^ -o $@ -lxkbcommon

test: build/test_config build/test_layout build/test_tree build/test_keyfilter build/test_magnify build/test_barlogic build/test_tablet
	build/test_config
	build/test_layout
	build/test_tree
	build/test_keyfilter
	build/test_magnify
	build/test_barlogic
	build/test_tablet

# Tests that run the compositor headless (tests/keyhelp.sh, tests/keyaction.sh, tests/tilekeys.sh, tests/magnify.sh, tests/bardrag.sh, tests/tablet.sh, tests/popup.sh, tests/env.sh, tests/xwayland.sh). Not part of `make test`: they need a
# build of the compositor with the test driver, and grim for the screenshots of the magnifier and the bars.
headless: build/pacland-test build/testclient build/tabletclient build/popupclient build/redbox $(if $(filter 0,$(XWAYLAND)),,build/xclient)
	tests/keyhelp.sh
	tests/keyaction.sh
	tests/tilekeys.sh
	tests/magnify.sh
	tests/bardrag.sh
	tests/tablet.sh
	tests/popup.sh
	tests/env.sh
ifneq ($(XWAYLAND),0)
	tests/xwayland.sh
endif

# A small client to try the compositor with (not installed).
TC_XML = $(WL_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml $(WL_PROTOCOLS)/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml \
         $(WL_PROTOCOLS)/staging/xdg-dialog/xdg-dialog-v1.xml $(WL_PROTOCOLS)/unstable/tablet/tablet-unstable-v2.xml \
         $(PACOMMON)/protocol/wlr-layer-shell-unstable-v1.xml $(PACOMMON)/protocol/pac-drop-zones-v1.xml $(PACOMMON)/protocol/wlr-foreign-toplevel-management-unstable-v1.xml $(PACOMMON)/protocol/pac-window-workspaces-v1.xml
TC_SRCS = $(addprefix build/,$(notdir $(TC_XML:%.xml=%-client-protocol.c)))

build/%-client-protocol.h: | build
	wayland-scanner client-header $(filter %/$*.xml,$(TC_XML)) $@
build/%-client-protocol.c: | build
	wayland-scanner private-code $(filter %/$*.xml,$(TC_XML)) $@

build/testclient: tests/testclient.c $(TC_SRCS) $(TC_SRCS:.c=.h)
	$(CC) $(CFLAGS) -std=gnu11 -D_GNU_SOURCE -Ibuild $< $(TC_SRCS) -o $@ $(shell $(PKG_CONFIG) --cflags --libs wayland-client)

# A tablet-v2 client for tests/tablet.sh: it reads the tablet events as Qt's Wayland plugin does.
build/tabletclient: tests/tabletclient.c $(TC_SRCS) $(TC_SRCS:.c=.h)
	$(CC) $(CFLAGS) -std=gnu11 -D_GNU_SOURCE -Ibuild $< $(TC_SRCS) -o $@ $(shell $(PKG_CONFIG) --cflags --libs wayland-client)

# A window with a menu-like popup for tests/popup.sh: it says whether the popup is dismissed.
build/popupclient: tests/popupclient.c $(TC_SRCS) $(TC_SRCS:.c=.h)
	$(CC) $(CFLAGS) -std=gnu11 -D_GNU_SOURCE -Ibuild $< $(TC_SRCS) -o $@ $(shell $(PKG_CONFIG) --cflags --libs wayland-client)

# An X11 client for tests/xwayland.sh (only when X11 support is built).
build/xclient: tests/xclient.c | build
	$(CC) $(CFLAGS) -std=gnu11 $< -o $@ $(shell $(PKG_CONFIG) --cflags --libs xcb)

build/redbox: tests/redbox.c | build
	$(CC) $(CFLAGS) -std=gnu11 $< -o $@

# The compositor with the test driver (tests/driver.c) built in; never installed.
build/pacland-test: $(wildcard src/*.c) $(COMMON_SRCS) tests/driver.c $(PROTO_HEADERS) $(PROTO_OBJS) | build
	$(CC) $(ALL_CFLAGS) $(ALL_LDFLAGS) -DPACLAND_TEST $(filter %.c,$^) $(PROTO_OBJS) -o $@ $(ALL_LIBS)

build/locale/%/LC_MESSAGES/pacland.mo: po/%.po
	@mkdir -p $(dir $@)
	msgfmt --check -o $@ $<

mo: $(MOS)

pot:
	xgettext --from-code=UTF-8 --language=C --keyword=_ --keyword=N_ --add-comments=TRANSLATORS: \
	    --package-name=pacland --package-version=$(VERSION) \
	    --copyright-holder='the pacland authors' -o po/pacland.pot src/*.c $(PACOMMON)/src/config_file.c
	for po in $(POS); do msgmerge --update --backup=none $$po po/pacland.pot; done

check-conf: $(TARGET)
	./$(TARGET) --check --config pacland.conf

clean:
	rm -rf build $(TARGET)

install: $(TARGET) $(MOS)
	install -Dm755 $(TARGET) $(DESTDIR)$(BINDIR)/$(TARGET)
	install -Dm644 pacland.conf $(DESTDIR)$(DOCDIR)/pacland.conf.example
	install -Dm644 pacland.1 $(DESTDIR)$(MANDIR)/man1/pacland.1
	install -Dm644 LICENSE $(DESTDIR)$(DOCDIR)/LICENSE
	$(call pac_install_keep,pacland.conf,$(DESTDIR)$(SYSCONFDIR)/pac/pacland.conf,644)
	$(call pac_install_keep,pacland.desktop,$(DESTDIR)$(SESSIONDIR)/pacland.desktop,644)
	install -Dm644 pacland-session.target $(DESTDIR)$(PREFIX)/lib/systemd/user/pacland-session.target
	$(pac_install_shared_conf)
	for mo in $(MOS); do \
	    lang=$${mo#build/locale/}; lang=$${lang%%/*}; \
	    install -Dm644 $$mo $(DESTDIR)$(LOCALEDIR)/$$lang/LC_MESSAGES/pacland.mo; \
	done

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET) $(DESTDIR)$(MANDIR)/man1/pacland.1
	rm -rf $(DESTDIR)$(DOCDIR)
	rm -f $(DESTDIR)$(PREFIX)/lib/systemd/user/pacland-session.target
	$(call pac_uninstall_keep,pacland.conf,$(DESTDIR)$(SYSCONFDIR)/pac/pacland.conf)
	-rmdir $(DESTDIR)$(SYSCONFDIR)/pac 2>/dev/null
	rm -f $(DESTDIR)$(LOCALEDIR)/*/LC_MESSAGES/pacland.mo
	$(call pac_uninstall_keep,pacland.desktop,$(DESTDIR)$(SESSIONDIR)/pacland.desktop)

-include $(wildcard build/*.d)


# The tests again under AddressSanitizer and UBSan.
sanitize:
	$(MAKE) clean
	$(MAKE) test CFLAGS="-g -fsanitize=address,undefined $(CFLAGS)" LDFLAGS="-fsanitize=address,undefined $(LDFLAGS)"

.PHONY: sanitize mo pot all clean install uninstall test check-conf headless
