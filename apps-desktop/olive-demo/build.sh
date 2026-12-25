#!/usr/bin/env bash
# Build the olive.c demos with the C+ compiler (legacy-C mode for olive.c).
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
mkdir -p "$PROJECT_DIR/bin" "$PROJECT_DIR/out"
for src in triangle_demo examples/lines_demo examples/text_demo examples/squish_demo; do
  name=$(basename "$src")
  "$CPLUS" "$PROJECT_DIR/src/$src.cp" "$MODE" --legacy-c --sanitize=none -std=c11 \
    -I"$PROJECT_DIR/src" -o "$PROJECT_DIR/bin/$name"
done
last=bin/squish_demo
if have_pkg sdl3; then
  # shellcheck disable=SC2046
  "$CPLUS" "$PROJECT_DIR/src/olive_sdl_demo.cp" "$MODE" --legacy-c --sanitize=none -std=c11 \
    -I"$PROJECT_DIR/src" $(pkg-config --cflags sdl3) -o "$PROJECT_DIR/bin/olive_sdl_demo" -- \
    $(pkg-config --libs sdl3) -Wno-unused-command-line-argument
  last=bin/olive_sdl_demo
else
  echo "warning: SDL3 missing; skipping olive_sdl_demo" >&2
fi
echo "$last"
