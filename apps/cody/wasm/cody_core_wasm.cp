/*
 * cody_core_wasm.cp — browser (WebAssembly) entry for the Cody editor core.
 *
 * It is the same cody_engine.hp that drives the native SDL3 editor, lowered to C
 * by `c+ --emit-c` and compiled for wasm32 with the repo's freestanding libc
 * (web/wasm_shim). CODY_WASM drops the zlib PNG writer, the SDL3 window
 * (cody_ui.cp) and the CLI entry; everything else — piece-table buffer,
 * undo/redo, find/replace + regex, syntax highlighting, line operations,
 * indent detection and bracket matching — is the shared core.
 */
#define CODY_WASM 1
#include "../src/cody_engine.hp"
