# marrow-diorama tests

Builds `games-3d/marrow-diorama` (if needed) and runs the real binary:
`--selftest` (mesher face counts, terrain determinism, arena fit, block
placement hash, raycast, render), deterministic `--frames` stats, PPM frame
dump and `--bench`.

```sh
python3 -m unittest discover -s tests/marrow-diorama -v
```
