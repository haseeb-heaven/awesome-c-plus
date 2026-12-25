# calculator tests

```sh
python3 -m unittest tests/calculator/test_calculator.py -v
```

Builds `bin/` through `apps-desktop/calculator/build.sh` and runs each
front-end in deterministic proof mode (`CPLUS_PROOF=1`, and
`GUI_PROOF=1 SDL_VIDEODRIVER=dummy` for the GUI).
