#!/usr/bin/env bash
# Build the stb image and text demos with the C+ compiler.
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
if [ ! -f "$PROJECT_DIR/build/stb_impl.o" ]; then
  "$CC" -c "$SDK/third_party/stb/stb_impl.c" -o "$PROJECT_DIR/build/stb_impl.o" -O2 \
    -I"$SDK/third_party/stb"
fi
for demo in image_lab text_poster; do
  "$CPLUS" "$PROJECT_DIR/src/$demo.cp" "$MODE" --default --no-werror --sanitize=none \
    -I"$SDK/third_party/stb" -o "$PROJECT_DIR/bin/$demo" -- "$PROJECT_DIR/build/stb_impl.o"
done
echo "bin/text_poster"
