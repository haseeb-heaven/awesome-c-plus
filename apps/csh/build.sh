#!/usr/bin/env bash
# Build csh with the C+ compiler (macOS / Linux).
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$PROJECT_DIR"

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
    *) echo "error: unknown argument: $arg" >&2; exit 2 ;;
  esac
done

mkdir -p bin
"$CPLUS" build src/csh_main.cp "$MODE" --default --no-werror --sanitize=none -I src -o bin/csh
echo "built bin/csh"

if [ "$MODE" = "--release" ]; then
  mkdir -p dist
  cp bin/csh dist/csh-macos-arm64
  echo "copied dist/csh-macos-arm64"
fi
echo "bin/csh"
