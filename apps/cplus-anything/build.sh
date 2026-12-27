#!/usr/bin/env sh
# Build cplus-anything: the checker CLI, the worked example port, and the dist binary.
#   sh build.sh
#
# The checker is built in C+'s default checked mode (c+ --release) with
# its data model in src/cplus_anything.h; the worked example
# (examples/slugify/slugify.cp) builds the same way.
set -eu

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

if [ -z "${CPLUS:-}" ]; then
    if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
        CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
    elif command -v c+ >/dev/null 2>&1; then
        CPLUS=c+
    else
        echo "error: c+ compiler not found. Install the C+ SDK (v0.4.0-alpha) or set CPLUS=/path/to/c+." >&2
        exit 1
    fi
fi

mkdir -p "$HERE/bin" "$HERE/dist"
"$CPLUS" "$HERE/src/main.cp" --release --default --no-werror --sanitize=none -o "$HERE/bin/cplus-anything"
"$CPLUS" "$HERE/examples/slugify/slugify.cp" --release --default --no-werror --sanitize=none -o "$HERE/bin/slugify-port"

case "$(uname -s)-$(uname -m)" in
    Darwin-arm64)  cp "$HERE/bin/cplus-anything" "$HERE/dist/cplus-anything-macos-arm64" ;;
    Linux-x86_64)  cp "$HERE/bin/cplus-anything" "$HERE/dist/cplus-anything-linux-x86_64" ;;
    Linux-aarch64) cp "$HERE/bin/cplus-anything" "$HERE/dist/cplus-anything-linux-arm64" ;;
esac

echo "built $HERE/bin/cplus-anything ($(wc -c < "$HERE/bin/cplus-anything" | tr -d ' ') bytes) and $HERE/bin/slugify-port"
