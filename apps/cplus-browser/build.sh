#!/usr/bin/env bash
# Build cplus-browser (C+ port of Falco) — macOS / Linux.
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
    -h|--help)
      echo "usage: build.sh [--release|--debug]"
      exit 0
      ;;
  esac
done

SOURCES=("$PROJECT_DIR/src/main.cp")
if [ -f "$PROJECT_DIR/src/base/fc_base.cp" ]; then
  SOURCES+=("$PROJECT_DIR/src/base/fc_base.cp")
fi

mkdir -p "$PROJECT_DIR/bin"
"$CPLUS" "$MODE" --no-werror --sanitize=none -I "$PROJECT_DIR/src/include" \
  "${SOURCES[@]}" -o "$PROJECT_DIR/bin/cplus-browser"
echo "built bin/cplus-browser"

if [ "$MODE" = "--release" ]; then
  OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
  [ "$OS" = "darwin" ] && OS="macos"
  ARCH="$(uname -m)"
  case "$ARCH" in
    arm64|aarch64) ARCH="arm64" ;;
    x86_64|amd64) ARCH="x86_64" ;;
  esac
  mkdir -p "$PROJECT_DIR/dist"
  cp "$PROJECT_DIR/bin/cplus-browser" "$PROJECT_DIR/dist/cplus-browser-${OS}-${ARCH}"
  echo "copied dist/cplus-browser-${OS}-${ARCH}"
fi
echo "bin/cplus-browser"
