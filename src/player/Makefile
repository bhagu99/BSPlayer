# BSPlayer - the TinyMusicOS music player (binary: tinymusic).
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

TM_CFLAGS  := -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
              -D_GNU_SOURCE -DTM_VERSION='"$(VERSION)"' \
              $(shell $(PKG_CONFIG) --cflags $(PKGS))
TM_LDLIBS  := $(shell $(PKG_CONFIG) --libs $(PKGS)) -lpthread -lm

SRCS := main.c ui.c theme.c audio.c eq.c media.c library.c gfx.c font.c input.c settings.c util.c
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
