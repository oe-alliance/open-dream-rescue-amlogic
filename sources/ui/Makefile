#!/usr/bin/make -f
#
# Copyright (C) 2017 Dream Property GmbH, Germany
#                    https://dreambox.de/
#

prefix ?= /usr/local
exec_prefix ?= $(prefix)
bindir ?= $(exec_prefix)/bin
sysconfdir ?= $(prefix)/etc
localstatedir ?= $(prefix)/var
runstatedir ?= $(localstatedir)/run

PKG_CONFIG ?= pkg-config
STATIC ?= 1
ifeq ($(STATIC),1)
PKGCONFIG_LINK_MODE := --static
override LDFLAGS += -static
endif
PKGCONFIG_CFLAGS := $(shell $(PKG_CONFIG) --cflags libmnl liblzma)
PKGCONFIG_LIBS := $(shell $(PKG_CONFIG) $(PKGCONFIG_LINK_MODE) --libs libmnl liblzma)

override CFLAGS := $(CFLAGS) $(PKGCONFIG_CFLAGS) -Wall -Wextra -std=c99
override CPPFLAGS := $(CPPFLAGS) -DNDEBUG -MD
override LDLIBS := $(PKGCONFIG_LIBS)

INITSCRIPT := recovery-ui.init
TARGETS := recovery-ui
TEST_TARGETS := tests/test-info tests/test-message tests/test-display tests/test-unxz
TEST_CFLAGS ?= -O1 -g -Wall -Wextra -Werror -std=c99
SANITIZE_FLAGS ?=

default: $(INITSCRIPT) $(TARGETS)

recovery-ui: recovery-ui.o lcd.o unxz.o rescue-info.o ui-message.o

ODR_SOURCES := odr-ui.c odr-state.c odr-bootconfig.c odr-render.c odr-platform.c odr-remote.c rescue-info.c
ODR_HEADERS := odr-state.h odr-render.h odr-platform.h odr-remote.h rescue-info.h $(wildcard fonts/bootmenu-*.h)
ODR_CFLAGS ?= -Os -g -std=c99 -Wall -Wextra -Werror -ffunction-sections -fdata-sections

# The test UI has no libmnl/liblzma/font-runtime dependencies.
recovery-ui-odr: $(ODR_SOURCES) $(ODR_HEADERS)
	$(CC) $(ODR_CFLAGS) $(LDFLAGS) -Wl,--gc-sections $(ODR_SOURCES) -o $@

tests/test-odr: tests/test-odr.c odr-state.c odr-bootconfig.c odr-render.c odr-remote.c rescue-info.c $(ODR_HEADERS)
	$(CC) $(TEST_CFLAGS) $(SANITIZE_FLAGS) $(LDFLAGS) tests/test-odr.c odr-state.c odr-bootconfig.c odr-render.c odr-remote.c rescue-info.c -o $@

tests/test-info: tests/test-info.c rescue-info.c rescue-info.h
	$(CC) $(TEST_CFLAGS) $(SANITIZE_FLAGS) tests/test-info.c rescue-info.c -o $@

tests/test-message: tests/test-message.c ui-message.c ui-message.h
	$(CC) $(TEST_CFLAGS) $(SANITIZE_FLAGS) tests/test-message.c ui-message.c -o $@

tests/test-display: tests/test-display.c recovery-ui.c lcd.h rescue-info.c rescue-info.h ui-message.c ui-message.h
	$(CC) $(TEST_CFLAGS) $(SANITIZE_FLAGS) $(PKGCONFIG_CFLAGS) tests/test-display.c rescue-info.c ui-message.c -o $@ $(PKGCONFIG_LIBS)

tests/test-unxz: tests/test-unxz.c unxz.c unxz.h lcdlogo_400x240_rgb565_xz.h
	$(CC) $(TEST_CFLAGS) $(SANITIZE_FLAGS) $(PKGCONFIG_CFLAGS) tests/test-unxz.c unxz.c -o $@ $(PKGCONFIG_LIBS)

check: $(TEST_TARGETS)
	./tests/test-info
	./tests/test-message
	./tests/test-display
	./tests/test-unxz

recovery-ui.init: recovery-ui.init.in Makefile
	sed -e 's,@bindir@,$(bindir),g' \
	    -e 's,@sysconfdir@,$(sysconfdir),g' \
	    -e 's,@runstatedir@,$(runstatedir),g' \
	    < $< > $@

clean:
	$(RM) $(INITSCRIPT) $(TARGETS) $(TEST_TARGETS) recovery-ui-odr tests/test-odr *.[do]

install: $(INITSCRIPT) $(TARGETS)
	install -d $(DESTDIR)$(sysconfdir)/init.d
	install -m 755 $(INITSCRIPT) $(DESTDIR)$(sysconfdir)/init.d/recovery-ui
	install -d $(DESTDIR)$(bindir)
	install -m 755 $(TARGETS) $(DESTDIR)$(bindir)

-include $(wildcard *.d)

.PHONY: default check clean install
