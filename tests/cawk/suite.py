#!/usr/bin/env python3
"""End-to-end tests for the C+ bawk port.

Every case runs the real binary and compares stdout bytes and exit code.
Expected outputs were checked against Blood bawk 0.1.3 for the supported
subset with tests/cawk/cawk_differential.py. Set CAWK_BIN to override the
binary under test.
"""
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.environ.get("CAWK_BIN") or os.path.join(ROOT, "cli-devtools", "cawk", "bin", "cawk")
if not os.path.isfile(BIN):
    BIN = os.path.join(ROOT, "cli-devtools", "cawk", "bin", "cawk")

HELP = (
    "usage: bawk [-F fs] [-v var=value] [-f progfile | 'prog'] [file ...]\n"
    "POSIX pattern scanning and processing language in pure Blood.\n"
    "  -F fs          set the field separator FS\n"
    "  -v var=value   assign value to variable var before BEGIN\n"
    "  -f progfile    read AWK program source from progfile (repeatable)\n"
    "  --posix        strict POSIX mode (disables traditional -F t and sub \\\\ extensions)\n"
    "  -safe          only read initial operands/stdin; disable other file/process I/O\n"
    "  -h, --help     show this help\n"
    "  -V, --version  show the version\n"
)

passed = 0
failed = 0


def run_case(name, args, rc=0, out=b"", err_contains=None, stdin=b"",
             cwd=None):
    global passed, failed
    try:
        proc = subprocess.run([BIN] + args, input=stdin, cwd=cwd,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              timeout=5)
    except subprocess.TimeoutExpired:
        failed += 1
        print(f"FAIL {name}: timeout")
        return
    got_out = proc.stdout
    if isinstance(out, str):
        out = out.encode()
    ok = proc.returncode == rc and got_out == out
    if ok and err_contains is not None:
        ok = err_contains.encode() in proc.stderr
    if ok:
        passed += 1
    else:
        failed += 1
        print(f"FAIL {name}")
        print(f"  rc={proc.returncode} want={rc}")
        print(f"  out={got_out!r} want={out!r}")
        print(f"  err={proc.stderr!r}")


def main():
    global passed, failed
    if not os.path.isfile(BIN):
        print(f"bawk binary not found: {BIN}", file=sys.stderr)
        return 2
    tmp = tempfile.mkdtemp(prefix="bawk-test-")
    try:
        in_a = os.path.join(tmp, "a.txt")
        with open(in_a, "w") as fh:
            fh.write("alpha beta gamma\none two three\n")
        in_colon = os.path.join(tmp, "colon.txt")
        with open(in_colon, "w") as fh:
            fh.write("1:2\na::b\n")
        in_tsv = os.path.join(tmp, "tsv.txt")
        with open(in_tsv, "w") as fh:
            fh.write("a\tb\tc\nd\te\tf\n")
        in_num = os.path.join(tmp, "num.txt")
        with open(in_num, "w") as fh:
            fh.write("10 x\na y\n\n")

        # --- core records, fields and rules ---
        run_case("records", ["{ print $2, NF, NR, FNR }", in_a],
                 out="beta 3 1 1\ntwo 3 2 2\n")
        run_case("begin_end", ["BEGIN { print \"start\", FS } { s += NF } END { print \"end\", s }", in_a],
                 out="start  \nend 6\n")
        run_case("default_action", ["NR == 2", in_a], out="one two three\n")
        run_case("action_only", ["{ print NR }", in_a], out="1\n2\n")
        run_case("pattern_regex", ["/two/ { print \"hit\", $1 }", in_a],
                 out="hit one\n")
        run_case("pattern_expr", ["$1 == \"one\" { print \"yes\" }", in_a],
                 out="yes\n")
        run_case("next_and_rules", ["NR == 1 { next } { print $1 }", in_a],
                 out="one\n")
        run_case("stdin", ["{ print FILENAME, NR, FNR, $1 }"],
                 stdin=b"a b\nc d\n", out=" 1 1 a\n 2 2 c\n")
        run_case("dash_stdin", ["{ print $2 }", "-"], stdin=b"a b\n",
                 out="b\n")
        run_case("multi_file", ["{ print FILENAME, FNR, NR }", in_a, in_colon],
                 out=f"{in_a} 1 1\n{in_a} 2 2\n{in_colon} 1 3\n{in_colon} 2 4\n")
        run_case("fs_attached", ["-F:", "{ print NF, $2 }", in_colon],
                 out="2 2\n3 \n")
        run_case("fs_tab_sep", ["-F", r"\t", "{ print NF, $3 }", in_tsv],
                 out="3 c\n3 f\n")
        run_case("fs_traditional_t", ["-F", "t", "{ print NF }", in_tsv],
                 out="3\n3\n")
        run_case("fs_posix_t", ["--posix", "-F", "t", "{ print NF }", in_tsv],
                 out="1\n1\n")
        run_case("fs_regex", ["-F", "[0-9]+", "{ print NF, $2 }", in_num],
                 out="2  x\n1 \n1 \n")
        run_case("fs_multichar_literal", ["-F", "::", "{ print NF, $2 }"],
                 stdin=b"a::b::c\n", out="3 b\n")
        run_case("fs_zero_len_match", ["-F", "a*", "{ print NF, \"[\" $1 \"]\" }"],
                 stdin=b"b\n", out="1 [b]\n")
        run_case("fs_no_match", ["-F", "z+", "{ print NF, $1 }"],
                 stdin=b"abc\n", out="1 abc\n")
        run_case("assign_fields", ["BEGIN { OFS=\"-\" } { $2 = \"X\"; print; $5 = \"Z\"; print NF }", in_a],
                 out="alpha-X-gamma\n5\none-X-three\n5\n")
        run_case("assign_record", ["{ $0 = \"p q r\"; print NF, $2 }", in_a],
                 out="3 q\n3 q\n")
        run_case("assign_nf", ["{ NF = 1; print $0 \"|\" NF; NF = 3; print \"[\" $0 \"]\", NF }", in_a],
                 out="alpha|1\n[alpha  ] 3\none|1\n[one  ] 3\n")
        run_case("field_beyond", ["{ print NF, \"[\" $5 \"]\" }", in_a],
                 out="3 []\n3 []\n")
        run_case("empty_line", ["{ print NR, NF, \"[\" $0 \"]\" }", in_num],
                 out="1 2 [10 x]\n2 2 [a y]\n3 0 []\n")
        run_case("whitespace_lead", ["{ print NF, \"[\" $1 \"]\" }"],
                 stdin=b"   a   b  \n", out="2 [a]\n")
        run_case("leading_colon", ["-F:", "{ print NF, \"[\" $1 \"]\", \"[\" $4 \"]\" }"],
                 stdin=b":a::\n", out="4 [] []\n")

        # --- expressions and operators ---
        run_case("arithmetic", ["BEGIN { print 1 + 2, 7 - 2, 3 * 4, 10 / 4, 7 % 3, 2 ^ 10, 2 ^ 3 ^ 2, -2 ^ 2, +5, - -5 }"],
                 out="3 5 12 2.5 1 1024 512 -4 5 5\n")
        run_case("arith_assign", ["BEGIN { x = 5; x += 2; print x; x -= 1; print x; x *= 3; print x; x /= 2; print x; x %= 4; print x; x ^= 3; print x }"],
                 out="7\n6\n18\n9\n1\n1\n")
        run_case("incr", ["BEGIN { i = 1; print i++, i, ++i, i--, i, --i, i }"],
                 out="1 2 3 3 2 1 1\n")
        run_case("numbers", ["BEGIN { print 1e6, 1e7, 1234567, 1/3, 0.1+0.2, 1e16, 1e-5, -0.0, 2^31 }"],
                 out="1000000 10000000 1234567 0.333333 0.3 10000000000000000 1e-05 0 2147483648\n")
        run_case("string_num", ["BEGIN { print \"abc\" + 1, \"12abc\" + 1, \" 3.5x\" + 1, \"1e3\" + 0, \"1e\" + 0 }"],
                 out="1 13 4.5 1000 1\n")
        run_case("comparisons", ["BEGIN { print (1 == 1), (1 != 2), (1 < 2), (1 <= 1), (2 > 1), (2 >= 3), (\"a\" < \"b\"), (\"abc\" == \"abd\"), (\"b\" > \"a\") }"],
                 out="1 1 1 1 1 0 1 0 1\n")
        run_case("strnum_compare", ["$1 == 10 || $1 == \"a\" { print \"ok\", $1 }", in_num],
                 out="ok 10\nok a\n")
        run_case("string_vs_number", ["BEGIN { print (\"10\" < \"9\"), (\"10\" + 0 < \"9\" + 0), (\"abc\" < 5), (\"10\" == 10) }"],
                 out="1 0 0 1\n")
        run_case("concatenation", ["BEGIN { print \"a\" \"b\", 1 2, \"x\" 1+2, (1) (2) }"],
                 out="ab 12 x3 12\n")
        run_case("logical", ["BEGIN { print (1 && 0), (0 || 2), !0, !1, !\"x\", !\"\", (1 ? \"yes\" : \"no\"), (0 ? \"yes\" : \"no\") }"],
                 out="0 1 1 0 0 1 yes no\n")
        run_case("short_circuit", ["BEGIN { x = 0; if (0 && (x = 1)) print \"no\"; if (1 || (x = 2)) print \"yes\"; print x }"],
                 out="yes\n0\n")
        run_case("match_ops", ["BEGIN { print (\"abc\" ~ /b/), (\"abc\" !~ /z/), (\"abc\" ~ \"c\"), (\"abc\" !~ \"x\") }"],
                 out="1 1 1 1\n")
        run_case("ternary_nested", ["BEGIN { print (0 ? 1 : 0 ? 2 : 3), (1 ? 0 ? 2 : 3 : 4) }"],
                 out="3 3\n")
        run_case("uninit", ["BEGIN { print (x == 0), (x == \"\"), (x + 0), length(x), x \"\" }"],
                 out="1 1 0 0 \n")

        # --- control flow ---
        run_case("if_else", ["BEGIN { if (1) print \"a\"; else print \"b\"; if (0) print \"c\"; else print \"d\" }"],
                 out="a\nd\n")
        run_case("if_no_else", ["BEGIN { if (0) print \"c\"; print \"after\" }"],
                 out="after\n")
        run_case("while_break_continue", ["BEGIN { i = 0; while (i < 5) { i++; if (i == 2) continue; if (i == 4) break; print i } }"],
                 out="1\n3\n")
        run_case("for_variants", ["BEGIN { for (i = 0; i < 3; i++) print i; for (;;) { print \"once\"; break } }"],
                 out="0\n1\n2\nonce\n")
        run_case("nested_loops", ["BEGIN { for (i = 0; i < 2; i++) for (j = 0; j < 2; j++) print i j }"],
                 out="00\n01\n10\n11\n")
        run_case("next_in_loop", ["NR == 1 { for (i = 0; i < 3; i++) { if (i == 1) next; print \"n\", i } print \"never\" } { print \"r\", NR }", in_a],
                 out="n 0\nr 2\n")
        run_case("exit_main", ["{ print $1; if (NR == 1) exit 3 } END { print \"end\" }", in_a],
                 out="alpha\nend\n", rc=3)
        run_case("exit_begin", ["BEGIN { print \"b\"; exit 5 } END { print \"e\" }", in_a],
                 out="b\ne\n", rc=5)
        run_case("exit_end_override", ["BEGIN { exit 3 } END { exit 7 }"],
                 rc=7)
        run_case("exit_no_code", ["BEGIN { exit }"], rc=0)
        run_case("block_empty_stmt", ["BEGIN { ; { } }"], out="")
        run_case("expr_stmt", ["BEGIN { 1 + 2; \"str\" }"], out="")

        run_case("field_lvalue", ["{ $2++; print $2; $1 += 5; print $1; ++$3; --$1; print }", in_a],
                 out="1\n5\n4 1 1\n1\n5\n4 1 1\n")

        # --- builtin functions ---
        run_case("length_func", ["BEGIN { print length(\"hello\"), length(1234), length(), length(x) }"],
                 out="5 4 0 0\n")
        run_case("length_record", ["{ print length() }", in_a], out="16\n13\n")
        run_case("substr_func", ["BEGIN { print substr(\"abcdef\", 2, 3), substr(\"abcdef\", 3), substr(\"abcdef\", 0, 3), substr(\"abcdef\", 2, -1), substr(\"abcdef\", 9), substr(\"abcdef\", -2, 99) }"],
                 out="bcd cdef abc   abcdef\n")
        run_case("index_func", ["BEGIN { print index(\"abcabc\", \"ca\"), index(\"abc\", \"z\"), index(\"abc\", \"\"), index(\"abc\", \"abcd\") }"],
                 out="3 0 1 0\n")
        run_case("case_funcs", ["BEGIN { print toupper(\"aBc123\"), tolower(\"AbC123\") }"],
                 out="ABC123 abc123\n")
        run_case("math_funcs", ["BEGIN { print int(3.9), int(-3.9), int(\"7.5\"), sqrt(9), sqrt(2) }"],
                 out="3 -3 7 3 1.41421\n")

        # --- printf ---
        run_case("printf_int", ["BEGIN { printf \"%d|%i|%5d|%-5d|%05d|%.3d|%.0d|%+d|% d\\n\", 7, 8, 7, 7, 7, 7, 0, 5, 5 }"],
                 out="7|8|    7|7    |00007|007||+5| 5\n")
        run_case("printf_bases", ["BEGIN { printf \"%x|%X|%o|%u|%#x|%#o|%#x\\n\", 255, 255, 8, 9, 255, 8, 0 }"],
                 out="ff|FF|10|9|0xff|010|0\n")
        run_case("printf_float", ["BEGIN { printf \"%f|%.2f|%8.2f|%e|%.1E|%g|%G|%08.2f|%+f\\n\", 2.5, 2.5, 2.5, 1234.5, 2.5, 0.00001, 2.5, -2.5, 2.5 }"],
                 out="2.500000|2.50|    2.50|1.234500e+03|2.5E+00|1e-05|2.5|-0002.50|+2.500000\n")
        run_case("printf_string", ["BEGIN { printf \"%s|%5s|%-5s|%.2s|%c|%c|%d\\n\", \"abc\", \"abc\", \"abc\", \"abc\", \"xyz\", 65, 65.9 }"],
                 out="abc|  abc|abc  |ab|x|A|65\n")
        run_case("printf_pct", ["BEGIN { printf \"100%% done\\n\" }"], out="100% done\n")
        run_case("printf_dynamic", ["BEGIN { f = \"%d-%s\\n\"; printf f, 4, \"x\" }"],
                 out="4-x\n")
        run_case("printf_width32", ["BEGIN { printf \"%40d|%-40s|\\n\", 1, \"x\" }"],
                 out=" " * 39 + "1|x" + " " * 39 + "|\n")
        run_case("printf_trailing_pct", ["BEGIN { printf \"abc%\" }"], out="abc%")
        run_case("printf_defaults", ["BEGIN { printf \"%s %d %f\\n\", \"s\", 3, 1.5 }"],
                 out="s 3 1.500000\n")

        # --- strings, lexer, program structure ---
        run_case("string_escapes", ["BEGIN { print \"a\\tb\\nc\\\\d\\\"e\\/f\\q\", \"\\101\\102\" }"],
                 out="a\tb\nc\\d\"e/fq AB\n")
        run_case("comments_continuation", ["BEGIN { # comment\n x = 1 + \\\n 2; print x }"],
                 out="3\n")
        run_case("multiline_program", ["BEGIN {\n  x = 1\n  y = 2\n  print x + y\n}\n"],
                 out="3\n")
        run_case("regex_pattern_value", ["{ if (/two/) print \"m\", $1 }", in_a],
                 out="m one\n")
        run_case("empty_regex_alternation", ["BEGIN { print (\"x\" ~ /x+y*/) }"], out="1\n")
        run_case("big_literal", ["BEGIN { print \"" + "a" * 70000 + "\" }"],
                 out="a" * 70000 + "\n")
        long_line = os.path.join(tmp, "long.txt")
        with open(long_line, "w") as fh:
            fh.write("x" * 70000 + " " + "tail\n")
        run_case("long_record", ["{ print length($1), $2 }", long_line],
                 out="70000 tail\n")

        # --- variable decoding, multiple -f, options ---
        run_case("v_options", ["-v", "x=7", "-v", r"y=a\tb", "-v", r"z=\n\r\b\f\v\a\\\"\q", "BEGIN { print x + 1, length(y), y, length(z) }"],
                 out="8 3 a\tb 10\n")
        prog1 = os.path.join(tmp, "p1.awk")
        with open(prog1, "w") as fh:
            fh.write("BEGIN { print \"p1\" }\n")
        prog2 = os.path.join(tmp, "p2.awk")
        with open(prog2, "w") as fh:
            fh.write("BEGIN { print \"p2\" }\n")
        run_case("multiple_f", ["-f", prog1, "-f", prog2], out="p1\np2\n")
        run_case("f_attached", ["-fp1" if False else "-f" + prog1], out="p1\n")
        run_case("f_stdin", ["-f", "-"], stdin=b"BEGIN { print \"fromstdin\" }\n",
                 out="fromstdin\n")
        run_case("end_options", ["--", "BEGIN { print 1 }"], out="1\n")
        run_case("safe_flags", ["-safe", "--safe", "--sandbox", "BEGIN { print 2 }"],
                 out="2\n")
        run_case("help_short", ["-h"], out=HELP)
        run_case("help_long", ["--help"], out=HELP)
        run_case("version_short", ["-V"], out="bawk 0.1.3\n")
        run_case("version_long", ["--version"], out="bawk 0.1.3\n")
        run_case("version_dash", ["-version"], out="bawk 0.1.3\n")
        run_case("fdash_options", ["-F", r"\t", "-v", r"s=a\tb", "--", "BEGIN { print length(s), NF }"],
                 out="3 0\n")

        # --- numeric coercion, regex values and lexer coverage ---
        num_fields = "0\n00\n1\n-1\n 5 \n1e\n+3.5\n.5\n1e+\nabc\n\n1.5e2\n-2.5e-1\n1e3x\n"
        run_case("numeric_fields", ["{ print NR, ($1 == 1), ($1 < 2), ($1 + 0), ($1 ? \"T\" : \"F\") }"],
                 stdin=num_fields.encode(),
                 out="1 0 1 0 F\n2 0 1 0 F\n3 1 1 1 T\n4 0 1 -1 T\n"
                     "5 0 0 5 T\n6 0 1 1 T\n7 0 0 3.5 T\n8 0 1 0.5 T\n"
                     "9 0 1 1 T\n10 0 0 0 T\n11 0 1 0 F\n12 0 0 150 T\n"
                     "13 0 1 -0.25 T\n14 0 1 1000 T\n")
        run_case("numeric_false_truth", ["{ if ($1) print \"T\"; else print \"F\" }"],
                 stdin=b"0\n0.0\n00\n1\n-1\nx\n\n",
                 out="F\nF\nF\nT\nT\nT\nF\n")
        run_case("string_to_num_paths", ["BEGIN { print \" -12.5e2\" + 0, \"+3\" + 0, \".5\" + 0, \"1e\" + 0, \"abc\" + 0, \" 5 \" + 0 }"],
                 out="-1250 3 0.5 1 0 5\n")
        run_case("regex_value_var", ["BEGIN { r = /ab+/; print (\"abbb\" ~ r), (\"x\" !~ r), r + 0 }"],
                 out="1 1 0\n")
        run_case("escapes_all", [r'BEGIN { print "\r\b\f\v\a", length("\r\b\f\v\a") }'],
                 out="\r\b\f\v\a 5\n")
        run_case("octal_terminator", [r'BEGIN { print "\1x", "\7\10" }'],
                 out="\x01x \x07\x08\n")
        run_case("regex_escaped_slash", [r'BEGIN { print ("a/b" ~ /a\/b/) }'], out="1\n")
        run_case("dot_number", ["BEGIN { print .5 + 1 }"], out="1.5\n")
        run_case("number_exp_empty", ["BEGIN { print 1e }"], out="1\n")
        long_a = "a" * 300
        long_pat = "a" * 130
        run_case("long_regex",
                 [f'BEGIN {{ print ("{long_a}" ~ /{long_pat}b/), ("{long_a}" ~ /{long_pat}/) }}'],
                 out="0 1\n")
        run_case("field_truth_regex", ["{ if (/a/) print \"r\" }"], stdin=b"abc\nxyz\n",
                 out="r\n")
        run_case("nf_negative", ["{ NF = -1; print NF, \"[\" $0 \"]\" }", in_a],
                 rc=2, err_contains="NF set to negative or out of range value")
        run_case("double_set_record", ["{ $0 = \"x y\"; $0 = \"p q\"; print $1, $2 }", in_a],
                 out="p q\np q\n")
        run_case("printf_negative", ["BEGIN { printf \"%d|%05d|%.3d|%+d% d|%u|%x\\n\", -7, -7, -7, -3, -3, 5, -1 }"],
                 out="-7|-0007|-007|-3-3|5|ffffffffffffffff\n")
        run_case("printf_bare_percent", ["BEGIN { printf \"%\" }"], out="%")
        run_case("printf_truncated_width", ["BEGIN { printf \"a%5\" }"], out="a%5")
        run_case("missing_named_var", ["BEGIN { print \"[\" FILENAME \"]\", NR }"],
                 out="[] 0\n")
        run_case("field_inc_error", ["{ $(-1)++ }", in_a], rc=2,
                 err_contains="trying to access out of range field")
        run_case("field_compound_index_error", ["{ $(1/0) += 1 }", in_a], rc=2,
                 err_contains="bawk: division by zero")
        run_case("assign_rhs_error", ["BEGIN { x = 1/0 }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("compound_rhs_error", ["BEGIN { x = 1; x += 1/0 }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("and_rhs_error", ["BEGIN { print 1 && (1/0) }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("or_rhs_error", ["BEGIN { print 0 || (1/0) }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("bin_left_error", ["BEGIN { print (1/0) + 1 }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("bin_right_error", ["BEGIN { print 1 + (1/0) }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("ternary_cond_error", ["BEGIN { print (1/0) ? 1 : 2 }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("unary_error", ["BEGIN { print -(1/0) }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("if_cond_error", ["BEGIN { if (1/0) print 1 }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("while_cond_error", ["BEGIN { while (1/0) print 1 }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("for_init_error", ["BEGIN { for (1/0; 1; 1) print 1 }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("for_cond_error", ["BEGIN { for (; 1/0; ) print 1 }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("for_step_error", ["BEGIN { for (i=0; i<1; i=i+1/0) print 1 }"], rc=2,
                 out="1\n", err_contains="bawk: division by zero")
        run_case("exit_expr_error", ["BEGIN { exit 1/0 }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("print_expr_error", ["BEGIN { print 1, 1/0 }"], rc=2,
                 out="1", err_contains="bawk: division by zero")
        run_case("pattern_error", ["$(-1) { print }", in_a], rc=2,
                 err_contains="trying to access out of range field")
        run_case("rule_error_stops", ["NR == 1 { 1/0 } NR == 2 { print \"never\" }", in_a], rc=2,
                 err_contains="bawk: division by zero")
        run_case("empty_v_name", ["-v", "=x", "BEGIN { print 1 }"], out="1\n")
        rules_many = " ".join(f"BEGIN {{ print {i} }}" for i in range(10))
        run_case("many_rules", [rules_many], out="".join(f"{i}\n" for i in range(10)))
        run_case("dollar_nf", ["{ print $NF }", in_a], out="gamma\nthree\n")
        run_case("dollar_string", ["BEGIN { print $\"0\" }"], out="\n")
        run_case("empty_stmt_if", ["BEGIN { if (0) ; print \"ok\" }"], out="ok\n")
        run_case("empty_stmt_true", ["BEGIN { if (1) ; print \"ok\" }"], out="ok\n")
        run_case("printf_truncated_prec", ["BEGIN { printf \"%5.2\" }"], out="%5.2")
        run_case("numeric_var_spaces", ["-v", "s= 5 ", "BEGIN { print (s == 5), (s == \" 5 \"), s + 0 }"],
                 out="1 1 5\n")
        run_case("substr_two_arg_neg", ["BEGIN { print \"[\" substr(\"abcdef\", -2) \"]\" }"],
                 out="[abcdef]\n")
        run_case("assign_field_index_error", ["{ $(1/0) = 1 }", in_a], rc=2,
                 err_contains="bawk: division by zero")
        run_case("and_left_error", ["BEGIN { print (1/0) && 1 }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("while_body_error", ["BEGIN { while (1) { 1/0 } }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("while_body_exit", ["BEGIN { while (1) { exit 7 } }"], rc=7)
        run_case("for_body_error", ["BEGIN { for (;;) { 1/0 } }"], rc=2,
                 err_contains="bawk: division by zero")
        run_case("stdin_runtime_error", ["{ 1/0 }", "-"], stdin=b"a\n", rc=2,
                 err_contains="bawk: division by zero")
        run_case("end_runtime_error", ["END { 1/0 }", in_a], rc=2,
                 err_contains="bawk: division by zero")
        run_case("end_options_file", ["-F", ":", "--", "{ print $2 }", in_colon], out="2\n\n")
        run_case("range_pattern", ["/a/,/c/ { print NR }"], stdin=b"x\na1\nb\nc\na2\n",
                 out="2\n3\n4\n5\n")
        run_case("range_same_line", ["/a/,/b/ { print NR }"], stdin=b"ab\ncd\n", out="1\n")
        run_case("range_pairs", ["/a/,/a/ { print NR }"], stdin=b"x\na\ny\na\n", out="2\n4\n")
        run_case("range_pattern_error", ["/a/, $(1/0) { print }"], stdin=b"a\n", rc=2,
                 err_contains="bawk: division by zero")

        # --- error handling ---
        run_case("err_no_args", [], rc=2,
                 err_contains="bawk: Usage: bawk [-F fs]")
        run_case("err_unknown_opt", ["-Q"], rc=2,
                 err_contains="bawk: unknown option -Q")
        run_case("err_missing_F", ["-F"], rc=2,
                 err_contains="no field separator")
        run_case("err_missing_f", ["-f"], rc=2,
                 err_contains="no program filename")
        run_case("err_missing_v", ["-v"], rc=2,
                 err_contains="no variable argument to -v")
        run_case("err_bad_v", ["-v", "novalue", "BEGIN {}"], rc=2,
                 err_contains="invalid -v option argument: novalue")
        run_case("err_progfile", ["-f", os.path.join(tmp, "missing.awk")], rc=2,
                 err_contains="can't open file")
        run_case("err_progfile_dir", ["-f", tmp], rc=2,
                 err_contains="read error on")
        run_case("err_input_file", ["{ print }", os.path.join(tmp, "nope.txt")],
                 rc=2, out="b", err_contains="can't open file") if False else None
        run_case("err_input_file2", ["BEGIN{print \"b\"} {print} END{print \"e\"}",
                                     os.path.join(tmp, "nope.txt")],
                 rc=2, out="b\n", err_contains="can't open file")
        run_case("err_div0", ["BEGIN { print 1/0 }"], rc=2, out="",
                 err_contains="bawk: division by zero")
        run_case("err_mod0", ["BEGIN { print 1%0 }"], rc=2,
                 err_contains="bawk: division by zero in mod")
        run_case("err_field_neg", ["{ print $(-1) }", in_a], rc=2,
                 err_contains="trying to access out of range field")
        run_case("err_field_assign_neg", ["{ $(-1) = 1 }", in_a], rc=2,
                 err_contains="trying to access out of range field")
        run_case("err_dynamic_regex", ["BEGIN { if (\"x\" ~ \"[\") print 1 }"], rc=2,
                 err_contains="invalid regular expression")
        run_case("err_fs_regex", ["-F", "[a-", "{ print $1 }", in_a], rc=2,
                 err_contains="invalid field separator regex")
        run_case("err_printf_args", ["BEGIN { printf \"%s %d\\n\" }"], rc=2,
                 err_contains="bawk: not enough args in printf")
        run_case("err_printf_runtime", ["BEGIN { printf \"%d\\n\", 1/0 }"], rc=2,
                 err_contains="division by zero")

        parse_errors = [
            ("unclosed_block", "BEGIN { print 1"),
            ("field_missing_index", "BEGIN { print $ }"),
            ("field_paren_unclosed", "BEGIN { print $(1 + 2 }"),
            ("unknown_function", "BEGIN { foo(1) }"),
            ("builtin_arity", "BEGIN { sqrt(1, 2) }"),
            ("preinc_target", "BEGIN { ++1 }"),
            ("postinc_target", "BEGIN { 1++ }"),
            ("unexpected_token", "BEGIN { print + }"),
            ("paren_unclosed", "BEGIN { print (1 + 2 }"),
            ("ternary_colon", "BEGIN { print 1 ? 2 }"),
            ("assign_target", "BEGIN { 1 = 2 }"),
            ("if_paren", "BEGIN { if 1 print 2 }"),
            ("if_cond_close", "BEGIN { if (1 print 2 }"),
            ("while_paren", "BEGIN { while 1 print 2 }"),
            ("while_cond_close", "BEGIN { while (1 print 2 }"),
            ("for_paren", "BEGIN { for 1 print 2 }"),
            ("for_semi1", "BEGIN { for (i = 0 i < 1; i++) print i }"),
            ("for_semi2", "BEGIN { for (i = 0; i < 1 i++) print i }"),
            ("for_rparen", "BEGIN { for (i = 0; i < 1; i++ print i }"),
            ("printf_no_args", "BEGIN { printf }"),
            ("begin_no_block", "BEGIN"),
            ("bad_assign_RHS", "BEGIN { x = }"),
            ("end_no_block", "END"),
            ("load_regex_unterminated", "BEGIN { print /abc }"),
            ("load_regex_invalid", "/[a-/ { print }"),
            ("load_string_unterminated", "BEGIN { print \"abc }"),
            ("load_string_newline", "BEGIN { print \"abc\n\" }"),
            ("load_char_unexpected", "BEGIN { print @ }"),
            ("load_ampersand", "BEGIN { print 1 & 2 }"),
            ("load_pipe", "BEGIN { print 1 | 2 }"),
            ("load_dollar_seq", "BEGIN { print $$ }"),
            ("expr_missing_operand", "BEGIN { print 1 + }"),
            ("dollar_paren_expr", "BEGIN { print $(1 + }"),
            ("dollar_bad", "BEGIN { print $+ }"),
            ("paren_expr_fail", "BEGIN { print (1 + }"),
            ("call_arg_fail", "BEGIN { print sqrt(1 + ) }"),
            ("call_paren_fail", "BEGIN { print sqrt(1 }"),
            ("preinc_fail", "BEGIN { print ++ }"),
            ("power_rhs_fail", "BEGIN { print 2 ^ }"),
            ("unary_fail", "BEGIN { print - }"),
            ("mult_rhs_fail", "BEGIN { print 1 * }"),
            ("concat_rhs_fail", "BEGIN { print 1 2 + }"),
            ("match_rhs_fail", "BEGIN { print \"a\" ~ }"),
            ("cmp_rhs_fail", "BEGIN { print 1 == }"),
            ("and_rhs_fail", "BEGIN { print 1 && }"),
            ("or_rhs_fail", "BEGIN { print 1 || }"),
            ("ternary_yes_fail", "BEGIN { print 1 ? }"),
            ("ternary_no_fail", "BEGIN { print 1 ? 2 : }"),
            ("printf_arg_fail", "BEGIN { printf 1 + }"),
            ("if_cond_fail", "BEGIN { if (1 + ) print 1 }"),
            ("if_body_fail", "BEGIN { if (1) }"),
            ("while_cond_fail", "BEGIN { while (1 + ) print 1 }"),
            ("while_body_fail", "BEGIN { while (0) }"),
            ("for_init_fail", "BEGIN { for (1 + ; ; ) print 1 }"),
            ("for_cond_fail", "BEGIN { for (; 1 + ; ) print 1 }"),
            ("for_step_fail", "BEGIN { for (; ; 1 + ) print 1 }"),
            ("for_body_fail", "BEGIN { for (;;) }"),
            ("exit_arg_fail", "BEGIN { exit 1 + }"),
            ("stmt_trailing", "BEGIN { print 1 ] }"),
            ("begin_block_fail", "BEGIN 1"),
            ("second_rule_fail", "BEGIN { print 1 } 1 +"),
            ("main_action_fail", "1 { print } 1 {"),
            ("index_bracket", "BEGIN { print [1] }"),
            ("if_else_body_fail", "BEGIN { if (1) print 1; else }"),
            ("for_semi_missing", "BEGIN { for (i=0) print 1 }"),
            ("expr_stmt_trailing", "BEGIN { x 1 ] }"),
            ("regex_newline", "/abc\n/ { print }"),
            ("string_trailing_backslash", "BEGIN { print \"abc\\"),
            ("range_pattern_second_fail", "/a/, { print }"),
        ]
        for name, prog in parse_errors:
            run_case("parse_" + name, [prog], rc=2,
                     err_contains="bawk: syntax error at source line 1:")
        run_case("parse_line_number", ["BEGIN {\n    print (1\n}"], rc=2,
                 err_contains="bawk: syntax error at source line")
        run_case("lex_error_after_newline", ["BEGIN { print 1 }\n@"], rc=2,
                 err_contains="bawk: syntax error at source line 2:")

        # BwStrList growth past its initial capacity, and many -v assignments.
        many_files = [in_a] * 10
        many_args = ["{ }"] + many_files
        run_case("many_files", many_args, out="")
        many_v = []
        for i in range(12):
            many_v += ["-v", f"v{i}={i}"]
        run_case("many_v", many_v + ["BEGIN { print v0 + v11 }"], out="11\n")

        run_case("printf_precision_float",
                 ["BEGIN { printf \"%.1000f\\n\", 1 }"],
                 out="1." + "0" * 1000 + "\n")
        run_case("printf_precision_int",
                 ["BEGIN { printf \"%.10000d\\n\", 5 }"],
                 out="0" * 9999 + "5\n")
        run_case("printf_precision_int_200",
                 ["BEGIN { printf \"%.200d\\n\", 5 }"],
                 out="0" * 199 + "5\n")
        run_case("printf_width_too_large",
                 ["BEGIN { printf \"%99999999999d\\n\", 5 }"], rc=2,
                 err_contains="printf width or precision exceeds 1000000")
        run_case("printf_precision_too_large",
                 ["BEGIN { printf \"%.1000001d\\n\", 5 }"], rc=2,
                 err_contains="printf width or precision exceeds 1000000")
        run_case("printf_weird_conversion",
                 ["BEGIN { printf \"%q\\n\", 65 }"], rc=2,
                 err_contains="bad printf format")
        write_probe = subprocess.run(
            ["sh", "-c", f"'{BIN}' 'BEGIN {{ for (i = 0; i < 200000; i++) print i }}' 1>&-"],
            stderr=subprocess.PIPE, timeout=5)
        if write_probe.returncode == 2 and b"<stdout>:" in write_probe.stderr:
            passed += 1
        else:
            failed += 1
            print("FAIL closed_stdout")
            print(f"  rc={write_probe.returncode} err={write_probe.stderr!r}")
        run_case("nf_out_of_range",
                 ["BEGIN { NF = 1e300; print NF }"], rc=2,
                 err_contains="NF set to negative or out of range value")
        run_case("nf_too_large",
                 ["BEGIN { NF = 1048577; print NF }"], rc=2,
                 err_contains="NF set to negative or out of range value")
        run_case("field_out_of_range",
                 ["{ print $1e300 }"], stdin=b"a\n", rc=2,
                 err_contains="trying to access out of range field")
        run_case("deep_parens",
                 ["BEGIN { print " + "(" * 600 + "1" + ")" * 600 + " }"],
                 rc=2, err_contains="expression nesting too deep")
        run_case("deep_unary",
                 ["BEGIN { print " + "!" * 600 + "1 }"],
                 rc=2, err_contains="expression nesting too deep")
        run_case("fs_empty_splits_chars", ["-F", "", "{ print NF, $2 }"],
                 stdin=b"abc\n", out="3 b\n")
        run_case("empty_regex_literal", ["//{ print \"x\" }"],
                 stdin=b"a\n", out="x\n")
        run_case("empty_regex_dynamic",
                 ["BEGIN { print (\"a\" ~ \"\") }"], rc=2,
                 err_contains="invalid regular expression")
        in_dir = os.path.join(tmp, "adir")
        os.mkdir(in_dir)
        run_case("directory_input", ["{ print }", in_dir], rc=2,
                 err_contains="I/O read error")
        r = subprocess.run(
            ["sh", "-c", f"'{BIN}' '{{ print NR }}' 0<&-"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        if r.returncode == 0 and r.stdout == b"":
            passed += 1
        else:
            failed += 1
            print("FAIL closed_stdin")
            print(f"  rc={r.returncode} out={r.stdout!r} err={r.stderr!r}")

        print(f"bawk tests: {passed} passed, {failed} failed")
        return 0 if failed == 0 else 1
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
