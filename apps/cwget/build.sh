#!/usr/bin/env bash
# Build cwget with the C+ compiler (macOS / Linux).
#
#   ./build.sh            release build -> bin/cwget and dist/cwget-<os>-<arch>
#   ./build.sh --debug    debug build with the default sanitizers
#
# Honors $CPLUS as the compiler.  Links the system libcurl (pkg-config when
# present, otherwise -lcurl) plus pthreads and libm.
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

CURL_CFLAGS=""
CURL_LIBS="-lcurl"
if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists libcurl 2>/dev/null; then
  CURL_CFLAGS="$(pkg-config --cflags libcurl)"
  CURL_LIBS="$(pkg-config --libs libcurl)"
fi

mkdir -p "$PROJECT_DIR/bin" "$PROJECT_DIR/build"
# shellcheck disable=SC2086
"$CPLUS" build "$PROJECT_DIR/src/cwget.cp" $MODE --default --no-werror $SANITIZE \
  -I "$PROJECT_DIR/src" $CURL_CFLAGS -o "$PROJECT_DIR/bin/cwget" \
  -- $CURL_LIBS -lpthread -lm

OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
ARCH="$(uname -m)"
case "$OS" in
  darwin) OS="macos" ;;
esac
mkdir -p "$PROJECT_DIR/dist"
cp "$PROJECT_DIR/bin/cwget" "$PROJECT_DIR/dist/cwget-$OS-$ARCH"
echo "built $PROJECT_DIR/dist/cwget-$OS-$ARCH"
echo "$PROJECT_DIR/bin/cwget"
