#!/usr/bin/env bash

# build.sh - checks deps, compiles universal-downloader, and installs it
# (binary + icon + wordmark logo + .desktop launcher) for the current user.
# No root needed.
# Distro: Arch Linux

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

PROG="universal-downloader"
SRC="universal-downloader.c"
ICON_SRC="universal-downloader.png"
WORDMARK_SRC="universal-downloader-wordmark.png"
DESKTOP_IN="universal-downloader.desktop.in"

BINDIR="$HOME/.local/bin"
ICONDIR="$HOME/.local/share/icons/hicolor/512x512/apps"
WORDMARKDIR="$HOME/.local/share/universal-downloader"
DESKTOPDIR="$HOME/.local/share/applications"

echo "==> Checking build dependencies..."

if ! command -v gcc >/dev/null 2>&1 && ! command -v cc >/dev/null 2>&1; then
    echo "Error: no C compiler found (gcc/cc). Install 'base-devel' or 'gcc'." >&2
    exit 1
fi

if ! command -v pkg-config >/dev/null 2>&1; then
    echo "Error: pkg-config not found. Install 'pkgconf' or 'pkg-config'." >&2
    exit 1
fi

MISSING_PKGCONFIG=()
for pkg in gtk+-3.0 glib-2.0 gio-2.0; do
    if ! pkg-config --exists "$pkg"; then
        MISSING_PKGCONFIG+=("$pkg")
    fi
done

if (( ${#MISSING_PKGCONFIG[@]} > 0 )); then
    echo "Error: missing development packages for: ${MISSING_PKGCONFIG[*]}" >&2
    echo "On Arch Linux, install with:" >&2
    echo "    sudo pacman -S gtk3 glib2" >&2
    exit 1
fi

if [[ ! -f "$ICON_SRC" ]]; then
    echo "Error: icon file '$ICON_SRC' not found next to this script." >&2
    exit 1
fi

if [[ ! -f "$WORDMARK_SRC" ]]; then
    echo "Error: wordmark file '$WORDMARK_SRC' not found next to this script." >&2
    exit 1
fi

echo "==> Build dependencies OK."

echo "==> Checking runtime dependencies (warnings only)..."
for tool in aria2c yt-dlp git flatpak; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "Warning: '$tool' not found on PATH. Install it before using that feature." >&2
    fi
done

echo "==> Compiling $PROG..."
CC="${CC:-gcc}"
CFLAGS="${CFLAGS:--Wall -Wextra -O2}"
PKG_CFLAGS="$(pkg-config --cflags gtk+-3.0 glib-2.0 gio-2.0)"
PKG_LIBS="$(pkg-config --libs gtk+-3.0 glib-2.0 gio-2.0)"
ASSET_DEFINES="-DICON_INSTALL_PATH=\"$ICONDIR/$ICON_SRC\" -DWORDMARK_INSTALL_PATH=\"$WORDMARKDIR/$WORDMARK_SRC\""

# shellcheck disable=SC2086
"$CC" $CFLAGS $PKG_CFLAGS $ASSET_DEFINES -o "$PROG" "$SRC" $PKG_LIBS

echo "==> Build complete: ./$PROG"

echo "==> Installing for the current user..."
mkdir -p "$BINDIR" "$ICONDIR" "$WORDMARKDIR" "$DESKTOPDIR"

install -m755 "$PROG" "$BINDIR/$PROG"
install -m644 "$ICON_SRC" "$ICONDIR/$ICON_SRC"
install -m644 "$WORDMARK_SRC" "$WORDMARKDIR/$WORDMARK_SRC"

if [[ -f "$DESKTOP_IN" ]]; then
    sed -e "s|@BINDIR@|$BINDIR|g" -e "s|@ICONDIR@|$ICONDIR|g" \
        "$DESKTOP_IN" > "$DESKTOPDIR/${PROG}.desktop"
    chmod 644 "$DESKTOPDIR/${PROG}.desktop"
else
    echo "Warning: '$DESKTOP_IN' not found, skipping .desktop file." >&2
fi

if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$DESKTOPDIR" 2>/dev/null || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -f -t "$HOME/.local/share/icons/hicolor" 2>/dev/null || true
fi

echo "==> Installed:"
echo "    binary:   $BINDIR/$PROG"
echo "    icon:     $ICONDIR/$ICON_SRC"
echo "    wordmark: $WORDMARKDIR/$WORDMARK_SRC"
echo "    desktop:  $DESKTOPDIR/${PROG}.desktop"
echo
echo "It should now show up in your application menu as 'Universal Downloader'."
if [[ ":$PATH:" != *":$BINDIR:"* ]]; then
    echo "Note: $BINDIR is not on your PATH — add it to run '$PROG' directly from a terminal."
fi
