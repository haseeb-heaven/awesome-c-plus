# doom-bloom tests

Moved from the c-plus `app/doom/proof.sh` suite. It checks the `--help` text
and runs the deterministic headless proof (map load, combat, audio, screenshot
and levels 1-9) when the shareware `doom1.wad` v1.9 is available (via
`DOOM_WAD` or next to the project); otherwise the WAD-dependent proof reports
`SKIP`.

```sh
python3 -m unittest tests/doom-bloom/test_doom_bloom.py -v
DOOM_WAD=/path/to/doom1.wad sh games-3d/doom-bloom/tests/proof.sh
```
