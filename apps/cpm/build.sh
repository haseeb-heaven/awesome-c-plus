#!/usr/bin/env bash
# Build cpm with the C+ compiler (macOS / Linux).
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
SANITIZE="--sanitize=none"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug"; SANITIZE="" ;;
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

mkdir -p "$PROJECT_DIR/bin" "$PROJECT_DIR/dist"
# shellcheck disable=SC2086
"$CPLUS" "$PROJECT_DIR/src/cpm.cp" "$MODE" --default --no-werror $SANITIZE \
  -I "$PROJECT_DIR/src" -o "$PROJECT_DIR/bin/cpm" -- -lz
echo "built bin/cpm"

if [ "$MODE" = "--release" ]; then
  case "$(uname -s)-$(uname -m)" in
    Darwin-arm64) cp "$PROJECT_DIR/bin/cpm" "$PROJECT_DIR/dist/cpm-macos-arm64" ;;
    Linux-x86_64) cp "$PROJECT_DIR/bin/cpm" "$PROJECT_DIR/dist/cpm-linux-x86_64" ;;
    Linux-aarch64 | Linux-arm64) cp "$PROJECT_DIR/bin/cpm" "$PROJECT_DIR/dist/cpm-linux-arm64" ;;
  esac
fi
echo "$PROJECT_DIR/bin/cpm"
