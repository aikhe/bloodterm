#!/usr/bin/env bash
# Removes user-installed Bloodterm binary, desktop entry, and icon.
# Pass `--with-bmux` to also remove standalone bmux; pass `--purge` to also remove config/cache files.

set -euo pipefail

PURGE=0
REMOVE_BMUX=0
for arg in "$@"; do
    case "$arg" in
        --purge) PURGE=1 ;;
        --with-bmux) REMOVE_BMUX=1 ;;
        -h|--help)
            echo "Usage: uninstall.sh [--with-bmux] [--purge]"
            exit 0
            ;;
        *)
            echo "Unknown argument: $arg" >&2
            exit 2
            ;;
    esac
done

DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
CONFIG_HOME="${XDG_CONFIG_HOME:-$HOME/.config}"
CACHE_HOME="${XDG_CACHE_HOME:-$HOME/.cache}"
APP_DIR="$DATA_HOME/bloodterm"
BIN_DIR="${BLOODTERM_BIN_DIR:-$HOME/.local/bin}"
APPS_DIR="$DATA_HOME/applications"
ICON_PATH="$DATA_HOME/icons/hicolor/scalable/apps/bloodterm.svg"

rm -f "$BIN_DIR/bloodterm" "$APPS_DIR/bloodterm.desktop" "$ICON_PATH"
if [ "$REMOVE_BMUX" -eq 1 ]; then
    rm -f "$BIN_DIR/bmux"
elif [ -L "$BIN_DIR/bmux" ]; then
    case "$(readlink "$BIN_DIR/bmux")" in
        "$APP_DIR"/*) rm -f "$BIN_DIR/bmux" ;;
    esac
fi
rm -rf "$APP_DIR"

if [ "$PURGE" -eq 1 ]; then
    rm -rf "$CONFIG_HOME/bloodterm" "$CACHE_HOME/bloodterm"
    if [ "$REMOVE_BMUX" -eq 1 ]; then
        rm -rf "$CONFIG_HOME/bmux"
    fi
fi

if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$APPS_DIR" >/dev/null 2>&1 || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -f -t "$DATA_HOME/icons/hicolor" >/dev/null 2>&1 || true
fi

echo "Uninstalled Bloodterm."
