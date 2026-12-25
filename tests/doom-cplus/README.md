# doom-cplus tests

Builds `games/doom-cplus` (if needed) and runs the real release binary end to end:

- binary + `dist/doom-cplus-macos-arm64` presence and identity,
- engine startup and the `DOOM_CPLUS SKIP` path when `doom1.wad` is missing
  (exit code 3) and rejection of a non-IWAD file (exit code 2),
- with the shareware WAD: the deterministic proof/autoplay run (`--proof
  --steps 1000`) on E1M1 — 1000 tics, bot kills, non-silent FM audio, a
  320×200 PPM framebuffer with real pixels, identical state across two runs —
  all nine maps loading, and `--record` frame dumps.

The WAD is looked up from `DOOM_WAD`, `games/doom-cplus/doom1.wad`, the
repository root and `~/.capy/work/doom1.wad`; if none is present the test
downloads the shareware v1.9 `doom1.wad` from a public mirror and verifies
MD5 `f0cefca49926d00903cf57551d901abe`. Offline, the WAD-dependent tests skip
and build/startup/SKIP are still verified.

```sh
python3 -m unittest discover -s tests/doom-cplus -v
```
