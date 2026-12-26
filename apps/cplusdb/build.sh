#!/usr/bin/env bash
# Build cplusdb with the C+ compiler (c+ v0.4.0-alpha).
set -euo pipefail
cd "$(dirname "$0")"
if ! command -v c+ >/dev/null 2>&1; then
  export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"
fi
command -v c+ >/dev/null 2>&1 || { echo "error: c+ compiler not found (see README: toolchain)" >&2; exit 1; }
mkdir -p bin
c+ src/cplusdb.cp --release --default --no-werror --sanitize=none -o bin/cplusdb
mkdir -p dist
if [ "$(uname -s)" = "Darwin" ] && [ "$(uname -m)" = "arm64" ]; then
  cp bin/cplusdb dist/cplusdb-macos-arm64
fi
echo "built bin/cplusdb"
