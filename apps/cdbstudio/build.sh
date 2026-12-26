#!/usr/bin/env bash
# Build cdbstudio (C+ desktop database studio) with SDL3 + system SQLite.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
cd "$HERE"
SDK="${CPLUS_SDK_DIR:-$HOME/.capy/work/cplus-sdk-0.4.0}"
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"

MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
  esac
done

# SDL3 is expected under /opt/homebrew on macOS or the standard prefixes on Linux.
SDL_INC=""
SDL_LIB_DIR=""
for prefix in /opt/homebrew /usr/local /usr; do
  if [ -f "$prefix/include/SDL3/SDL.h" ]; then
    SDL_INC="-I$prefix/include"
    SDL_LIB_DIR="$prefix/lib"
    break
  fi
done
if [ -z "$SDL_INC" ]; then
  echo "cdbstudio: SDL3 headers not found (install sdl3, e.g. brew install sdl3)" >&2
  exit 1
fi
SDL_LDFLAGS="-L$SDL_LIB_DIR -Wl,-rpath,$SDL_LIB_DIR -lSDL3"

mkdir -p "$HERE/bin"
"$CPLUS" build "$HERE/src/cdbstudio.cp" "$MODE" --sanitize=none --no-werror \
  -I"$SDK" -I"$HERE/src" $SDL_INC -o "$HERE/bin/cdbstudio" -- \
  $SDL_LDFLAGS -lsqlite3 -Wno-unused-command-line-argument

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$HERE/dist"
    cp "$HERE/bin/cdbstudio" "$HERE/dist/cdbstudio-macos-arm64"
    ;;
  Linux-x86_64)
    mkdir -p "$HERE/dist"
    cp "$HERE/bin/cdbstudio" "$HERE/dist/cdbstudio-linux-x86_64"
    ;;
esac

echo "bin/cdbstudio"
