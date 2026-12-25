#!/usr/bin/env sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
[ -x "$HERE/bin/mu" ] || sh "$HERE/build.sh"
exec "$HERE/bin/mu" "$@"
