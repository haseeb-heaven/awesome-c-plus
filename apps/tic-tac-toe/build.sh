#!/usr/bin/env bash
# Build tic-tac-toe natively (SDL3 window + headless --selftest/--frames).
#   Browser build: web/build-wasm.sh (same src/game.hp core).
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS_BIN:-$HOME/.capy/work/cplus-sdk/bin/c+}"
if [ ! -x "$CPLUS" ]; then CPLUS="$(command -v c+ || true)"; fi
if [ -z "$CPLUS" ]; then echo "error: C+ compiler not found (set CPLUS_BIN)" >&2; exit 1; fi
mkdir -p "$DIR/bin"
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
# shellcheck disable=SC2086
"$CPLUS" build "$DIR/src/main.cp" --release --sanitize=none --no-werror $SDL_CFLAGS -o "$DIR/bin/tic-tac-toe" -- $SDL_LIBS -lm
case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$DIR/dist"
    cp "$DIR/bin/tic-tac-toe" "$DIR/dist/tic-tac-toe-macos-arm64"
    ;;
esac
echo "built $DIR/bin/tic-tac-toe"
