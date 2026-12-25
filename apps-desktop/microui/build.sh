#!/usr/bin/env bash
# Build the microui GUI app (SDL3) with the C+ compiler.
set -euo pipefail
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.3.3-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi
SDK="${CPLUS_SDK_DIR:-$(cd "$(dirname "$CPLUS")/.." && pwd)}"
MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
  esac
done
CC="${CC:-clang}"
have_pkg() { command -v pkg-config >/dev/null 2>&1 && pkg-config --exists "$1"; }
SDL_EXTRA=""
if [ "$(uname -s)" = "Darwin" ]; then
  SDL_EXTRA="-framework Cocoa -framework OpenGL -framework CoreVideo -framework IOKit -framework QuartzCore"
fi
mkdir -p "$PROJECT_DIR/bin" "$PROJECT_DIR/build"
if ! have_pkg sdl3; then
  echo "error: SDL3 development files not found (pkg-config sdl3)" >&2
  exit 1
fi
SDLC="$(pkg-config --cflags sdl3)"
SDLL="$(pkg-config --libs sdl3)"
# shellcheck disable=SC2086
"$CPLUS" "$SDK/stdlib/microui/microui.c" --legacy-c --sanitize=none -std=c11 \
  -I"$SDK/stdlib/microui" $SDLC -c -o "$PROJECT_DIR/build/microui.o"
# shellcheck disable=SC2086
"$CPLUS" "$SDK/stdlib/microui/microui_sdl3_backend.c" --legacy-c --sanitize=none -std=c11 \
  -I"$SDK/stdlib/microui" $SDLC -c -o "$PROJECT_DIR/build/microui_backend.o"
# shellcheck disable=SC2086
"$CPLUS" "$PROJECT_DIR/src/microui_app.cp" "$MODE" --default --sanitize=none \
  -I"$SDK/stdlib/microui" $SDLC -o "$PROJECT_DIR/bin/microui" -- \
  "$PROJECT_DIR/build/microui.o" "$PROJECT_DIR/build/microui_backend.o" \
  $SDLL $SDL_EXTRA -Wno-unused-command-line-argument
echo "bin/microui"
