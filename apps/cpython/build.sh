#!/usr/bin/env bash
# Build cpython with the C+ compiler (c+ v0.4.0-alpha).
set -euo pipefail
cd "$(dirname "$0")"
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
mkdir -p bin
"$CPLUS" build src/cpython.cp --release --default --no-werror --sanitize=none -o bin/cpython
echo "built bin/cpython"
