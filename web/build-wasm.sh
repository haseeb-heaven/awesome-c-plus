#!/usr/bin/env bash
# build-wasm.sh — rebuild every WebAssembly target used by web/index.html.
#
# Pipeline (no emscripten, no wasi-sdk): `c+ --emit-c` lowers each Modern C+
# source to C, then clang compiles that C together with the freestanding
# mini-libc in web/wasm_shim (malloc, printf, a virtual FS, a few math calls)
# for the wasm32 target. The same C+ sources that build the native binaries
# produce the .wasm files; nothing is re-implemented for the browser.
#
# Usage: web/build-wasm.sh [--games-only|--apps-only] [target ...]
#   With target names (snake, pacman, tic-tac-toe, ...) only those are built.
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$DIR/.." && pwd)"
OUT="$DIR/wasm"
BUILD="$ROOT/build/wasm"
SHIM="$DIR/wasm_shim"
CPLUS="${CPLUS_BIN:-$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+}"
[ -x "$CPLUS" ] || CPLUS="$(command -v c+ || true)"
if [ -z "$CPLUS" ] || [ ! -x "$CPLUS" ]; then echo "error: C+ compiler not found (set CPLUS_BIN)" >&2; exit 1; fi
SDKDIR="$(cd "$(dirname "$CPLUS")/.." && pwd)"
if ! clang --target=wasm32 -print-targets 2>/dev/null | grep -q wasm32; then
  echo "error: this clang has no wasm32 target" >&2; exit 1
fi

RESOURCE_INCLUDE="$(clang --target=wasm32 -print-resource-dir)/include"
CFLAGS=(-O2 -ffreestanding -ffp-contract=off -fno-builtin -nostdinc
        -isystem "$RESOURCE_INCLUDE" -isystem "$SHIM" -isystem "$SHIM/sdl3inc"
        -I "$SDKDIR/third_party/ctl" -w)
GAME_HEAP=$((24 * 1024 * 1024))
APP_HEAP=$((48 * 1024 * 1024))
# 40 MiB: 2D game statics (framebuffer + scratch) + heap
GAME_MEM_INIT=$((40 * 1024 * 1024))
GAME_MEM_MAX=$((80 * 1024 * 1024))
# formula-cplus (3D): 260k-triangle world mesh + scratch mesh + the 960x540
# framebuffers need a larger initial memory than the 2D games.
FORMULA_MEM_INIT=$((64 * 1024 * 1024))
FORMULA_MEM_MAX=$((128 * 1024 * 1024))
APP_MEM_INIT=$((80 * 1024 * 1024))
APP_MEM_MAX=$((2048 * 1024 * 1024))
# cgimp (image editor): 16 snapshot history states of a 960x600 RGBA document
# plus layer/stroke/filter scratch need a bigger heap than the small apps.
CGIMP_HEAP=$((96 * 1024 * 1024))
CGIMP_MEM_INIT=$((104 * 1024 * 1024))
CGIMP_MEM_MAX=$((192 * 1024 * 1024))
# cody (code editor): a document is the piece table + undo snapshots + the
# highlight state cache; 24 MiB heap is plenty for the browser demo documents.
CODY_HEAP=$((24 * 1024 * 1024))
CODY_MEM_INIT=$((32 * 1024 * 1024))
CODY_MEM_MAX=$((96 * 1024 * 1024))
# code-editor (GTK4 editor core in the browser): document buffers + undo
# history + the per-line highlight state cache; 24 MiB heap is plenty.
CODE_EDITOR_HEAP=$((24 * 1024 * 1024))
CODE_EDITOR_MEM_INIT=$((32 * 1024 * 1024))
CODE_EDITOR_MEM_MAX=$((96 * 1024 * 1024))
# Goose GUI apps (calculator, pomodoro, e-journal, pixel-studio): each font
# size keeps a 1024x512 glyph atlas texture (2 MiB) plus the 1 MiB framebuffer.
CUI_HEAP=$((32 * 1024 * 1024))
CUI_MEM_INIT=$((64 * 1024 * 1024))
CUI_MEM_MAX=$((256 * 1024 * 1024))

mkdir -p "$OUT" "$BUILD"
MODE="all"
TARGETS=()
for arg in "$@"; do
  case "$arg" in
    --games-only|--apps-only) MODE="$arg" ;;
    *) TARGETS+=("$arg") ;;
  esac
done
want() {
  local name="$1"
  local t
  if [ "${#TARGETS[@]}" -gt 0 ]; then
    for t in "${TARGETS[@]}"; do [ "$t" = "$name" ] && return 0; done
    return 1
  fi
  case "$MODE" in
    --apps-only) return 1 ;;
    --games-only) [ "$name" != "__app" ] && return 0; return 1 ;;
    *) return 0 ;;
  esac
}
# Goose GUI apps are built in every mode except --games-only, and by name when
# targets are passed on the command line.
cui_want() {
  local name="$1"
  local t
  if [ "${#TARGETS[@]}" -gt 0 ]; then
    for t in "${TARGETS[@]}"; do [ "$t" = "$name" ] && return 0; done
    return 1
  fi
  [ "$MODE" = "--games-only" ] && return 1
  return 0
}

lower() { # lower <src.cp> <out.c>
  local src="$1" out="$2"
  local hpdir="$BUILD/hp_$(basename "$out" .c)"
  rm -rf "$hpdir"; mkdir -p "$hpdir"
  rm -f "$out"
  snapshot_hp "$hpdir" &
  local watcher=$!
  TMPDIR="$hpdir" "$CPLUS" "$src" --release --no-werror --emit-c "$out" -o "$BUILD/_link_probe" >"$BUILD/lower.log" 2>&1 || true
  stop_snapshot "$watcher"
  restore_hp "$hpdir"
  if [ ! -s "$out" ]; then echo "error: c+ could not lower $src (see $BUILD/lower.log)" >&2; exit 1; fi
  python3 "$SHIM/inline_hp.py" "$out"
}

# c+ 0.4.0 --emit-c / -E leave #include lines pointing at transient
# cplus-hp-*.h lowered headers that c+ deletes on exit; snapshot them while
# the compiler runs so the output can be made self-contained afterwards.
snapshot_hp() { # snapshot_hp <dir>
  local dir="$1"
  while :; do
    for f in "$dir"/cplus-hp-*.h; do
      [ -s "$f" ] && cp -f "$f" "$dir/keep-$(basename "$f")" 2>/dev/null
    done
    sleep 0.05
  done
}

stop_snapshot() { # stop_snapshot <pid>
  kill "$1" 2>/dev/null || true
  wait "$1" 2>/dev/null || true
}

restore_hp() { # restore_hp <dir>
  local dir="$1"
  for f in "$dir"/keep-cplus-hp-*.h; do
    [ -e "$f" ] || continue
    cp -f "$f" "$dir/$(basename "$f" | sed 's/^keep-//')"
  done
}

# c+ --emit-c rewrites .hp includes to short-lived temp files that are gone
# when c+ exits. Flatten local and SDK .hp headers first so the emitted C is
# self-contained. See web/wasm_shim/flatten_hp.py.
lower_core() { # lower_core <src.cp> <out.c> <name>
  local src="$1" out="$2" name="$3"
  # Snapshot the transient cplus-hp-*.h headers while c+ lowers the core (same
  # pipeline as lower()); this keeps the C+ stdlib headers as real includes so
  # the safety analyser sees them in SDK context.
  local hpdir="$BUILD/hp_core_$name"
  rm -rf "$hpdir"; mkdir -p "$hpdir"
  rm -f "$out"
  snapshot_hp "$hpdir" &
  local watcher=$!
  TMPDIR="$hpdir" "$CPLUS" "$src" --release --no-werror --emit-c "$out" -o "$BUILD/_link_probe" >"$BUILD/lower.log" 2>&1 || true
  stop_snapshot "$watcher"
  restore_hp "$hpdir"
  if [ -s "$out" ]; then
    python3 "$SHIM/inline_hp.py" "$out"
    return 0
  fi
  # fallback: flatten local + SDK headers then lower
  local flat="$BUILD/$name.flat.cp"
  python3 "$SHIM/flatten_hp.py" "$src" "$flat" -I "$SDKDIR" -I "$SDKDIR/stdlib"
  CPLUS_KEEP_TEMP=1 "$CPLUS" "$flat" --release --no-werror --emit-c "$out" -o "$BUILD/_link_probe" >"$BUILD/lower.log" 2>&1 || true
  if [ ! -s "$out" ]; then echo "error: c+ could not lower $src (see $BUILD/lower.log)" >&2; exit 1; fi
}

build_libc() { # build_libc <heap-bytes> <object> [extra-flags]
  local heap="$1" obj="$2"; shift 2 || true
  clang --target=wasm32 "${CFLAGS[@]}" "$@" -DHEAP_BYTES="$heap" -c "$SHIM/wasm_libc.c" -o "$obj"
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
  if ! lower "$proj/src/main.cp" "$BUILD/$name.c"; then
    echo "  warning: ${name}.wasm skipped (lowering failed, see $BUILD/lower.log)"
    return 0
  fi
  local obj="$BUILD/${name}_wrap.o"
  if ! clang --target=wasm32 "${CFLAGS[@]}" -x c -DCP_LOWERED_SOURCE="\"$BUILD/$name.c\"" \
        -I "$proj/src" -c "$wrapper" -o "$obj"; then
    echo "  warning: ${name}.wasm skipped (wrapper compile failed)"
    return 0
  fi
  link_wasm "$OUT/$name.wasm" "$obj" "$BUILD/wasm_libc_games.o" -- "$GAME_MEM_INIT" "$GAME_MEM_MAX"
}

build_core_game() { # build_core_game <name> <project-dir> <core.cp> <wrapper>
  local name="$1" proj="$2" core="$3" wrapper="$4"
  lower_core "$core" "$BUILD/$name.c" "$name"
  local obj="$BUILD/${name}_wrap.o"
  clang --target=wasm32 "${CFLAGS[@]}" -x c -DCP_LOWERED_SOURCE="\"$BUILD/$name.c\"" \
        -I "$proj/src" -c "$wrapper" -o "$obj"
  link_wasm "$OUT/$name.wasm" "$obj" "$BUILD/wasm_libc_games.o" -- "$GAME_MEM_INIT" "$GAME_MEM_MAX"
}

build_doom() { # doom-cplus: the pure BLOOM engine (no SDL); WAD is fetched by the page
  local name="doom" proj="$ROOT/games/doom-cplus"
  lower_core "$proj/src/doom_engine.cp" "$BUILD/doom.c" "$name"
  local obj="$BUILD/doom_wrap.o"
  clang --target=wasm32 "${CFLAGS[@]}" -x c -DCP_LOWERED_SOURCE="\"$BUILD/doom.c\"" \
        -I "$proj/src" -c "$proj/wasm/doom_wasm.cp" -o "$obj"
  # static engine state (~12 MiB) + 24 MiB heap + 1 MiB stack
  link_wasm "$OUT/doom.wasm" "$obj" "$BUILD/wasm_libc_games.o" -- "$((56 * 1024 * 1024))" "$((96 * 1024 * 1024))"
}

# formula-cplus — the 3D Formula Blood port (games/formula-cplus). It is the
# same game.hp / ui.hp / render.hp / physics.hp / race.hp source tree as the
# SDL3 desktop binary, lowered without SDL3 (games/formula-cplus/wasm). Its
# header tree is too large for the flatten_hp -> --emit-c path (the C+
# frontend traps on that flattened file), so it is lowered with `c+ -E` and
# extract_lowered.py keeps the lowered C+ body for the wasm backend.
build_formula() {
  local entry="$ROOT/games/formula-cplus/wasm/formula_core.cp"
  local pre="$BUILD/formula.pre.c"
  local hpdir="$BUILD/formula_hp"
  rm -rf "$hpdir" "$pre" "$BUILD/formula.c"
  mkdir -p "$hpdir"
  snapshot_hp "$hpdir" &
  local watcher=$!
  TMPDIR="$hpdir" "$CPLUS" "$entry" --release --no-werror -E -o "$pre" >"$BUILD/lower.log" 2>&1 || true
  stop_snapshot "$watcher"
  restore_hp "$hpdir"
  if [ ! -s "$pre" ]; then echo "error: c+ could not lower $entry (see $BUILD/lower.log)" >&2; exit 1; fi
  python3 "$SHIM/extract_lowered.py" "$pre" "$BUILD/formula.c"
  local obj="$BUILD/formula_wrap.o"
  clang --target=wasm32 "${CFLAGS[@]}" -x c -DCP_LOWERED_SOURCE="\"$BUILD/formula.c\"" \
        -c "$ROOT/games/formula-cplus/wasm/formula_wasm.cp" -o "$obj"
  link_wasm "$OUT/formula.wasm" "$obj" "$BUILD/wasm_libc_games.o" -- "$FORMULA_MEM_INIT" "$FORMULA_MEM_MAX"
}

# cgimp — the raster image editor (apps/cgimp). The browser build lowers the
# shared editor core (cgimp_doc.hp: image, filters, selection, ops, layers,
# history) with no SDL3 and no stb codec; the page passes RGBA pixels in and
# out (canvas ImageData) and draws its own toolbar around the canvas.
build_cgimp() {
  local entry="$ROOT/apps/cgimp/wasm/cgimp_core.cp"
  local flat="$BUILD/cgimp.flat.cp"
  python3 "$SHIM/flatten_hp.py" "$entry" "$flat" \
    -I "$ROOT/apps/cgimp/src" -I "$ROOT/apps/cgimp/wasm" -I "$SDKDIR" -I "$SDKDIR/stdlib"
  rm -f "$BUILD/cgimp.c"
  CPLUS_KEEP_TEMP=1 "$CPLUS" "$flat" --release --no-werror --emit-c "$BUILD/cgimp.c" \
    -o "$BUILD/_link_probe" >"$BUILD/lower.log" 2>&1 || true
  if [ ! -s "$BUILD/cgimp.c" ]; then echo "error: c+ could not lower $entry (see $BUILD/lower.log)" >&2; exit 1; fi
  local obj="$BUILD/cgimp_wrap.o"
  clang --target=wasm32 "${CFLAGS[@]}" -x c -DCP_LOWERED_SOURCE="\"$BUILD/cgimp.c\"" \
    -I "$ROOT/apps/cgimp/src" -I "$SDKDIR/third_party/stb" \
    -c "$ROOT/apps/cgimp/wasm/cgimp_wasm.cp" -o "$obj"
  link_wasm "$OUT/cgimp.wasm" "$obj" "$BUILD/wasm_libc_cgimp.o" -- "$CGIMP_MEM_INIT" "$CGIMP_MEM_MAX"
}

# cody — the code editor (apps/cody). The browser build lowers the shared
# editor core (cody_engine.hp with CODY_WASM: piece-table buffer, undo/redo,
# find/replace + regex, syntax highlighting, line ops, indent detection,
# bracket matching) with no SDL3, no zlib and no CLI; the page draws the rows
# returned by cp_render() and sends edits back into the same core.
build_cody() {
  local entry="$ROOT/apps/cody/wasm/cody_core_wasm.cp"
  local flat="$BUILD/cody.flat.cp"
  python3 "$SHIM/flatten_hp.py" "$entry" "$flat" \
    -I "$ROOT/apps/cody/src" -I "$ROOT/apps/cody/wasm" -I "$SDKDIR" -I "$SDKDIR/stdlib"
  rm -f "$BUILD/cody.c"
  CPLUS_KEEP_TEMP=1 "$CPLUS" "$flat" --release --sanitize=none --no-werror --emit-c "$BUILD/cody.c" \
    -o "$BUILD/_link_probe" >"$BUILD/lower.log" 2>&1 || true
  if [ ! -s "$BUILD/cody.c" ]; then echo "error: c+ could not lower $entry (see $BUILD/lower.log)" >&2; exit 1; fi
  local obj="$BUILD/cody_wrap.o"
  clang --target=wasm32 "${CFLAGS[@]}" -x c -DCP_LOWERED_SOURCE="\"$BUILD/cody.c\"" \
    -I "$ROOT/apps/cody/src" -c "$ROOT/apps/cody/wasm/cody_wasm.cp" -o "$obj"
  link_wasm "$OUT/cody.wasm" "$obj" "$BUILD/wasm_libc_cody.o" -- "$CODY_MEM_INIT" "$CODY_MEM_MAX"
}

# code-editor — the GTK4 editor's shared Modern C+ core (apps/code-editor):
# TextBuffer, UndoHistory, TextSearch, LanguageMap and SyntaxHighlighter from
# src/editor_core.hp, wrapped by wasm/editor_core.cp. The page draws the rows
# returned by cp_render() and sends edits, undo and search back.
build_code_editor() {
  local entry="$ROOT/apps/code-editor/wasm/editor_core.cp"
  local flat="$BUILD/code-editor.flat.cp"
  python3 "$SHIM/flatten_hp.py" "$entry" "$flat" \
    -I "$ROOT/apps/code-editor/src" -I "$ROOT/apps/code-editor/wasm" -I "$SDKDIR" -I "$SDKDIR/stdlib"
  rm -f "$BUILD/code-editor.c"
  CPLUS_KEEP_TEMP=1 "$CPLUS" "$flat" --release --sanitize=none --no-werror --emit-c "$BUILD/code-editor.c" \
    -o "$BUILD/_link_probe" >"$BUILD/lower.log" 2>&1 || true
  if [ ! -s "$BUILD/code-editor.c" ]; then echo "error: c+ could not lower $entry (see $BUILD/lower.log)" >&2; exit 1; fi
  local obj="$BUILD/code-editor_wrap.o"
  clang --target=wasm32 "${CFLAGS[@]}" -x c -DCP_LOWERED_SOURCE="\"$BUILD/code-editor.c\"" \
    -I "$ROOT/apps/code-editor/src" -c "$ROOT/apps/code-editor/wasm/editor_wasm.c" -o "$obj"
  link_wasm "$OUT/code-editor.wasm" "$obj" "$BUILD/wasm_libc_code_editor.o" -- "$CODE_EDITOR_MEM_INIT" "$CODE_EDITOR_MEM_MAX"
}

# Goose GUI apps — the shared SDL3 UI toolkit (apps/common/cui.hp) built
# against web/wasm_shim/sdl3inc/SDL3/SDL.h (software RGBA framebuffer + event queue)
# with an embedded TrueType font and the stb headers for the glyph atlas and
# PNG export. The app's own main.cp is lowered unmodified; the wrapper renames
# main() away and steps the same UI/state every frame.
build_stb_wasm() {
  local obj="$BUILD/stb_wasm.o"
  if [ ! -f "$obj" ] || [ "$SDKDIR/third_party/stb/stb_impl.c" -nt "$obj" ]; then
    clang --target=wasm32 "${CFLAGS[@]}" -I "$SDKDIR/third_party/stb" -c "$SDKDIR/third_party/stb/stb_impl.c" -o "$obj"
  fi
}

build_sdl_wasm() {
  local obj="$BUILD/sdl3_wasm.o"
  if [ ! -f "$obj" ] || [ "$SHIM/sdl3_wasm.c" -nt "$obj" ] || [ "$SHIM/sdl3inc/SDL3/SDL.h" -nt "$obj" ]; then
    clang --target=wasm32 "${CFLAGS[@]}" -c "$SHIM/sdl3_wasm.c" -o "$obj"
  fi
}

gen_font_data() {
  local ttf="$SHIM/fonts/Barlow-Regular.ttf"
  local out="$BUILD/font_data.c"
  if [ ! -f "$out" ] || [ "$ttf" -nt "$out" ]; then
    python3 - "$ttf" "$out" <<'PY'
import sys
src, dst = sys.argv[1], sys.argv[2]
data = open(src, "rb").read()
with open(dst, "w") as f:
    f.write("/* generated from web/wasm_shim/fonts/Barlow-Regular.ttf (SIL OFL 1.1) */\n")
    f.write("unsigned char cp_ui_font_ttf[] = {\n")
    for i in range(0, len(data), 20):
        f.write("  " + ",".join(str(b) for b in data[i:i + 20]) + ",\n")
    f.write("};\nint cp_ui_font_ttf_len = %d;\n" % len(data))
PY
  fi
  clang --target=wasm32 "${CFLAGS[@]}" -c "$out" -o "$BUILD/font_data.o"
}

build_cui_app() { # build_cui_app <name> <project-dir> <wrapper.c>
  local name="$1" proj="$2" wrapper="$3"
  local hpdir="$BUILD/hp_$name"
  rm -rf "$hpdir"; mkdir -p "$hpdir"
  rm -f "$BUILD/$name.c"
  snapshot_hp "$hpdir" &
  local watcher=$!
  TMPDIR="$hpdir" "$CPLUS" "$proj/src/main.cp" --release --sanitize=none --no-werror --emit-c "$BUILD/$name.c" \
    -o "$BUILD/_link_probe" -I "$SHIM/sdl3inc" -I "$SDKDIR/third_party/stb" >"$BUILD/lower.log" 2>&1 || true
  stop_snapshot "$watcher"
  restore_hp "$hpdir"
  if [ ! -s "$BUILD/$name.c" ]; then
    echo "error: c+ could not lower $proj/src/main.cp (see $BUILD/lower.log)" >&2; exit 1
  fi
  python3 "$SHIM/inline_hp.py" "$BUILD/$name.c"
  # Every STL string reserves its own VM arena; 64 MiB each quickly exhausts
  # the browser memory ceiling, so the cui apps reserve 4 MiB per string.
  python3 - "$BUILD/$name.c" <<'PYCUI'
import sys
p = sys.argv[1]
with open(p, encoding="utf-8", errors="replace") as f:
    s = f.read()
s = s.replace("#define CPLUS_STL_STRING_RESERVE ((size_t)64u * 1024u * 1024u)",
              "#define CPLUS_STL_STRING_RESERVE ((size_t)2u * 1024u * 1024u)")
s = s.replace("#define STDLIB_DATASTACK_RESERVE ((size_t)256u * 1024u * 1024u)",
              "#define STDLIB_DATASTACK_RESERVE ((size_t)4u * 1024u * 1024u)")
s = s.replace("#define STDLIB_ARENA_RESERVE ((size_t)64u * 1024u * 1024u)",
              "#define STDLIB_ARENA_RESERVE ((size_t)2u * 1024u * 1024u)")
# wasm32 without threads has no TLS: the per-thread scratch pointers the STL
# string layer keeps would stay null, so they become plain statics.
s = s.replace("__thread ", "")
with open(p, "w", encoding="utf-8") as f:
    f.write(s)
PYCUI
  local obj="$BUILD/${name}_wrap.o"
  clang --target=wasm32 "${CFLAGS[@]}" -x c -DCP_LOWERED_SOURCE="\"$BUILD/$name.c\"" \
    -I "$ROOT/apps/common" -I "$SDKDIR/stdlib" -I "$SDKDIR/third_party/stb" \
    -c "$wrapper" -o "$obj"
  link_wasm "$OUT/$name.wasm" "$obj" "$BUILD/sdl3_wasm.o" "$BUILD/wasm_libc_cui.o" "$BUILD/stb_wasm.o" "$BUILD/font_data.o" \
    -- "$CUI_MEM_INIT" "$CUI_MEM_MAX"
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

# build_app_hp <name> <src.cp> <include-dir> <wrapper.c>
# Apps whose entry source includes local .hp headers (sysmon): flatten the
# headers first so the emitted C is self-contained, and compile the app's own
# wasm wrapper (it keeps the CLI shim and adds extra exports on top).
build_app_hp() {
  local name="$1" src="$2" inc="$3" wrapper="$4"
  lower "$src" "$BUILD/$name.c"
  local obj="$BUILD/${name}_wrap.o"
  clang --target=wasm32 "${CFLAGS[@]}" -x c -DCP_LOWERED_SOURCE="\"$BUILD/$name.c\"" \
        -I "$inc" -c "$wrapper" -o "$obj"
  link_wasm "$OUT/$name.wasm" "$obj" "$BUILD/wasm_libc_apps.o" -- "$APP_MEM_INIT" "$APP_MEM_MAX"
}

GAMES=(formula snake maze-3d retro-maze-3d pacman doom tic-tac-toe neon-breakout sky-dash super-goose voxel-runner)
APPS=(uq cpython cplusdb mu cpip devbox sysbench sysmon)
CUIAPPS=(calculator pomodoro e-journal pixel-studio)
need_games_libc=0
need_apps_libc=0
need_cgimp=0
need_cody=0
need_code_editor=0
need_cui=0
if [ "${#TARGETS[@]}" -gt 0 ]; then
  for t in "${TARGETS[@]}"; do
    [ "$t" = "cgimp" ] && need_cgimp=1
    [ "$t" = "cody" ] && need_cody=1
    [ "$t" = "code-editor" ] && need_code_editor=1
    for c in "${CUIAPPS[@]}"; do [ "$t" = "$c" ] && need_cui=1; done
  done
else
  [ "$MODE" = "--games-only" ] || need_cgimp=1
  [ "$MODE" = "--games-only" ] || need_cody=1
  [ "$MODE" = "--games-only" ] || need_code_editor=1
  [ "$MODE" = "--games-only" ] || need_cui=1
fi
[ "$MODE" = "--apps-only" ] || for g in "${GAMES[@]}"; do want "$g" && need_games_libc=1; done
[ "$MODE" = "--games-only" ] || for a in "${APPS[@]}"; do want "$a" && need_apps_libc=1; done

if [ "$need_games_libc" = "1" ]; then
  echo "== games (software framebuffer -> canvas)"
  build_libc "$GAME_HEAP" "$BUILD/wasm_libc_games.o"
  if want formula; then build_formula; fi
  if want snake; then build_core_game snake "$ROOT/games/snake" "$ROOT/games/snake/src/core.cp" "$ROOT/games/snake/wasm/snake_wasm.cp"; fi
  if want maze-3d; then build_core_game maze-3d "$ROOT/games/maze-3d" "$ROOT/games/maze-3d/src/core.cp" "$ROOT/games/maze-3d/wasm/maze3d_wasm.cp"; fi
  if want retro-maze-3d; then build_core_game retro-maze-3d "$ROOT/games/retro-maze-3d" "$ROOT/games/retro-maze-3d/src/core.cp" "$ROOT/games/retro-maze-3d/wasm/retromaze_wasm.cp"; fi
  if want pacman; then build_core_game pacman "$ROOT/games/pacman" "$ROOT/games/pacman/src/core.cp" "$ROOT/games/pacman/wasm/pacman_wasm.cp"; fi
  if want doom; then build_doom; fi
  if want tic-tac-toe; then build_core_game tic-tac-toe "$ROOT/apps/tic-tac-toe" "$ROOT/apps/tic-tac-toe/src/core.cp" "$ROOT/apps/tic-tac-toe/wasm/ttt_wasm.cp"; fi
  if want neon-breakout; then build_core_game neon-breakout "$ROOT/games/neon-breakout" "$ROOT/games/neon-breakout/wasm/neon_breakout_core.cp" "$ROOT/games/neon-breakout/wasm/neon_breakout_wasm.cp"; fi
  if want sky-dash; then build_core_game sky-dash "$ROOT/games/sky-dash" "$ROOT/games/sky-dash/wasm/sky_dash_core.cp" "$ROOT/games/sky-dash/wasm/sky_dash_wasm.cp"; fi
  if want super-goose; then build_core_game super-goose "$ROOT/games/super-goose" "$ROOT/games/super-goose/wasm/super_goose_core.cp" "$ROOT/games/super-goose/wasm/super_goose_wasm.cp"; fi
  if want voxel-runner; then build_core_game voxel-runner "$ROOT/games/voxel-runner" "$ROOT/games/voxel-runner/wasm/voxel_runner_core.cp" "$ROOT/games/voxel-runner/wasm/voxel_runner_wasm.cp"; fi
fi

if [ "$need_cgimp" = "1" ]; then
  echo "== editors (image editor -> canvas)"
  build_libc "$CGIMP_HEAP" "$BUILD/wasm_libc_cgimp.o"
  build_cgimp
fi

if [ "$need_cody" = "1" ]; then
  echo "== editors (code editor -> page canvas)"
  build_libc "$CODY_HEAP" "$BUILD/wasm_libc_cody.o"
  build_cody
fi

if [ "$need_code_editor" = "1" ]; then
  echo "== editors (GTK4 code editor core -> page canvas)"
  build_libc "$CODE_EDITOR_HEAP" "$BUILD/wasm_libc_code_editor.o"
  build_code_editor
fi

if [ "$need_cui" = "1" ]; then
  echo "== apps (Goose GUI apps -> canvas)"
  build_libc "$CUI_HEAP" "$BUILD/wasm_libc_cui.o"
  build_stb_wasm
  build_sdl_wasm
  gen_font_data
  if cui_want calculator; then build_cui_app calculator "$ROOT/apps/calculator" "$ROOT/apps/calculator/wasm/calculator_wasm.c"; fi
  if cui_want pomodoro; then build_cui_app pomodoro "$ROOT/apps/pomodoro" "$ROOT/apps/pomodoro/wasm/pomodoro_wasm.c"; fi
  if cui_want e-journal; then build_cui_app e-journal "$ROOT/apps/e-journal" "$ROOT/apps/e-journal/wasm/e_journal_wasm.c"; fi
  if cui_want pixel-studio; then build_cui_app pixel-studio "$ROOT/apps/pixel-studio" "$ROOT/apps/pixel-studio/wasm/pixel_studio_wasm.c"; fi
fi

if [ "$need_apps_libc" = "1" ]; then
  echo "== apps / sims (terminal harness)"
  build_libc "$APP_HEAP" "$BUILD/wasm_libc_apps.o"
  if want uq; then build_app uq "$ROOT/apps/uq/src/uq.cp" "$ROOT/apps/uq/src"; fi
  if want cpython; then build_app cpython "$ROOT/apps/cpython/src/cpython.cp" "$ROOT/apps/cpython/src"; fi
  if want cplusdb; then build_app cplusdb "$ROOT/apps/cplusdb/src/cplusdb.cp" "$ROOT/apps/cplusdb/src"; fi
  if want mu; then build_app mu "$ROOT/apps/mu/src/main.cp" "$ROOT/apps/mu/src"; fi
  if want cpip; then build_app cpip "$ROOT/apps/cpip/src/cpip.cp" "$ROOT/apps/cpip/src"; fi
  if want devbox; then build_app devbox "$ROOT/apps/devbox/src/devbox.cp" "$ROOT/apps/devbox/src"; fi
  if want sysbench; then build_app sysbench "$ROOT/apps/sysbench/src/sysbench.cp" "$ROOT/apps/sysbench/src"; fi
  if want sysmon; then build_app_hp sysmon "$ROOT/apps/sysmon/src/sysmon.cp" "$ROOT/apps/sysmon/src" "$ROOT/apps/sysmon/wasm/sysmon_wasm.c"; fi
fi

echo "done -> $OUT"

# Emit the base64 bundle the page loads (so it also works from file://).
python3 - "$OUT" <<'PY'
import base64, json, os, sys
out = sys.argv[1]
names = ["formula", "snake", "maze-3d", "retro-maze-3d", "pacman", "doom",
         "tic-tac-toe", "neon-breakout", "sky-dash", "super-goose", "voxel-runner",
         "cgimp", "cody", "code-editor", "uq", "cpython", "cplusdb", "mu", "cpip",
         "devbox", "sysbench", "sysmon",
         "calculator", "pomodoro", "e-journal", "pixel-studio"]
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

# Bundle the cgimp sample landscape as a data URL so the browser editor works
# from file:// as well as over HTTP.
root = os.path.dirname(os.path.dirname(out))
sample_png = os.path.join(root, "apps", "cgimp", "samples", "landscape.png")
sample_js = os.path.join(out, "..", "cgimp-sample.js")
if os.path.exists(sample_png):
    data = base64.b64encode(open(sample_png, "rb").read()).decode("ascii")
    with open(sample_js, "w") as f:
        f.write("/* generated by web/build-wasm.sh from apps/cgimp/samples/landscape.png */\n")
        f.write("window.CGIMP_SAMPLE_PNG = \"data:image/png;base64," + data + "\";\n")
    print("  cgimp-sample.js        %6d KB" % (os.path.getsize(sample_js) // 1024))
PY
