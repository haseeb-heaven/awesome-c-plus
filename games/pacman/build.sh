#!/usr/bin/env bash
# Build pacman natively (SDL3 window + C+ audio via miniaudio, src/main.cp).
#   Browser build: web/build-wasm.sh pacman (same src/game.hp).
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS_BIN:-$HOME/.capy/work/cplus-sdk/bin/c+}"
if [ ! -x "$CPLUS" ]; then CPLUS="$(command -v c+ || true)"; fi
if [ -z "$CPLUS" ]; then echo "error: C+ compiler not found (set CPLUS_BIN)" >&2; exit 1; fi
SDKDIR="$(cd "$(dirname "$CPLUS")/.." && pwd)"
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
MINIAUDIO="${MINIAUDIO_DIR:-$SDKDIR/third_party/miniaudio}"
EXTRA_LIBS=""
if [ -f "$MINIAUDIO/miniaudio.h" ]; then
  if [ ! -f "$DIR/build/miniaudio.o" ] || [ "$MINIAUDIO/miniaudio_impl.c" -nt "$DIR/build/miniaudio.o" ]; then
    clang -c "$MINIAUDIO/miniaudio_impl.c" -O2 -I"$MINIAUDIO" -o "$DIR/build/miniaudio.o"
  fi
  case "$(uname -s)" in
    Darwin) EXTRA_LIBS="-framework CoreAudio -framework AudioToolbox -framework CoreFoundation" ;;
    Linux) EXTRA_LIBS="-lpthread -ldl -lm" ;;
  esac
  AUDIO_FLAGS="-I$MINIAUDIO"
  AUDIO_OBJS="$DIR/build/miniaudio.o"
else
  echo "warning: miniaudio not found at $MINIAUDIO — building without native audio (set MINIAUDIO_DIR)" >&2
  AUDIO_FLAGS="-DPAC_NO_AUDIO=1"
  AUDIO_OBJS=""
fi
# shellcheck disable=SC2086
"$CPLUS" build "$DIR/src/main.cp" --release --sanitize=none --no-werror $SDL_CFLAGS $AUDIO_FLAGS -o "$DIR/bin/pacman" -- $AUDIO_OBJS $SDL_LIBS $EXTRA_LIBS -lm
echo "built $DIR/bin/pacman"
