# yadw-userland: the yadwOS desktop (yadwde), its apps and its look
CC      ?= cc
PREFIX  ?= /usr/local
SHARE    = $(PREFIX)/share/yadwde
ICONS    = $(PREFIX)/share/icons/yadw
PKGS     = x11 xcomposite xdamage xfixes xrender xext xcursor cairo cairo-xlib pangocairo librsvg-2.0
TPKGS    = x11 xft xrender fontconfig
CFLAGS  += -O2 -Wall -Wextra -DSHARE=\"$(SHARE)\"
LIBS     = `pkg-config --libs $(PKGS)` -lm

all: de/yadwde apps/yadw-about apps/yadw-term apps/yadw-settings

de/yadwde: de/yadwde.c common/wallpaper.h
	$(CC) $(CFLAGS) `pkg-config --cflags $(PKGS)` -o $@ de/yadwde.c $(LIBS)

apps/yadw-about: apps/yadw-about.c
	$(CC) $(CFLAGS) `pkg-config --cflags $(PKGS)` -o $@ apps/yadw-about.c $(LIBS)

apps/yadw-settings: apps/yadw-settings.c common/wallpaper.h
	$(CC) $(CFLAGS) `pkg-config --cflags $(PKGS)` -o $@ apps/yadw-settings.c $(LIBS)

apps/yadw-term: apps/yadw-term.c
	$(CC) $(CFLAGS) -Wno-unused-parameter `pkg-config --cflags $(TPKGS)` -o $@ apps/yadw-term.c `pkg-config --libs $(TPKGS)` -lm

# the icon theme is drawn by icons/make-icons.py (needs python3); the generated icons are in git too
icons/yadw/index.theme: icons/make-icons.py
	python3 icons/make-icons.py

install: all
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(SHARE)/icons $(DESTDIR)$(ICONS)
	install -m 755 de/yadwde apps/yadw-about apps/yadw-term apps/yadw-settings $(DESTDIR)$(PREFIX)/bin/
	cp -R icons/yadw/ $(DESTDIR)$(ICONS)/
	install -m 644 icons/yadw/scalable/apps/yadwos.svg $(DESTDIR)$(SHARE)/icons/yadwos.svg
	install -m 644 share/dock.example share/xinitrc share/gtk-settings.ini $(DESTDIR)$(SHARE)/
	-gtk-update-icon-cache -q -f $(DESTDIR)$(ICONS) 2>/dev/null

clean:
	rm -f de/yadwde apps/yadw-about apps/yadw-term apps/yadw-settings

.PHONY: all install clean
