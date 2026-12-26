# ccoreutils — 30 core Unix utilities in one Modern C+ multicall binary

`ccoreutils` is a busybox-style multicall binary that implements the POSIX core file and text
utilities in Modern C+ (`.cp` + `.hp`, default safe mode, C+ 0.4.0-alpha): `ls`, `cat`, `cp`,
`mv`, `rm`, `mkdir`, `touch`, `head`, `tail`, `wc`, `sort`, `uniq`, `cut`, `tr`, `tee`, `stat`,
`chmod`, `find`, `xargs`, `sha256sum`, `base64`, `date`, `sleep`, `env`, `printf`, `seq`, `ln`,
`readlink`, `du`, `df`.

![ccoreutils terminal session](../../docs/screenshots/ccoreutils/session.png)

## Why C+

- **One small binary, 30 tools.** The release build is ~248 KB for all 30 utilities; the
  symlinks `bin/ls`, `bin/cat`, ... dispatch on `argv[0]`, and `ccoreutils <tool>` works
  without symlinks (needed on Windows).
- **Safe mode throughout.** No `--legacy-c`, no ObjC shims, no `system()` calls. Every
  allocation goes through the checked C+ stdlib heap (`stdlib_alloc`/`stdlib_realloc`/
  `stdlib_release` inside owned C+ classes: `StrVec`, `Buf`, `SizeVec`, `LsList`, `WcList`,
  `DfList`, `DuSeen`, `FindNodes`, `FindParser`).
- **Real algorithms, not wrappers.** SHA-256 is implemented from scratch (validated against
  the `abc` NIST vector and 1.1 MB random blobs vs Python `hashlib`), `sort` uses a stable
  merge sort with key/field extraction, `find` parses a real boolean expression grammar with
  fork/exec, `printf` builds C format specs and recycles the format over argument lists.
- **Verified against system tools.** Golden tests run both binaries on the same fixtures and
  compare stdout bytes and exit codes.

## Boundary with the existing apps

`ccoreutils` does not replace or duplicate the Blood CLI ports already in this repository:

| Existing app | Interface | How ccoreutils differs |
| --- | --- | --- |
| `ctools` | Generates PATH shim scripts / aliases for the Blood suite | `ccoreutils` is an actual multicall binary, not a shim generator |
| `cfd` | `fd`-style ranked file finder with JSON output (Blood bfd port) | `find` implements the POSIX expression language (`-name -type -size -o ! ( ) -exec -delete`); no TUI/JSON |
| `cdu` | `bdu`-style ranked disk usage with JSON/TUI (Blood bdu port) | `du` implements POSIX flags (`-s -a -c -h -k -m -b -d -x`) and prints plain `size\tpath` lines |
| `cgrep` / `cjq` / `cawk` | `rg` / `jq` / `awk` clones | no equivalent utilities in this set |

## Build and run

```sh
bash apps/ccoreutils/build.sh        # macOS / Linux -> bin/ccoreutils + 30 symlinks, dist/ccoreutils-macos-arm64
apps/ccoreutils/bin/ccoreutils --version
apps/ccoreutils/bin/ccoreutils ls -lh apps/ccoreutils
apps/ccoreutils/bin/ccoreutils sha256sum README.md
```

Windows (`build.ps1`, not executed on Windows here): builds `bin/ccoreutils.exe` and
`dist/ccoreutils-windows-x64.exe`; invoke as `ccoreutils.exe <utility> [args...]` because
multicall symlinks are not used.

The build is included in `scripts/build-all.sh`; tests run through `scripts/test-all.sh`
automatically.

## Usage examples

```sh
ccoreutils --help
ccoreutils --version
ccoreutils --selftest              # 41 end-to-end self-checks, exit 0/1

# multicall dispatch: both forms work
ccoreutils sort -t: -k2,2n data.txt
bin/ls -laF src                    # via symlink

# pipelines
find . -name '*.cp' -exec wc -l {} \;
printf 'b\na\nc\n' | sort -u | tr a-z A-Z
sha256sum -c checksums.sha256
find tree -name '*.log' -delete
printf 'a b c\n' | xargs -n 2 echo
seq -w 8 12 | xargs printf '%s|'
date -u -d @0 +%Y-%m-%dT%H:%M:%SZ
```

## Feature and compatibility matrix

Honest coverage per utility. "Golden" = byte-for-byte comparison with the host tool is part of
the test suite; "verified" = behaviour and values are tested directly. Every utility supports
`--help`; illegal options print `illegal option -- ...` and exit 2.

| Utility | Flags implemented | Verification | Known gaps |
| --- | --- | --- | --- |
| `ls` | `-1 -a -A -l -h -r -t -S -R -d -F -i -n -s` | golden ordering/fields; behaviour for long format | single-column output (no column packing), no colour, no `-G -@ -e -T -u -U -c` |
| `cat` | `-n -b -E -T -s -v -A` (`-u` accepted) | golden vs `/bin/cat` for `-n -b -s -v`; explicit checks for `-E -T -A` | no true unbuffered `-u` |
| `cp` | `-r/-R -f -n -p -v` | behaviour, recursive trees, preserve mode | no `-i -u -a -x -l -s`, no ACL/xattr/sparse; follows symlinks |
| `mv` | `-f -n -v` | behaviour, directory move, cross-device fallback | no `-i -u`; cross-device copies through `cp` + `rm` |
| `rm` | `-r/-R -f -d -v` | behaviour, refuses `/`, `.`, `..` | no `-i` |
| `mkdir` | `-p -v -m` | behaviour, nested creation, modes | no `-Z` |
| `touch` | `-a -m -c -t -r` | behaviour, `-t` timestamp format `[[CC]YY]MMDDhhmm[.ss]` | no `-d` free-form date, no `-h` no-dereference |
| `head` | `-n N -c N -q -v`, `-N` | golden vs `/usr/bin/head` | no negative counts (`-n -N`), no suffix multipliers on `-c` |
| `tail` | `-n N -c N -q -v`, `+N` start offsets | golden vs `/usr/bin/tail` | no `-f -F -b -r -s` |
| `wc` | `-l -w -c -m -L` | golden vs `/usr/bin/wc`; UTF-8 `-m` check | tab stops fixed at 8, no locale-dependent `-m` |
| `sort` | `-n -r -u -f -b -h -t SEP -k F[.C][,F[.C]][nrfhb] -o FILE -c` | golden for `-n -r -u -f -b`, explicit key tests | no `-m -z -R -V -g -T`, `-s` (always stable), no reverse tie-break legacy |
| `uniq` | `-c -d -u -i -f N -s N [in [out]]` | golden `-d -u`; `-c` field-compared; behaviour for `-i -f -s` | no `-w N` |
| `cut` | `-b -c -f LIST -d DELIM -s --complement -n` | golden vs `/usr/bin/cut` (except `--complement`, checked explicitly) | byte-oriented `-b/-c` (no multibyte) |
| `tr` | `SET1 [SET2]`, ranges `a-z`, escapes, POSIX classes, `-d -s -c` | golden vs `/usr/bin/tr` | no `-t` truncation, no equivalence classes |
| `tee` | `-a`, multiple files (`-i` accepted) | behaviour | `-i` does not install a SIGINT handler |
| `stat` | `-L -c FORMAT -f`; `%n %N %s %b %B %f %F %a %A %u %U %g %G %h %i %d %D %t %T %x %X %y %Y %z %Z %w %W`, fs `%n %T %b %f %a %c %d %s %S %l` | value checks per specifier; default layout checked for content | default multi-line layout is our own, not byte-identical to BSD/GNU; Linux `%T` reports `unknown` |
| `chmod` | octal, symbolic `[ugoa]*[+-=][rwxXst]+` with `ugo` copy, `-R -v -f` | behaviour for octal/symbolic/recursive | no `-h -H -L -P`; omitted `who` applies to all classes (not umask) |
| `find` | paths, `-name -iname -path -type -size -empty -perm -maxdepth -mindepth`, `-a/-o/!/-not`, `( )`, `-print -print0 -delete -exec ... ;` | behaviour for all predicates, boolean grammar, delete/exec | no `-mtime -newer -user -group -links -inum -prune -printf -follow`; `-exec ... +` runs per file |
| `xargs` | `-0 -n N -L N -I REPL -d DELIM -r -t` | behaviour, quote parsing, exit-code mapping | no `-P -s -E -e`; GNU rule: empty input runs nothing |
| `sha256sum` | files/stdin, `-c/--check --quiet --status --warn -b` | NIST vectors, 1.1 MB blob vs `hashlib`, check modes | binary/text flag ignored, no `-z --tag --ignore-missing` |
| `base64` | `-e -d -i -w COLS` | golden vs `/usr/bin/base64` on binary data; round-trip | no `--ignore-garbage` long form, no `-D` |
| `date` | `-u -d DATESTR -r FILE +FORMAT` (incl. `%s`, `%N`) | format output vs expectations, epoch/ISO parsing | cannot set the clock; `-d` accepts `@EPOCH`, `now/today/yesterday/tomorrow` and ISO-like dates only; no `-j -v -f` |
| `sleep` | multiple operands, `s m h d` suffixes, fractions | timing check | no long options |
| `env` | `-i -u NAME -`, `NAME=VALUE`, command execution | behaviour, `-i/-u` listing, exit codes 126/127 | no `-0 -S -C --argv0` |
| `printf` | `%s %b %c %d %i %u %o %x %X %f %F %e %E %g %G %%`, flags `- + space # 0`, width/precision incl. `*`, `\n \t \r \\ \a \b \f \v \xHH \NNN` | explicit format checks | no `%a %A`, no `'` grouping, no `%q` |
| `seq` | `[first [incr]] last`, `-w -s -f` | golden vs `/usr/bin/seq` (integers/width); numeric check for floats | float output uses operand precision (e.g. `1.00 1.25 1.50`) where BSD `seq` trims zeros |
| `ln` | `-s -f -n -v -r` (relative with `-s`) | behaviour, hard/symbolic links, relative links | no `-F -L -P`; `-r` only with `-s` |
| `readlink` | `-n -f -e -m -q` | behaviour for all modes | no `-v` |
| `du` | `-s -a -c -h -k -m -b -d N -x` | digits match GNU `du` conventions on tested trees; `-b` check | default 1K blocks (GNU convention), no `-L -H --exclude`, no apparent-size-by-default |
| `df` | `-h -k -m -P -T` | header/row checks, specific path | GNU-like column layout of our own; no `-i -t -x` filters; filesystem type on Linux reports `unknown` |

Exit codes: `0` success, `1` runtime failure (missing file, verification failure, mismatch),
`2` usage error (unknown utility, illegal option, missing operand).

## Tests

```sh
python3 -m pytest tests/ccoreutils -q
```

143 tests: unit cases per utility, golden comparisons against system tools, integration
(multicall symlink dispatch, pipelines, recursive trees, `sha256sum -c` round-trip, `find
-exec`/`-delete`), and negative cases (missing files, invalid options/modes/lists/expressions,
`rm /` refusal, bad base64, bad numbers, exit-code propagation). The built-in
`ccoreutils --selftest` runs 41 end-to-end checks by forking the binary itself. See
[tests/ccoreutils/README.md](../../tests/ccoreutils/README.md).

## Benchmark

`python3 benchmarks/ccoreutils/bench.py` — median of 5 runs on this Apple Silicon MacBook Pro
(arm64, macOS 27.2.1), C+ 0.4.0-alpha release build (`--release --default --sanitize=none`),
every output digest-checked before timing. Full method and numbers:
[benchmarks/ccoreutils/results.md](../../benchmarks/ccoreutils/results.md).

| Workload | C+ ccoreutils (ms) | Baseline (ms) | C+ / baseline | Note |
| --- | ---: | ---: | ---: | --- |
| ls -1 (1,000 files) | 11.50 | ls 32.46 | 0.35x | faster |
| ls -l (1,000 files) | 14.56 | ls 17.65 | 0.82x | faster |
| cat 8 MiB | 8.13 | cat 7.73 | 1.05x | slower |
| wc -l 8 MiB | 30.06 | wc 16.20 | 1.86x | slower |
| sha256sum 8 MiB | 75.61 | shasum 50.86 | 1.49x | slower |
| sort -n -k2 (100k lines) | 1228.48 | sort 213.46 | 5.76x | slower |
| sort -t' ' -k1,1 (100k lines) | 728.44 | sort 305.76 | 2.38x | slower |
| uniq -c (100k lines) | 49.19 | uniq 29.32 | 1.68x | slower |
| base64 -w 0 4 MiB | 18.85 | base64 12.07 | 1.56x | slower |
| find -name '*.txt' (2,000 files) | 15.62 | find 11.04 | 1.42x | slower |
| du -sk (2,000 files) | 16.53 | du 11.17 | 1.48x | slower |
| cp -R (2,000 files) | 364.40 | cp 1075.87 | 0.34x | faster |

Headline: streaming `cat` is within 1.05x of `/bin/cat`, `ls -1` is 2.9x faster and recursive
`cp` is 2.9x faster than `/bin/cp` on 2,000 files; `sort` is the slowest relative case
(2.4x–5.8x slower) because keys are extracted per comparison instead of pre-decorated.

## Design notes

- `src/core.hp` — owned containers (`StrVec`, `Buf`, `SizeVec`), path/size/mode helpers,
  checked `cc_stdout`; everything uses `stdlib_alloc` so safe mode's FFI checks pass.
- `src/ut_fs.hp`, `ut_fs2.hp` — `ls` (sorted entry list + long-format column widths),
  `cat`, `cp`/`mv` (recursive copy with cross-device fallback), `rm`, `mkdir`, `touch`.
- `src/ut_meta.hp` — symbolic+octal `chmod`, `stat` format engine (file and filesystem),
  `ln`, `readlink` canonicalisation, `du` inode-dedup walk, `df` over `statvfs`/`getmntinfo`.
- `src/ut_text.hp`, `ut_text2.hp` — `head`, `tail`, `wc`, `cut`, `uniq`, `tr`, `tee`,
  `base64`, stable merge-sort `sort`, SHA-256, `printf`, `seq`, `date`, `sleep`, `env`.
- `src/ut_proc.hp` — `find` with a recursive-descent expression parser and AST, `xargs`
  with quote-aware splitting and child exit-status mapping.
- `src/selftest.hp` — forks the multicall binary, redirects stdout/stdin, and asserts real
  CLI output for all 30 utilities in a fresh temp directory.

Compiler constraint worth recording: C+ safe mode's FILE-tracker flags `fclose()` on one
branch followed by reuse on another as "use of closed FILE*", so file copy loops close once
on a single path; the ownership/bounds analyzer also requires initialising every local before
non-trivial use and explicit `fwrite` result checks.
