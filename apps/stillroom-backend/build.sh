#!/usr/bin/env bash
# Build stillroom with the C+ compiler (c+ v0.4.0-alpha).
set -euo pipefail
cd "$(dirname "$0")"
CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: c+ compiler not found. Install c+ 0.4.0-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi
mkdir -p bin
"$CPLUS" src/stillroom.cp --release --sanitize=none --no-werror -o bin/stillroom
echo "built bin/stillroom"
if [ "$(uname -s)" = "Darwin" ] && [ "$(uname -m)" = "arm64" ]; then
  mkdir -p dist
  cp bin/stillroom dist/stillroom-backend-macos-arm64
  echo "built dist/stillroom-backend-macos-arm64"
fi
