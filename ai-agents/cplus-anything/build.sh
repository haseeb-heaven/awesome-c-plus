#!/usr/bin/env sh
# Build cplus-anything: the checker CLI, the worked example port, and the dist binary.
#   sh build.sh
#
# The checker is built in C+'s default checked mode (c+ build --release) with
# its data model in src/cplus_anything.h; the worked example
# (examples/slugify/slugify.cp) builds the same way.
set -eu

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$HERE/../.." && pwd)

if [ -z "${CPLUS:-}" ]; then
    if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
        CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
    elif command -v c+ >/dev/null 2>&1; then
        CPLUS=c+
    else
        echo "error: c+ compiler not found. Install the C+ SDK (v0.3.3-alpha) or set CPLUS=/path/to/c+." >&2
        exit 1
    fi
fi

mkdir -p "$HERE/bin" "$ROOT/dist/cplus-anything"
"$CPLUS" build "$HERE/src/main.cp" --release -o "$HERE/bin/cplus-anything"
"$CPLUS" build "$HERE/examples/slugify/slugify.cp" --release -o "$HERE/bin/slugify-port"

case "$(uname -s)-$(uname -m)" in
    Darwin-arm64)  cp "$HERE/bin/cplus-anything" "$ROOT/dist/cplus-anything/cplus-anything-macos-arm64" ;;
    Linux-x86_64)  cp "$HERE/bin/cplus-anything" "$ROOT/dist/cplus-anything/cplus-anything-linux-x86_64" ;;
    Linux-aarch64) cp "$HERE/bin/cplus-anything" "$ROOT/dist/cplus-anything/cplus-anything-linux-arm64" ;;
esac

echo "built $HERE/bin/cplus-anything ($(wc -c < "$HERE/bin/cplus-anything" | tr -d ' ') bytes) and $HERE/bin/slugify-port"
