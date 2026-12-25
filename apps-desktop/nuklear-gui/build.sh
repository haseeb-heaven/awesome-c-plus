#!/usr/bin/env bash
# Build the Nuklear GUI app (SDL3) with the C+ compiler.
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
"$CPLUS" "$SDK/third_party/nuklear/nuklear_impl.c" --legacy-c --sanitize=none -std=c11 \
  -I"$SDK/third_party/nuklear" $SDLC -c -o "$PROJECT_DIR/build/nuklear_impl.o"
"$CPLUS" "$SDK/third_party/stb/stb_impl.c" --legacy-c --sanitize=none -std=c11 \
  -I"$SDK/third_party/stb" -c -o "$PROJECT_DIR/build/stb_impl.o"
# shellcheck disable=SC2086
"$CPLUS" "$PROJECT_DIR/src/vendor/nuklear_gui_backend.c" --legacy-c --sanitize=none -std=c11 \
  -I"$SDK/third_party/nuklear" -I"$PROJECT_DIR/src/vendor" $SDLC -c -o "$PROJECT_DIR/build/nuklear_backend.o"
# shellcheck disable=SC2086
"$CPLUS" "$PROJECT_DIR/src/nuklear_gui.cp" "$MODE" --default --sanitize=none \
  -I"$PROJECT_DIR/src/vendor" $SDLC -o "$PROJECT_DIR/bin/nuklear-gui" -- \
  "$PROJECT_DIR/build/nuklear_impl.o" "$PROJECT_DIR/build/nuklear_backend.o" \
  "$PROJECT_DIR/build/stb_impl.o" $SDLL $SDL_EXTRA -Wno-unused-command-line-argument
echo "bin/nuklear-gui"
