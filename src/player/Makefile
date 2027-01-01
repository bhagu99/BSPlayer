# BSPlayer - the music player (binary: tinymusic; the whole OS is also called BSPlayer).
#
# Native (desktop test):   make
# Buildroot passes CC, CFLAGS, LDFLAGS and PKG_CONFIG on the command line,
# so project flags live in TM_* variables that command-line values cannot
# override.

VERSION    ?= dev
CC         ?= cc
PKG_CONFIG ?= pkg-config
CFLAGS     ?= -O2 -g
LDFLAGS    ?=

PKGS := alsa libavformat libavcodec libavutil libswresample libswscale freetype2

# Bluetooth control (bt.c) needs libdbus; without it the player builds with
# Bluetooth stubbed out.
HAVE_DBUS := $(shell $(PKG_CONFIG) --exists dbus-1 && echo 1)
ifeq ($(HAVE_DBUS),1)
PKGS += dbus-1
TM_DEFS := -DTM_BLUETOOTH
endif

TM_CFLAGS  := -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
              -D_GNU_SOURCE -DTM_VERSION='"$(VERSION)"' $(TM_DEFS) \
              $(shell $(PKG_CONFIG) --cflags $(PKGS))
TM_LDLIBS  := $(shell $(PKG_CONFIG) --libs $(PKGS)) -lpthread -lm

SRCS := main.c ui.c theme.c aa.c audio.c eq.c loud.c bt.c bt_phone.c media.c library.c gfx.c font.c input.c settings.c util.c video.c phdec.c videopos.c net.c yt.c osk.c \
        games.c gbapu.c taxi.c touchdrv.c dc.c phone.c camera.c photos.c map.c route.c storage.c standby.c yuvpx.c
OBJS := $(SRCS:.c=.o)

all: tinymusic

tinymusic: $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(TM_LDLIBS)

%.o: %.c *.h
	$(CC) $(CFLAGS) $(TM_CFLAGS) -c -o $@ $<

install: tinymusic
	install -D -m 0755 tinymusic $(DESTDIR)/usr/bin/tinymusic

clean:
	rm -f $(OBJS) tinymusic

.PHONY: all install clean
