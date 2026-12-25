# Tests

One folder per project: `tests/<project>/test_*.py`. The suites are plain
Python (pytest or unittest, zero network) and drive the real binaries
end-to-end.

```sh
scripts/test-all.sh                 # every project
scripts/test-all.sh python-parser   # one project
# or directly:
python3 -m pytest tests/python-parser -q
python3 -m unittest discover -s tests/python-parser -t tests/python-parser -p 'test_*.py'
```

See [docs/CONVENTIONS.md](../docs/CONVENTIONS.md) for the contract.
