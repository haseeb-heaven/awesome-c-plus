#!/usr/bin/env python3
"""Differential checks for the C+ bawk port against Blood bawk.

Usage: CAWK_BIN=build/app/cawk-rel CAWK_BLOOD=/path/to/blood/bawk \\
           python3 tests/cawk/cawk_differential.py

Compares stdout bytes and exit codes for the supported subset. Stderr is
also compared for errors whose wording intentionally matches Blood; regex
and grammar diagnostic wording is allowed to differ.
"""
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OURS = os.environ.get("CAWK_BIN") or os.path.join(ROOT, "cli-devtools", "cawk", "bin", "cawk")
BLOOD = os.environ.get("CAWK_BLOOD") or os.path.expanduser(
    "~/.capy/work/blood-bin/bawk-0.1.3/bawk"
)

TSV = b"a\t10\tx\nb\t20\ty\nc\t30\tz\n"
COLON = b"1:one\n2:two\n"
TEXT = b"alpha\nbeta\ngamma\n"

# (name, args, stdin, stderr_must_match)
CASES = [
    ("records_fields", ["-F", "\t", "{ print $2, $1 }", "-"], TSV, False),
    ("field_fs_default", ["{ print NF, $1 }", "-"], TEXT, False),
    ("field_fs_char", ["-F:", "{ print $2 }", "-"], COLON, False),
    ("field_fs_regex", ["-F", "[0-9]+", "{ print $1, $2 }", "-"], b"a12b\n", False),
    ("field_assign", ["{ $2 = \"X\"; print }", "-"], b"a b c\n", False),
    ("nf_assign", ["{ NF = 2; print $0 }", "-"], b"a b c\n", False),
    ("begin_end", ["BEGIN { print \"start\" } { print } END { print NR }", "-"], TEXT, False),
    ("patterns", ["/a/ { print \"A\" } NR == 2 { print \"two\" } !/x/ { print $1 }", "-"], TEXT, False),
    ("ranges", ["/alpha/,/beta/ { print NR }", "-"], TEXT, False),
    ("ranges_same_line", ["/a/,/b/ { print NR }", "-"], b"ab\ncd\n", False),
    ("ranges_pairs", ["/a/,/a/ { print NR }", "-"], b"x\na\ny\na\n", False),
    ("ranges_unsynced", ["/a/,/z/ { print NR }", "-"], TEXT, False),
    ("v_escapes", ["-v", "s=a\\tb\\n", "BEGIN { print length(s); print s }"], b"", False),
    ("print_ofs_ors", ["BEGIN { OFS = \":\"; ORS = \"|\"; print 1, 2; print 3 }"], b"", False),
    ("printf", ["BEGIN { printf \"%d|%05d|%.2f|%s|%x\\n\", 7, 7, 1.5, \"ok\", 255 }"], b"", False),
    ("printf_no_newline", ["BEGIN { printf \"%s\", \"x\" }"], b"", False),
    ("arithmetic", ["BEGIN { print 1 + 2 * 3, 7 % 4, 2 ^ 3, -5 / 2, 20 % 6 }"], b"", False),
    ("comparisons", ["{ print ($1 > 1), ($1 <= 1), ($1 == 1) }"], b"1\n2\n", False),
    ("strnum", ["-v", "s= 5 ", "BEGIN { print (s == 5), (s == \" 5 \"), s + 0 }"], b"", False),
    ("concat_and_truth", ["BEGIN { print 1 2, (0 ? \"T\" : \"F\"), (\"x\" ? 1 : 0) }"], b"", False),
    ("loops", ["BEGIN { i = 0; while (i < 3) { i++; if (i == 2) continue; print i } for (j = 0; j < 2; j++) print j }"], b"", False),
    ("next_stmt", ["{ if (NR == 2) next; print $1 } END { print NR }", "-"], TEXT, False),
    ("break_stmt", ["BEGIN { for (i = 0; i < 5; i++) { if (i == 2) break; print i } }"], b"", False),
    ("exit_code", ["BEGIN { exit 7 } END { print \"end\" }"], b"", False),
    ("builtins", ["BEGIN { print length(\"abc\"), substr(\"abcdef\", 2, 3), index(\"abc\", \"b\"), toupper(\"aB\"), tolower(\"Ab\"), int(2.9), sqrt(9) }"], b"", False),
    ("match_ops", ["BEGIN { print (\"abc\" ~ /b/), (\"abc\" !~ /z/), (\"a\" ~ /a/) }"], b"", False),
    ("regex_dynamic", ["BEGIN { r = \"^a+\"; print (\"aaa\" ~ r) }"], b"", False),
    ("ternary_and_or", ["BEGIN { print (1 && 0), (1 || 0), (!0), (!!1) }"], b"", False),
    ("assign_ops", ["BEGIN { x = 2; x += 3; x *= 2; x -= 1; print x }"], b"", False),
    ("inc_dec", ["BEGIN { x = 1; print x++, ++x, x--, --x, x }"], b"", False),
    ("multiple_files", ["{ print FILENAME, FNR, NR }", "FILE1", "FILE2"], b"", False),
    ("stdin_dash", ["-F:", "{ print FILENAME, NF, $1 }", "-"], COLON, False),
    ("help", ["--help"], b"", False),
    ("version", ["-V"], b"", False),
    ("err_unknown_option", ["-Z"], b"", True),
    ("err_missing_F_arg", ["-F"], b"", True),
    ("err_missing_f_arg", ["-f"], b"", True),
    ("err_missing_v_arg", ["-v"], b"", True),
    ("err_bad_v", ["-v", "novalue", "BEGIN {}"], b"", True),
    ("err_div0", ["BEGIN { print 1 / 0 }"], b"", True),
    ("err_mod0", ["BEGIN { print 1 % 0 }"], b"", True),
    ("err_printf_args", ["BEGIN { printf \"%s %d\\n\" }"], b"", True),
    ("err_field_range", ["{ print $(-1) }", "-"], b"a\n", True),
    ("err_missing_input", ["{ print }", "NO_SUCH_FILE_BAWK"], b"", True),
    ("err_missing_progfile", ["-f", "NO_SUCH_PROG_BAWK"], b"", True),
    ("err_syntax", ["BEGIN { print (1 + }"], b"", False),
    ("err_bad_regex", ["BEGIN { print (\"x\" ~ \"[\") }"], b"", False),
    ("string_unterminated", ["BEGIN { print \"abc }"], b"", False),
]


def run(binary, args, stdin, tmp):
    real = []
    for arg in args:
        if arg in ("FILE1", "FILE2"):
            real.append(os.path.join(tmp, arg))
        else:
            real.append(arg)
    proc = subprocess.run([binary] + real, input=stdin,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    return proc.returncode, proc.stdout, proc.stderr


def main():
    if not os.path.isfile(OURS):
        print(f"missing C+ binary: {OURS}")
        return 2
    if not os.path.isfile(BLOOD):
        print(f"missing Blood binary: {BLOOD} (set CAWK_BLOOD)")
        return 2
    tmp = tempfile.mkdtemp(prefix="bawk-diff-")
    passed = 0
    failed = 0
    try:
        for arg in ("FILE1", "FILE2"):
            with open(os.path.join(tmp, arg), "wb") as fh:
                fh.write(b"one\ntwo\n")
        for name, args, stdin, check_err in CASES:
            rc_a, out_a, err_a = run(OURS, args, stdin, tmp)
            rc_b, out_b, err_b = run(BLOOD, args, stdin, tmp)
            ok = rc_a == rc_b and out_a == out_b
            if check_err:
                ok = ok and err_a == err_b
            if ok:
                passed += 1
            else:
                failed += 1
                print(f"FAIL {name}")
                if rc_a != rc_b:
                    print(f"  rc ours={rc_a} blood={rc_b}")
                if out_a != out_b:
                    print(f"  out ours={out_a!r} blood={out_b!r}")
                if check_err and err_a != err_b:
                    print(f"  err ours={err_a!r} blood={err_b!r}")
        print(f"bawk differential: {passed} matched, {failed} differed")
        return 0 if failed == 0 else 1
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
