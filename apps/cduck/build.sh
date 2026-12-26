#!/usr/bin/env bash
# Build cduck (CLI + embeddable static library) with the C+ compiler (c+ v0.4.0-alpha).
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
case "${1:-}" in
  --debug) MODE="--debug" ;;
  --release | "") MODE="--release" ;;
  *) echo "error: unknown build mode '$1' (use --release or --debug)" >&2; exit 2 ;;
esac

mkdir -p bin dist

"$CPLUS" build src/cduck.cp "$MODE" --default --no-werror --sanitize=none -I src -l m -o bin/cduck

# embeddable static library (object + archive)
if "$CPLUS" build src/cduck_embed.cp "$MODE" --default --no-werror --sanitize=none -I src -c -o bin/cduck_embed.o 2>build-embed.log; then
  rm -f dist/libcduck.a
  ar rcs dist/libcduck.a bin/cduck_embed.o
  AR_OK=1
else
  echo "warning: library build failed (see build-embed.log); CLI binary is still usable" >&2
  AR_OK=0
fi
rm -f build-embed.log

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    cp bin/cduck dist/cduck-macos-arm64
    [ "$AR_OK" = 1 ] && cp dist/libcduck.a dist/libcduck-macos-arm64.a
    ;;
  Linux-x86_64)
    cp bin/cduck dist/cduck-linux-x86_64
    [ "$AR_OK" = 1 ] && cp dist/libcduck.a dist/libcduck-linux-x86_64.a
    ;;
  Linux-aarch64)
    cp bin/cduck dist/cduck-linux-arm64
    [ "$AR_OK" = 1 ] && cp dist/libcduck.a dist/libcduck-linux-arm64.a
    ;;
esac

mkdir -p bin
cp src/cduck.h dist/cduck.h

echo "bin/cduck"
