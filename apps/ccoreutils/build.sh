#!/usr/bin/env bash
# Build ccoreutils with the C+ compiler (macOS / Linux).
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

mkdir -p bin
"$CPLUS" build src/ccoreutils.cp --release --default --no-werror --sanitize=none -I src -o bin/ccoreutils
echo "built bin/ccoreutils"

# Multicall links: bin/<utility> -> ccoreutils
for u in ls cat cp mv rm mkdir touch head tail wc sort uniq cut tr tee stat chmod \
         find xargs sha256sum base64 date sleep env printf seq ln readlink du df; do
  ln -sf ccoreutils "bin/$u"
done
echo "linked 30 utility names in bin/"

mkdir -p dist
cp bin/ccoreutils dist/ccoreutils-macos-arm64
if [ "$(uname -s)" = "Linux" ]; then
  cp bin/ccoreutils dist/ccoreutils-linux-$(uname -m)
fi
echo "copied dist/ccoreutils-macos-arm64"
