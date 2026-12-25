#!/usr/bin/env bash
# build-wasm.sh — rebuild every WebAssembly target used by web/index.html.
#
# Pipeline (no emscripten, no wasi-sdk): `c+ --emit-c` lowers each Modern C+
# source to C, then clang compiles that C together with the freestanding
# mini-libc in web/wasm_shim (malloc, printf, a virtual FS, a few math calls)
# for the wasm32 target. The same C+ sources that build the native binaries
# produce the .wasm files; nothing is re-implemented for the browser.
#
# Usage: web/build-wasm.sh [--games-only|--apps-only]
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$DIR/.." && pwd)"
OUT="$DIR/wasm"
BUILD="$ROOT/build/wasm"
SHIM="$DIR/wasm_shim"
CPLUS="${CPLUS_BIN:-$HOME/.capy/work/cplus-sdk/bin/c+}"
[ -x "$CPLUS" ] || CPLUS="$(command -v c+ || true)"
if [ -z "$CPLUS" ] || [ ! -x "$CPLUS" ]; then echo "error: C+ compiler not found (set CPLUS_BIN)" >&2; exit 1; fi
if ! clang --target=wasm32 -print-targets 2>/dev/null | grep -q wasm32; then
  echo "error: this clang has no wasm32 target" >&2; exit 1
fi

RESOURCE_INCLUDE="$(clang --target=wasm32 -print-resource-dir)/include"
CFLAGS=(-O2 -ffreestanding -ffp-contract=off -fno-builtin -nostdinc
        -isystem "$RESOURCE_INCLUDE" -isystem "$SHIM" -w)
GAME_HEAP=$((24 * 1024 * 1024))
APP_HEAP=$((48 * 1024 * 1024))
GAME_MEM_INIT=$((32 * 1024 * 1024))
GAME_MEM_MAX=$((64 * 1024 * 1024))
APP_MEM_INIT=$((56 * 1024 * 1024))
APP_MEM_MAX=$((128 * 1024 * 1024))

mkdir -p "$OUT" "$BUILD"
MODE="${1:-all}"

lower() { # lower <src.cp> <out.c>
  local src="$1" out="$2"
  rm -f "$out"
  "$CPLUS" build "$src" --release --no-werror --emit-c "$out" -o "$BUILD/_link_probe" >"$BUILD/lower.log" 2>&1 || true
  if [ ! -s "$out" ]; then echo "error: c+ could not lower $src (see $BUILD/lower.log)" >&2; exit 1; fi
}

build_libc() { # build_libc <heap-bytes> <object>
  clang --target=wasm32 "${CFLAGS[@]}" -DHEAP_BYTES="$1" -c "$SHIM/wasm_libc.c" -o "$2"
}

link_wasm() { # link_wasm <out.wasm> <objects...> -- <mem-init> <mem-max>
  local out="$1"; shift
  local objs=()
  while [ "$1" != "--" ]; do objs+=("$1"); shift; done
  shift
  clang --target=wasm32 -nostdlib -Wl,--no-entry -Wl,--strip-debug \
        -Wl,--initial-memory="$1" -Wl,--max-memory="$2" -Wl,-z,stack-size=1048576 \
        -o "$out" "${objs[@]}"
  printf '  %-22s %6s KB\n' "$(basename "$out")" "$(( $(wc -c < "$out") / 1024 ))"
}

build_game() { # build_game <name> <project-dir> <wrapper-file>
  local name="$1" proj="$2" wrapper="$3"
  lower "$proj/src/main.cp" "$BUILD/$name.c"
  local obj="$BUILD/${name}_wrap.o"
  clang --target=wasm32 "${CFLAGS[@]}" -x c -DCP_LOWERED_SOURCE="\"$BUILD/$name.c\"" \
        -I "$proj/src" -c "$wrapper" -o "$obj"
  link_wasm "$OUT/$name.wasm" "$obj" "$BUILD/wasm_libc_games.o" -- "$GAME_MEM_INIT" "$GAME_MEM_MAX"
}

build_app() { # build_app <name> <src.cp> [include-dir]
  local name="$1" src="$2" inc="${3:-}"
  lower "$src" "$BUILD/$name.c"
  local obj="$BUILD/${name}_wrap.o"
  local extra=()
  [ -n "$inc" ] && extra+=(-I "$inc")
  clang --target=wasm32 "${CFLAGS[@]}" -x c -DCP_LOWERED_SOURCE="\"$BUILD/$name.c\"" \
        "${extra[@]}" -c "$SHIM/cli_wasm.c" -o "$obj"
  link_wasm "$OUT/$name.wasm" "$obj" "$BUILD/wasm_libc_apps.o" -- "$APP_MEM_INIT" "$APP_MEM_MAX"
}

if [ "$MODE" != "--apps-only" ]; then
  echo "== games (software framebuffer -> canvas)"
  build_libc "$GAME_HEAP" "$BUILD/wasm_libc_games.o"
  build_game doom        "$ROOT/games-3d/doom-cplus"     "$ROOT/games-3d/doom-cplus/wasm/doom_wasm.cp"
  build_game last-drop   "$ROOT/games-3d/last-drop"      "$ROOT/games-3d/last-drop/wasm/lastdrop_wasm.cp"
  build_game formula     "$ROOT/games-3d/formula-cplus"  "$ROOT/games-3d/formula-cplus/wasm/formula_wasm.cp"
  build_game marrow      "$ROOT/games-3d/marrow-diorama" "$ROOT/games-3d/marrow-diorama/wasm/marrow_wasm.cp"
  build_game crow-flock  "$ROOT/games-3d/crow-flock"     "$ROOT/games-3d/crow-flock/wasm/crow_wasm.cp"
fi

if [ "$MODE" != "--games-only" ]; then
  echo "== apps / sims (terminal harness)"
  build_libc "$APP_HEAP" "$BUILD/wasm_libc_apps.o"
  build_app uq             "$ROOT/cli-devtools/uq/src/uq.cp"                  "$ROOT/cli-devtools/uq/src"
  build_app python-parser  "$ROOT/compilers-infra/python-parser/src/python_parser.cp" "$ROOT/compilers-infra/python-parser/src"
  build_app cplusdb        "$ROOT/compilers-infra/cplusdb/src/cplusdb.cp"     "$ROOT/compilers-infra/cplusdb/src"
  build_app mu             "$ROOT/ai-agents/mu/src/main.cp"                   "$ROOT/ai-agents/mu/src"
  build_app cpip           "$ROOT/cli-devtools/cpip/src/cpip.cp"              "$ROOT/cli-devtools/cpip/src"
  build_app crow-flock-sim "$ROOT/games-3d/crow-flock/src/main.cp"            "$ROOT/games-3d/crow-flock/src"
fi

echo "done -> $OUT"

# Emit the base64 bundle the page loads (so it also works from file://.
python3 - "$OUT" <<'PY'
import base64, json, os, sys
out = sys.argv[1]
names = ["doom", "last-drop", "formula", "marrow", "crow-flock",
         "uq", "python-parser", "cplusdb", "mu", "cpip", "crow-flock-sim"]
entries = {}
for n in names:
    p = os.path.join(out, n + ".wasm")
    if os.path.exists(p):
        entries[n] = base64.b64encode(open(p, "rb").read()).decode("ascii")
with open(os.path.join(out, "bundle.js"), "w") as f:
    f.write("/* generated by web/build-wasm.sh from the .wasm files in this folder */\n")
    f.write("window.CP_WASM_B64 = {\n")
    items = sorted(entries.items())
    for i, (k, v) in enumerate(items):
        f.write("  %s: %s%s\n" % (json.dumps(k), json.dumps(v), "," if i + 1 < len(items) else ""))
    f.write("};\n")
print("  bundle.js              %6d KB (%d modules)" % (os.path.getsize(os.path.join(out, "bundle.js")) // 1024, len(entries)))
PY
