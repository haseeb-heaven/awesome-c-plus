#!/usr/bin/env bash
# Build last-drop.
#   Window + input: SDL3 through the Modern C+ Stage class (src/stage.hp).
#   Audio: C+ stdlib/audio.hp over miniaudio (third_party/miniaudio).
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS_BIN:-$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+}"
if [ ! -x "$CPLUS" ]; then CPLUS="$(command -v c+ || true)"; fi
if [ -z "$CPLUS" ]; then echo "error: C+ compiler not found (set CPLUS_BIN)" >&2; exit 1; fi
mkdir -p "$DIR/bin" "$DIR/build"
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
MINIAUDIO="${MINIAUDIO_DIR:-$HOME/.capy/work/cplus-sdk-0.4.0/third_party/miniaudio}"
if [ ! -f "$MINIAUDIO/miniaudio.h" ]; then
  echo "error: miniaudio not found at $MINIAUDIO (set MINIAUDIO_DIR)" >&2
  exit 1
fi
if [ ! -f "$DIR/build/miniaudio.o" ] || [ "$MINIAUDIO/miniaudio_impl.c" -nt "$DIR/build/miniaudio.o" ]; then
  clang -c "$MINIAUDIO/miniaudio_impl.c" -O2 -I"$MINIAUDIO" -o "$DIR/build/miniaudio.o"
fi
EXTRA_LIBS=""
case "$(uname -s)" in
  Darwin) EXTRA_LIBS="-framework CoreAudio -framework AudioToolbox -framework CoreFoundation" ;;
  Linux) EXTRA_LIBS="-lpthread -ldl -lm" ;;
esac
# shellcheck disable=SC2086
"$CPLUS" "$DIR/src/main.cp" --release --sanitize=none --no-werror $SDL_CFLAGS -I"$MINIAUDIO" -o "$DIR/bin/last-drop" -- "$DIR/build/miniaudio.o" $SDL_LIBS $EXTRA_LIBS -lm
echo "built $DIR/bin/last-drop"
