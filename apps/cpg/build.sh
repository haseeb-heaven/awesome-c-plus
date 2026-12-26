#!/usr/bin/env bash
# Build cpg with the C+ compiler (c+ v0.3.3-alpha; macOS / Linux).
set -euo pipefail
cd "$(dirname "$0")"

CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.3.3-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi

MODE="${1:---release}"
mkdir -p bin dist
if [ "$MODE" = "--debug" ]; then
  "$CPLUS" build src/cpg.cp --default --no-werror --sanitize=none -o bin/cpg
else
  "$CPLUS" build src/cpg.cp --release --no-werror --sanitize=none -o bin/cpg
fi
echo "built bin/cpg"

if [ "$(uname -s)" = "Darwin" ] && [ "$(uname -m)" = "arm64" ]; then
  cp bin/cpg dist/cpg-macos-arm64
  echo "copied dist/cpg-macos-arm64"
else
  arch="$(uname -s | tr '[:upper:]' '[:lower:]')-$(uname -m)"
  cp bin/cpg "dist/cpg-${arch}"
  echo "copied dist/cpg-${arch}"
fi
