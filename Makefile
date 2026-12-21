# yadw-userland: the yadwOS desktop (yadwde), its apps and its look
CC      ?= cc
PREFIX  ?= /usr/local
SHARE    = $(PREFIX)/share/yadwde
PKGS     = x11 xcomposite xdamage xfixes xrender xext xcursor cairo cairo-xlib pangocairo librsvg-2.0
CFLAGS  += -O2 -Wall -Wextra `pkg-config --cflags $(PKGS)` -DSHARE=\"$(SHARE)\"
LIBS     = `pkg-config --libs $(PKGS)` -lm

all: de/yadwde apps/yadw-about

de/yadwde: de/yadwde.c
	$(CC) $(CFLAGS) -o $@ de/yadwde.c $(LIBS)

apps/yadw-about: apps/yadw-about.c
	$(CC) $(CFLAGS) -o $@ apps/yadw-about.c $(LIBS)

install: all
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(SHARE)/icons
	install -m 755 de/yadwde apps/yadw-about $(DESTDIR)$(PREFIX)/bin/
	install -m 644 icons/*.svg $(DESTDIR)$(SHARE)/icons/
	install -m 644 share/dock.example share/xinitrc share/gtk-settings.ini $(DESTDIR)$(SHARE)/

clean:
	rm -f de/yadwde apps/yadw-about

.PHONY: all install clean
