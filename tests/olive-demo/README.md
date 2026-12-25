# olive-demo tests

```sh
python3 -m unittest tests/olive-demo/test_olive_demo.py -v
```

Builds the four still-frame binaries plus the SDL3 demo and verifies the
deterministic 230,415-byte PPM frames against their recorded SHA-256 digests,
and the SDL3 proof run under the dummy video driver.
