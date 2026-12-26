#!/usr/bin/env bash
# Build cgimp (C+ raster image editor: headless CLI + SDL3 GUI) on macOS / Linux.
#
# Usage: apps/cgimp/build.sh [--release|--debug]
# Requires the C+ toolchain (c+ 0.4.0-alpha), clang for the stb_image C object,
# and SDL3 development files (Homebrew: /opt/homebrew, Linux: pkg-config sdl3).
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
    -h | --help)
      sed -n '2,8p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      echo "cgimp build: unknown option '$arg'" >&2
      exit 2
      ;;
  esac
done

CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
  elif [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "cgimp build: C+ compiler not found (install c+ 0.4.0-alpha or set CPLUS=/path/to/c+)" >&2
    exit 1
  fi
fi
SDK="${CPLUS_SDK_DIR:-$( [ -d "$HOME/.capy/work/cplus-sdk-0.4.0" ] && echo "$HOME/.capy/work/cplus-sdk-0.4.0" || echo "$HOME/.capy/work/cplus-sdk" )}"
CLANG="${CLANG:-clang}"

# Locate SDL3 (Homebrew on macOS, pkg-config elsewhere).
SDL3_CFLAGS=""
SDL3_LIBS=""
if [ -d /opt/homebrew/include/SDL3 ]; then
  SDL3_CFLAGS="-I/opt/homebrew/include"
  SDL3_LIBS="-L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3"
elif pkg-config --exists sdl3 2>/dev/null; then
  SDL3_CFLAGS="$(pkg-config --cflags sdl3)"
  SDL3_LIBS="$(pkg-config --libs sdl3)"
else
  echo "cgimp build: SDL3 not found (macOS: brew install sdl3; Linux: install libsdl3-dev)" >&2
  exit 1
fi

# Find the C+ SDK's vendored stb headers so the image codec object can be built
# and the .cp translation unit can include them.
STB_DIR=""
for cand in "$SDK/third_party/stb" "$(dirname "$CPLUS")/../third_party/stb" /opt/homebrew/include; do
  if [ -f "$cand/stb_image.h" ] && [ -f "$cand/stb_image_write.h" ]; then
    STB_DIR="$cand"
    break
  fi
done
if [ -z "$STB_DIR" ]; then
  echo "cgimp build: stb_image.h not found (expected in \$CPLUS_SDK_DIR/third_party/stb)" >&2
  exit 1
fi

mkdir -p "$PROJECT_DIR/bin" "$PROJECT_DIR/build"

# 1. Compile the vendored stb_image / stb_image_write implementation once.
STB_OBJ="$PROJECT_DIR/build/stb_impl.o"
STB_SRC="$STB_DIR/stb_impl.c"
if [ ! -f "$STB_SRC" ]; then
  # No prebuilt stb_impl.c: generate one that only needs the two headers.
  STB_SRC="$PROJECT_DIR/build/stb_impl_gen.c"
  cat > "$STB_SRC" <<'EOF'
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#include "stb_image.h"
#include "stb_image_write.h"
EOF
fi
"$CLANG" -O2 -c "$STB_SRC" -I"$STB_DIR" -o "$STB_OBJ"

# 2. Compile cgimp (C+ safe mode by default: no --legacy-c).
# shellcheck disable=SC2086
"$CPLUS" "$PROJECT_DIR/src/cgimp.cp" "$MODE" --default --no-werror --sanitize=none \
  -I"$PROJECT_DIR/src" -I"$STB_DIR" $SDL3_CFLAGS \
  -o "$PROJECT_DIR/bin/cgimp" -- \
  "$STB_OBJ" $SDL3_LIBS -lm -Wno-unused-command-line-argument

echo "built bin/cgimp"

if [ "$MODE" = "--release" ]; then
  case "$(uname -s)-$(uname -m)" in
    Darwin-arm64)
      mkdir -p "$PROJECT_DIR/dist"
      cp "$PROJECT_DIR/bin/cgimp" "$PROJECT_DIR/dist/cgimp-macos-arm64"
      echo "copied dist/cgimp-macos-arm64"
      ;;
  esac
fi

echo "$PROJECT_DIR/bin/cgimp"
