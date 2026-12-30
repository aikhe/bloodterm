#!/usr/bin/env bash
# Builds and packages Bloodterm + bmux for Linux x86-64 into build/bloodterm-<version>-linux-x64.tar.gz.
#
# Environment variables (all optional):
#   BLOOD_BIN        Path to `blood` executable (default: `blood` on PATH)
#   BLOOD_CC         C compiler (Clang 19+ required for pkg/ui's #embed shaders)
#   BLOOD_CPU        Target CPU microarchitecture (default: `generic` for broad x86-64 compatibility)
#   WGPU_NATIVE_DIR  Directory containing `include/webgpu/webgpu.h` and `lib/libwgpu_native.so`
#                    (auto-detected in /usr/local or downloaded if missing when FETCH_WGPU=1)
#   FETCH_WGPU       Set to 1 to download pinned wgpu-native v29.0.1.1 into build/.wgpu-native
#   DEV_BUILD        Set to 1 for faster `--dev` builds

set -euo pipefail

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

VERSION="${VERSION:-$(sed -nE 's/^priv const dm_VERSION: str = "([^"]+)"$/\1/p' "$ROOT_DIR/src/cli/args.blood")}"
if [ -z "$VERSION" ]; then
    echo "error: could not read dm_VERSION from src/cli/args.blood" >&2
    exit 1
fi
PACKAGE_NAME="bloodterm-${VERSION}-linux-x64"
BLOOD_BIN="${BLOOD_BIN:-blood}"
export BLOOD_CPU="${BLOOD_CPU:-generic}"
OUT_DIR="${OUT_DIR:-$ROOT_DIR/build/$PACKAGE_NAME}"
ARCHIVE="$ROOT_DIR/build/$(basename -- "$OUT_DIR").tar.gz"
WGPU_VERSION="v29.0.1.1"
WGPU_SHA256="95a4d90c071005a98d03eab348beaa6b07e16eb00d1dcdb9f8348f75eb97ec5a"
WGPU_ZIP_URL="https://github.com/gfx-rs/wgpu-native/releases/download/${WGPU_VERSION}/wgpu-linux-x86_64-release.zip"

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

locate_wgpu() {
    local d
    for d in "${WGPU_NATIVE_DIR:-}" "$ROOT_DIR/build/.wgpu-native" "/usr/local" "/usr"; do
        [ -n "$d" ] || continue
        if [ -f "$d/include/webgpu/webgpu.h" ] && [ -f "$d/lib/libwgpu_native.so" ]; then
            printf '%s' "$d"
            return 0
        fi
    done
    return 1
}

WGPU_DIR="$(locate_wgpu || true)"
if [ -z "$WGPU_DIR" ] && [ "${FETCH_WGPU:-0}" = "1" ]; then
    WGPU_DIR="$ROOT_DIR/build/.wgpu-native"
    mkdir -p "$WGPU_DIR"
    tmp_zip="$ROOT_DIR/build/wgpu-linux-x86_64-release.zip"
    echo "Downloading wgpu-native ${WGPU_VERSION}..."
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
# compiler wrapper whenever wgpu-native lives outside /usr/local or /usr.
WRAPPER_CC=""
cleanup() {
    if [ -n "$WRAPPER_CC" ] && [ -f "$WRAPPER_CC" ]; then
        rm -f "$WRAPPER_CC"
    fi
}
trap cleanup EXIT

if [ "$WGPU_DIR" != "/usr" ] && [ "$WGPU_DIR" != "/usr/local" ]; then
    mkdir -p "$ROOT_DIR/build"
    WRAPPER_CC="$ROOT_DIR/build/.bloodterm-cc-wrapper.sh"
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
    exec "$REAL_CC" -isystem "$WGPU_DIR/include" "\$@"
else
    exec "$REAL_CC" -isystem "$WGPU_DIR/include" -L"$WGPU_DIR/lib" "\$@"
fi
EOF
    chmod +x "$WRAPPER_CC"
    export BLOOD_CC="$WRAPPER_CC"
else
    export BLOOD_CC="$REAL_CC"
fi

BUILD_FLAGS=()
if [ "${DEV_BUILD:-0}" = "1" ]; then
    BUILD_FLAGS+=(--dev)
fi

rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR/lib" "$OUT_DIR/licenses"

echo "Building bloodterm with BLOOD_CC=$REAL_CC (wgpu-native: $WGPU_DIR)..."
"$BLOOD_BIN" build "${BUILD_FLAGS[@]}" bloodterm.main -o "$OUT_DIR/bloodterm"

echo "Building bmux..."
"$BLOOD_BIN" build "${BUILD_FLAGS[@]}" bmux_cli.main -o "$OUT_DIR/bmux"

cp -L "$WGPU_DIR/lib/libwgpu_native.so" "$OUT_DIR/lib/libwgpu_native.so"
chmod 0755 "$OUT_DIR/bloodterm" "$OUT_DIR/bmux" "$OUT_DIR/lib/libwgpu_native.so"

if command -v patchelf >/dev/null 2>&1; then
    patchelf --set-rpath '$ORIGIN/lib:$ORIGIN:/usr/local/lib' "$OUT_DIR/bloodterm"
else
    echo "warning: patchelf not found; bundled lib/libwgpu_native.so will require LD_LIBRARY_PATH or /usr/local/lib" >&2
fi

if command -v ldd >/dev/null 2>&1; then
    if ldd "$OUT_DIR/bloodterm" | grep -q "not found"; then
        echo "error: unresolved shared library dependencies in $OUT_DIR/bloodterm:" >&2
        ldd "$OUT_DIR/bloodterm" >&2
        exit 1
    fi
fi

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
tar -C "$ROOT_DIR/build" -czf "$ARCHIVE" "$(basename -- "$OUT_DIR")"
(
    cd "$ROOT_DIR/build"
    sha256sum "$(basename -- "$ARCHIVE")" > "$(basename -- "$ARCHIVE").sha256"
)

echo "Packaged: $ARCHIVE"
cat "$ARCHIVE.sha256"
if [ -n "${GITHUB_OUTPUT:-}" ]; then
    printf 'name=%s\narchive=%s\n' "$(basename -- "$OUT_DIR")" "$(basename -- "$ARCHIVE")" >> "$GITHUB_OUTPUT"
fi
