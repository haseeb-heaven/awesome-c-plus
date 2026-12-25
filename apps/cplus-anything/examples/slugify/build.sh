#!/usr/bin/env sh
# Build the worked example port (full C+ safe mode, no warnings).
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if [ -z "${CPLUS:-}" ]; then
    if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+";
    elif command -v c+ >/dev/null 2>&1; then CPLUS=c++;
    else echo "error: c+ not found (set CPLUS=/path/to/c+)" >&2; exit 1; fi
fi
mkdir -p "$HERE/../../bin"
"$CPLUS" build "$HERE/slugify.cp" --release --sanitize=none -o "$HERE/../../bin/slugify-port"
echo "built $HERE/../../bin/slugify-port"
