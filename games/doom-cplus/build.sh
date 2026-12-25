#!/usr/bin/env bash
# Build doom-cplus: the Modern C+ DOOM episode-one engine + SDL3 host.
#   Engine + host sources: src/doom_engine.cp, src/doom_engine.h, src/doom.cp
#   Window, input and audio output: SDL3 (pkg-config sdl3, or /opt/homebrew)
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS_BIN:-$HOME/.capy/work/cplus-sdk/bin/c+}"
if [ ! -x "$CPLUS" ]; then CPLUS="$(command -v c+ || true)"; fi
if [ -z "$CPLUS" ]; then echo "error: C+ compiler not found (set CPLUS_BIN)" >&2; exit 1; fi
if pkg-config --exists sdl3 2>/dev/null; then
  SDL_CFLAGS="$(pkg-config --cflags sdl3)"
  SDL_LIBS="$(pkg-config --libs sdl3)"
elif [ -d /opt/homebrew/include/SDL3 ]; then
  SDL_CFLAGS="-I/opt/homebrew/include"
  SDL_LIBS="-L/opt/homebrew/lib -lSDL3 -Wl,-rpath,/opt/homebrew/lib"
elif [ -d /usr/local/include/SDL3 ]; then
  SDL_CFLAGS="-I/usr/local/include"
  SDL_LIBS="-L/usr/local/lib -lSDL3 -Wl,-rpath,/usr/local/lib"
else
  echo "error: SDL3 not found. Install SDL3 (macOS: brew install sdl3; Linux: apt-get install libsdl3-dev)." >&2
  exit 1
fi
mkdir -p "$DIR/bin" "$DIR/dist"
# shellcheck disable=SC2086
"$CPLUS" build "$DIR/src/doom.cp" "$DIR/src/doom_engine.cp" \
  --release --default --no-werror --sanitize=none \
  -I"$DIR/src" $SDL_CFLAGS -o "$DIR/bin/doom-cplus" -- $SDL_LIBS -lm
echo "built $DIR/bin/doom-cplus"
if [ "$(uname -s)" = "Darwin" ]; then
  case "$(uname -m)" in
    arm64) DIST="$DIR/dist/doom-cplus-macos-arm64" ;;
    *) DIST="$DIR/dist/doom-cplus-macos-x86_64" ;;
  esac
  cp -f "$DIR/bin/doom-cplus" "$DIST"
  echo "copied $DIST"
fi
