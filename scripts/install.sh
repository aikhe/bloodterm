#!/usr/bin/env bash
# Installs Bloodterm (and optionally standalone bmux) for the current Linux user:
# - Application files under ${XDG_DATA_HOME:-$HOME/.local/share}/bloodterm
# - Symlink in ${BLOODTERM_BIN_DIR:-$HOME/.local/bin}/bloodterm
# - Desktop entry + scalable SVG icon under ~/.local/share/{applications,icons}
# - Pass `--with-bmux` (or INSTALL_BMUX=1) to also install standalone `bmux` into $BIN_DIR/bmux
#
# Works from an extracted release archive (`./install.sh`) or from a source checkout
# (`./scripts/install.sh [--with-bmux]`, which runs `scripts/package-linux.sh` first).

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
    SRC_DIR="$ROOT_DIR/build/bloodterm-${VERSION}-linux-${ARCH_SHORT}"
    if [ "$INSTALL_BMUX" -eq 1 ] && [ -x "$ROOT_DIR/build/bmux-${VERSION}-linux-${ARCH_SHORT}/bmux" ]; then
        BMUX_SRC="$ROOT_DIR/build/bmux-${VERSION}-linux-${ARCH_SHORT}/bmux"
    fi
else
    echo "error: could not locate built bloodterm binary next to install.sh" >&2
    exit 1
fi

DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
APP_DIR="$DATA_HOME/bloodterm"
BIN_DIR="${BLOODTERM_BIN_DIR:-$HOME/.local/bin}"
APPS_DIR="$DATA_HOME/applications"
ICON_DIR="$DATA_HOME/icons/hicolor/scalable/apps"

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

# Clean up any legacy bundled bmux copy from older Bloodterm installs.
rm -f "$APP_DIR/bmux"
if [ -L "$BIN_DIR/bmux" ]; then
    case "$(readlink "$BIN_DIR/bmux")" in
        "$APP_DIR"/*) rm -f "$BIN_DIR/bmux" ;;
    esac
fi

ln -sfn "$APP_DIR/bloodterm" "$BIN_DIR/bloodterm"

INSTALLED_BMUX=0
if [ -n "$BMUX_SRC" ] && { [ "$INSTALL_BMUX" -eq 1 ] || [ -x "$SCRIPT_DIR/bmux" ]; }; then
    install -m 0755 "$BMUX_SRC" "$BIN_DIR/bmux"
    INSTALLED_BMUX=1
fi

if [ -f "$SRC_DIR/bloodterm.svg" ]; then
    install -m 0644 "$SRC_DIR/bloodterm.svg" "$ICON_DIR/bloodterm.svg"
fi

if [ -f "$SRC_DIR/bloodterm.desktop" ]; then
    sed \
        -e "s|^TryExec=bloodterm$|TryExec=$BIN_DIR/bloodterm|" \
        -e "s|^Exec=bloodterm$|Exec=$BIN_DIR/bloodterm|" \
        "$SRC_DIR/bloodterm.desktop" > "$APPS_DIR/bloodterm.desktop"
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
    echo "Binaries installed at $BIN_DIR/bloodterm and $BIN_DIR/bmux"
else
    echo "Binary linked at $BIN_DIR/bloodterm"
fi
case ":${PATH:-}:" in
    *":$BIN_DIR:"*) ;;
    *)
        echo "Note: add $BIN_DIR to your PATH (for example: export PATH=\"$BIN_DIR:\$PATH\")"
        ;;
esac
