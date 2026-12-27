#!/usr/bin/env bash
# Build cmemprof (the analyzer CLI) and libcmemprof (the allocation interposer)
# with the C+ compiler on macOS / Linux.
#
# Usage: build.sh [--release|--debug]
# Produces bin/cmemprof + bin/libcmemprof.{dylib,so} and, for release builds,
# dist/cmemprof/cmemprof-macos-arm64 + dist/cmemprof/libcmemprof.dylib.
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
    *)
      echo "error: unknown option '$arg'" >&2
      exit 2
      ;;
  esac
done

mkdir -p bin
"$CPLUS" src/cmemprof.cp "$MODE" --default --no-werror --sanitize=none -o bin/cmemprof
echo "built bin/cmemprof"

if [ "$(uname -s)" = "Darwin" ]; then
  LIB="bin/libcmemprof.dylib"
else
  LIB="bin/libcmemprof.so"
fi
"$CPLUS" src/libcmemprof.cp -shared "$MODE" --default --no-werror --sanitize=none -o "$LIB"
echo "built $LIB"

if [ "$MODE" = "--release" ]; then
  mkdir -p dist/cmemprof
  ARCH="$(uname -m)"
  OS="$(uname -s)"
  case "$OS" in
    Darwin) PLATFORM="macos-$ARCH" ;;
    Linux) PLATFORM="linux-$ARCH" ;;
    *) PLATFORM="$(echo "$OS" | tr '[:upper:]' '[:lower:]')-$ARCH" ;;
  esac
  cp bin/cmemprof "dist/cmemprof/cmemprof-$PLATFORM"
  cp "$LIB" dist/cmemprof/libcmemprof
  rm -f dist/cmemprof/libcmemprof.dylib dist/cmemprof/libcmemprof.so
  echo "copied dist/cmemprof/cmemprof-$PLATFORM and dist/cmemprof/libcmemprof"
fi
