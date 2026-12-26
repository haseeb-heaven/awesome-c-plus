#!/usr/bin/env bash
# Build credis with the C+ compiler (macOS / Linux).
set -euo pipefail
cd "$(dirname "$0")"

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

mkdir -p bin
"$CPLUS" build src/credis.cp "$MODE" --default --no-werror --sanitize=none -o bin/credis
echo "built bin/credis"

if [ "$MODE" = "--release" ]; then
  mkdir -p dist
  case "$(uname -s)" in
    Darwin) OS="macos" ;;
    Linux) OS="linux" ;;
    *) OS="$(uname -s | tr '[:upper:]' '[:lower:]')" ;;
  esac
  ARCH="$(uname -m)"
  cp bin/credis "dist/credis-${OS}-${ARCH}"
  echo "copied dist/credis-${OS}-${ARCH}"
fi
echo "bin/credis"
