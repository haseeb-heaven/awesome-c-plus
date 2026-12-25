# tic-tac-toe — CLI game in C+

A two-player terminal tic-tac-toe game using `stdlib/io.hp` and
`stdlib/string.hp`.

## Build and run

```sh
./build.sh                    # -> bin/tic-tac-toe
./bin/tic-tac-toe             # interactive board
CPLUS_PROOF=1 ./bin/tic-tac-toe   # deterministic proof run
```

The proof line is `TIC_TAC_TOE moves=5 winner=1`.

## Tests

```sh
python3 -m unittest tests/tic-tac-toe/test_tic_tac_toe.py -v
```
