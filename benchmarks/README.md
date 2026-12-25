# Benchmarks

One folder per project: `benchmarks/<project>/bench.py` (runnable with
`python3 bench.py` from its folder) and `benchmarks/<project>/results.md`
recording the numbers actually measured on Apple Silicon (macOS arm64) plus a
comparison to the roadmap baseline where one exists.

```sh
scripts/bench-all.sh
scripts/bench-all.sh stillroom-backend
python3 benchmarks/stillroom-backend/bench.py
```

See [docs/CONVENTIONS.md](../docs/CONVENTIONS.md) for the contract.
