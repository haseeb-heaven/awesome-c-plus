# cjq tests

End-to-end suite for the C+ cjq port, moved from the c-plus repository's
`app/tests/cjq_test.py`. It builds `bin/cjq` if missing and runs the
full case table against the real binary.

```sh
python3 -m unittest tests/cjq/test_cjq.py -v
# or the suite directly
python3 tests/cjq/suite.py
```

`differential.py` compares stdout bytes and exit codes against the Blood
reference binary when one is available (`CJQ_BLOOD=/path/to/bjq`).
