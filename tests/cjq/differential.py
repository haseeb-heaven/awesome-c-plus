#!/usr/bin/env python3
"""Differential checks for the C+ bjq port against Blood bjq 0.1.2.

Usage: CJQ_BIN=build/app/cjq-rel CJQ_BLOOD=/path/to/blood/bjq \\
           python3 tests/cjq/cjq_differential.py

Compares stdout bytes and exit codes for the supported query subset and
CLI option surface. Stderr is checked for presence on error cases; exact
jq diagnostic wording is not required.
"""
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OURS = os.environ.get("CJQ_BIN") or os.path.join(ROOT, "cli-devtools", "cjq", "bin", "cjq")
BLOOD = os.environ.get("CJQ_BLOOD") or os.path.expanduser(
    "~/.capy/work/blood-bin/bjq-0.1.2/bjq"
)

DOC = b'{"id":1,"name":"a","score":95}\n'
ARR = b'[{"id":1,"name":"a","score":95},{"id":2,"name":"b","score":80}]\n'
OBJ = b'{"b":2,"a":1}\n'

CASES = [
    # Core navigation and formatting
    ("identity_object", ["."], OBJ, False),
    ("identity_compact", ["-c", "."], OBJ, False),
    ("identity_nested", ["."], b'{"a":[1,{"b":true}],"c":null}\n', False),
    ("empty_containers", ["."], b'{"a":[],"b":{},"c":""}\n', False),
    ("field_access", ["-c", ".name"], DOC, False),
    ("field_missing", ["-c", ".missing"], DOC, False),
    ("field_on_null", ["-c", ".a"], b'null\n', False),
    ("field_quoted", ["-c", '.["name"]'], DOC, False),
    ("field_dot_quoted", ["-c", '."name"'], DOC, False),
    ("index_positive", ["-c", ".[0]"], b'[10,20,30]\n', False),
    ("index_negative", ["-c", ".[-1]"], b'[10,20,30]\n', False),
    ("index_oob", ["-c", ".[9]"], b'[10,20]\n', False),
    ("array_index_chain", ["-c", ".[0].a"], b'[{"a":1},{"a":2}]\n', False),
    ("iter_array", ["-c", ".[]"], b'[1,"x",null]\n', False),
    ("iter_object", ["-c", ".[]"], b'{"b":2,"a":1}\n', False),
    ("pipe_field", ["-c", ".a | .b"], b'{"a":{"b":7}}\n', False),
    ("comma_values", ["-c", ".a, .b"], OBJ, False),
    ("paren_pipe", ["-c", "(.a, .b)"], OBJ, False),

    # Literals and comparisons
    ("literal_null", ["-n", "-c", "null"], b"", False),
    ("literal_bools", ["-n", "-c", "true, false"], b"", False),
    ("literal_numbers", ["-n", "-c", "1, -2, 3.5"], b"", False),
    ("literal_strings", ["-n", "-c", '"a\\nb"'], b"", False),
    ("cmp_numbers", ["-c", "(.score >= 90), (.score < 90), (.score == 95), (.score != 95)"], DOC, False),
    ("cmp_strings", ["-c", '(.name == "a"), (.name < "b"), (.name > "b")'], DOC, False),
    ("cmp_deep_arrays", ["-n", "-c", '[1,2] == [1,2], [1,2] == [2,1]'], b"", False),
    ("cmp_deep_objects", ["-n", "-c", '{"a":1,"b":2} == {"b":2,"a":1}'], b"", False),
    ("type_names", ["-c", "type"], b'null\ntrue\n1\n"s"\n[]\n{}\n', False),
    ("not_truth", ["-c", "not"], b'false\ntrue\nnull\n0\n""\n', False),

    # Builtins and constructors
    ("length_string", ["-c", "length"], b'"\xc3\xa9\xf0\x9f\x98\x80"\n', False),
    ("length_values", ["-c", "length"], b'[1,2]\n{"a":1}\nnull\n', False),
    ("keys_object", ["-c", "keys"], OBJ, False),
    ("keys_array", ["-c", "keys"], b'[10,20]\n', False),
    ("add_numbers", ["-c", "add"], b'[1,2,3]\n', False),
    ("add_strings", ["-c", "add"], b'["a","b"]\n', False),
    ("add_arrays", ["-c", "add"], b'[[1],[2,3]]\n', False),
    ("add_empty", ["-c", "add"], b'[]\n', False),
    ("join_basic", ["-c", 'join(",")'], b'["a","b","c"]\n', False),
    ("join_null_num", ["-c", 'join(":")'], b'["a",null,1,true]\n', False),
    ("has_object", ["-c", 'has("a"), has("z")'], b'{"a":1}\n', False),
    ("map_array", ["-c", "map(.a)"], b'[{"a":1},{"a":2}]\n', False),
    ("map_object", ["-c", "map(.)"], OBJ, False),
    ("select_filter", ["-c", ".[] | select(.score >= 90) | {id, name}"], ARR, False),
    ("object_shorthand", ["-c", "{id, name}"], DOC, False),
    ("object_exprs", ["-c", "{x: .id, y: .name}"], DOC, False),
    ("object_string_key", ["-c", '{"x y": .id}'], DOC, False),
    ("object_var_key", ["--arg", "v", "hi", "-n", "-c", "{x: $v}"], b"", False),
    ("var_shorthand", ["--arg", "x", "hi", "-n", "-c", "{$x}"], b"", False),
    ("array_constructor", ["-c", "[.id, .name]"], DOC, False),
    ("array_constructor_empty", ["-n", "-c", "[]"], b"", False),
    ("array_iter_inside", ["-c", "[.a[]]"], b'{"a":[1,2]}\n', False),
    ("alt_value", ["-c", ".a // 5"], b'{"a":7}\n', False),
    ("alt_fallback", ["-c", ".a // 5"], b"{}\n", False),
    ("alt_false_fallback", ["-c", ".a // 5"], b'{"a":false}\n', False),
    ("optional_field", ["-c", ".a?"], b'1\n', False),
    ("optional_iter", ["-c", ".[]?"], b'null\n', False),
    ("optional_index", ["-c", ".[0]?"], b'{"a":1}\n', False),

    # Input modes and options
    ("stream_values", ["-c", "."], b'1\n2\n{"a":3}\n', False),
    ("slurp", ["-s", "-c", "."], b'1\n2\n', False),
    ("slurp_empty", ["-s", "-c", "."], b"", False),
    ("raw_input", ["-R", "-c", "."], b"a\nb\n", False),
    ("raw_input_slurp", ["-Rs", "-c", "."], b"a\nb\n", False),
    ("null_input", ["-n", "-c", "1,2"], b"", False),
    ("compact_short_combined", ["-cr", ".[]"], b'["a","b"]\n', False),
    ("raw_output", ["-r", ".[]"], b'["a","b"]\n', False),
    ("join_output", ["-j", ".[]"], b'["a","b"]\n', False),
    ("raw_output0", ["--raw-output0", ".[]"], b'["a","b"]\n', False),
    ("sort_keys", ["-S", "-c", "."], OBJ, False),
    ("sort_keys_nested", ["-S", "-c", "."], b'{"b":{"z":1,"a":2},"a":0}\n', False),
    ("tab_indent", ["--tab", "."], b'[1,2]\n', False),
    ("indent_zero", ["--indent", "0", "."], b'[1,2]\n', False),
    ("indent_seven", ["--indent=7", "."], b'[1,2]\n', False),
    ("exit_false", ["-e", "."], b'false\n', False),
    ("exit_true", ["-e", "."], b'true\n', False),
    ("exit_empty", ["-e", "empty"], b'null\n', False),
    ("argjson", ["--argjson", "n", "3", "-n", "-c", "{$n}"], b"", False),
    ("named_args", ["--arg", "x", "hi", "-n", "-c", "$ARGS"], b"", False),
    ("args_strings", ["--args", "-n", "-c", "[$ARGS.positional[]]", "a", "b"], b"", False),
    ("jsonargs", ["--jsonargs", "-n", "-c", "[$ARGS.positional[]]", "1", "true", '"x"'], b"", False),
    ("number_forms", ["-c", "."], b'[0,-0,1,1.0,1.5,0.1,1e3,1e20,1e-7,123456789012345]\n', False),
    ("unicode_escapes", ["-c", "."], b'"\\u00e9\\u4e2d\\ud83d\\ude00"\n', False),
    ("string_escapes", ["-c", "."], b'["a\\nb","q\\"x","\\\\","\\t"]\n', False),

    # File-backed options and errors
    ("from_file", ["-c", "-f", "{FILTER}"], DOC, False),
    ("rawfile", ["--rawfile", "x", "{RAW}", "-n", "-c", "$x"], b"", False),
    ("slurpfile", ["--slurpfile", "x", "{SLURP}", "-n", "-c", "$x"], b"", False),
    ("two_input_files", ["-c", ".a", "{FILE1}", "{FILE2}"], b"", False),
    ("err_invalid_json", ["."], b"{bad\n", True),
    ("err_trailing_bad", ["."], b'{"a":1}\nxyz\n', True),
    ("err_unknown_flag", ["--nope", "."], b"1\n", True),
    ("err_missing_file", [".", "NO_SUCH_BJQ_FILE"], b"", True),
    ("err_invalid_filter", [".. |"], b"1\n", True),
    ("err_type_field", ["-c", ".a"], b"1\n", True),
    ("err_iter_null", ["-c", ".[]"], b"null\n", True),
    ("err_keys_string", ["-c", "keys"], b'"ab"\n', True),
    ("err_bad_indent", ["--indent", "9", "."], b"1\n", True),
]


def prepare(tmp):
    with open(os.path.join(tmp, "FILTER"), "wb") as fh:
        fh.write(b".a\n")
    with open(os.path.join(tmp, "RAW"), "wb") as fh:
        fh.write(b"hello")
    with open(os.path.join(tmp, "SLURP"), "wb") as fh:
        fh.write(b"1\n2\n")
    with open(os.path.join(tmp, "FILE1"), "wb") as fh:
        fh.write(b'{"a":1}\n')
    with open(os.path.join(tmp, "FILE2"), "wb") as fh:
        fh.write(b'{"a":2}\n')


def run(binary, args, stdin, tmp):
    real = [a.replace("{FILTER}", os.path.join(tmp, "FILTER"))
             .replace("{RAW}", os.path.join(tmp, "RAW"))
             .replace("{SLURP}", os.path.join(tmp, "SLURP"))
             .replace("{FILE1}", os.path.join(tmp, "FILE1"))
             .replace("{FILE2}", os.path.join(tmp, "FILE2"))
            for a in args]
    proc = subprocess.run([binary] + real, input=stdin,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    return proc.returncode, proc.stdout, proc.stderr


def main():
    if not os.path.isfile(OURS):
        print(f"missing C+ binary: {OURS}")
        return 2
    if not os.path.isfile(BLOOD):
        print(f"missing Blood binary: {BLOOD} (set CJQ_BLOOD)")
        return 2
    tmp = tempfile.mkdtemp(prefix="bjq-diff-")
    prepare(tmp)
    passed = 0
    failed = 0
    try:
        for name, args, stdin, err_case in CASES:
            rc_a, out_a, err_a = run(OURS, args, stdin, tmp)
            rc_b, out_b, err_b = run(BLOOD, args, stdin, tmp)
            ok = rc_a == rc_b and out_a == out_b
            if err_case:
                ok = ok and (len(err_a) > 0) == (len(err_b) > 0)
            if ok:
                passed += 1
            else:
                failed += 1
                print(f"FAIL {name}")
                if rc_a != rc_b:
                    print(f"  rc ours={rc_a} blood={rc_b}")
                if out_a != out_b:
                    print(f"  out ours={out_a!r} blood={out_b!r}")
                if err_case:
                    print(f"  stderr ours={err_a!r} blood={err_b!r}")
        print(f"bjq differential: {passed} matched, {failed} differed")
        return 0 if failed == 0 else 1
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
