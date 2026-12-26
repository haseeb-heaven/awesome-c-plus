# caudacity tests

End-to-end tests for `apps/caudacity` (Modern C+ waveform audio editor).

```sh
python3 -m unittest tests/caudacity/test_caudacity.py -v
# or through the repo runner
scripts/test-all.sh caudacity
```

The suite builds `apps/caudacity/bin/caudacity` with `apps/caudacity/build.sh`
unless `CAUDACITY_SKIP_BUILD=1` is set (and the binary already exists).

## What is covered

| Group | Tests |
| --- | --- |
| CLI basics | `--help`, `--version`, `--selftest` (46 built-in C+ unit checks), release binary parity, bad flags |
| Formats | WAV16/24/32/float32 round trips, 8-bit read, extensible WAV, AIFF16/24 + AIFC `sowt` read, stereo/mono conversion, `info` measurements, MP3 decode (fixture synthesised with `ffmpeg`; skipped if ffmpeg is missing) |
| DSP | amplify/gain, normalize, fade in/out, silence, reverse (full + range), cut/trim/copy/paste, selection scoping, undo/redo, low-pass/high-pass/shelving/peaking EQ measured with a Goertzel analyser on known sine mixes, recording/playback on miniaudio's null backend, benchmark smoke test |
| Negative | missing/directory/empty input, bad magic, truncated WAV at many cut points, unsupported codecs, bad AIFF, malformed MP3, 20+ invalid operation chains, random garbage input, invalid GUI scripts |
| GUI e2e | headless SDL3 (`SDL_VIDEODRIVER=dummy`) scripted edit → exported WAV + 1200×760 BMP screenshot, scripted record/export, cut/undo/redo, real macOS window screenshot |

`test_mp3_decode` needs `ffmpeg` on PATH to synthesise the MP3 input; it is
skipped otherwise. The real-window GUI test runs on macOS only.
