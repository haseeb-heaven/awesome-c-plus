/*
 * formula_core.cp — the SDL-free entry the WebAssembly build lowers.
 *
 * This is the same Modern C+ game as the desktop binary: ../src/ui.hp pulls
 * in game.hp -> world.hp -> render.hp / track.hp / physics.hp / race.hp
 * (and their mathx.hp / font.hp headers). Only the two SDL3 files of the
 * desktop entry (../src/main.cp's window loop + ../src/stage.hp and
 * ../src/audio.hp) are left out; the browser wrapper formula_wasm.cp feeds
 * keyboard bitmasks in and blits the 960x540 software framebuffer to a canvas.
 *
 * web/build-wasm.sh lowers this file with `c+ -E` and extracts the lowered
 * C+ body (web/wasm_shim/extract_lowered.py), then compiles it together with
 * the freestanding shim and the wrapper for clang --target=wasm32.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../src/ui.hp"
