#!/usr/bin/env bash
# Build cwasm — the WebAssembly binary reader, validator and dissector — with the C+ compiler.
# Works on macOS (arm64/x86_64) and Linux (x86_64/aarch64).
set -euo pipefail
cd "$(dirname "$0")"
MODE="${1:---release}"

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

mkdir -p bin dist
if [ "$MODE" = "--debug" ]; then
  "$CPLUS" build src/cwasm.cp --default --no-werror --sanitize=none -I src -o bin/cwasm
else
  "$CPLUS" build src/cwasm.cp --release --default --no-werror --sanitize=none -I src -o bin/cwasm
fi
echo "built bin/cwasm"

OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
ARCH="$(uname -m)"
if [ "$OS" = "darwin" ] && [ "$ARCH" = "arm64" ]; then
  TARGET="dist/cwasm-macos-arm64"
elif [ "$OS" = "linux" ]; then
  TARGET="dist/cwasm-linux-${ARCH}"
else
  TARGET="dist/cwasm-${OS}-${ARCH}"
fi
cp bin/cwasm "$TARGET"
chmod +x "$TARGET"
echo "copied $TARGET"
