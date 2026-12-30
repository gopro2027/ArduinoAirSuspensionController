#!/usr/bin/env bash
# Build the controller UI to WebAssembly for the oasman website's live demo.
#
#   tools/ui_preview/web/build.sh [outdir]
#
# Output (default web/build/dist): oasman-ui.mjs + oasman-ui.wasm.
#
# Needs emscripten. If emcc is not on PATH this falls back to the pinned emscripten/emsdk Docker
# image, which is the usual route on Windows -- no emsdk, cmake or make install required.
set -euo pipefail

# LVGL to compile against. platformio.ini asks for `lvgl/lvgl@^9.4.0`, which both the PlatformIO
# registry and GitHub currently resolve to 9.6.1, so this matches what the firmware really builds
# with. It is pinned rather than floating because a wasm artifact gets committed to the website:
# the version it was built from has to be knowable after the fact. Bump deliberately.
LVGL_TAG="${LVGL_TAG:-v9.6.1}"
EMSDK_IMAGE="${EMSDK_IMAGE:-emscripten/emsdk:7.0.5}"

WEB_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FW_ROOT="$(cd "$WEB_DIR/../../../.." && pwd)"          # repo root, above Wireless_Controller
BUILD_DIR="$WEB_DIR/build"
OUT_DIR="${1:-$BUILD_DIR/dist}"
LVGL_DIR="${LVGL_DIR:-$BUILD_DIR/lvgl}"

mkdir -p "$BUILD_DIR"

if [ ! -d "$LVGL_DIR/.git" ] && [ ! -f "$LVGL_DIR/lvgl.h" ]; then
  echo "==> cloning LVGL $LVGL_TAG"
  rm -rf "$LVGL_DIR"
  git clone --depth 1 --branch "$LVGL_TAG" https://github.com/lvgl/lvgl.git "$LVGL_DIR"
fi

# Paths handed to cmake must be valid inside whichever environment runs it.
run_build() {
  local root="$1" lvgl="$2" out="$3"
  emcmake cmake -S "$root/Wireless_Controller/tools/ui_preview/web" \
                -B "$root/Wireless_Controller/tools/ui_preview/web/build/cmake" \
                -DCMAKE_BUILD_TYPE=Release \
                -DLVGL_DIR="$lvgl"
  cmake --build "$root/Wireless_Controller/tools/ui_preview/web/build/cmake" -j"$(nproc 2>/dev/null || echo 4)"
  mkdir -p "$out"
  cp "$root/Wireless_Controller/tools/ui_preview/web/build/cmake/oasman-ui.mjs" \
     "$root/Wireless_Controller/tools/ui_preview/web/build/cmake/oasman-ui.wasm" "$out/"
}

if command -v emcc >/dev/null 2>&1; then
  echo "==> building with local emcc ($(emcc --version | head -1))"
  run_build "$FW_ROOT" "$LVGL_DIR" "$OUT_DIR"
else
  echo "==> emcc not found; building in $EMSDK_IMAGE"
  command -v docker >/dev/null 2>&1 || {
    echo "error: neither emcc nor docker is available" >&2; exit 1; }
  # The whole repo is mounted at /src so the firmware tree and its LVGL checkout keep the same
  # relative layout they have on the host; cmake paths then resolve identically either way.
  #
  # Git Bash rewrites anything that looks like a unix path in an argument to a Windows program, so
  # a bare "/c/foo:/src" reaches docker as garbage and "-w /src" becomes "C:/Program Files/Git/src".
  # cygpath gives docker the Windows path it wants, and MSYS2_ARG_CONV_EXCL stops the rewrite.
  mount="$FW_ROOT"
  if command -v cygpath >/dev/null 2>&1; then mount="$(cygpath -m "$FW_ROOT")"; fi
  MSYS2_ARG_CONV_EXCL='*' MSYS_NO_PATHCONV=1 \
  docker run --rm -v "$mount:/src" -w /src "$EMSDK_IMAGE" bash -lc "
    set -euo pipefail
    emcmake cmake -S /src/Wireless_Controller/tools/ui_preview/web \
                  -B /src/Wireless_Controller/tools/ui_preview/web/build/cmake \
                  -DCMAKE_BUILD_TYPE=Release \
                  -DLVGL_DIR=/src/Wireless_Controller/tools/ui_preview/web/build/lvgl
    cmake --build /src/Wireless_Controller/tools/ui_preview/web/build/cmake -j\$(nproc)
  "
  mkdir -p "$OUT_DIR"
  cp "$BUILD_DIR/cmake/oasman-ui.mjs" "$BUILD_DIR/cmake/oasman-ui.wasm" "$OUT_DIR/"
fi

echo
echo "==> built into $OUT_DIR"
for f in "$OUT_DIR"/oasman-ui.*; do
  printf '    %-18s %8s raw  %8s gzipped\n' "$(basename "$f")" \
    "$(wc -c < "$f")" "$(gzip -9 -c "$f" | wc -c)"
done
