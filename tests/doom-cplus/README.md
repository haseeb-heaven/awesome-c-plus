# doom-cplus tests

End-to-end tests that build `games-3d/doom-cplus` (if needed) and run the real
binary: `--selftest`, deterministic `--frames` JSON summaries, PPM frame dump
size/colour checks, and `--bench`.

```sh
python3 -m unittest discover -s tests/doom-cplus -v
```
