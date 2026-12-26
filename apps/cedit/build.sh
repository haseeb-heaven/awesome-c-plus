#!/usr/bin/env bash
# Build cedit (FullBleed-style Markdown editor in Modern C+, SDL3 window).
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$PROJECT_DIR"

CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.4.0-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi

MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
  esac
done

if ! pkg-config --exists sdl3 2>/dev/null; then
  echo "error: SDL3 development files not found (pkg-config sdl3 is missing)" >&2
  exit 1
fi

mkdir -p "$PROJECT_DIR/bin"
# shellcheck disable=SC2046
"$CPLUS" build "$PROJECT_DIR/src/cedit.cp" "$MODE" --default --no-werror --sanitize=none \
  -I "$PROJECT_DIR/src" $(pkg-config --cflags sdl3) \
  -o "$PROJECT_DIR/bin/cedit" -- $(pkg-config --libs sdl3) \
  -Wno-unused-command-line-argument
echo "built bin/cedit"

if [ "$MODE" = "--release" ]; then
  mkdir -p "$PROJECT_DIR/dist"
  OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
  ARCH="$(uname -m)"
  case "$OS" in
    darwin) OS="macos" ;;
    linux) OS="linux" ;;
  esac
  cp "$PROJECT_DIR/bin/cedit" "$PROJECT_DIR/dist/cedit-${OS}-${ARCH}"
  echo "copied dist/cedit-${OS}-${ARCH}"
fi

echo "bin/cedit"
