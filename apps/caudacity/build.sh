#!/usr/bin/env bash
# Build caudacity (Modern C+, SDL3 window + miniaudio device/decoder).
#
#   ./build.sh [--release|--debug]
#
# Honors $CPLUS (C+ compiler) and $CPLUS_SDK_DIR (SDK root containing stdlib/
# and third_party/miniaudio). The miniaudio implementation object is compiled
# once with the host C compiler, exactly as upstream documents.
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$DIR"
MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
    -h | --help)
      sed -n '2,9p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *) echo "unknown option: $arg" >&2; exit 2 ;;
  esac
done

CPLUS="${CPLUS:-}"
if [[ -z "$CPLUS" ]]; then
  if [[ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.4.0-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi

SDK="${CPLUS_SDK_DIR:-$HOME/.capy/work/cplus-sdk-0.4.0}"
if [[ ! -f "$SDK/stdlib/audio.hp" || ! -f "$SDK/third_party/miniaudio/miniaudio_impl.c" ]]; then
  # Fall back to the SDK next to the compiler binary.
  CAND="$(cd "$(dirname "$CPLUS")/.." && pwd)"
  if [[ -f "$CAND/stdlib/audio.hp" && -f "$CAND/third_party/miniaudio/miniaudio_impl.c" ]]; then
    SDK="$CAND"
  else
    echo "error: C+ SDK stdlib/miniaudio not found under $SDK (set CPLUS_SDK_DIR)" >&2
    exit 1
  fi
fi

if pkg-config --exists sdl3 2>/dev/null; then
  SDL_CFLAGS="$(pkg-config --cflags sdl3)"
  SDL_LIBS="$(pkg-config --libs sdl3)"
elif [[ -f /opt/homebrew/include/SDL3/SDL.h ]]; then
  SDL_CFLAGS="-I/opt/homebrew/include"
  SDL_LIBS="-L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3"
elif [[ -f /usr/local/include/SDL3/SDL.h ]]; then
  SDL_CFLAGS="-I/usr/local/include"
  SDL_LIBS="-L/usr/local/lib -Wl,-rpath,/usr/local/lib -lSDL3"
elif [[ -f /usr/include/SDL3/SDL.h ]]; then
  SDL_CFLAGS="$(pkg-config --cflags sdl3 2>/dev/null || true)"
  SDL_LIBS="$(pkg-config --libs sdl3 2>/dev/null || echo -lSDL3)"
else
  echo "error: SDL3 not found. Install SDL3 (macOS: brew install sdl3; Linux: apt-get install libsdl3-dev)." >&2
  exit 1
fi

CC="${CC:-clang}"
if ! command -v "$CC" >/dev/null 2>&1; then
  CC="cc"
fi

OS="$(uname -s)"
ARCH="$(uname -m)"
if [[ "$OS" == "Darwin" ]]; then
  MINI_LIBS="-framework CoreAudio -framework AudioToolbox -framework CoreFoundation"
  PLATFORM="macos-arm64"
  [[ "$ARCH" == "x86_64" ]] && PLATFORM="macos-x86_64"
else
  MINI_LIBS="-ldl -lpthread"
  PLATFORM="linux-x86_64"
  [[ "$ARCH" == "aarch64" ]] && PLATFORM="linux-aarch64"
fi

mkdir -p "$DIR/bin" "$DIR/dist"
# shellcheck disable=SC2086
"$CC" -c -O2 -I"$SDK/third_party/miniaudio" "$SDK/third_party/miniaudio/miniaudio_impl.c" \
  -o "$DIR/bin/miniaudio_impl.o"

if [[ "$MODE" == "--release" ]]; then
  BUILD_FLAGS="--release"
else
  BUILD_FLAGS="--debug"
fi
# shellcheck disable=SC2086
"$CPLUS" build "$DIR/src/main.cp" $BUILD_FLAGS --sanitize=none --no-werror \
  -I"$DIR/src" -I"$SDK" -I"$SDK/third_party/miniaudio" $SDL_CFLAGS \
  -o "$DIR/bin/caudacity" -- "$DIR/bin/miniaudio_impl.o" $SDL_LIBS $MINI_LIBS -lm

if [[ "$MODE" == "--release" ]]; then
  cp "$DIR/bin/caudacity" "$DIR/dist/caudacity-$PLATFORM"
  echo "built $DIR/dist/caudacity-$PLATFORM"
else
  echo "built $DIR/bin/caudacity (debug)"
fi
