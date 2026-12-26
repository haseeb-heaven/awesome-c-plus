#!/usr/bin/env bash
# Build ctreesitter with the C+ compiler (macOS / Linux).
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
  elif [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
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

if command -v python3 >/dev/null 2>&1; then
  python3 "$PROJECT_DIR/tools/embed.py" >/dev/null
fi

mkdir -p "$PROJECT_DIR/bin"
"$CPLUS" build "$PROJECT_DIR/src/ctreesitter.cp" "$MODE" --default --no-werror --sanitize=none \
  -I "$PROJECT_DIR/src" -o "$PROJECT_DIR/bin/ctreesitter"

if [ "$MODE" = "--release" ]; then
  mkdir -p "$PROJECT_DIR/dist"
  cp "$PROJECT_DIR/bin/ctreesitter" "$PROJECT_DIR/dist/ctreesitter-macos-arm64"
  chmod +x "$PROJECT_DIR/dist/ctreesitter-macos-arm64"
fi
echo "bin/ctreesitter"
