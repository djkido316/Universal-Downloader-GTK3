# Makefile for universal-downloader (GTK3 / C)
# System-wide install target (defaults to /usr/local, override with PREFIX=/usr)

PROG            := universal-downloader
SRC             := universal-downloader.c
ICON_SRC        := universal-downloader.png
WORDMARK_SRC    := universal-downloader-wordmark.png
DESKTOP_IN      := universal-downloader.desktop.in
DESKTOP_OUT     := universal-downloader.desktop

PREFIX          := /usr/local
BINDIR          := $(PREFIX)/bin
ICONDIR         := $(PREFIX)/share/icons/hicolor/512x512/apps
WORDMARKDIR     := $(PREFIX)/share/universal-downloader
DESKTOPDIR      := $(PREFIX)/share/applications

PKGS            := gtk+-3.0 glib-2.0 gio-2.0
CC              ?= gcc
CFLAGS          ?= -Wall -Wextra -O2
PKG_CFLAGS      := $(shell pkg-config --cflags $(PKGS))
PKG_LIBS        := $(shell pkg-config --libs $(PKGS))
ASSET_DEFINES   := -DICON_INSTALL_PATH=\"$(ICONDIR)/$(ICON_SRC)\" \
                    -DWORDMARK_INSTALL_PATH=\"$(WORDMARKDIR)/$(WORDMARK_SRC)\"

.PHONY: all clean install uninstall run desktop-file

all: $(PROG)

$(PROG): $(SRC)
	$(CC) $(CFLAGS) $(PKG_CFLAGS) $(ASSET_DEFINES) -o $(PROG) $(SRC) $(PKG_LIBS)

run: $(PROG)
	./$(PROG)

desktop-file: $(DESKTOP_IN)
	sed -e "s|@BINDIR@|$(BINDIR)|g" -e "s|@ICONDIR@|$(ICONDIR)|g" \
		$(DESKTOP_IN) > $(DESKTOP_OUT)

install: $(PROG) desktop-file
	install -Dm755 $(PROG) "$(DESTDIR)$(BINDIR)/$(PROG)"
	install -Dm644 $(ICON_SRC) "$(DESTDIR)$(ICONDIR)/$(ICON_SRC)"
	install -Dm644 $(WORDMARK_SRC) "$(DESTDIR)$(WORDMARKDIR)/$(WORDMARK_SRC)"
	install -Dm644 $(DESKTOP_OUT) "$(DESTDIR)$(DESKTOPDIR)/$(DESKTOP_OUT)"
	-command -v gtk-update-icon-cache >/dev/null 2>&1 && \
		gtk-update-icon-cache -f -t "$(DESTDIR)$(PREFIX)/share/icons/hicolor" 2>/dev/null || true
	-command -v update-desktop-database >/dev/null 2>&1 && \
		update-desktop-database "$(DESTDIR)$(DESKTOPDIR)" 2>/dev/null || true
	@echo "Installed. Launch from your app menu as 'Universal Downloader', or run: $(PROG)"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/$(PROG)"
	rm -f "$(DESTDIR)$(ICONDIR)/$(ICON_SRC)"
	rm -f "$(DESTDIR)$(WORDMARKDIR)/$(WORDMARK_SRC)"
	rm -f "$(DESTDIR)$(DESKTOPDIR)/$(DESKTOP_OUT)"

clean:
	rm -f $(PROG) $(DESKTOP_OUT)
