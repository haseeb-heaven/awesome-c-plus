#!/usr/bin/env sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
[ -x "$HERE/bin/macos-computer-use" ] || sh "$HERE/build.sh"
exec "$HERE/bin/macos-computer-use" "$@"
