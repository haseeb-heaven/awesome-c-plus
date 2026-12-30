# voxel-runner tests

End-to-end tests for `games/voxel-runner` (3D endless cyber-highway runner, C+ port of Goose `voxel_runner`).

```sh
python3 -m unittest tests/voxel-runner/test_voxel_runner.py -v
```

Builds `games/voxel-runner/bin/voxel-runner` if missing (via `games/voxel-runner/build.sh`) and runs it headlessly — the SDL3 window is hidden and the OpenGL 3.3 context still renders on the GPU, so no visible window or network is needed. Requires SDL3 and an OpenGL 3.3-capable GPU (macOS arm64 verified).

| Test | What it proves |
| --- | --- |
| `test_selftest_passes` | `--test` proves the deterministic rules, splitmix64 spawns, jump gravity, collisions, pickups, autopilot and mesh builder (11 checks) |
| `test_bench_json_and_gpu_speed` | `--bench N` returns a JSON row with frames, ms/frame, fps above 60, a non-zero frame hash and the batched vertex/index counts |
| `test_bench_is_deterministic` | two identical scripted runs produce the same frame hash and game state |
| `test_demo_shot_reproduces_goose_demo_state` | `--demo --frames 120` reproduces Goose's own demo state (SCORE 138, DIST 38m), writes a valid 960x600 P6 PPM with real 3D content, and hashes identically across runs |
| `test_shot_custom_size_and_hud` | `--screenshot ... --size 640x480` writes the requested size and the HUD score text is drawn |
| `test_help_mentions_modes` | `--help` lists the headless modes |
| `test_release_dist_binary` | `dist/voxel-runner-macos-arm64` exists and passes its selftest (macOS arm64) |
