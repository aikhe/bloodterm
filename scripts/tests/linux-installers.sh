#!/usr/bin/env bash
# Tests install.sh, uninstall.sh and package-linux.sh in a temporary folder with stand-in programs.
# Needs Clang 19+. Never touches the real home folder or this checkout's build/.
#   bash scripts/tests/linux-installers.sh

set -euo pipefail

REPO="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }
ok() { echo "ok: $*"; }
absent() { [ ! -e "$1" ] && [ ! -L "$1" ] || fail "$1 should not exist"; }
links_to() { [ -L "$1" ] && [ "$(readlink -- "$1")" = "$2" ] || fail "$1 should link to $2"; }

# A clean environment, so settings of the caller can't point outside $T.
clean() { env -i PATH="$PATH" HOME="$HOME" "$@"; }
new_home() { HOME="$T/home$((++HOMES))"; APP="$HOME/.local/share/bloodterm"; ENTRY="$HOME/.local/share/applications/bloodterm.desktop"; mkdir -p "$HOME"; }
HOMES=0

# What an extracted release looks like.
PKG="$T/pkg"
mkdir -p "$PKG/lib"
printf '#!/bin/sh\necho bloodterm\n' > "$PKG/bloodterm"
printf '#!/bin/sh\necho bmux\n' > "$PKG/bmux"
chmod +x "$PKG/bloodterm" "$PKG/bmux"
echo lib > "$PKG/lib/libwgpu_native.so"
cp -r "$REPO/scripts/install.sh" "$REPO/scripts/uninstall.sh" "$REPO/LICENSE" "$REPO/licenses" \
    "$REPO/assets/linux/bloodterm.desktop" "$REPO/assets/icon/bloodterm.svg" "$PKG/"

new_home
clean bash "$PKG/install.sh" >/dev/null
links_to "$HOME/.local/bin/bloodterm" "$APP/bloodterm"
links_to "$HOME/.local/bin/bmux" "$APP/bmux"
grep -qx "Exec=$HOME/.local/bin/bloodterm" "$ENTRY" || fail "plain Exec"
clean bash "$PKG/install.sh" >/dev/null
clean bash "$APP/uninstall.sh" >/dev/null
# The desktop's own tools leave caches there.
left="$(find "$HOME" ! -type d ! -name '*.cache')"
[ -z "$left" ] || fail "uninstall left files: $left"
clean bash "$PKG/uninstall.sh" >/dev/null
ok "install, reinstall, uninstall, uninstall again"

new_home
mkdir -p "$HOME/.local/bin"
echo mine > "$HOME/.local/bin/bmux"
if clean bash "$PKG/install.sh" >/dev/null 2>&1; then fail "installed over a foreign file"; fi
[ "$(cat "$HOME/.local/bin/bmux")" = mine ] || fail "foreign file changed"
absent "$APP"
absent "$HOME/.local/bin/bloodterm"
rm "$HOME/.local/bin/bmux"
ln -s /nowhere/bmux "$HOME/.local/bin/bmux"
if clean bash "$PKG/install.sh" >/dev/null 2>&1; then fail "installed over a foreign dangling link"; fi
links_to "$HOME/.local/bin/bmux" /nowhere/bmux
ok "install refuses foreign commands and changes nothing"

new_home
clean bash "$PKG/install.sh" >/dev/null
rm "$HOME/.local/bin/bmux" "$HOME/.local/bin/bloodterm"
echo mine > "$HOME/.local/bin/bmux"
ln -s /bin/true "$HOME/.local/bin/bloodterm"
clean bash "$APP/uninstall.sh" >/dev/null
[ "$(cat "$HOME/.local/bin/bmux")" = mine ] || fail "uninstall removed a foreign file"
links_to "$HOME/.local/bin/bloodterm" /bin/true
absent "$APP"
ok "uninstall keeps foreign commands"

new_home
custom="$HOME/my bin&x|100% \$a\`b\"c\\d"
clean BLOODTERM_BIN_DIR="$custom" bash "$PKG/install.sh" >/dev/null
links_to "$custom/bmux" "$APP/bmux"
if command -v desktop-file-validate >/dev/null; then desktop-file-validate "$ENTRY"; fi
if python3 -c 'from gi.repository import GLib' 2>/dev/null; then
    # Read it back the way desktops do.
    python3 - "$ENTRY" "$custom/bloodterm" <<'PY'
import sys
from gi.repository import GLib
f = GLib.KeyFile()
f.load_from_file(sys.argv[1], GLib.KeyFileFlags.NONE)
assert f.get_string("Desktop Entry", "TryExec") == sys.argv[2]
for group in "Desktop Entry", "Desktop Action new-window":
    argv = GLib.shell_parse_argv(f.get_string(group, "Exec").replace("%%", "%"))[1]
    assert argv == [sys.argv[2]], argv
PY
else
    echo "skip: no python3 GLib, desktop entry not read back"
fi
# An upgrade without the variable stays in the same folder.
clean bash "$PKG/install.sh" >/dev/null
links_to "$custom/bloodterm" "$APP/bloodterm"
absent "$HOME/.local/bin/bloodterm"
clean bash "$APP/uninstall.sh" >/dev/null
absent "$custom/bloodterm"
absent "$custom/bmux"
ok "custom BLOODTERM_BIN_DIR with special characters is quoted and remembered"

new_home
clean BLOODTERM_BIN_DIR="$HOME/one" bash "$PKG/install.sh" >/dev/null
(cd "$HOME" && clean BLOODTERM_BIN_DIR="two" bash "$PKG/install.sh" >/dev/null)
absent "$HOME/one/bloodterm"
links_to "$HOME/two/bloodterm" "$APP/bloodterm"
grep -qx "Exec=$HOME/two/bloodterm" "$ENTRY" || fail "relative folder not made absolute"
if clean BLOODTERM_BIN_DIR="$APP" bash "$PKG/install.sh" >/dev/null 2>&1; then fail "accepted the app folder"; fi
clean bash "$APP/uninstall.sh" >/dev/null
absent "$HOME/two/bloodterm"
ok "moving to another BLOODTERM_BIN_DIR leaves no old links"

# An install from before the folder was recorded.
new_home
clean bash "$PKG/install.sh" >/dev/null
rm "$APP/bin-dir"
clean bash "$PKG/install.sh" >/dev/null
rm "$APP/bin-dir"
clean bash "$APP/uninstall.sh" >/dev/null
absent "$HOME/.local/bin/bloodterm"
ok "installs from older versions upgrade and uninstall"

# Packaging, from a copy of the parts of the repository it reads.
new_home
SRC="$T/repo"
mkdir -p "$SRC/src/cli"
cp -r "$REPO/scripts" "$REPO/assets" "$REPO/LICENSE" "$REPO/licenses" "$SRC/"
cp "$REPO/src/cli/args.blood" "$SRC/src/cli/args.blood"
VER="$(sed -nE 's/^priv const dm_VERSION: str = "([^"]+)"$/\1/p' "$SRC/src/cli/args.blood")"
case "$(uname -m)" in
    x86_64|amd64) ARCH_SHORT="x64" ;;
    aarch64|arm64) ARCH_SHORT="arm64" ;;
    *) fail "unsupported arch $(uname -m)" ;;
esac
PKG_NAME="bloodterm-${VER}-linux-${ARCH_SHORT}"
cat > "$T/blood" <<'SH'
#!/bin/sh
while [ "$1" != -o ]; do shift; done
cp /bin/true "$2"
SH
chmod +x "$T/blood"
CC=""
for cand in clang-21 clang-20 clang-19 clang; do
    if command -v "$cand" >/dev/null; then CC="$cand"; break; fi
done
[ -n "$CC" ] || fail "needs Clang 19+"
fake_wgpu() {
    mkdir -p "$T/wgpu$1/include/webgpu" "$T/wgpu$1/lib"
    : > "$T/wgpu$1/include/webgpu/webgpu.h"
    echo "unsigned wgpuGetVersion(void) { return $1u << 24 | 257; }" |
        "$CC" -shared -fPIC -x c - -o "$T/wgpu$1/lib/libwgpu_native.so"
}
fake_wgpu 29
fake_wgpu 27
package() { clean BLOOD_BIN="$T/blood" WGPU_NATIVE_DIR="$T/wgpu29" DEV_BUILD=1 "$@" bash "$SRC/scripts/package-linux.sh"; }
ARCHIVE="$SRC/build/${PKG_NAME}.tar.gz"
holds() { grep -qx "$1" <<< "$(tar -tzf "$2")"; }

package >/dev/null 2>&1 || fail "default OUT_DIR"
holds "${PKG_NAME}/bloodterm" "$ARCHIVE" || fail "default archive"
holds "bmux-${VER}-linux-${ARCH_SHORT}/bmux" "$SRC/build/bmux-${VER}-linux-${ARCH_SHORT}.tar.gz" || fail "default bmux archive"
rm "$ARCHIVE"
package OUT_DIR="$T/out dir/pkg" >/dev/null 2>&1 || fail "custom OUT_DIR"
package OUT_DIR="$T/out dir/pkg" >/dev/null 2>&1 || fail "custom OUT_DIR again"
holds pkg/bloodterm "$SRC/build/pkg.tar.gz" || fail "custom archive"
(cd "$SRC/build" && sha256sum --quiet -c pkg.tar.gz.sha256)
ok "packages from default and custom OUT_DIR"

mkdir -p "$T/precious" "$T/prefix/lib"
echo mine > "$T/precious/notes"
ln -s "$HOME" "$T/homelink"
for bad in / "$HOME" "$T/homelink" "$SRC" "$T" "$SRC/build" "$SRC/scripts" "$T/precious" "$T/precious/notes" "$T/prefix" "$SRC/build/../.."; do
    if out="$(package OUT_DIR="$bad" 2>&1)"; then fail "accepted OUT_DIR=$bad"; fi
    [[ "$out" == *"refusing to replace OUT_DIR"* ]] || fail "OUT_DIR=$bad: $out"
done
[ "$(cat "$T/precious/notes")" = mine ] || fail "deleted a foreign OUT_DIR"
ok "refuses unsafe OUT_DIR"

if out="$(package WGPU_NATIVE_DIR="$T/wgpu27" 2>&1)"; then fail "bundled wgpu-native v27"; fi
[[ "$out" == *"found v27.0.1.1, need v29"* ]] || fail "wgpu version message: $out"
mkdir -p "$SRC/build"
cp -r "$T/wgpu27" "$SRC/build/.wgpu-native"
out="$(package WGPU_NATIVE_DIR= 2>&1)" || true
[[ "$out" == *"skipping wgpu-native in $SRC/build/.wgpu-native: found v27"* ]] || fail "found wgpu not checked: $out"
ok "checks the wgpu-native version"

clean BLOOD_BIN="$T/blood" WGPU_NATIVE_DIR="$T/wgpu29" DEV_BUILD=1 OUT_DIR=build/other bash "$SRC/scripts/install.sh" >/dev/null 2>&1 || fail "install from source"
[ -x "$APP/bloodterm" ] || fail "install from source installed nothing"
clean bash "$APP/uninstall.sh" >/dev/null
ok "installs from a source checkout with OUT_DIR"

echo "All Linux installer tests passed."
