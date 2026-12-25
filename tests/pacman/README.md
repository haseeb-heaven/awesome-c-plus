# pacman tests

```sh
python3 -m unittest tests/pacman/test_pacman.py -v
```

Builds `bin/pacman` (macOS sokol backend) and runs `PACMAN_PROOF=1`, checking
the `PACMAN_GAME` proof line and the captured PPM frame.
