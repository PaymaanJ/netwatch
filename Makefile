# netwatch - Author: Paymaan Jafari - MIT License
CC       ?= gcc
CFLAGS   ?= -O2
CFLAGS   += -std=gnu11 -Wall -Wextra -D_GNU_SOURCE
LDFLAGS  += -s
PREFIX   ?= /usr/local

GTK_CFLAGS := $(shell pkg-config --cflags gtk+-3.0 2>/dev/null)
GTK_LIBS   := $(shell pkg-config --libs gtk+-3.0 2>/dev/null)

.PHONY: all cli install uninstall clean

all: netwatch netwatch-gui

cli: netwatch

netwatch: src/cli.c src/core.c src/core.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ src/cli.c src/core.c

netwatch-gui: src/gui.c src/core.c src/core.h
	$(CC) $(CFLAGS) -Wno-deprecated-declarations $(GTK_CFLAGS) $(LDFLAGS) -o $@ src/gui.c src/core.c $(GTK_LIBS)

install: all
	install -Dm755 netwatch $(DESTDIR)$(PREFIX)/bin/netwatch
	install -Dm755 netwatch-gui $(DESTDIR)$(PREFIX)/bin/netwatch-gui
	install -Dm755 tools/netwatch-charts $(DESTDIR)$(PREFIX)/bin/netwatch-charts
	install -Dm644 packaging/netwatch.desktop $(DESTDIR)$(PREFIX)/share/applications/netwatch.desktop

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/netwatch $(DESTDIR)$(PREFIX)/bin/netwatch-gui $(DESTDIR)$(PREFIX)/bin/netwatch-charts
	rm -f $(DESTDIR)$(PREFIX)/share/applications/netwatch.desktop

clean:
	rm -f netwatch netwatch-gui
