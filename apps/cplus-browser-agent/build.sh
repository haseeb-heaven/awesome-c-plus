#!/usr/bin/env bash
# Build cplus-browser-agent with the C+ compiler (macOS / Linux).
#
# Usage: build.sh [--release|--debug]
#   --release  optimised build (default), also copies dist/cplus-browser-agent-macos-arm64
#   --debug    unoptimised build for development
#
# Requires C+ 0.4.0-alpha. Resolution order: $CPLUS, ~/.capy/work/cplus-sdk-0.4.0,
# then `c+` on PATH. Each C+ translation unit is compiled with `c+ -c` and the
# objects are linked with clang against the SDK runtime archives (C+ 0.4.0-alpha
# mis-lowers combined multi-source invocations). Links OpenSSL (TLS), zlib
# (gzip/deflate) and libbrotli (br) when available. Wave 1 modules are detected
# at build time and wired in once their dependency set is present.
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$PROJECT_DIR"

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
SDK_ROOT="$(cd "$(dirname "$CPLUS")/.." && pwd)"
RUNTIME_A="$SDK_ROOT/lib/libcplus_runtime.a"
SAFECRT_A="$SDK_ROOT/lib/libcplus_safecrt.a"

LINKER=""
for cand in clang cc; do
  if command -v "$cand" >/dev/null 2>&1; then
    LINKER="$cand"
    break
  fi
done
if [ -z "$LINKER" ]; then
  echo "error: no C compiler (clang/cc) available to link the binary" >&2
  exit 1
fi

MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
    -h|--help)
      echo "usage: build.sh [--release|--debug]"
      exit 0
      ;;
    *)
      echo "error: unknown option: $arg" >&2
      exit 2
      ;;
  esac
done

# ---- dependency flags (OpenSSL + zlib + brotli) ----
SSL_CFLAGS=""
SSL_LIBS="-lssl -lcrypto"
ZLIB_CFLAGS=""
ZLIB_LIBS="-lz"
BROTLI_CFLAGS=""
BROTLI_LIBS=""
DEFS=()

if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists openssl 2>/dev/null; then
  SSL_CFLAGS="$(pkg-config --cflags openssl)"
  SSL_LIBS="$(pkg-config --libs openssl)"
else
  for prefix in /opt/homebrew/opt/openssl@3 /opt/homebrew/opt/openssl /usr/local/opt/openssl@3 /usr/local/opt/openssl /usr; do
    if [ -f "$prefix/include/openssl/ssl.h" ]; then
      SSL_CFLAGS="-I$prefix/include"
      SSL_LIBS="-L$prefix/lib -lssl -lcrypto"
      break
    fi
  done
fi
if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists zlib 2>/dev/null; then
  ZLIB_CFLAGS="$(pkg-config --cflags zlib)"
  ZLIB_LIBS="$(pkg-config --libs zlib)"
fi
if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists libbrotlidec 2>/dev/null; then
  BROTLI_CFLAGS="$(pkg-config --cflags libbrotlidec)"
  BROTLI_LIBS="$(pkg-config --libs libbrotlidec)"
  DEFS+=("-DCB_HAVE_BROTLI")
else
  for prefix in /opt/homebrew/opt/brotli /usr/local/opt/brotli /usr; do
    if [ -f "$prefix/include/brotli/decode.h" ]; then
      BROTLI_CFLAGS="-I$prefix/include"
      BROTLI_LIBS="-L$prefix/lib -lbrotlidec"
      DEFS+=("-DCB_HAVE_BROTLI")
      break
    fi
  done
fi

SRC="$PROJECT_DIR/src"
INC="$SRC/include"
OBJDIR="$PROJECT_DIR/build/obj"
BIN="$PROJECT_DIR/bin/cplus-browser-agent"
mkdir -p "$OBJDIR" "$PROJECT_DIR/bin"

SOURCES=(
  "$SRC/main.cp"
  "$SRC/base/cb_base.cp"
  "$SRC/net/cb_net_url.cp"
  "$SRC/net/cb_net_cookie.cp"
  "$SRC/net/cb_net_decode.cp"
  "$SRC/net/cb_net_http.cp"
  "$SRC/cli/cb_cli_parse.cp"
  "$SRC/cli/cb_cli_job.cp"
  "$SRC/cli/cb_cli_main.cp"
)

# Wave 1 sibling modules: wire them in once their .cp files (and dependency
# closure) are present in this checkout.
have_module() {
  local dir="$1"
  [ -d "$SRC/$dir" ] && ls "$SRC/$dir"/*.cp >/dev/null 2>&1
}
add_module() {
  local dir="$1" macro="$2" file
  for file in "$SRC/$dir"/*.cp; do
    SOURCES+=("$file")
  done
  DEFS+=("-D$macro")
}

HAVE_DOM=0; HAVE_HTML=0; HAVE_CSS=0; HAVE_RASTER=0; HAVE_FONTS=0; HAVE_LAYOUT=0; HAVE_PAINT=0
have_module dom && HAVE_DOM=1
have_module html && [ "$HAVE_DOM" = "1" ] && HAVE_HTML=1
have_module css && [ "$HAVE_DOM" = "1" ] && HAVE_CSS=1
have_module raster && HAVE_RASTER=1
have_module fonts && [ "$HAVE_RASTER" = "1" ] && HAVE_FONTS=1
have_module layout && [ "$HAVE_DOM" = "1" ] && [ "$HAVE_CSS" = "1" ] && [ "$HAVE_RASTER" = "1" ] && \
  [ "$HAVE_FONTS" = "1" ] && HAVE_LAYOUT=1
have_module paint && [ "$HAVE_DOM" = "1" ] && [ "$HAVE_CSS" = "1" ] && [ "$HAVE_RASTER" = "1" ] && \
  [ "$HAVE_FONTS" = "1" ] && [ "$HAVE_LAYOUT" = "1" ] && HAVE_PAINT=1

[ "$HAVE_DOM" = "1" ] && add_module dom CB_HAVE_DOM
[ "$HAVE_HTML" = "1" ] && add_module html CB_HAVE_HTML
[ "$HAVE_CSS" = "1" ] && add_module css CB_HAVE_CSS
[ "$HAVE_RASTER" = "1" ] && add_module raster CB_HAVE_RASTER
[ "$HAVE_FONTS" = "1" ] && add_module fonts CB_HAVE_FONTS
[ "$HAVE_LAYOUT" = "1" ] && add_module layout CB_HAVE_LAYOUT
[ "$HAVE_PAINT" = "1" ] && add_module paint CB_HAVE_PAINT
HAVE_EXTRACT=0
have_module extract && [ "$HAVE_CSS" = "1" ] && HAVE_EXTRACT=1
[ "$HAVE_EXTRACT" = "1" ] && add_module extract CB_HAVE_EXTRACT

# ---- C shims (raster image encode/decode, system fonts) ----
SHIM_OBJS=()
LINK_EXTRA=()
if [ "$HAVE_RASTER" = "1" ] && [ -f "$PROJECT_DIR/shims/cb_image_shim.c" ]; then
  clang -O2 -c "$PROJECT_DIR/shims/cb_image_shim.c" \
    -I"$SDK_ROOT/third_party/stb" -o "$OBJDIR/cb_image_shim.o"
  SHIM_OBJS+=("$OBJDIR/cb_image_shim.o")
fi
if [ "$HAVE_FONTS" = "1" ] && [ -f "$PROJECT_DIR/shims/cb_sysfonts_shim.c" ]; then
  clang -O2 -c "$PROJECT_DIR/shims/cb_sysfonts_shim.c" -o "$OBJDIR/cb_sysfonts_shim.o"
  SHIM_OBJS+=("$OBJDIR/cb_sysfonts_shim.o")
  if [ "$(uname -s)" = "Darwin" ]; then
    LINK_EXTRA+=(-framework CoreText -framework CoreFoundation)
  fi
fi

# ---- compile each C+ translation unit (c+ -c), in parallel ----
compile_one() {
  local src="$1" stem out log
  stem="$(basename "$src" .cp)"
  out="$OBJDIR/$stem.o"
  log="$OBJDIR/$stem.log"
  # shellcheck disable=SC2086
  if ! "$CPLUS" -c "$src" $MODE --default --no-werror --sanitize=none \
      "${DEFS[@]}" -I "$INC" -I "$SRC" \
      $SSL_CFLAGS $ZLIB_CFLAGS $BROTLI_CFLAGS -o "$out" >"$log" 2>&1; then
    return 1
  fi
  return 0
}

MAX_JOBS="${CB_BUILD_JOBS:-4}"
pids=()
srcs=()
failed=0
for src in "${SOURCES[@]}"; do
  while [ "$(jobs -rp | wc -l | tr -d ' ')" -ge "$MAX_JOBS" ]; do
    sleep 0.2
  done
  compile_one "$src" &
  pids+=("$!")
  srcs+=("$src")
done
idx=0
for pid in "${pids[@]}"; do
  if ! wait "$pid"; then
    stem="$(basename "${srcs[$idx]}" .cp)"
    echo "error: failed to compile ${srcs[$idx]}" >&2
    tail -n 30 "$OBJDIR/$stem.log" >&2 || true
    failed=1
  fi
  idx=$((idx + 1))
done
if [ "$failed" = "1" ]; then
  exit 1
fi

OBJECTS=()
for src in "${SOURCES[@]}"; do
  OBJECTS+=("$OBJDIR/$(basename "$src" .cp).o")
done

# ---- link ----
# shellcheck disable=SC2086
"$LINKER" "${OBJECTS[@]}" "${SHIM_OBJS[@]}" "$RUNTIME_A" \
  $( [ -f "$SAFECRT_A" ] && echo "$SAFECRT_A" ) \
  $SSL_LIBS $ZLIB_LIBS $BROTLI_LIBS "${LINK_EXTRA[@]}" -lm -o "$BIN"
echo "built bin/cplus-browser-agent"

if [ "$MODE" = "--release" ]; then
  OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
  [ "$OS" = "darwin" ] && OS="macos"
  ARCH="$(uname -m)"
  case "$ARCH" in
    arm64|aarch64) ARCH="arm64" ;;
    x86_64|amd64) ARCH="x86_64" ;;
  esac
  mkdir -p "$PROJECT_DIR/dist"
  cp "$BIN" "$PROJECT_DIR/dist/cplus-browser-agent-${OS}-${ARCH}"
  echo "copied dist/cplus-browser-agent-${OS}-${ARCH}"
fi
echo "bin/cplus-browser-agent"
