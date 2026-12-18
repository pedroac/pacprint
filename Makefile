# The code shared by the pac tools: the ./pacommon submodule, else a pacommon next to this tool.
PACOMMON ?= $(patsubst %/pac.mk,%,$(firstword $(wildcard pacommon/pac.mk ../pacommon/pac.mk)))
ifeq ($(wildcard $(PACOMMON)/pac.mk),)
$(error pacommon not found: run `git submodule update --init`, clone it next to this tool, or set PACOMMON=path/to/pacommon)
endif
include $(PACOMMON)/pac.mk

CC ?= gcc
# I18N=0 builds an English-only binary: no gettext, HarfBuzz, FriBidi, per-language fonts or catalogs.
I18N ?= 1

PKGS = wayland-client cairo freetype2 xkbcommon libjpeg libwebp $(PAC_SPEECH_PKGS)
ifeq ($(I18N),1)
PKGS += harfbuzz fribidi
else
I18N_CFLAGS = -DNO_I18N   # pacommon's files do not all include config.h
endif
LDFLAGS ?= -s
CFLAGS ?= -Os -fno-plt -Wall -Wextra -Wshadow -Wvla -Wformat-security
CET_CFLAGS := $(shell echo 'int main(void){return 0;}' | $(CC) -x c - -fcf-protection=full \
                -o /dev/null 2>/dev/null && echo -fcf-protection=full)
ALL_CFLAGS := $(CFLAGS) -DSYSCONFDIR='"$(SYSCONFDIR)"' -ffunction-sections -fdata-sections -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 -fstack-protector-strong \
              -fstack-clash-protection $(CET_CFLAGS) -fPIE -MMD -MP -Ibuild -I$(PACOMMON)/src $(I18N_CFLAGS) $(PAC_SPEECH_CFLAGS) \
              $(shell pkg-config --cflags $(PKGS))
ALL_LDFLAGS := $(LDFLAGS) -Wl,--as-needed -Wl,--gc-sections -pie -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack
ALL_LIBS := $(LDLIBS) -pthread $(shell pkg-config --libs $(PKGS)) -lm

WL_PROTOCOLS = $(shell pkg-config --variable=pkgdatadir wayland-protocols)
PROTOCOLS = $(PACOMMON)/protocol/wlr-layer-shell-unstable-v1.xml \
            $(PACOMMON)/protocol/wlr-foreign-toplevel-management-unstable-v1.xml \
            $(PACOMMON)/protocol/pac-window-workspaces-v1.xml \
            $(WL_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml \
            $(WL_PROTOCOLS)/staging/cursor-shape/cursor-shape-v1.xml \
            $(WL_PROTOCOLS)/unstable/tablet/tablet-unstable-v2.xml \
            $(WL_PROTOCOLS)/unstable/xdg-output/xdg-output-unstable-v1.xml

PROTO_NAMES = $(basename $(notdir $(PROTOCOLS)))
PROTO_HEADERS = $(PROTO_NAMES:%=build/%-client-protocol.h)
PROTO_OBJS = $(PROTO_NAMES:%=build/%-client-protocol.o)

SRCS = $(wildcard src/*.c)
COMMON_SRCS = $(PACOMMON)/src/config_file.c $(PACOMMON)/src/fontfind.c $(PACOMMON)/src/language.c \
              $(PACOMMON)/src/setting.c $(PACOMMON)/src/utf8.c $(PACOMMON)/src/field.c \
              $(PACOMMON)/src/textlayout.c $(PACOMMON)/src/textdraw.c $(PACOMMON)/src/palette.c $(PACOMMON)/src/speech.c \
              $(PACOMMON)/src/length.c $(PACOMMON)/src/paths.c \
              $(PACOMMON)/src/fileuri.c $(PACOMMON)/src/gui_kit.c $(PACOMMON)/src/gui_win.c $(PACOMMON)/src/gui_icons.c $(PACOMMON)/src/gui_img.c \
              $(PACOMMON)/src/cmdjob.c
COMMON_OBJS = $(COMMON_SRCS:$(PACOMMON)/src/%.c=build/pacommon_%.o)
OBJS = $(SRCS:src/%.c=build/%.o) $(PROTO_OBJS) $(COMMON_OBJS)

PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
DOCDIR ?= $(PREFIX)/share/doc/pacprint
LOCALEDIR ?= $(PREFIX)/share/locale
export LOCALEDIR

# Translations (gettext): po/LANG.po, compiled to LOCALEDIR/LANG/LC_MESSAGES/pacprint.mo.
# `make pot` rewrites po/pacprint.pot from the sources and merges it into every po/*.po.
POS = $(if $(filter 0,$(I18N)),,$(wildcard po/*.po))
MOS = $(POS:po/%.po=build/locale/%/LC_MESSAGES/pacprint.mo)

all: pacprint $(MOS)

pacprint: $(OBJS)
	$(CC) $(ALL_LDFLAGS) $^ -o $@ $(ALL_LIBS)

# The web page to PDF helper is separate: it needs WPE WebKit with the print-to-PDF addition of pacwebkit (patch 0007). pacprint runs it by name.
pacprint-html2pdf: tools/pacprint-html2pdf.c
	$(CC) $(filter-out -MMD -MP,$(ALL_CFLAGS)) $(shell pkg-config --cflags wpe-webkit-2.0 wpe-platform-headless-2.0) $< -o $@ $(ALL_LDFLAGS) $(shell pkg-config --libs wpe-webkit-2.0 wpe-platform-headless-2.0)

build/pacommon_%.o: $(PACOMMON)/src/%.c | $(PROTO_HEADERS) build/config.h
	$(CC) $(ALL_CFLAGS) -Isrc -DPACOMMON_I18N='"i18n.h"' -c $< -o $@

build/%.o: src/%.c | $(PROTO_HEADERS) build/config.h
	$(CC) $(ALL_CFLAGS) -c $< -o $@

build/%.o: build/%.c | $(PROTO_HEADERS)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

# Rewritten only when its content changes, so a new LOCALEDIR or I18N rebuilds what uses it.
build/config.h: FORCE | build
	@case "$$LOCALEDIR" in *[[:cntrl:]]*) echo "LOCALEDIR must not contain control characters" >&2; exit 1;; esac; \
	{ printf '#define LOCALEDIR "%s"\n' "$$(printf '%s' "$$LOCALEDIR" | sed 's/[\\"]/\\&/g')"; \
	   [ '$(I18N)' = 1 ] || echo '#define NO_I18N 1'; } > $@.tmp
	@cmp -s $@.tmp $@ && rm $@.tmp || mv $@.tmp $@

vpath %.xml $(sort $(dir $(PROTOCOLS)))

build/%-client-protocol.h: %.xml | build
	wayland-scanner client-header $< $@

build/%-client-protocol.c: %.xml | build
	wayland-scanner private-code $< $@

build:
	mkdir -p build

# Unit tests for what needs no Wayland connection: the settings and the command line, reading what the CUPS programs say, the arguments of lp, and printing with stand-ins for lp, lpstat and lpoptions.
# The programs are given less time than in pacprint, so that one that hangs is tested.
TEST_SRCS = tests/test.c src/print.c src/options.c $(PACOMMON)/src/cmdjob.c $(PACOMMON)/src/config_file.c \
            $(PACOMMON)/src/setting.c $(PACOMMON)/src/length.c $(PACOMMON)/src/paths.c

build/test: $(TEST_SRCS) $(wildcard src/*.h) | build/config.h
	$(CC) $(ALL_CFLAGS) -DPROGRAM_WAIT_MS=1000 -Isrc $(TEST_SRCS) -o $@ $(ALL_LDFLAGS) $(ALL_LIBS)

test: build/test
	build/test

build/locale/%/LC_MESSAGES/pacprint.mo: po/%.po
	@mkdir -p $(dir $@)
	msgfmt --check -o $@ $<

mo: $(MOS)

pot:
	mkdir -p po
	xgettext --from-code=UTF-8 --language=C --keyword=_ --keyword=N_ --add-comments=TRANSLATORS: \
	    --package-name=pacprint --copyright-holder='the pacprint authors' -o po/pacprint.pot \
	    src/*.c $(PACOMMON)/src/config_file.c $(PACOMMON)/src/speech.c $(PACOMMON)/src/icon_theme.c
	for po in $(POS); do msgmerge --update --backup=none $$po po/pacprint.pot; done

clean:
	rm -rf build pacprint pacprint-html2pdf

install: all
	install -Dm755 pacprint $(DESTDIR)$(BINDIR)/pacprint
	$(call pac_install_keep,pacprint.conf,$(DESTDIR)$(SYSCONFDIR)/pac/pacprint.conf,644)
	if [ -x pacprint-html2pdf ]; then install -Dm755 pacprint-html2pdf $(DESTDIR)$(BINDIR)/pacprint-html2pdf; fi
	install -Dm644 pacprint.conf $(DESTDIR)$(DOCDIR)/pacprint.conf.example
	install -Dm644 desktop/pacprint.desktop $(DESTDIR)$(PREFIX)/share/applications/pacprint.desktop
	$(pac_install_shared_conf)
	for mo in $(MOS); do \
	    lang=$${mo#build/locale/}; lang=$${lang%%/*}; \
	    install -Dm644 $$mo $(DESTDIR)$(LOCALEDIR)/$$lang/LC_MESSAGES/pacprint.mo; \
	done

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/pacprint $(DESTDIR)$(BINDIR)/pacprint-html2pdf
	$(call pac_uninstall_keep,pacprint.conf,$(DESTDIR)$(SYSCONFDIR)/pac/pacprint.conf)
	rm -rf $(DESTDIR)$(DOCDIR)
	rm -f $(DESTDIR)$(PREFIX)/share/applications/pacprint.desktop
	$(RM) $(DESTDIR)$(LOCALEDIR)/*/LC_MESSAGES/pacprint.mo

-include $(wildcard build/*.d)

# The tests again under AddressSanitizer and UBSan.
sanitize:
	$(MAKE) clean
	$(MAKE) test CFLAGS="-g -fsanitize=address,undefined $(CFLAGS)" LDFLAGS="-fsanitize=address,undefined $(LDFLAGS)"

.PHONY: mo pot sanitize all clean install uninstall test FORCE
