#!/usr/bin/env bash
# Build cblender (C+ 3D modelling and rendering app).
#   Window + input: SDL3.  PNG output: zlib.
#   Headless commands (--selftest, render, viewport, script, bench) never open a window.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
cd "$HERE"
CPLUS="${CPLUS_BIN:-$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+}"
if [ ! -x "$CPLUS" ]; then CPLUS="$(command -v c+ || true)"; fi
if [ -z "$CPLUS" ]; then
  echo "error: C+ compiler not found. Install c+ 0.4.0-alpha or set CPLUS_BIN=/path/to/c+" >&2
  exit 1
fi

if pkg-config --exists sdl3 2>/dev/null; then
  SDL_CFLAGS="$(pkg-config --cflags sdl3)"
  SDL_LIBS="$(pkg-config --libs sdl3)"
elif [ -d /opt/homebrew/include/SDL3 ]; then
  SDL_CFLAGS="-I/opt/homebrew/include"
  SDL_LIBS="-L/opt/homebrew/lib -lSDL3 -Wl,-rpath,/opt/homebrew/lib"
else
  echo "error: SDL3 not found. Install SDL3 (macOS: brew install sdl3; Linux: apt-get install libsdl3-dev)." >&2
  exit 1
fi

ZLIBS="-lz"
EXTRA=""
[ "$(uname -s)" = "Linux" ] && EXTRA="-lm"

mkdir -p "$HERE/bin"
# shellcheck disable=SC2086
"$CPLUS" build "$HERE/src/main.cp" --release --sanitize=none --no-werror $SDL_CFLAGS -o "$HERE/bin/cblender" -- $SDL_LIBS $ZLIBS $EXTRA

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$HERE/dist"
    cp "$HERE/bin/cblender" "$HERE/dist/cblender-macos-arm64"
    ;;
  Darwin-x86_64)
    mkdir -p "$HERE/dist"
    cp "$HERE/bin/cblender" "$HERE/dist/cblender-macos-x86_64"
    ;;
  Linux-x86_64)
    mkdir -p "$HERE/dist"
    cp "$HERE/bin/cblender" "$HERE/dist/cblender-linux-x86_64"
    ;;
esac

echo "built $HERE/bin/cblender"
