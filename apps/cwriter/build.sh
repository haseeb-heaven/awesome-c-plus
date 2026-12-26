#!/usr/bin/env bash
# Build cwriter (C+ rich-text document editor: core + paginated layout + SDL3 GUI).
# Each .cp source is lowered to an object with c+ and linked with clang so the
# build is incremental.
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS:-c+}"
if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
  SDK="${CPLUS_SDK_DIR:-$HOME/.capy/work/cplus-sdk-0.4.0}"
else
  SDK="${CPLUS_SDK_DIR:-$HOME/.capy/work/cplus-sdk}"
fi
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS_BIN="$(command -v "$CPLUS" || true)"
if [ -z "$CPLUS_BIN" ]; then
  echo "cwriter: C+ compiler not found (set CPLUS or CPLUS_SDK_DIR)" >&2
  exit 1
fi
CPLUS_REAL="$(cd "$(dirname "$CPLUS_BIN")" && pwd)/$(basename "$CPLUS_BIN")"
# SDK root is the parent of the directory that holds c+ when it lives in a SDK.
if [ ! -d "$SDK/lib" ] || [ ! -f "$SDK/third_party/stb/stb_truetype.h" ]; then
  CAND="$(cd "$(dirname "$CPLUS_REAL")/.." && pwd)"
  if [ -f "$CAND/third_party/stb/stb_truetype.h" ]; then SDK="$CAND"; fi
fi
MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
  esac
done

STB="$SDK/third_party/stb"
if [ ! -f "$STB/stb_truetype.h" ]; then
  echo "cwriter: missing stb headers at $STB (set CPLUS_SDK_DIR)" >&2
  exit 1
fi

SDL_CFLAGS=""
SDL_LIBS=""
SDL_RPATH=""
if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists sdl3 2>/dev/null; then
  SDL_CFLAGS="$(pkg-config --cflags sdl3)"
  SDL_LIBS="$(pkg-config --libs sdl3)"
elif [ -d /opt/homebrew/include/SDL3 ]; then
  SDL_CFLAGS="-I/opt/homebrew/include"
  SDL_LIBS="-L/opt/homebrew/lib -lSDL3"
  SDL_RPATH="-Wl,-rpath,/opt/homebrew/lib"
elif [ -d /usr/include/SDL3 ]; then
  SDL_LIBS="-lSDL3"
elif [ -d /usr/local/include/SDL3 ]; then
  SDL_CFLAGS="-I/usr/local/include"
  SDL_LIBS="-L/usr/local/lib -lSDL3"
  SDL_RPATH="-Wl,-rpath,/usr/local/lib"
fi

mkdir -p "$PROJECT_DIR/bin" "$PROJECT_DIR/build"
CC="${CC:-$(command -v clang || command -v cc)}"

if [ ! -f "$PROJECT_DIR/build/stb_impl.o" ] || [ "$STB/stb_impl.c" -nt "$PROJECT_DIR/build/stb_impl.o" ]; then
  "$CC" -c -O2 -I"$STB" "$STB/stb_impl.c" -o "$PROJECT_DIR/build/stb_impl.o"
fi

OBJS=""
for name in cwriter_core cwriter_io cwriter_layout cwriter_render cwriter_mem main; do
  src="$PROJECT_DIR/src/$name.cp"
  obj="$PROJECT_DIR/build/$name.o"
  OBJS="$OBJS $obj"
  if [ ! -f "$obj" ] || [ "$src" -nt "$obj" ] || [ "$PROJECT_DIR/src/cwriter.h" -nt "$obj" ] || [ "$CPLUS_REAL" -nt "$obj" ]; then
    "$CPLUS" "$src" "$MODE" --default --sanitize=none --no-werror \
      -I"$PROJECT_DIR/src" -I"$STB" $SDL_CFLAGS -c -o "$obj"
  fi
done

# shellcheck disable=SC2086
"$CC" $OBJS "$PROJECT_DIR/build/stb_impl.o" $SDL_LIBS $SDL_RPATH \
  "$SDK/lib/libcplus_runtime.a" -lm -o "$PROJECT_DIR/bin/cwriter"

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$PROJECT_DIR/dist"
    cp "$PROJECT_DIR/bin/cwriter" "$PROJECT_DIR/dist/cwriter-macos-arm64"
    ;;
esac

echo "bin/cwriter"
