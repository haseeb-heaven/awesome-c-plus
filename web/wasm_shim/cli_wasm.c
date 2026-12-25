/*
 * cli_wasm.c — generic WebAssembly entry for a C+ command-line app.
 * The app's Modern C+ source is lowered to C by `c+ --emit-c` and included
 * here; its main() becomes cp_main, which the libc shim's shim_run() calls.
 */
#define main cp_main
#include CP_LOWERED_SOURCE
#undef main
