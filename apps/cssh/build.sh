#!/usr/bin/env bash
# Build cssh (SSH-2 client) with the C+ compiler on macOS / Linux.
#
# Requirements: c+ 0.4.0-alpha and OpenSSL 3 (libcrypto + headers).
#   macOS:   brew install openssl@3        (picked up from /opt/homebrew or /usr/local)
#   Debian:  sudo apt install libssl-dev   (picked up from /usr)
# Override the OpenSSL prefix with OPENSSL_PREFIX=/path/to/prefix.
set -euo pipefail
cd "$(dirname "$0")"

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

OPENSSL_PREFIX="${OPENSSL_PREFIX:-}"
if [ -z "$OPENSSL_PREFIX" ]; then
  for p in /opt/homebrew /usr/local /usr; do
    if [ -f "$p/include/openssl/evp.h" ] && [ -f "$p/lib/libcrypto.dylib" -o -f "$p/lib/libcrypto.so" -o -f "$p/lib/libcrypto.a" -o -f "$p/lib/x86_64-linux-gnu/libcrypto.so" -o -f "$p/lib/aarch64-linux-gnu/libcrypto.so" ]; then
      OPENSSL_PREFIX="$p"
      break
    fi
  done
fi
if [ -z "$OPENSSL_PREFIX" ]; then
  echo "error: OpenSSL 3 headers/libs not found. Set OPENSSL_PREFIX (e.g. /opt/homebrew) or install OpenSSL 3." >&2
  exit 1
fi

mkdir -p bin dist
"$CPLUS" build src/cssh.cp --release --default --no-werror --sanitize=none \
  -I src -I "$OPENSSL_PREFIX/include" -L "$OPENSSL_PREFIX/lib" -l crypto -o bin/cssh
echo "built bin/cssh"
cp bin/cssh "dist/cssh-macos-arm64"
echo "copied dist/cssh-macos-arm64 (host build: $(uname -s)-$(uname -m))"
