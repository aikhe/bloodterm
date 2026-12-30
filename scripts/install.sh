#!/usr/bin/env bash
# Installs Bloodterm and bmux for the current Linux user:
# - Application files under ${XDG_DATA_HOME:-$HOME/.local/share}/bloodterm
# - Symlinks in ${BLOODTERM_BIN_DIR:-$HOME/.local/bin}/{bloodterm,bmux}
# - Desktop entry + scalable SVG icon under ~/.local/share/{applications,icons}
#
# Works both from an extracted release archive (`./install.sh`) and from a source checkout
# (`./scripts/install.sh`, which runs `scripts/package-linux.sh` first).

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

if [ -x "$SCRIPT_DIR/bloodterm" ] && [ -x "$SCRIPT_DIR/bmux" ]; then
    SRC_DIR="$SCRIPT_DIR"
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
    FETCH_WGPU="${FETCH_WGPU:-1}" VERSION="$VERSION" bash "$SCRIPT_DIR/package-linux.sh"
    SRC_DIR="$ROOT_DIR/build/bloodterm-${VERSION}-linux-${ARCH_SHORT}"
else
    echo "error: could not locate built bloodterm/bmux binaries next to install.sh" >&2
    exit 1
fi

DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
APP_DIR="$DATA_HOME/bloodterm"
BIN_DIR="${BLOODTERM_BIN_DIR:-$HOME/.local/bin}"
APPS_DIR="$DATA_HOME/applications"
ICON_DIR="$DATA_HOME/icons/hicolor/scalable/apps"

mkdir -p "$APP_DIR/lib" "$APP_DIR/licenses" "$BIN_DIR" "$APPS_DIR" "$ICON_DIR"

install -m 0755 "$SRC_DIR/bloodterm" "$APP_DIR/bloodterm"
install -m 0755 "$SRC_DIR/bmux" "$APP_DIR/bmux"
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

ln -sfn "$APP_DIR/bloodterm" "$BIN_DIR/bloodterm"
ln -sfn "$APP_DIR/bmux" "$BIN_DIR/bmux"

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
echo "Binaries linked at $BIN_DIR/bloodterm and $BIN_DIR/bmux"
case ":${PATH:-}:" in
    *":$BIN_DIR:"*) ;;
    *)
        echo "Note: add $BIN_DIR to your PATH (for example: export PATH=\"$BIN_DIR:\$PATH\")"
        ;;
esac
