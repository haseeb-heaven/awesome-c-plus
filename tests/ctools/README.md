# ctools tests

End-to-end suite for the C+ ctools port, moved from the c-plus repository's
`app/tests/ctools_test.py`. It builds `bin/ctools` if missing and runs the
full case table against the real binary.

```sh
python3 -m unittest tests/ctools/test_ctools.py -v
# or the suite directly
python3 tests/ctools/suite.py
```

`differential.py` compares stdout bytes and exit codes against the Blood
reference binary when one is available (`CTOOLS_BLOOD=/path/to/blood-tools`).
