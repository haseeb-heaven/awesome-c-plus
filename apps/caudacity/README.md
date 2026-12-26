# caudacity — a waveform audio editor in Modern C+

`caudacity` is a desktop waveform audio editor and a command-line audio
processor in one Modern C+ binary. It opens WAV, AIFF/AIFC and MP3, shows a
zoomable waveform with drag selection and a transport, and edits audio with
cut / copy / paste, trim, silence, linear fades, normalize, amplify/gain,
reverse and a 3-band biquad EQ, with snapshot undo/redo. The same edit chain
runs headless from the CLI for scripted conversion and batch processing.

![caudacity waveform editor](../../docs/screenshots/caudacity/gui-editor.png)

## Why C+

The editor is mostly tight float loops over sample buffers (gain, fades,
biquads, format conversion) next to a thin SDL3 UI and miniaudio device layer.
C+ gives C's control over layout and speed while default safe mode checks
bounds and pointer lifetime, and the C+ stdlib supplies the SDL3 graphics
facade and the miniaudio audio engine. The result is one 840 KB release
binary that links only SDL3, miniaudio's platform audio frameworks and libm.

## Features

- **Formats read**: WAV (PCM 8/16/24/32-bit, IEEE float 32/64-bit,
  `WAVE_FORMAT_EXTENSIBLE`), AIFF and AIFC (PCM 8/16/24/32-bit big-endian,
  `sowt` little-endian, `FL32` float), and MP3 through miniaudio's dr_mp3
  decoder (FLAC and Ogg Vorbis also decode through the same path).
- **Formats written**: WAV 16-bit, 24-bit, 32-bit PCM and 32-bit float; AIFF
  16-bit and 24-bit.
- **Editing**: cut, copy, paste (at cursor, selection or end), trim to
  selection/range, silence, linear fade in/out, normalize to a target peak
  (dBFS), amplify by ±dB, reverse, channel conversion (mono ↔ stereo ↔ up to
  8 channels), undo / redo (64 snapshots, 512 MB history cap).
- **Effects**: 3-band EQ — low shelf, peaking (mid) and high shelf with a
  selectable Q — plus resonant low-pass and high-pass biquads (RBJ cookbook,
  Direct Form II transposed, per-channel state).
- **Playback & recording**: miniaudio device streaming over the edited
  buffer; recording captures the default input device and inserts the take at
  the cursor. Falls back to miniaudio's null backend when no audio hardware is
  present.
- **GUI** (SDL3): dark waveform editor with time ruler, selection overlay,
  cursor, playhead, two rows of tool buttons, keyboard shortcuts and numeric
  prompts for dB/seconds. Drag a WAV/AIFF/MP3 onto the window to open it.
- **CLI**: `--help`, `--version`, `--selftest` (46 built-in unit checks),
  `--bench`, `info`, `convert`, `play`, `record`, and an edit chain
  (`--trim`, `--cut`, `--copy`, `--paste`, `--silence`, `--fade`, `--normalize`,
  `--amplify`/`--gain`, `--reverse`, `--eq`, `--lowpass`, `--highpass`,
  `--channels`, `--select`, `--undo`, `--redo`, `--format`, `--export`).

## Build

```sh
# macOS (Apple Silicon): brew install sdl3
bash apps/caudacity/build.sh --release          # -> apps/caudacity/dist/caudacity-macos-arm64

# Linux (needs SDL3 dev packages: apt-get install libsdl3-dev)
bash apps/caudacity/build.sh --release          # -> apps/caudacity/dist/caudacity-linux-x86_64
```

The script resolves the C+ compiler (`$CPLUS`, `~/.capy/work/cplus-sdk-0.4.0/bin/c+`,
or `c+` on PATH) and the C+ SDK (for `stdlib/gfx_sdl3.hp`,
`stdlib/audio.hp` and `third_party/miniaudio`). The miniaudio implementation
is compiled once as a separate object by the host C compiler, exactly as
upstream documents.

`build.ps1` targets Windows; as of c+ 0.4.0-alpha there is no Windows C+
toolchain or Windows SDL3 package wired up here, so it exits with a clear
message and the manual recipe in its header comment. The C+ sources use no
macOS-only API (SDL3 + miniaudio cover Windows too).

## Run

```sh
# open the editor on a file
apps/caudacity/bin/caudacity gui song.wav

# CLI: trim, fade in, normalize to -1 dBFS and export 24-bit WAV
apps/caudacity/bin/caudacity voice.wav --trim 0.5 4.0 --fade in 0.05 \
    --normalize -1 --format wav24 -o clean.wav

# apply an effect chain to a time selection only
apps/caudacity/bin/caudacity mix.wav --select 1.0 2.5 --amplify -3 --reverse -o fixed.wav

# cut, paste at a frame position (s suffix = samples), lower the low shelf
apps/caudacity/bin/caudacity take.wav --copy 0 4800s --paste 24000s \
    --eq low 250 -4 -o edited.wav

# decode MP3 straight to AIFF
apps/caudacity/bin/caudacity song.mp3 --format aiff16 -o song.aiff

# inspect a file
apps/caudacity/bin/caudacity info song.wav

# record 3 seconds from the default input and play a range
apps/caudacity/bin/caudacity record 3 -o take.wav --channels 1 --rate 44100
apps/caudacity/bin/caudacity play take.wav --from 0 --to 1.5
```

Times are seconds (floats) or sample counts with an `s` suffix (`4800s`).
`--select A B` sets the active range; every value operation (fade, normalize,
amplify, reverse, silence, cut, copy, eq, filters) then applies to that range
instead of the whole buffer. `--select all` clears the selection.

### GUI controls

| Input | Action |
| --- | --- |
| drag on the waveform | select a range (click places the cursor) |
| mouse wheel, `I` / `O`, `+`/`-` zoom buttons, `0` | zoom in/out about the pointer; `0` fits the file |
| `Space` | play / stop (selection if one exists, else from the cursor) |
| `R` | start / stop recording and insert the take at the cursor |
| `Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z` | undo / redo (also toolbar buttons) |
| `Ctrl+X` `Ctrl+C` `Ctrl+V` | cut / copy / paste at the selection start |
| `Delete` | silence the selection |
| `T` | trim the file to the selection |
| `F` / `G` | fade in / fade out (prompts for seconds, default 10 % of the range) |
| `N` | normalize the selection (or whole file) to -1 dBFS |
| `A` | amplify — prompts for dB |
| `B` / `E` | low shelf @ 250 Hz / high shelf @ 4 kHz — prompts for dB |
| `=` / `-` | amplify +1 dB / -1 dB |
| `Left` / `Right` | nudge the cursor (`Shift` extends the selection) |
| `Ctrl+E` or Export | write `<name>-edited.wav` next to the opened file |
| `Esc` | quit |

Headless script mode drives the same GUI code path (used by the tests):

```sh
SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software \
  caudacity gui in.wav --script "select 0 0.25; normalize -1; fade in 0.05; export out.wav" \
  --shot frame.bmp
```

## Feature & compatibility matrix

| Capability | CLI | GUI | Notes |
| --- | :---: | :---: | --- |
| WAV PCM 8/16/24/32-bit, float 32/64, extensible — read | ✅ | ✅ | tested for every depth incl. synthetic 8-bit and extensible files |
| WAV 16/24/32-bit PCM, float32 — write | ✅ | ✅ | default 16-bit; `-f wav24`, `-f wav32`, `-f wav32f` |
| AIFF / AIFC (big-endian, `sowt`, `FL32`) — read | ✅ | ✅ | tested with real AIFF16/24 and a synthetic `sowt` AIFC |
| AIFF 16/24-bit — write | ✅ | ✅ | `-f aiff16`, `-f aiff24` |
| MP3 — read | ✅ | ✅ | via miniaudio/dr_mp3; tested against an ffmpeg-encoded fixture |
| FLAC / Ogg Vorbis — read | ✅ | ✅ | available through the same decoder; not covered by an automated test |
| Waveform view, zoom, drag selection, playhead, cursor | — | ✅ | 1200×760 window, fit/zoom about pointer |
| Cut / copy / paste (multi-channel) | ✅ | ✅ | paste position in samples/seconds; GUI pastes at selection start |
| Trim, silence, fade in/out, normalize, amplify/gain, reverse | ✅ | ✅ | linear fades; normalize target selectable in CLI, fixed -1 dBFS in GUI |
| 3-band EQ (low shelf / peak / high shelf) + LP/HP filters | ✅ | ✅ | arbitrary freq/gain/Q in CLI; GUI shelves fixed at 250 Hz / 4 kHz, prompts for dB |
| Undo / redo | ✅ | ✅ | 64 snapshots / 512 MB cap; every mutation is snapshot-backed |
| Playback, recording | ✅ | ✅ | miniaudio device; falls back to null backend on machines without audio |
| Channel conversion (1–8 channels) | ✅ | — | `--channels N` |
| Export edited copy | ✅ | ✅ | GUI writes `<stem>-edited.<ext>` in the source folder (no save dialog) |
| Open file in GUI | CLI arg / drag-and-drop | ✅ | no native file-picker dialog |
| Resampling / rate conversion | ❌ | ❌ | gap: the sample rate is preserved; convert rates with ffmpeg/sox first |
| MP3 / FLAC / OGG export | ❌ | ❌ | gap: export is PCM WAV or AIFF only |
| Multi-track mixing, spectral view, time-stretch, pitch shift | ❌ | ❌ | out of scope |
| 8-bit / float64 WAV write | ❌ | ❌ | read-only for those depths |
| Windows binary | ❌ | ❌ | no Windows C+ toolchain published yet (build.ps1 documents the manual path) |
| Save dialog, preferences, themes | ❌ | ❌ | single dark theme; export path is deterministic |

## Testing

```sh
python3 -m unittest tests/caudacity/test_caudacity.py -v   # 49 e2e tests
apps/caudacity/bin/caudacity --selftest                    # 46 C+ unit checks
scripts/test-all.sh caudacity
```

- **Unit** (`--selftest`, C+): 46 checks over buffer management, gain,
  normalize, linear fades, reverse, cut/insert/trim, biquad low/high-pass and
  shelf/peak responses on known sine waves, channel conversion, undo/redo,
  the command interpreter and WAV/AIFF round trips + malformed inputs.
- **Integration / e2e** (Python, `tests/caudacity/test_caudacity.py`): 49 tests
  covering the format matrix, DSP results measured with a Goertzel analyser,
  MP3 decode, recording/playback on the null backend, 20+ negative cases,
  truncated/fuzzed inputs, and the SDL3 GUI in headless script mode and as a
  real macOS window (screenshot checked for non-blank 1200×760 output).
- **Negative**: unknown flags/operations, missing/directory/empty files,
  malformed RIFF/AIFF headers, unsupported codecs, out-of-range and inverted
  ranges, invalid dB/Q/frequency values, empty clipboard and undo on an
  empty history.

## Benchmark

Measured on this Mac (Apple Silicon, macOS arm64) with the release build,
30 seconds of stereo 44.1 kHz material (2.65 M frames). Full report:
[benchmarks/caudacity/results.md](../../benchmarks/caudacity/results.md).

| Operation (30 s stereo, 2.65 M frames) | Time | Throughput |
| --- | ---: | ---: |
| gain +3 dB | 1.13 ms | 26,643 xRT |
| normalize -1 dB | 5.62 ms | 5,338 xRT |
| reverse | 2.36 ms | 12,733 xRT |
| fade in 10 % | 0.34 ms | 89,286 xRT |
| EQ peaking +3 dB | 78.64 ms | 382 xRT |
| low-pass 4 kHz | 96.78 ms | 310 xRT |
| stereo → mono | 16.76 ms | 1,790 xRT |
| WAV16 encode / decode | 21.20 / 5.48 ms | 1,415 / 5,471 xRT |
| WAV32f encode / decode | 149.92 / 4.78 ms | 200 / 6,275 xRT |

Baselines on the same material: Python pure-loop +3 dB gain 2,586 ms (12 xRT);
ffmpeg end-to-end +3 dB WAV→WAV process 282 ms (107 xRT) including start-up;
caudacity's in-process WAV16 decode + gain + encode is 26.7 ms (1,124 xRT).
Numbers vary by a few ms between runs on a shared laptop; the run is fully
reproducible with the command below.

Reproduce:

```sh
python3 benchmarks/caudacity/bench.py > /tmp/bench.md
apps/caudacity/bin/caudacity --bench --seconds 30
```

## Project layout

```
apps/caudacity/
  build.sh build.ps1
  src/
    main.cp        CLI, selftest, benchmark
    caudacity.h    shared types and prototypes
    dsp.hp         buffers, DSP ops, biquads, history, session ops
    formats.hp     WAV/AIFF codecs + miniaudio decoder bridge
    engine.hp      playback and recording (miniaudio device)
    script.hp      command interpreter shared by CLI and GUI scripts
    gui.hp         SDL3 waveform editor
  dist/caudacity-macos-arm64
tests/caudacity/   Python end-to-end suite
benchmarks/caudacity/  bench.py + results.md
docs/screenshots/caudacity/
```

## Design notes & gaps

- **Undo is snapshot-based** (whole-buffer copies, capped at 64 steps / 512 MB)
  rather than a command log: simple and exact, at the cost of memory on long
  files and no undo of selection/cursor moves.
- **Fades are linear** (0 → 1 over the fade length, last sample of a fade-out
  is exactly zero); equal-power fades are not exposed.
- **Normalization and EQ run over the selection when one is active**, else the
  whole buffer, in both the CLI and the GUI.
- **`--select` is the only way to scope value operations in the CLI**; there
  are no explicit `[START END]` arguments on `--normalize`/`--amplify`/`--eq`.
- **GUI export** always writes next to the opened file (or
  `caudacity-export.wav` for a recorded/unsaved buffer); there is no native
  save dialog.
- **Recording** uses the default system input; macOS asks for microphone
  permission on first use. Tests exercise the recording path on the null
  backend, which produces deterministic silence.
- **MP3 seek table / gapless metadata** is not used: dr_mp3 decodes the whole
  stream, so encoder delay/padding frames are kept.
- **No resampling**: files keep their original sample rate end to end.

## Screenshots

![caudacity — selection, normalized waveform](../../docs/screenshots/caudacity/gui-editor.png)

![caudacity — CLI selftest and info](../../docs/screenshots/caudacity/cli-selftest.png)
