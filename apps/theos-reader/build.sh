#!/usr/bin/env bash
# Build theos-reader (C+ reader with an SDL3 window/UI).
# macOS: also compiles the native menu-bar shim and links Cocoa.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="$HOME/.capy/work/cplus-sdk-0.4.0"
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"
CC="${CC:-clang}"

mkdir -p "$HERE/bin"

SDL_CFLAGS=""
SDL_LIBS=""
if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists sdl3 2>/dev/null; then
  SDL_CFLAGS="$(pkg-config --cflags sdl3)"
  SDL_LIBS="$(pkg-config --libs sdl3)"
fi
if [ -z "$SDL_LIBS" ]; then
  if [ -d /opt/homebrew/include ]; then
    SDL_CFLAGS="-I/opt/homebrew/include"
    SDL_LIBS="-L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3"
  else
    SDL_LIBS="-lSDL3"
  fi
fi

if [ "$(uname -s)" = "Darwin" ]; then
  MIN_OS="${MACOSX_DEPLOYMENT_TARGET:-13.0}"
  "$CC" -c -fobjc-arc -O2 -mmacosx-version-min="$MIN_OS" -Wall -Wextra \
    "$HERE/src/theos_menu.m" -o "$HERE/bin/theos_menu.o"
  "$CPLUS" "$HERE/src/theos_core.cp" --release --sanitize=none --no-werror \
    -I"$SDK" $SDL_CFLAGS -o "$HERE/bin/theos-reader" -- \
    "$HERE/bin/theos_menu.o" -framework Cocoa -framework AppKit -framework Foundation \
    -lz $SDL_LIBS -Wno-unused-command-line-argument
  case "$(uname -m)" in
    arm64)
      mkdir -p "$HERE/dist"
      cp "$HERE/bin/theos-reader" "$HERE/dist/theos-reader-macos-arm64"
      ;;
  esac
else
  "$CPLUS" "$HERE/src/theos_core.cp" --release --sanitize=none --no-werror \
    -I"$SDK" $SDL_CFLAGS -o "$HERE/bin/theos-reader" -- \
    -lz $SDL_LIBS -Wno-unused-command-line-argument
fi

echo "built $HERE/bin/theos-reader"
