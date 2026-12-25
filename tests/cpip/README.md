# cpip tests

End-to-end tests for the C+ wheel installer. The tests build `cpip` if needed,
generate real PEP 427-style wheels with Python's `zipfile` (stored and deflated
entries) and drive the binary as a subprocess.

```sh
python3 -m unittest tests/cpip/test_cpip.py -v
```

Coverage (13 tests):

- `--version`, `--help`, unknown command
- install by package name: picks the highest version from the wheelhouse
- install by explicit `.whl` path (stored and deflated), including a 70 KB
  binary payload, an empty file and nested directories
- manifest contents: schema, name/version, file list, per-file SHA-256 hex
- hash mismatch against `RECORD` fails loudly and writes nothing
- missing wheel, non-zip file, missing arguments, uninstall of unknown package
- zip without METADATA/RECORD rejected
- path traversal (`../escaped.txt`) rejected and never written
- `list` human table and `--json`
- `uninstall` removes files, prunes empty directories, keeps other packages
- `verify` detects tampered files; reinstall repairs them
- `CPIP_WHEELHOUSE` / `CPIP_TARGET` env defaults and `--quiet`
- quoted RECORD path containing a comma
