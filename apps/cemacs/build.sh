#!/usr/bin/env bash
# Build cemacs with the C+ compiler (macOS / Linux).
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
    *)
      echo "error: unknown argument: $arg (expected --release or --debug)" >&2
      exit 2
      ;;
  esac
done

mkdir -p "$PROJECT_DIR/bin"
"$CPLUS" build "$PROJECT_DIR/src/cemacs.cp" "$MODE" --default --no-werror --sanitize=none \
  -I "$PROJECT_DIR/src" -l m -o "$PROJECT_DIR/bin/cemacs"

if [ "$MODE" = "--release" ]; then
  mkdir -p "$PROJECT_DIR/dist"
  case "$(uname -s)-$(uname -m)" in
    Darwin-arm64) cp "$PROJECT_DIR/bin/cemacs" "$PROJECT_DIR/dist/cemacs-macos-arm64" ;;
    Linux-x86_64) cp "$PROJECT_DIR/bin/cemacs" "$PROJECT_DIR/dist/cemacs-linux-x86_64" ;;
    Linux-aarch64) cp "$PROJECT_DIR/bin/cemacs" "$PROJECT_DIR/dist/cemacs-linux-arm64" ;;
  esac
fi

echo "bin/cemacs"
