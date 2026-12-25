# cpip tests

End-to-end tests for the C+ pip-compatible wheel installer. The tests build
`cpip` if needed, generate real PEP 427-style wheels with Python's `zipfile`
(stored and deflated entries) and drive the binary as a subprocess.

```sh
python3 -m unittest tests/cpip/test_cpip.py -v
# or: bash scripts/test-all.sh cpip
```

Coverage (29 tests):

- `--version`, `-V`, `--help`, unknown command, `install --help`
- install by package name: picks the highest version from the wheelhouse,
  writes `RECORD`/`INSTALLER` and the cpip manifest
- install by explicit `.whl` path (stored and deflated), including a 70 KB
  binary payload, an empty file and nested directories
- `-r requirements.txt` and `-f/--find-links`
- dependency resolution from `Requires-Dist` with version specifiers, extra
  markers skipped, `--no-deps`
- already-satisfied no-op and `--force-reinstall` repair
- `--no-compile`, `--target`, `--prefix`
- `--python VENV` (reads `pyvenv.cfg`, installs into site-packages, dist-info
  only) driving install/list/freeze/show/check/uninstall
- hash mismatch against `RECORD` fails loudly and writes nothing
- missing wheel, non-zip file, missing arguments, uninstall of unknown package
- zip without METADATA/RECORD rejected
- path traversal (`../escaped.txt`) rejected and never written
- `list` columns/freeze/json formats and invalid format error
- `freeze` and `--exclude`
- `show` pip fields, `Required-by`, `-f/--files`, multi-package and missing
- `check` clean, missing dependency, and every PEP 440 specifier kind
  (`==` wildcard, `!=`, `<=`, `>=`, `<`, `>`, `~=`)
- `uninstall -y` removes RECORD files, prunes dirs, deletes dist-info, cleans
  the manifest, and warns for unknown packages
- `verify` detects tampered files; `--force-reinstall` repairs them
- `download` copies valid wheels and rejects invalid ones
- `wheel` copies/validates wheels into `--wheel-dir`
- `hash` sha256 / sha384 / sha512 output and error cases
- `cache dir/info/list/purge`, warm-cache install into a fresh target,
  already-installed no-op timing, `--no-cache-dir`, corrupt cache fallback
- `CPIP_WHEELHOUSE` / `CPIP_TARGET` env defaults and `--quiet`
- quoted RECORD path containing a comma
