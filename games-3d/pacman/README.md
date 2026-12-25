# Pac-Man (C+ port)

`pacman.cp` is a Modern C+ (Safe mode) port of
[floooh/pacman.c](https://github.com/floooh/pacman.c) (MIT, Andre Weissflog),
a single-file Pac-Man clone written in C99. The original code lives in one
file, readable from top to bottom.

The port is a drop-in translation unit: no new keywords, no changes to C
struct layouts, and no generated runtime C. It compiles with zero C+
diagnostics under `c+ pacman.cp --default --sanitize=none -std=c99`.

## Compatibility fixes applied to the C source

- `CPLUS_NULLABLE` macro is defined when the compiler does not provide it,
  and nullable out-parameters are marked with it.
- `CPLUS_NONNULL` does not wrap array declarators (struct fields such as
  `ghost[NUM_GHOSTS]` are skipped by the nonnull site check).
- C+ compound literals `(int2_t){x, y}` are not supported; the
  `int2_t` helper functions assign the fields explicitly.
- Array parameters get declared extents, and the tile fetch bounds-checks
  against `TILE_ROM_BYTES`.
- Division-by-zero in the audio volume computations is guarded (double
  division instead of integer division).
- Shift-based bit extraction is replaced by a `kBitMask[8]` table
  (`kBitMask[n]` is bit `7 - n`), keeping the shift count provably in
  range for the C+ analyzer.
- `1 << state.game.num_ghosts_eaten` is replaced by a `kGhostScore[8]`
  table.

## Build and run

```sh
./build.sh && ./bin/pacman
```

The runner compiles the vendored sokol implementation (`sokol.c`) as
Objective-C, generates the Objective-C class-message stubs the linker would
normally synthesise (`gen_objc_stubs.py`), then builds and links
`pacman.cp` with the C+ compiler against the macOS frameworks (QuartzCore,
Cocoa, Metal, OpenGL, AudioToolbox, Foundation) plus `-lobjc`.

`sokol/` headers and `sokol.c` are vendored next to `pacman.cp` in this
directory (`sokol_app.h`, `sokol_gfx.h`, `sokol_audio.h`, `sokol_log.h`,
`sokol_glue.h`, `sokol_letterbox.h`, `sokol.c`).

## Note on the Objective-C stubs

Clang's selector-stub ABI refers to symbols of the form
`objc_msgSendClass$<selector>$_OBJC_CLASS_$_<Class>`. When the ObjC object
is linked outside an ObjC toolchain invocation the linker does not
synthesise them, so `gen_objc_stubs.py` emits them. Each stub preserves the
argument registers: the class pointer and selector are resolved once by a
load-time constructor, and the stub only loads them into the receiver and
selector registers before tail-branching to `objc_msgSend`.
