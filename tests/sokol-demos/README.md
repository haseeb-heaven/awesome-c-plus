# sokol-demos tests

```sh
python3 -m unittest tests/sokol-demos/test_sokol_demos.py -v
```

Builds both demos (sokol Objective-C implementation, generated ObjC stubs,
stb_image_write from the C+ SDK, then the C+ sources) and runs `SOKOL_PROOF=1`,
asserting the `SOKOL_TRIANGLE`/`SOKOL_CUBE` proof lines. The proof needs a GPU
context; on headless runners the test reports an explicit skip.
