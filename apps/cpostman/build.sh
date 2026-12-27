#!/usr/bin/env bash
# Build cpostman (C+ API development studio: SDL3 GUI + libcurl transport).
#
# Usage: apps/cpostman/build.sh [--release|--debug]
# Honors $CPLUS (default: ~/.capy/work/cplus-sdk-0.4.0/bin/c+, then c+ on PATH).
# Last line of stdout is the built binary path.
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
    -h | --help)
      sed -n '2,7p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
  esac
done

if [ -z "${CPLUS:-}" ]; then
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

# SDL3 + libcurl include/library locations (Homebrew on macOS, system on Linux).
EXTRA_CFLAGS=()
EXTRA_LDFLAGS=()
if command -v pkg-config >/dev/null 2>&1; then
  while read -r flag; do [ -n "$flag" ] && EXTRA_CFLAGS+=("$flag"); done < <(pkg-config --cflags sdl3 2>/dev/null | tr ' ' '\n')
  while read -r flag; do [ -n "$flag" ] && EXTRA_LDFLAGS+=("$flag"); done < <(pkg-config --libs sdl3 2>/dev/null | tr ' ' '\n')
fi
if [ -d /opt/homebrew/include ]; then
  EXTRA_CFLAGS+=("-I/opt/homebrew/include")
  EXTRA_LDFLAGS+=("-L/opt/homebrew/lib" "-Wl,-rpath,/opt/homebrew/lib")
fi
if [ -d /opt/homebrew/opt/curl/lib ] && [ -d /opt/homebrew/opt/curl/include ]; then
  EXTRA_CFLAGS+=("-I/opt/homebrew/opt/curl/include")
  EXTRA_LDFLAGS+=("-L/opt/homebrew/opt/curl/lib" "-Wl,-rpath,/opt/homebrew/opt/curl/lib")
elif command -v pkg-config >/dev/null 2>&1 && pkg-config --exists libcurl 2>/dev/null; then
  while read -r flag; do [ -n "$flag" ] && EXTRA_CFLAGS+=("$flag"); done < <(pkg-config --cflags libcurl | tr ' ' '\n')
  while read -r flag; do [ -n "$flag" ] && EXTRA_LDFLAGS+=("$flag"); done < <(pkg-config --libs libcurl | tr ' ' '\n')
fi

mkdir -p "$PROJECT_DIR/bin"
"$CPLUS" "$PROJECT_DIR/src/cpostman.cp" "$MODE" --default --no-werror --sanitize=none \
  -I"$PROJECT_DIR/src" "${EXTRA_CFLAGS[@]}" \
  -o "$PROJECT_DIR/bin/cpostman" -- \
  "${EXTRA_LDFLAGS[@]}" -lSDL3 -lcurl -Wno-unused-command-line-argument

# Keep the release binary in dist/ as well.
case "$MODE" in
  --release)
    if [ "$(uname -s)" = "Darwin" ] && [ "$(uname -m)" = "arm64" ]; then
      mkdir -p "$PROJECT_DIR/dist"
      cp "$PROJECT_DIR/bin/cpostman" "$PROJECT_DIR/dist/cpostman-macos-arm64"
    fi
    ;;
esac

echo "bin/cpostman"
