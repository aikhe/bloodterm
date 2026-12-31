#!/usr/bin/env bash
# Builds and packages Bloodterm (and optionally standalone bmux) for Linux (x86-64 and ARM64) into:
#   - build/bloodterm-<version>-linux-<arch>.tar.gz (+ .sha256)
#   - build/bmux-<version>-linux-<arch>.tar.gz (+ .sha256)           when BUILD_BMUX=1 (default)
#   - build/bloodterm-<version>-<deb-arch>.deb (+ .sha256)           when BUILD_DEB=1
#   - build/bloodterm-<version>-<appimage-arch>.AppImage (+ .sha256) when BUILD_APPIMAGE=1
#
# Environment variables (all optional):
#   BLOOD_BIN          Path to `blood` executable (default: `blood` on PATH)
#   BLOOD_CC           C compiler (Clang 19+ required for pkg/ui's #embed shaders)
#   BLOOD_CPU          Target CPU microarchitecture (default: `generic` for broad compatibility)
#   WGPU_NATIVE_DIR    Directory containing `include/webgpu/webgpu.h` and `lib/libwgpu_native.so`
#                      (auto-detected in /usr/local or downloaded if missing when FETCH_WGPU=1).
#                      Must be wgpu-native v29; other versions found on the system are skipped.
#   FETCH_WGPU         Set to 1 to download pinned wgpu-native v29.0.1.1 into build/.wgpu-native
#   BUILD_BMUX         Set to 1 (default) to also build standalone bmux tarball; 0 to skip bmux
#   BUILD_DEB          Set to 1 to also build a .deb package via dpkg-deb
#   BUILD_APPIMAGE     Set to 1 to also build an AppImage via appimagetool
#   APPIMAGETOOL       Path to appimagetool executable (or auto-downloaded when FETCH_APPIMAGETOOL=1)
#   FETCH_APPIMAGETOOL Set to 1 to download pinned appimagetool 1.9.1 into build/.appimagetool
#   DEV_BUILD          Set to 1 for faster unstripped `--dev` builds
#   MAX_GLIBC_VERSION  Optional glibc ceiling (e.g. `2.35`) enforced on built `bloodterm`,
#                      bundled `libwgpu_native.so`, and standalone `bmux` via `readelf`
#   OUT_DIR            Folder to package from, replaced on each run (default: build/bloodterm-<ver>-linux-<arch>).
#                      The archive always goes to build/. Refused if it holds anything but an earlier package.

set -euo pipefail

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

HOST_ARCH="$(uname -m)"
case "$HOST_ARCH" in
    x86_64|amd64)
        ARCH_SHORT="x64"
        DEB_ARCH="amd64"
        APPIMAGE_ARCH="x86_64"
        APPIMAGE_NAME_ARCH="x86_64"
        WGPU_ARCH="x86_64"
        WGPU_SHA256="95a4d90c071005a98d03eab348beaa6b07e16eb00d1dcdb9f8348f75eb97ec5a"
        APPIMAGETOOL_SHA256="ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0"
        ;;
    aarch64|arm64)
        ARCH_SHORT="arm64"
        DEB_ARCH="arm64"
        APPIMAGE_ARCH="aarch64"
        APPIMAGE_NAME_ARCH="arm64"
        WGPU_ARCH="aarch64"
        WGPU_SHA256="015fcdf1dbae82e614a783cc38017e5399ae0927a889fe9b69c9b664bc61b47a"
        APPIMAGETOOL_SHA256="f0837e7448a0c1e4e650a93bb3e85802546e60654ef287576f46c71c126a9158"
        ;;
    *)
        echo "error: unsupported Linux architecture: $HOST_ARCH (expected x86_64 or aarch64)" >&2
        exit 1
        ;;
esac

VERSION="${VERSION:-$(sed -nE 's/^priv const dm_VERSION: str = "([^"]+)"$/\1/p' "$ROOT_DIR/src/cli/args.blood")}"
if [ -z "$VERSION" ]; then
    echo "error: could not read dm_VERSION from src/cli/args.blood" >&2
    exit 1
fi

PACKAGE_NAME="bloodterm-${VERSION}-linux-${ARCH_SHORT}"
BMUX_PACKAGE_NAME="bmux-${VERSION}-linux-${ARCH_SHORT}"
BLOOD_BIN="${BLOOD_BIN:-blood}"
export BLOOD_CPU="${BLOOD_CPU:-generic}"
OUT_DIR="${OUT_DIR:-$ROOT_DIR/build/$PACKAGE_NAME}"
BMUX_OUT_DIR="${BMUX_OUT_DIR:-$ROOT_DIR/build/$BMUX_PACKAGE_NAME}"
ARCHIVE="$ROOT_DIR/build/$(basename -- "$OUT_DIR").tar.gz"
BMUX_ARCHIVE="$ROOT_DIR/build/$(basename -- "$BMUX_OUT_DIR").tar.gz"
BUILD_BMUX="${BUILD_BMUX:-1}"
WGPU_VERSION="v29.0.1.1"
WGPU_ZIP_URL="https://github.com/gfx-rs/wgpu-native/releases/download/${WGPU_VERSION}/wgpu-linux-${WGPU_ARCH}-release.zip"
APPIMAGETOOL_VERSION="1.9.1"
APPIMAGETOOL_URL="https://github.com/AppImage/appimagetool/releases/download/${APPIMAGETOOL_VERSION}/appimagetool-${APPIMAGE_ARCH}.AppImage"

# OUT_DIR is deleted below, so only accept a folder that can't hold anything else.
check_out_dir() {
    local entry entry_found=""
    OUT_DIR="$(realpath -m -- "$OUT_DIR")"
    case "$(realpath -m -- "$ROOT_DIR")/" in
        "${OUT_DIR%/}"/*) refuse_out_dir "it contains this repository" ;;
    esac
    case "$(realpath -m -- "$HOME")/" in
        "${OUT_DIR%/}"/*) refuse_out_dir "it contains your home folder" ;;
    esac
    [ -e "$OUT_DIR" ] || return 0
    [ -d "$OUT_DIR" ] || refuse_out_dir "it is not a folder"
    while IFS= read -r -d '' entry; do
        entry_found=1
        case "${entry##*/}" in
            bloodterm | bmux | lib | licenses | LICENSE | bloodterm.desktop | bloodterm.svg | install.sh | uninstall.sh) ;;
            *) refuse_out_dir "it holds ${entry##*/}, which is not from an earlier package" ;;
        esac
    done < <(find "$OUT_DIR" -mindepth 1 -maxdepth 1 -print0)
    # Every package has licenses/, even one whose build failed. A folder with just a lib/ is something else.
    [ -z "$entry_found" ] || [ -d "$OUT_DIR/licenses" ] || refuse_out_dir "it is not an earlier package"
}

refuse_out_dir() {
    echo "error: refusing to replace OUT_DIR=$OUT_DIR: $1" >&2
    exit 1
}

check_out_dir

find_clang19() {
    if [ -n "${BLOOD_CC:-}" ] && command -v "$BLOOD_CC" >/dev/null 2>&1; then
        printf '%s' "$BLOOD_CC"
        return 0
    fi
    for cand in clang-21 clang-20 clang-19 clang; do
        if command -v "$cand" >/dev/null 2>&1; then
            local ver
            ver="$("$cand" --version | head -n1 | sed -nE 's/.*version ([0-9]+).*/\1/p')"
            if [ -n "$ver" ] && [ "$ver" -ge 19 ]; then
                printf '%s' "$(command -v "$cand")"
                return 0
            fi
        fi
    done
    return 1
}

REAL_CC="$(find_clang19 || true)"
if [ -z "$REAL_CC" ]; then
    echo "error: Clang 19+ is required to build Bloodterm on Linux (for C23 #embed in pkg/ui)" >&2
    exit 1
fi

# Succeeds when the library in $1 is the major version the bindings are written for.
# Asks the library itself, as neither its name nor its headers say. The top byte is the major version.
check_wgpu_version() {
    local probe found
    probe="$(mktemp -d)"
    if "$REAL_CC" -x c - -x none "$1/lib/libwgpu_native.so" -Wl,-rpath,"$1/lib" -o "$probe/version" 2>/dev/null <<'EOF'
#include <stdint.h>
#include <stdio.h>
uint32_t wgpuGetVersion(void);
int main(void) {
    uint32_t v = wgpuGetVersion();
    printf("v%u.%u.%u.%u", v >> 24, v >> 16 & 255, v >> 8 & 255, v & 255);
    return 0;
}
EOF
    then
        found="$("$probe/version" 2>/dev/null)" || found="unknown version"
    else
        found="unknown version"
    fi
    rm -rf "$probe"
    case "$found" in
        "${WGPU_VERSION%%.*}".*) ;;
        *)
            echo "warning: skipping wgpu-native in $1: found $found, need ${WGPU_VERSION%%.*}" >&2
            return 1
            ;;
    esac
}

if [ -n "${WGPU_NATIVE_DIR:-}" ] && [ -f "$WGPU_NATIVE_DIR/lib/libwgpu_native.so" ] && ! check_wgpu_version "$WGPU_NATIVE_DIR"; then
    echo "error: WGPU_NATIVE_DIR must hold wgpu-native ${WGPU_VERSION%%.*}" >&2
    exit 1
fi

locate_wgpu() {
    local d
    for d in "${WGPU_NATIVE_DIR:-}" "$ROOT_DIR/build/.wgpu-native-${WGPU_ARCH}" "$ROOT_DIR/build/.wgpu-native" "/usr/local" "/usr"; do
        [ -n "$d" ] || continue
        if [ -f "$d/include/webgpu/webgpu.h" ] && [ -f "$d/lib/libwgpu_native.so" ] && check_wgpu_version "$d"; then
            printf '%s' "$d"
            return 0
        fi
    done
    return 1
}

WGPU_DIR="$(locate_wgpu || true)"
if [ -z "$WGPU_DIR" ] && [ "${FETCH_WGPU:-0}" = "1" ]; then
    WGPU_DIR="$ROOT_DIR/build/.wgpu-native-${WGPU_ARCH}"
    mkdir -p "$WGPU_DIR"
    tmp_zip="$ROOT_DIR/build/wgpu-linux-${WGPU_ARCH}-release.zip"
    echo "Downloading wgpu-native ${WGPU_VERSION} (${WGPU_ARCH})..."
    curl -fsSL "$WGPU_ZIP_URL" -o "$tmp_zip"
    echo "$WGPU_SHA256  $tmp_zip" | sha256sum -c -
    unzip -qo "$tmp_zip" -d "$WGPU_DIR"
    rm -f "$tmp_zip"
fi

if [ -z "$WGPU_DIR" ] || [ ! -f "$WGPU_DIR/include/webgpu/webgpu.h" ] || [ ! -f "$WGPU_DIR/lib/libwgpu_native.so" ]; then
    echo "error: wgpu-native (${WGPU_VERSION}) headers/library not found." >&2
    echo "Install wgpu-native into /usr/local, set WGPU_NATIVE_DIR, or rerun with FETCH_WGPU=1." >&2
    exit 1
fi

# Blood clears CPATH/C_INCLUDE_PATH/LIBRARY_PATH when invoking the C compiler, so use a thin
# compiler wrapper to pass wgpu-native search paths and embed the $ORIGIN/lib rpath at link time.
WRAPPER_CC=""
cleanup() {
    if [ -n "$WRAPPER_CC" ] && [ -f "$WRAPPER_CC" ]; then
        rm -f "$WRAPPER_CC"
    fi
}
trap cleanup EXIT

mkdir -p "$ROOT_DIR/build"
# Place the wrapper in <WGPU_DIR>/bin/bloodterm-clang (no `.sh` suffix) when wgpu-native is in a
# custom prefix so Blood's `--lto` driver check recognizes Clang and its `<prefix>/include` check
# permits the bundled webgpu headers.
WGPU_INC_FLAG=""
WGPU_LIB_FLAG=""
if [ "$WGPU_DIR" != "/usr" ] && [ "$WGPU_DIR" != "/usr/local" ]; then
    mkdir -p "$WGPU_DIR/bin"
    WRAPPER_CC="$WGPU_DIR/bin/bloodterm-clang"
    WGPU_INC_FLAG="-isystem \"$WGPU_DIR/include\""
    WGPU_LIB_FLAG="-L\"$WGPU_DIR/lib\""
else
    WRAPPER_CC="$ROOT_DIR/build/.bloodterm-clang"
fi
cat >"$WRAPPER_CC" <<EOF
#!/usr/bin/env bash
is_compile=0
for arg in "\$@"; do
    if [ "\$arg" = "-c" ] || [ "\$arg" = "-E" ] || [ "\$arg" = "-fsyntax-only" ]; then
        is_compile=1
        break
    fi
done
if [ "\$is_compile" -eq 1 ]; then
    exec "$REAL_CC" ${WGPU_INC_FLAG} "\$@"
else
    exec "$REAL_CC" ${WGPU_INC_FLAG} ${WGPU_LIB_FLAG} -Wl,-rpath,'\$ORIGIN/lib:\$ORIGIN:/usr/local/lib' "\$@"
fi
EOF
chmod +x "$WRAPPER_CC"
export BLOOD_CC="$WRAPPER_CC"

if [ "${DEV_BUILD:-0}" = "1" ]; then
    BUILD_FLAGS=(--dev)
else
    # Matches Windows release size optimization flags (--opt s + full LTO + strip blame).
    BUILD_FLAGS=(--release --opt s --lto full --strip-blame)
fi

rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR/lib" "$OUT_DIR/licenses"

echo "Building bloodterm (${ARCH_SHORT}) with BLOOD_CC=$REAL_CC (wgpu-native: $WGPU_DIR)..."
"$BLOOD_BIN" build "${BUILD_FLAGS[@]}" bloodterm.main -o "$OUT_DIR/bloodterm"

cp -L "$WGPU_DIR/lib/libwgpu_native.so" "$OUT_DIR/lib/libwgpu_native.so"
chmod 0755 "$OUT_DIR/bloodterm" "$OUT_DIR/lib/libwgpu_native.so"

if [ "${DEV_BUILD:-0}" != "1" ] && command -v strip >/dev/null 2>&1; then
    strip --strip-all "$OUT_DIR/bloodterm"
    strip --strip-unneeded "$OUT_DIR/lib/libwgpu_native.so"
fi

if command -v patchelf >/dev/null 2>&1; then
    patchelf --set-rpath '$ORIGIN/lib:$ORIGIN:/usr/local/lib' "$OUT_DIR/bloodterm"
fi

if command -v ldd >/dev/null 2>&1; then
    if ldd "$OUT_DIR/bloodterm" | grep -q "not found"; then
        echo "error: unresolved shared library dependencies in $OUT_DIR/bloodterm:" >&2
        ldd "$OUT_DIR/bloodterm" >&2
        exit 1
    fi
fi

# Verifies that an ELF binary's `.gnu.version_r` GLIBC requirements stay at or
# below MAX_GLIBC_VERSION (e.g. `2.35` for Ubuntu 22.04 LTS) and rejects
# non-numeric GLIBC tags such as `GLIBC_ABI_DT_RELR` (glibc 2.36+) or `GLIBC_PRIVATE`.
check_glibc_floor() {
    local bin="$1" max_ver="${MAX_GLIBC_VERSION:-}"
    [ -n "$max_ver" ] || return 0
    if ! command -v readelf >/dev/null 2>&1; then
        echo "error: readelf is required when MAX_GLIBC_VERSION is set" >&2
        exit 1
    fi
    local raw versions highest="" found=0 bad=0 tag ver
    if ! raw="$(readelf --version-info "$bin")"; then
        echo "error: readelf failed on $bin" >&2
        exit 1
    fi
    versions="$(printf '%s\n' "$raw" | sed -nE 's/.*Name:[[:space:]]*(GLIBC_[^[:space:]]+).*/\1/p' | sort -u)"
    if [ -z "$versions" ]; then
        echo "error: no GLIBC version requirements found in $bin" >&2
        exit 1
    fi
    while IFS= read -r tag; do
        [ -n "$tag" ] || continue
        found=1
        case "$tag" in
            GLIBC_PRIVATE)
                echo "error: $bin requires private glibc version $tag" >&2
                bad=1
                ;;
            GLIBC_[0-9]*)
                ver="${tag#GLIBC_}"
                if [[ ! "$ver" =~ ^[0-9]+(\.[0-9]+)+$ ]]; then
                    echo "error: $bin requires unrecognized glibc version tag $tag" >&2
                    bad=1
                    continue
                fi
                if [ "$(printf '%s\n%s\n' "$ver" "$max_ver" | LC_ALL=C sort -V | tail -n1)" != "$max_ver" ]; then
                    echo "error: $bin requires $tag (exceeds MAX_GLIBC_VERSION=$max_ver)" >&2
                    bad=1
                fi
                if [ -z "$highest" ] || [ "$(printf '%s\n%s\n' "$ver" "$highest" | LC_ALL=C sort -V | tail -n1)" = "$ver" ]; then
                    highest="$ver"
                fi
                ;;
            *)
                echo "error: $bin requires glibc ABI tag $tag (disallowed with MAX_GLIBC_VERSION=$max_ver)" >&2
                bad=1
                ;;
        esac
    done <<< "$versions"
    if [ "$found" -eq 0 ] || [ "$bad" -ne 0 ]; then
        echo "GLIBC version requirements in $bin:" >&2
        printf '%s\n' "$versions" >&2
        exit 1
    fi
    echo "Verified glibc floor for $(basename -- "$bin"): max GLIBC_${highest} <= ${max_ver}"
}

check_glibc_floor "$OUT_DIR/bloodterm"
check_glibc_floor "$OUT_DIR/lib/libwgpu_native.so"

cp "$ROOT_DIR/assets/linux/bloodterm.desktop" "$OUT_DIR/bloodterm.desktop"
cp "$ROOT_DIR/assets/icon/bloodterm.svg" "$OUT_DIR/bloodterm.svg"
cp "$ROOT_DIR/scripts/install.sh" "$OUT_DIR/install.sh"
cp "$ROOT_DIR/scripts/uninstall.sh" "$OUT_DIR/uninstall.sh"
chmod 0755 "$OUT_DIR/install.sh" "$OUT_DIR/uninstall.sh"

cp "$ROOT_DIR/LICENSE" "$OUT_DIR/LICENSE"
cp "$ROOT_DIR/licenses/README.md" "$OUT_DIR/licenses/README.md"
cp "$ROOT_DIR/licenses/BLOOD.md" "$OUT_DIR/licenses/BLOOD.md"
cp "$ROOT_DIR/licenses/WGPU.md" "$OUT_DIR/licenses/WGPU.md"

rm -f "$ARCHIVE" "$ARCHIVE.sha256"
mkdir -p "$ROOT_DIR/build"
tar -C "$(dirname -- "$OUT_DIR")" -czf "$ARCHIVE" -- "$(basename -- "$OUT_DIR")"
(
    cd "$ROOT_DIR/build"
    sha256sum "$(basename -- "$ARCHIVE")" > "$(basename -- "$ARCHIVE").sha256"
)

echo "Packaged: $ARCHIVE"
cat "$ARCHIVE.sha256"
echo "Bloodterm bundle sizes:"
ls -lh "$OUT_DIR/bloodterm" "$OUT_DIR/lib/libwgpu_native.so"

BMUX_ARCHIVE_FILE=""
if [ "$BUILD_BMUX" = "1" ]; then
    rm -rf "$BMUX_OUT_DIR"
    mkdir -p "$BMUX_OUT_DIR/licenses"
    echo "Building standalone bmux (${ARCH_SHORT})..."
    BLOOD_CC="$REAL_CC" "$BLOOD_BIN" build "${BUILD_FLAGS[@]}" bmux_cli.main -o "$BMUX_OUT_DIR/bmux"
    chmod 0755 "$BMUX_OUT_DIR/bmux"
    if [ "${DEV_BUILD:-0}" != "1" ] && command -v strip >/dev/null 2>&1; then
        strip --strip-all "$BMUX_OUT_DIR/bmux"
    fi
    if command -v ldd >/dev/null 2>&1; then
        if ldd "$BMUX_OUT_DIR/bmux" | grep -q "not found"; then
            echo "error: unresolved shared library dependencies in $BMUX_OUT_DIR/bmux:" >&2
            ldd "$BMUX_OUT_DIR/bmux" >&2
            exit 1
        fi
    fi
    check_glibc_floor "$BMUX_OUT_DIR/bmux"
    cp "$ROOT_DIR/LICENSE" "$BMUX_OUT_DIR/LICENSE"
    cp "$ROOT_DIR/licenses/README.md" "$BMUX_OUT_DIR/licenses/README.md"
    cp "$ROOT_DIR/licenses/BLOOD.md" "$BMUX_OUT_DIR/licenses/BLOOD.md"

    rm -f "$BMUX_ARCHIVE" "$BMUX_ARCHIVE.sha256"
    tar -C "$ROOT_DIR/build" -czf "$BMUX_ARCHIVE" "$(basename -- "$BMUX_OUT_DIR")"
    (
        cd "$ROOT_DIR/build"
        sha256sum "$(basename -- "$BMUX_ARCHIVE")" > "$(basename -- "$BMUX_ARCHIVE").sha256"
    )
    BMUX_ARCHIVE_FILE="$(basename -- "$BMUX_ARCHIVE")"
    echo "Packaged: $BMUX_ARCHIVE"
    cat "$BMUX_ARCHIVE.sha256"
    ls -lh "$BMUX_OUT_DIR/bmux"
fi

DEB_FILE=""
if [ "${BUILD_DEB:-0}" = "1" ]; then
    if ! command -v dpkg-deb >/dev/null 2>&1; then
        echo "error: dpkg-deb is required when BUILD_DEB=1" >&2
        exit 1
    fi
    DEB_STAGE="$ROOT_DIR/build/.deb-stage-${DEB_ARCH}"
    DEB_FILE="bloodterm-${VERSION}-${DEB_ARCH}.deb"
    DEB_PATH="$ROOT_DIR/build/$DEB_FILE"
    rm -rf "$DEB_STAGE" "$DEB_PATH" "$DEB_PATH.sha256"
    mkdir -p \
        "$DEB_STAGE/DEBIAN" \
        "$DEB_STAGE/usr/bin" \
        "$DEB_STAGE/usr/lib/bloodterm/lib" \
        "$DEB_STAGE/usr/share/applications" \
        "$DEB_STAGE/usr/share/icons/hicolor/scalable/apps" \
        "$DEB_STAGE/usr/share/doc/bloodterm/licenses"

    install -m 0755 "$OUT_DIR/bloodterm" "$DEB_STAGE/usr/lib/bloodterm/bloodterm"
    install -m 0755 "$OUT_DIR/lib/libwgpu_native.so" "$DEB_STAGE/usr/lib/bloodterm/lib/libwgpu_native.so"
    ln -s ../lib/bloodterm/bloodterm "$DEB_STAGE/usr/bin/bloodterm"

    install -m 0644 "$ROOT_DIR/assets/linux/bloodterm.desktop" "$DEB_STAGE/usr/share/applications/bloodterm.desktop"
    install -m 0644 "$ROOT_DIR/assets/icon/bloodterm.svg" "$DEB_STAGE/usr/share/icons/hicolor/scalable/apps/bloodterm.svg"
    install -m 0644 "$ROOT_DIR/LICENSE" "$DEB_STAGE/usr/share/doc/bloodterm/copyright"
    install -m 0644 "$ROOT_DIR/licenses/README.md" "$DEB_STAGE/usr/share/doc/bloodterm/licenses/README.md"
    install -m 0644 "$ROOT_DIR/licenses/BLOOD.md" "$DEB_STAGE/usr/share/doc/bloodterm/licenses/BLOOD.md"
    install -m 0644 "$ROOT_DIR/licenses/WGPU.md" "$DEB_STAGE/usr/share/doc/bloodterm/licenses/WGPU.md"

    INSTALLED_KB="$(du -sk "$DEB_STAGE/usr" | awk '{print $1}')"
    cat >"$DEB_STAGE/DEBIAN/control" <<EOF
Package: bloodterm
Version: ${VERSION}
Section: x11
Priority: optional
Architecture: ${DEB_ARCH}
Installed-Size: ${INSTALLED_KB}
Maintainer: aikhe <ikeandrie.ro@gmail.com>
Homepage: https://github.com/aikhe/bloodterm
Depends: libc6 (>= 2.35), libgcc-s1 (>= 12), libfontconfig1, libfreetype6, libharfbuzz0b, libvulkan1, libwayland-client0, libxkbcommon0, libxcb1, libxcb-xkb1, libxcb-randr0, libxcb-icccm4, libxcb-keysyms1
Description: Fast, native GPU-accelerated terminal emulator written in Blood
 Bloodterm is a native GPU-accelerated terminal emulator with tabs, splits,
 live settings, and themes.
EOF
    dpkg-deb --root-owner-group --build "$DEB_STAGE" "$DEB_PATH"
    rm -rf "$DEB_STAGE"
    (
        cd "$ROOT_DIR/build"
        sha256sum "$DEB_FILE" > "${DEB_FILE}.sha256"
    )
    echo "Packaged: $DEB_PATH"
    cat "$DEB_PATH.sha256"
fi

APPIMAGE_FILE=""
if [ "${BUILD_APPIMAGE:-0}" = "1" ]; then
    TOOL="${APPIMAGETOOL:-}"
    if [ -z "$TOOL" ] && command -v appimagetool >/dev/null 2>&1; then
        TOOL="$(command -v appimagetool)"
    fi
    if [ -z "$TOOL" ] && [ "${FETCH_APPIMAGETOOL:-0}" = "1" ]; then
        TOOL="$ROOT_DIR/build/.appimagetool-${APPIMAGE_ARCH}.AppImage"
        if [ ! -x "$TOOL" ] || ! echo "$APPIMAGETOOL_SHA256  $TOOL" | sha256sum -c - >/dev/null 2>&1; then
            echo "Downloading appimagetool ${APPIMAGETOOL_VERSION} (${APPIMAGE_ARCH})..."
            curl -fsSL "$APPIMAGETOOL_URL" -o "$TOOL"
            echo "$APPIMAGETOOL_SHA256  $TOOL" | sha256sum -c -
            chmod 0755 "$TOOL"
        fi
    fi
    if [ -z "$TOOL" ] || [ ! -x "$TOOL" ]; then
        echo "error: appimagetool not found; set APPIMAGETOOL or rerun with FETCH_APPIMAGETOOL=1" >&2
        exit 1
    fi

    APPDIR="$ROOT_DIR/build/.AppDir-${APPIMAGE_ARCH}"
    APPIMAGE_FILE="bloodterm-${VERSION}-${APPIMAGE_NAME_ARCH}.AppImage"
    APPIMAGE_PATH="$ROOT_DIR/build/$APPIMAGE_FILE"
    rm -rf "$APPDIR" "$APPIMAGE_PATH" "$APPIMAGE_PATH.sha256"
    mkdir -p \
        "$APPDIR/usr/bin" \
        "$APPDIR/usr/lib" \
        "$APPDIR/usr/share/applications" \
        "$APPDIR/usr/share/icons/hicolor/scalable/apps" \
        "$APPDIR/usr/share/doc/bloodterm/licenses"

    install -m 0755 "$OUT_DIR/bloodterm" "$APPDIR/usr/bin/bloodterm"
    install -m 0755 "$OUT_DIR/lib/libwgpu_native.so" "$APPDIR/usr/lib/libwgpu_native.so"
    if command -v patchelf >/dev/null 2>&1; then
        patchelf --set-rpath '$ORIGIN/../lib:$ORIGIN:/usr/local/lib' "$APPDIR/usr/bin/bloodterm"
    fi

    install -m 0644 "$ROOT_DIR/assets/linux/bloodterm.desktop" "$APPDIR/bloodterm.desktop"
    install -m 0644 "$ROOT_DIR/assets/linux/bloodterm.desktop" "$APPDIR/usr/share/applications/bloodterm.desktop"
    install -m 0644 "$ROOT_DIR/assets/icon/bloodterm.svg" "$APPDIR/bloodterm.svg"
    install -m 0644 "$ROOT_DIR/assets/icon/bloodterm.svg" "$APPDIR/usr/share/icons/hicolor/scalable/apps/bloodterm.svg"
    ln -sf bloodterm.svg "$APPDIR/.DirIcon"
    install -m 0644 "$ROOT_DIR/LICENSE" "$APPDIR/usr/share/doc/bloodterm/LICENSE"
    install -m 0644 "$ROOT_DIR/licenses/README.md" "$APPDIR/usr/share/doc/bloodterm/licenses/README.md"
    install -m 0644 "$ROOT_DIR/licenses/BLOOD.md" "$APPDIR/usr/share/doc/bloodterm/licenses/BLOOD.md"
    install -m 0644 "$ROOT_DIR/licenses/WGPU.md" "$APPDIR/usr/share/doc/bloodterm/licenses/WGPU.md"

    cat >"$APPDIR/AppRun" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
export LD_LIBRARY_PATH="$HERE/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$HERE/usr/bin/bloodterm" "$@"
EOF
    chmod 0755 "$APPDIR/AppRun"

    ARCH="$APPIMAGE_ARCH" APPIMAGE_EXTRACT_AND_RUN=1 "$TOOL" --no-appstream "$APPDIR" "$APPIMAGE_PATH"
    chmod 0755 "$APPIMAGE_PATH"
    rm -rf "$APPDIR"
    (
        cd "$ROOT_DIR/build"
        sha256sum "$APPIMAGE_FILE" > "${APPIMAGE_FILE}.sha256"
    )
    echo "Packaged: $APPIMAGE_PATH"
    cat "$APPIMAGE_PATH.sha256"
fi

if [ -n "${GITHUB_OUTPUT:-}" ]; then
    printf 'name=%s\narchive=%s\n' "$(basename -- "$OUT_DIR")" "$(basename -- "$ARCHIVE")" >> "$GITHUB_OUTPUT"
    if [ -n "$BMUX_ARCHIVE_FILE" ]; then
        printf 'bmux_name=%s\nbmux_archive=%s\n' "$(basename -- "$BMUX_OUT_DIR")" "$BMUX_ARCHIVE_FILE" >> "$GITHUB_OUTPUT"
    fi
    if [ -n "$DEB_FILE" ]; then printf 'deb=%s\n' "$DEB_FILE" >> "$GITHUB_OUTPUT"; fi
    if [ -n "$APPIMAGE_FILE" ]; then printf 'appimage=%s\n' "$APPIMAGE_FILE" >> "$GITHUB_OUTPUT"; fi
fi
