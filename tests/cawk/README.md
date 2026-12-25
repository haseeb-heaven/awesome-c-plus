# cawk tests

End-to-end suite for the C+ cawk port, moved from the c-plus repository's
`app/tests/cawk_test.py`. It builds `bin/cawk` if missing and runs the
full case table against the real binary.

```sh
python3 -m unittest tests/cawk/test_cawk.py -v
# or the suite directly
python3 tests/cawk/suite.py
```

`differential.py` compares stdout bytes and exit codes against the Blood
reference binary when one is available (`CAWK_BLOOD=/path/to/bawk`).
