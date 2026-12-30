#!/usr/bin/env bash
# Build pixel-studio (Modern C+ SDL3 GUI) on macOS / Linux.
#   Needs: C+ 0.4.0-alpha, SDL3, clang (for the vendored stb object), pkg-config.
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$DIR/../.." && pwd)"
CPLUS="${CPLUS_BIN:-$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+}"
if [ ! -x "$CPLUS" ]; then CPLUS="$(command -v c+ || true)"; fi
if [ -z "$CPLUS" ]; then echo "error: C+ compiler not found (set CPLUS_BIN)" >&2; exit 1; fi
SDK="${CPLUS_SDK_DIR:-$HOME/.capy/work/cplus-sdk-0.4.0}"
STB_DIR="$SDK/third_party/stb"
if [ ! -f "$STB_DIR/stb_truetype.h" ]; then echo "error: stb headers not found in $STB_DIR" >&2; exit 1; fi
CLANG="${CLANG:-clang}"
if pkg-config --exists sdl3 2>/dev/null; then
  SDL_CFLAGS="$(pkg-config --cflags sdl3)"
  SDL_LIBS="$(pkg-config --libs sdl3)"
elif [ -d /opt/homebrew/include/SDL3 ]; then
  SDL_CFLAGS="-I/opt/homebrew/include"
  SDL_LIBS="-L/opt/homebrew/lib -lSDL3 -Wl,-rpath,/opt/homebrew/lib"
else
  echo "error: SDL3 not found (macOS: brew install sdl3; Linux: apt-get install libsdl3-dev)" >&2
  exit 1
fi
mkdir -p "$DIR/bin" "$DIR/build"
STB_OBJ="$DIR/build/stb_impl.o"
if [ ! -f "$STB_OBJ" ] || [ "$STB_DIR/stb_impl.c" -nt "$STB_OBJ" ]; then
  "$CLANG" -O2 -c "$STB_DIR/stb_impl.c" -I"$STB_DIR" -o "$STB_OBJ"
fi
# shellcheck disable=SC2086
"$CPLUS" "$DIR/src/main.cp" --release --sanitize=none --no-werror \
  -I"$ROOT/apps/common" -I"$STB_DIR" $SDL_CFLAGS -o "$DIR/bin/pixel-studio" -- \
  "$STB_OBJ" $SDL_LIBS -lm
case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$DIR/dist"
    cp "$DIR/bin/pixel-studio" "$DIR/dist/pixel-studio-macos-arm64"
    ;;
esac
echo "built $DIR/bin/pixel-studio"
