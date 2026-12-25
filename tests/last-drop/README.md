# last-drop tests

Builds `games-3d/last-drop` (if needed) and runs the real binary: `--selftest`,
deterministic `--frames` runs (bot damages and defeats bosses), procedural WAV
output validation and the PPM frame dump.

```sh
python3 -m unittest discover -s tests/last-drop -v
```
