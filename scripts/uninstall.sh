#!/usr/bin/env bash
# Removes user-installed Bloodterm binary, desktop entry, and icon.
# Commands that are not links into the Bloodterm folder are left alone.
# Pass `--with-bmux` to also remove bmux config when combined with `--purge`;
# pass `--purge` to also remove configuration and cache files.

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
APPS_DIR="$DATA_HOME/applications"
ICON_PATH="$DATA_HOME/icons/hicolor/scalable/apps/bloodterm.svg"

# Succeeds when $1 is a symlink that points straight into $APP_DIR, so it is ours to replace or remove.
is_our_link() {
    local target
    [ -L "$1" ] || return 1
    target="$(readlink -- "$1")"
    case "$target" in
        /*) ;;
        *) target="$(dirname -- "$1")/$target" ;;
    esac
    [ "$(readlink -m -- "$(dirname -- "$target")")" = "$(readlink -m -- "$APP_DIR")" ]
}

# Look in the folder install.sh recorded, and in the default one for installs older than the record.
BIN_DIRS=("$HOME/.local/bin")
if [ -n "${BLOODTERM_BIN_DIR:-}" ]; then
    BIN_DIRS+=("$BLOODTERM_BIN_DIR")
fi
if [ -f "$APP_DIR/bin-dir" ]; then
    BIN_DIRS+=("$(cat -- "$APP_DIR/bin-dir")")
fi

SEEN_DIRS=""
for dir in "${BIN_DIRS[@]}"; do
    canon="$(readlink -m -- "$dir")"
    case "$SEEN_DIRS" in
        *"|$canon|"*) continue ;;
    esac
    SEEN_DIRS="${SEEN_DIRS}|$canon|"
    for name in bloodterm bmux; do
        if is_our_link "$dir/$name"; then
            rm -f -- "$dir/$name"
        elif [ -e "$dir/$name" ] || [ -L "$dir/$name" ]; then
            echo "Kept $dir/$name: it was not installed by Bloodterm."
        fi
    done
done

rm -f "$APPS_DIR/bloodterm.desktop" "$ICON_PATH"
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
