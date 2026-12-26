#!/usr/bin/env bash
# Build celf — ELF64 reader, writer and inspection utilities — with the C+ compiler.
set -euo pipefail
cd "$(dirname "$0")"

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
    -h | --help)
      echo "usage: build.sh [--release|--debug]"
      exit 0
      ;;
    *)
      echo "unknown option: $arg" >&2
      exit 2
      ;;
  esac
done

mkdir -p bin
"$CPLUS" build src/celf.cp "$MODE" --default --no-werror --sanitize=none -I src -o bin/celf
echo "built bin/celf"

if [ "$MODE" = "--release" ]; then
  case "$(uname -s)-$(uname -m)" in
    Darwin-arm64)
      mkdir -p dist
      cp bin/celf dist/celf-macos-arm64
      echo "copied dist/celf-macos-arm64"
      ;;
    Linux-x86_64)
      mkdir -p dist
      cp bin/celf dist/celf-linux-x86_64
      echo "copied dist/celf-linux-x86_64"
      ;;
  esac
fi

echo "bin/celf"
