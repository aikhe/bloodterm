#!/usr/bin/env bash
# Installs Bloodterm (and optionally standalone bmux) for the current Linux user:
# - Application files under ${XDG_DATA_HOME:-$HOME/.local/share}/bloodterm
# - Symlink in ${BLOODTERM_BIN_DIR:-$HOME/.local/bin}/bloodterm (and bmux with --with-bmux).
#   The folder is remembered, so later installs and uninstall.sh use it without BLOODTERM_BIN_DIR.
# - Desktop entry + scalable SVG icon under ~/.local/share/{applications,icons}
# - Pass `--with-bmux` (or INSTALL_BMUX=1) to also install standalone `bmux` into $BIN_DIR/bmux
#
# Works from an extracted release archive (`./install.sh`) or from a source checkout
# (`./scripts/install.sh [--with-bmux]`, which runs `scripts/package-linux.sh` first).
#
# Stops before changing anything if a target command in $BIN_DIR is not a link from this installer.

set -euo pipefail

INSTALL_BMUX="${INSTALL_BMUX:-0}"
for arg in "$@"; do
    case "$arg" in
        --with-bmux) INSTALL_BMUX=1 ;;
        -h|--help)
            echo "Usage: install.sh [--with-bmux]"
            exit 0
            ;;
        *)
            echo "Unknown argument: $arg" >&2
            exit 2
            ;;
    esac
done

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
APP_DIR="$DATA_HOME/bloodterm"
APPS_DIR="$DATA_HOME/applications"
ICON_DIR="$DATA_HOME/icons/hicolor/scalable/apps"
BIN_DIR_RECORD="$APP_DIR/bin-dir"

OLD_BIN_DIR=""
if [ -f "$BIN_DIR_RECORD" ]; then
    OLD_BIN_DIR="$(cat -- "$BIN_DIR_RECORD")"
fi
BIN_DIR="${BLOODTERM_BIN_DIR:-${OLD_BIN_DIR:-$HOME/.local/bin}}"
case "$BIN_DIR" in
    *[[:cntrl:]]*)
        echo "error: BLOODTERM_BIN_DIR must not contain control characters" >&2
        exit 1
        ;;
    /*) ;;
    *) BIN_DIR="$PWD/$BIN_DIR" ;;
esac
case "$(readlink -m -- "$BIN_DIR")/" in
    "$(readlink -m -- "$APP_DIR")"/*)
        echo "error: BLOODTERM_BIN_DIR must not be inside $APP_DIR, which uninstall.sh deletes" >&2
        exit 1
        ;;
esac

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

WILL_INSTALL_BMUX=0
if [ "$INSTALL_BMUX" -eq 1 ] || [ -x "$SCRIPT_DIR/bmux" ]; then
    WILL_INSTALL_BMUX=1
fi

GUARD_NAMES=(bloodterm)
if [ "$WILL_INSTALL_BMUX" -eq 1 ]; then
    GUARD_NAMES+=(bmux)
fi
for name in "${GUARD_NAMES[@]}"; do
    link="$BIN_DIR/$name"
    if { [ -e "$link" ] || [ -L "$link" ]; } && ! is_our_link "$link"; then
        echo "error: $link already exists and was not installed by Bloodterm; nothing was changed" >&2
        echo "Move it away, or set BLOODTERM_BIN_DIR to another folder." >&2
        exit 1
    fi
done

BMUX_SRC=""
if [ -x "$SCRIPT_DIR/bloodterm" ]; then
    SRC_DIR="$SCRIPT_DIR"
    if [ -x "$SCRIPT_DIR/bmux" ]; then
        BMUX_SRC="$SCRIPT_DIR/bmux"
    fi
elif [ -f "$SCRIPT_DIR/package-linux.sh" ]; then
    ROOT_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"
    VERSION="${VERSION:-$(sed -nE 's/^priv const dm_VERSION: str = "([^"]+)"$/\1/p' "$ROOT_DIR/src/cli/args.blood")}"
    if [ -z "$VERSION" ]; then
        echo "error: could not read dm_VERSION from src/cli/args.blood" >&2
        exit 1
    fi
    case "$(uname -m)" in
        x86_64|amd64) ARCH_SHORT="x64" ;;
        aarch64|arm64) ARCH_SHORT="arm64" ;;
        *)
            echo "error: unsupported Linux architecture: $(uname -m)" >&2
            exit 1
            ;;
    esac
    FETCH_WGPU="${FETCH_WGPU:-1}" BUILD_BMUX="$INSTALL_BMUX" VERSION="$VERSION" bash "$SCRIPT_DIR/package-linux.sh"
    SRC_DIR="${OUT_DIR:-build/bloodterm-${VERSION}-linux-${ARCH_SHORT}}"
    # package-linux.sh reads a relative OUT_DIR from the repository root.
    case "$SRC_DIR" in
        /*) ;;
        *) SRC_DIR="$ROOT_DIR/$SRC_DIR" ;;
    esac
    if [ "$INSTALL_BMUX" -eq 1 ] && [ -x "$ROOT_DIR/build/bmux-${VERSION}-linux-${ARCH_SHORT}/bmux" ]; then
        BMUX_SRC="$ROOT_DIR/build/bmux-${VERSION}-linux-${ARCH_SHORT}/bmux"
    fi
else
    echo "error: could not locate built bloodterm binary next to install.sh" >&2
    exit 1
fi

mkdir -p "$APP_DIR/lib" "$APP_DIR/licenses" "$BIN_DIR" "$APPS_DIR" "$ICON_DIR"

install -m 0755 "$SRC_DIR/bloodterm" "$APP_DIR/bloodterm"
if [ -f "$SRC_DIR/lib/libwgpu_native.so" ]; then
    install -m 0755 "$SRC_DIR/lib/libwgpu_native.so" "$APP_DIR/lib/libwgpu_native.so"
fi
if [ -f "$SRC_DIR/uninstall.sh" ]; then
    install -m 0755 "$SRC_DIR/uninstall.sh" "$APP_DIR/uninstall.sh"
fi
if [ -f "$SRC_DIR/LICENSE" ]; then
    install -m 0644 "$SRC_DIR/LICENSE" "$APP_DIR/LICENSE"
fi
if [ -d "$SRC_DIR/licenses" ]; then
    cp -r "$SRC_DIR/licenses/." "$APP_DIR/licenses/"
fi

# Recorded before linking, so uninstall.sh finds the links even if this stops halfway.
printf '%s\n' "$BIN_DIR" > "$BIN_DIR_RECORD"
ln -sfn "$APP_DIR/bloodterm" "$BIN_DIR/bloodterm"
if [ -n "$OLD_BIN_DIR" ] && [ "$(readlink -m -- "$OLD_BIN_DIR")" != "$(readlink -m -- "$BIN_DIR")" ] &&
    is_our_link "$OLD_BIN_DIR/bloodterm"; then
    rm -f -- "$OLD_BIN_DIR/bloodterm"
fi

INSTALLED_BMUX=0
if [ -n "$BMUX_SRC" ] && [ "$WILL_INSTALL_BMUX" -eq 1 ]; then
    install -m 0755 "$BMUX_SRC" "$APP_DIR/bmux"
    ln -sfn "$APP_DIR/bmux" "$BIN_DIR/bmux"
    if [ -n "$OLD_BIN_DIR" ] && [ "$(readlink -m -- "$OLD_BIN_DIR")" != "$(readlink -m -- "$BIN_DIR")" ] &&
        is_our_link "$OLD_BIN_DIR/bmux"; then
        rm -f -- "$OLD_BIN_DIR/bmux"
    fi
    INSTALLED_BMUX=1
else
    # Clean up any legacy bundled bmux copy/link from older Bloodterm installs.
    rm -f "$APP_DIR/bmux"
    if is_our_link "$BIN_DIR/bmux"; then
        rm -f -- "$BIN_DIR/bmux"
    fi
    if [ -n "$OLD_BIN_DIR" ] && is_our_link "$OLD_BIN_DIR/bmux"; then
        rm -f -- "$OLD_BIN_DIR/bmux"
    fi
fi

if [ -f "$SRC_DIR/bloodterm.svg" ]; then
    install -m 0644 "$SRC_DIR/bloodterm.svg" "$ICON_DIR/bloodterm.svg"
fi

# Prints $1 with $3 put before every character that is in $2.
escape_chars() {
    local text="$1" out="" char i
    for ((i = 0; i < ${#text}; i++)); do
        char="${text:i:1}"
        case "$2" in
            *"$char"*) out+="$3" ;;
        esac
        out+="$char"
    done
    printf '%s' "$out"
}

# Prints a path as the program of a desktop entry's Exec key.
# https://specifications.freedesktop.org/desktop-entry-spec/latest/exec-variables.html
desktop_exec() {
    local value
    value="$(escape_chars "$1" '%' '%')"
    case "$1" in
        *[!A-Za-z0-9/._+,:@%-]*)
            value="\"$(escape_chars "$value" '"`$\' '\')\""
            # Backslashes are escaped again, as in every value of the file.
            value="$(escape_chars "$value" '\' '\')"
            ;;
    esac
    printf '%s' "$value"
}

if [ -f "$SRC_DIR/bloodterm.desktop" ]; then
    exec_value="$(desktop_exec "$BIN_DIR/bloodterm")"
    try_exec_value="$(escape_chars "$BIN_DIR/bloodterm" '\' '\')"
    while IFS= read -r line || [ -n "$line" ]; do
        case "$line" in
            TryExec=bloodterm) line="TryExec=$try_exec_value" ;;
            Exec=bloodterm | "Exec=bloodterm "*) line="Exec=$exec_value${line#Exec=bloodterm}" ;;
        esac
        printf '%s\n' "$line"
    done < "$SRC_DIR/bloodterm.desktop" > "$APPS_DIR/bloodterm.desktop"
    chmod 0644 "$APPS_DIR/bloodterm.desktop"
fi

if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$APPS_DIR" >/dev/null 2>&1 || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -f -t "$DATA_HOME/icons/hicolor" >/dev/null 2>&1 || true
fi

echo "Installed Bloodterm to $APP_DIR"
if [ "$INSTALLED_BMUX" -eq 1 ]; then
    echo "Binaries linked at $BIN_DIR/bloodterm and $BIN_DIR/bmux"
else
    echo "Binary linked at $BIN_DIR/bloodterm"
fi
case ":${PATH:-}:" in
    *":$BIN_DIR:"*) ;;
    *)
        echo "Note: add $BIN_DIR to your PATH (for example: export PATH=\"$BIN_DIR:\$PATH\")"
        ;;
esac
