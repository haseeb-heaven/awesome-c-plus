#!/usr/bin/env bash
# Build cleveldb with the C+ compiler (macOS / Linux).
#
# usage: build.sh [--release|--debug]
# Honors $CPLUS; falls back to the SDK install path then `c+` on PATH.
# Release builds write bin/cleveldb and copy it to dist/cleveldb-<os>-<arch>.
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
    *)
      echo "usage: build.sh [--release|--debug]" >&2
      exit 2
      ;;
  esac
done

mkdir -p bin
if [ "$MODE" = "--release" ]; then
  "$CPLUS" src/cldb.main.cp --release --default --no-werror --sanitize=none -o bin/cleveldb
else
  "$CPLUS" src/cldb.main.cp --debug --default --no-werror -o bin/cleveldb
fi

if [ "$MODE" = "--release" ]; then
  OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
  ARCH="$(uname -m)"
  case "$OS-$ARCH" in
    darwin-arm64) SUFFIX="macos-arm64" ;;
    darwin-x86_64) SUFFIX="macos-x86_64" ;;
    linux-x86_64) SUFFIX="linux-x86_64" ;;
    linux-aarch64 | linux-arm64) SUFFIX="linux-arm64" ;;
    *) SUFFIX="$OS-$ARCH" ;;
  esac
  mkdir -p dist
  cp bin/cleveldb "dist/cleveldb-$SUFFIX"
  chmod +x "dist/cleveldb-$SUFFIX"
  echo "built dist/cleveldb-$SUFFIX" >&2
fi

echo "bin/cleveldb"
