# stb-demos tests

```sh
python3 -m unittest tests/stb-demos/test_stb_demos.py -v
```

Builds both demos through the project build script and runs them,
asserting the `IMAGE_LAB` and `TEXT_POSTER` proof lines. `text_poster`
prints `TEXT_POSTER skipped=no-font` when no TrueType font is available
(set `CPLUS_FONT=/path/to/font.ttf`).
