#!/usr/bin/env bash
# Build cedit (SDL3 Markdown editor) with the C+ compiler (macOS / Linux).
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
MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
  esac
done
if ! command -v pkg-config >/dev/null 2>&1 || ! pkg-config --exists sdl3; then
  echo "error: SDL3 development files not found (pkg-config sdl3)" >&2
  exit 1
fi
mkdir -p "$PROJECT_DIR/bin"
# shellcheck disable=SC2046
"$CPLUS" "$PROJECT_DIR/src/cedit.cp" "$MODE" --default --no-werror --sanitize=none \
  $(pkg-config --cflags sdl3) -o "$PROJECT_DIR/bin/cedit" -- \
  $(pkg-config --libs sdl3) -Wno-unused-command-line-argument
echo "bin/cedit"
