#!/usr/bin/env bash
# Build crow-flock.
#   Window + input: SDL3 through the Modern C+ Stage class (src/stage.hp).
#   Headless modes (--frames / --selftest / --bench) never open a window.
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
"$CPLUS" build "$DIR/src/main.cp" --release --no-werror -ffp-contract=off $SDL_CFLAGS -o "$DIR/bin/crow-flock" -- $SDL_LIBS -lm
echo "built $DIR/bin/crow-flock"

# Optional WebAssembly target: freestanding core (clang --target=wasm32).
if clang --target=wasm32 -x c -O2 -ffp-contract=off -nostdlib -Wl,--no-entry -Wl,--initial-memory=2097152 \
        -Wl,--max-memory=16777216 -o "$DIR/bin/flock.wasm" "$DIR/wasm/flock_wasm.cp" 2>/dev/null; then
  echo "built $DIR/bin/flock.wasm"
else
  echo "note: wasm32 target unavailable in this clang; skipped bin/flock.wasm"
fi
