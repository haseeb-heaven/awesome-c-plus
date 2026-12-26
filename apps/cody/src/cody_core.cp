/*
 * cody_core.cp — native entry for Cody: the shared editor core (cody_engine.hp)
 * plus the SDL3 window (cody_ui.cp), the CLI modes and main().
 *
 * The browser build includes the same cody_engine.hp with CODY_WASM defined
 * (apps/cody/wasm/cody_core_wasm.cp), so the piece-table buffer, undo, find /
 * replace, highlighting, line operations, indent detection and bracket
 * matching are one implementation for both targets.
 */
#include "cody_engine.hp"
