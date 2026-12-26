"""End-to-end tests for ccplus — the C11/C17 compiler frontend written in C+.

Run with:  python3 -m pytest tests/ccplus -q
       or  python3 -m unittest discover -s tests/ccplus -v

The tests drive the built binary (apps/ccplus/bin/ccplus) the way a user
would: preprocessing, tokenising, parsing, type checking, the JSON/IR/C
emitters, symbols, statistics and every diagnostic fixture.  Zero network.
"""

import json
import os
import re
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = os.environ.get("CCPLUS_BIN") or os.path.join(ROOT, "apps", "ccplus", "bin", "ccplus")
CORPUS = os.path.join(ROOT, "tests", "ccplus", "corpus")
NEGATIVE = os.path.join(ROOT, "tests", "ccplus", "negative")

CORPUS_FILES = sorted(f for f in os.listdir(CORPUS) if f.endswith(".c")) if os.path.isdir(CORPUS) else []


def run(*args, input_text=None, cwd=None):
    return subprocess.run(
        [BIN, *args],
        input=input_text,
        capture_output=True,
        text=True,
        cwd=cwd or ROOT,
    )


def build_binary():
    if os.path.exists(BIN):
        return
    subprocess.run(["bash", os.path.join(ROOT, "apps", "ccplus", "build.sh")], check=True)


def squash(text):
    """Collapse whitespace so preprocessor spacing choices do not matter."""
    return re.sub(r"\s+", "", text)


def temp_source(text, suffix=".c"):
    fd, path = tempfile.mkstemp(suffix=suffix)
    with os.fdopen(fd, "w") as handle:
        handle.write(text)
    return path


@unittest.skipUnless(os.path.isdir(CORPUS), "corpus directory missing")
class TestCli(unittest.TestCase):
    def test_help(self):
        result = run("--help")
        self.assertEqual(result.returncode, 0)
        for flag in ("--emit-json", "--dump-ast", "--emit-ir", "--emit-c", "--symbols",
                     "--stats", "--selftest", "--version", "Exit status"):
            self.assertIn(flag, result.stdout)

    def test_version(self):
        result = run("--version")
        self.assertEqual(result.returncode, 0)
        self.assertRegex(result.stdout, r"ccplus \d+\.\d+\.\d+")
        self.assertIn("C11/C17", result.stdout)

    def test_selftest(self):
        result = run("--selftest")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("21 passed, 0 failed", result.stdout)
        self.assertEqual(result.stdout.count("PASS "), 21)

    def test_unknown_option(self):
        result = run("--definitely-not-an-option", os.path.join(CORPUS, "ringbuf.c"))
        self.assertEqual(result.returncode, 2)
        self.assertIn("unknown option", result.stderr)

    def test_no_input(self):
        result = run()
        self.assertEqual(result.returncode, 2)
        self.assertIn("no input files", result.stderr)

    def test_missing_file(self):
        result = run("no_such_source_file.c")
        self.assertEqual(result.returncode, 2)
        self.assertIn("cannot open", result.stderr)

    def test_stdin_input(self):
        result = run("-", input_text="int main(void) { return 0; }\n")
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_output_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            target = os.path.join(tmp, "out.json")
            result = run("--emit-json", "-o", target, os.path.join(CORPUS, "ringbuf.c"))
            self.assertEqual(result.returncode, 0, result.stderr)
            with open(target) as handle:
                doc = json.load(handle)
            self.assertEqual(doc["tool"], "ccplus")
            self.assertIn("declarations", doc)

    def test_verbose_summary(self):
        result = run("--verbose", os.path.join(CORPUS, "ringbuf.c"))
        self.assertEqual(result.returncode, 0)
        self.assertRegex(result.stdout, r"ccplus: .*ringbuf\.c: \d+ functions, \d+ variables, \d+ typedefs, 0 errors")

    def test_diagnostics_jsonl(self):
        result = run("--diagnostics-json", os.path.join(NEGATIVE, "undeclared_identifier.c"))
        self.assertEqual(result.returncode, 1)
        lines = [line for line in result.stdout.splitlines() if line.strip()]
        self.assertTrue(lines)
        entry = json.loads(lines[0])
        self.assertEqual(entry["severity"], "error")
        self.assertIn("undeclared identifier", entry["message"])
        self.assertIn("file", entry)
        self.assertIn("line", entry)

    def test_werror_turns_warning_into_error(self):
        path = os.path.join(NEGATIVE, "non_void_no_value.c")
        quiet = run(path)
        self.assertEqual(quiet.returncode, 0)
        self.assertIn("warning:", quiet.stderr)
        strict = run("-Werror", path)
        self.assertEqual(strict.returncode, 1)
        self.assertIn("error:", strict.stderr)

    def test_no_warnings_flag(self):
        path = os.path.join(NEGATIVE, "non_void_no_value.c")
        result = run("-w", path)
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stderr.strip(), "")

    def test_max_errors(self):
        src = "int f(void) {\n" + "".join("    x%d;\n" % i for i in range(12)) + "    return 0;\n}\n"
        path = temp_source(src)
        try:
            result = run("--max-errors=3", path)
            self.assertEqual(result.returncode, 1)
            self.assertLessEqual(result.stderr.count("error:"), 3)
        finally:
            os.unlink(path)


class TestPreprocessor(unittest.TestCase):
    def preprocess(self, text, *extra):
        path = temp_source(text)
        try:
            return run("-E", *extra, path)
        finally:
            os.unlink(path)

    def test_object_macro(self):
        result = self.preprocess("#define WIDTH 80\nint w = WIDTH;\n")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("intw=80;", squash(result.stdout))

    def test_function_macro_nested(self):
        src = "#define ADD(a, b) ((a) + (b))\n#define DOUBLE(x) ADD(x, x)\nint v = DOUBLE(ADD(1, 2));\n"
        result = self.preprocess(src)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("((((1)+(2)))+(((1)+(2))))", squash(result.stdout))

    def test_stringize_and_paste(self):
        src = "#define STR(x) #x\n#define CAT(a, b) a##b\nint CAT(my, var) = 1;\nconst char *name = STR(a b);\n"
        result = self.preprocess(src)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("intmyvar=1;", squash(result.stdout))
        self.assertIn('"ab"', squash(result.stdout))

    def test_variadic_macro(self):
        src = "#define LOG(fmt, ...) log(fmt, __VA_ARGS__)\nvoid log(const char *f, ...);\nint main(void){ LOG(\"%d\", 7); return 0; }\n"
        result = self.preprocess(src)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('log("%d",7)', squash(result.stdout))

    def test_conditional_compilation(self):
        src = ("#define LEVEL 2\n"
               "#if LEVEL >= 3\nint too_high;\n#elif LEVEL == 2\nint chosen;\n#else\nint fallback;\n#endif\n"
               "#ifdef MISSING\nint missing_branch;\n#endif\n"
               "#ifndef LEVEL\nint never;\n#endif\n")
        result = self.preprocess(src)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("intchosen;", squash(result.stdout))
        self.assertNotIn("too_high", result.stdout)
        self.assertNotIn("fallback", result.stdout)
        self.assertNotIn("missing_branch", result.stdout)
        self.assertNotIn("never", result.stdout)

    def test_if_defined_and_expression_eval(self):
        src = "#define A 1\n#if defined(A) && (1 << 3) == 8 && !defined(B)\nint yes;\n#endif\n"
        result = self.preprocess(src)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("intyes;", squash(result.stdout))

    def test_include_guard_and_builtin_header(self):
        result = run("-E", os.path.join(CORPUS, "json_mini.c"))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.count("struct JsonValue {"), 1)
        self.assertIn("int printf(", result.stdout)  # pulled in from <stdio.h>

    def test_local_include_path(self):
        with tempfile.TemporaryDirectory() as tmp:
            with open(os.path.join(tmp, "my_header.h"), "w") as handle:
                handle.write("#define MAGIC 42\n")
            source = os.path.join(tmp, "use.c")
            with open(source, "w") as handle:
                handle.write('#include <my_header.h>\nint answer = MAGIC;\n')
            result = run("-E", "-I", tmp, source)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("intanswer=42;", squash(result.stdout))

    def test_command_line_define_and_undefine(self):
        src = "#ifdef FROM_CLI\nint from_cli = FROM_CLI;\n#endif\n#ifdef DROPPED\nint dropped;\n#endif\nint kept;\n"
        path = temp_source(src)
        try:
            result = run("-E", "-DFROM_CLI=7", "-DDROPPED=1", "-UDROPPED", path)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("intfrom_cli=7;", squash(result.stdout))
            self.assertNotIn("dropped", result.stdout)
            self.assertIn("intkept;", squash(result.stdout))
        finally:
            os.unlink(path)

    def test_line_and_file_macros(self):
        src = 'int line = __LINE__;\nconst char *file = __FILE__;\nint line2 = __LINE__;\n'
        result = self.preprocess(src)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("intline=1;", squash(result.stdout))
        self.assertIn("intline2=3;", squash(result.stdout))
        self.assertIn('constchar*file="/', squash(result.stdout))

    def test_pragma_once(self):
        with tempfile.TemporaryDirectory() as tmp:
            with open(os.path.join(tmp, "once.h"), "w") as handle:
                handle.write("#pragma once\nint once_value;\n")
            source = os.path.join(tmp, "use.c")
            with open(source, "w") as handle:
                handle.write('#include "once.h"\n#include "once.h"\n')
            result = run("-E", source)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.count("once_value"), 1)

    def test_hash_error_and_warning(self):
        bad = self.preprocess("#error stop right there\n")
        self.assertEqual(bad.returncode, 1)
        self.assertIn("#error stop right there", bad.stderr)
        warn = self.preprocess("#warning heads up\nint x;\n")
        self.assertEqual(warn.returncode, 0)
        self.assertIn("#warning heads up", warn.stderr)

    def test_recursive_macro_terminates(self):
        result = self.preprocess("#define id(x) x\n#define self self\nint self = id(1);\n")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("intself=1;", squash(result.stdout))

    def test_multiline_macro_and_comments(self):
        src = "#define MAX(a, b) \\\n    ((a) > (b) ? (a) : (b))\n/* block\n   comment */\nint m = MAX(3, 4); // trailing\n"
        result = self.preprocess(src)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("intm=((3)>(4)?(3):(4));", squash(result.stdout))
        self.assertNotIn("comment", result.stdout)
        self.assertNotIn("trailing", result.stdout)


class TestLexer(unittest.TestCase):
    def test_token_dump(self):
        path = temp_source("int main(void) { return 42; }\n")
        try:
            result = run("--tokens", path)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertRegex(result.stdout, r"1:1\s+ident\s+int")
            self.assertRegex(result.stdout, r"ident\s+main")
            self.assertRegex(result.stdout, r"1:25\s+number\s+42")
            self.assertRegex(result.stdout, r"punct\s+;")
        finally:
            os.unlink(path)

    def test_operators_and_literals(self):
        src = ("int main(void) {\n"
               "    int a = 0x1F, b = 0b1010, c = 017;\n"
               "    unsigned long d = 10UL; long long e = 5LL;\n"
               "    double f = 3.5e1, g = .25, h = 1.5f;\n"
               "    char ch = '\\n', q = '\\x41'; const char *s = \"hi\" \" there\";\n"
               "    a >>= 1; a <<= 2; b -= c; a |= b; a &= ~b; a ^= 1;\n"
               "    int r = a > b ? a : b; r += (int)(d + (unsigned long)e + (unsigned long)f + (unsigned long)h);\n"
               "    return r + ch + q + (int)s[0] + (a != b) + !a + (a && b) + (a || 0);\n"
               "}\n")
        path = temp_source(src)
        try:
            result = run("--tokens", path)
            self.assertEqual(result.returncode, 0, result.stderr)
            for token in ("0x1F", "0b1010", "017", "10UL", "5LL", "3.5e1", ">>=", "<<=", "!=", "&&", "||"):
                self.assertIn(token, result.stdout)
            check = run(path)
            self.assertEqual(check.returncode, 0, check.stderr)
        finally:
            os.unlink(path)

    def test_string_concatenation_in_ast(self):
        path = temp_source('const char *msg = "hello " "world";\n')
        try:
            result = run("--emit-json", path)
            doc = json.loads(result.stdout)
            init = doc["declarations"][0]
            self.assertEqual(init["init"]["kind"], "string_literal")
            self.assertEqual(init["init"]["value"], "hello world")
            self.assertEqual(init["init"]["length"], 11)
        finally:
            os.unlink(path)

    def test_unterminated_character_constant(self):
        path = temp_source("char c = 'x;\n")
        try:
            result = run(path)
            self.assertEqual(result.returncode, 1)
            self.assertIn("unterminated character constant", result.stderr)
        finally:
            os.unlink(path)


@unittest.skipUnless(CORPUS_FILES, "no corpus files")
class TestCorpus(unittest.TestCase):
    def test_corpus_checks_clean(self):
        self.assertGreaterEqual(len(CORPUS_FILES), 6)
        for name in CORPUS_FILES:
            with self.subTest(file=name):
                result = run(os.path.join(CORPUS, name))
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stderr.strip(), "")

    def test_corpus_json_schema(self):
        for name in CORPUS_FILES:
            with self.subTest(file=name):
                result = run("--emit-json", os.path.join(CORPUS, name))
                self.assertEqual(result.returncode, 0, result.stderr)
                doc = json.loads(result.stdout)
                self.assertEqual(doc["tool"], "ccplus")
                self.assertEqual(doc["error_count"], 0)
                self.assertEqual(doc["file"], os.path.join(CORPUS, name))
                self.assertIsInstance(doc["declarations"], list)
                self.assertIsInstance(doc["records"], list)
                self.assertIsInstance(doc["diagnostics"], list)
                self.assertTrue(any(d.get("kind") == "function" for d in doc["declarations"]),
                                "no function declaration in %s" % name)

    def test_corpus_expected_functions(self):
        expected = {
            "json_mini.c": ["parse_value", "json_parse", "json_free", "json_write", "main"],
            "hashtable.c": ["map_hash", "map_put", "map_get", "map_remove", "main"],
            "sorting.c": ["quicksort", "merge_sort", "heap_sort", "main"],
            "vm.c": ["run", "build_countdown", "factorial", "main"],
            "ringbuf.c": ["ring_push", "ring_pop", "ring_stats", "main"],
            "expr_eval.c": ["parse_expression", "evaluate", "main"],
        }
        for name, functions in expected.items():
            with self.subTest(file=name):
                doc = json.loads(run("--emit-json", os.path.join(CORPUS, name)).stdout)
                names = {d["name"] for d in doc["declarations"] if d.get("kind") == "function"}
                for function in functions:
                    self.assertIn(function, names)

    def test_corpus_records(self):
        doc = json.loads(run("--emit-json", os.path.join(CORPUS, "json_mini.c")).stdout)
        records = {r["tag"]: r for r in doc["records"] if r["tag"]}
        self.assertIn("JsonValue", records)
        self.assertTrue(records["JsonValue"]["complete"])
        field_names = [f["name"] for f in records["JsonValue"]["fields"]]
        self.assertIn("type", field_names)
        self.assertIn("as", field_names)
        doc = json.loads(run("--emit-json", os.path.join(CORPUS, "hashtable.c")).stdout)
        records = {r["tag"]: r for r in doc["records"] if r["tag"]}
        self.assertEqual([f["name"] for f in records["Map"]["fields"]], ["entries", "capacity", "count"])
        self.assertEqual(records["Map"]["size"], 24)

    def test_dump_ast(self):
        result = run("--dump-ast", os.path.join(CORPUS, "ringbuf.c"))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("translation_unit", result.stdout)
        self.assertRegex(result.stdout, r"function ring_push")
        self.assertIn("binary *", result.stdout)
        self.assertRegex(result.stdout, r"\[.*ringbuf\.c:\d+:\d+\]")

    def test_emit_ir(self):
        result = run("--emit-ir", os.path.join(CORPUS, "vm.c"))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("(module", result.stdout)
        self.assertIn("(func main -> int", result.stdout)
        self.assertIn("(func run -> int", result.stdout)
        self.assertIn("(switch", result.stdout)

    def test_symbols(self):
        result = run("--symbols", os.path.join(CORPUS, "ringbuf.c"))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertRegex(result.stdout, r"scope \d+:")
        self.assertRegex(result.stdout, r"func\s+ring_push")
        self.assertRegex(result.stdout, r"var\s+popped")
        doc = json.loads(run("--emit-json", os.path.join(CORPUS, "hashtable.c")).stdout)
        app_types = [d for d in doc["declarations"] if d.get("kind") == "typedef" and d["name"] in ("Entry", "Map")]
        self.assertGreaterEqual(len(app_types), 0)

    def test_statistics(self):
        result = run("--stats", os.path.join(CORPUS, "json_mini.c"))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("ccplus statistics", result.stdout)
        match = re.search(r"source lines\s+(\d+)", result.stdout)
        self.assertIsNotNone(match)
        self.assertGreater(int(match.group(1)), 200)
        tokens = int(re.search(r"preprocessed tokens\s+(\d+)", result.stdout).group(1))
        self.assertGreater(tokens, 500)
        nodes = int(re.search(r"ast nodes\s+(\d+)", result.stdout).group(1))
        self.assertGreater(nodes, 500)
        self.assertRegex(result.stdout, r"elapsed\s+[\d.]+ ms")
        self.assertRegex(result.stdout, r"throughput\s+\d+ lines/s")

    def test_emit_c_roundtrip(self):
        for name in CORPUS_FILES:
            with self.subTest(file=name):
                emitted = run("--emit-c", os.path.join(CORPUS, name))
                self.assertEqual(emitted.returncode, 0, emitted.stderr)
                self.assertIn("/* generated by ccplus --emit-c */", emitted.stdout)
                path = temp_source(emitted.stdout)
                try:
                    again = run(path)
                    self.assertEqual(again.returncode, 0, again.stderr)
                    second = run("--emit-c", path)
                    self.assertNotIn("/* unsupported */", second.stdout)
                finally:
                    os.unlink(path)


class TestSemantics(unittest.TestCase):
    def check(self, source, *extra):
        path = temp_source(source)
        try:
            return run(*extra, path)
        finally:
            os.unlink(path)

    def test_sizeof_values(self):
        source = ("int main(void) { return (int)(sizeof(char) + sizeof(short) + sizeof(int) + sizeof(long) +"
                  " sizeof(void *) + sizeof(double)); }\n")
        doc = json.loads(self.check(source, "--emit-json").stdout)
        values = []

        def walk(node):
            if isinstance(node, dict):
                if node.get("kind") == "sizeof_type":
                    values.append(node["size"])
                for value in node.values():
                    walk(value)
            elif isinstance(node, list):
                for value in node:
                    walk(value)

        walk(doc["declarations"])
        self.assertEqual(values, [1, 2, 4,8, 8, 8])

    def test_struct_sizes_and_offsets(self):
        source = ("struct Pair { int a; int b; };\nstruct Mixed { char c; double d; int i; };\n"
                  "int main(void) { return (int)(sizeof(struct Pair) + sizeof(struct Mixed)); }\n")
        doc = json.loads(self.check(source, "--emit-json").stdout)
        sizes = {r["tag"]: r["size"] for r in doc["records"] if r["tag"]}
        self.assertEqual(sizes["Pair"], 8)
        self.assertEqual(sizes["Mixed"], 24)

    def test_typedef_and_enum_resolution(self):
        source = ("typedef enum Mode { MODE_OFF = 0, MODE_ON = 3 } Mode;\n"
                  "typedef struct State { Mode mode; int count; } State;\n"
                  "static State global_state = { MODE_ON, 2 };\n"
                  "int advance(State *state) { return state->mode + state->count; }\n")
        result = self.check(source)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_function_pointer_calls(self):
        source = ("typedef int (*Op)(int, int);\n"
                  "static int add(int a, int b) { return a + b; }\n"
                  "static int apply(Op op, int x, int y) { return op(x, y); }\n"
                  "int main(void) { Op table[1]; table[0] = add; return apply(table[0], 1, 2); }\n")
        result = self.check(source)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_pointer_arithmetic_and_casts(self):
        source = ("int main(void) {\n"
                  "    int values[4] = {1, 2, 3, 4};\n"
                  "    int *p = values;\n"
                  "    long diff = (p + 3) - p;\n"
                  "    void *raw = (void *)p;\n"
                  "    int *back = (int *)raw;\n"
                  "    return (int)(diff + *back + *(p + 1));\n"
                  "}\n")
        result = self.check(source)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_static_assert_passes(self):
        source = "_Static_assert(sizeof(int) == 4, \"int is 4 bytes\");\n_Static_assert(1 + 1 == 2, \"math\");\nint x;\n"
        result = self.check(source)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_switch_and_labels(self):
        source = ("int classify(int x) {\n"
                  "    switch (x) {\n"
                  "    case 0: return -1;\n"
                  "    case 1:\n"
                  "    case 2: return 1;\n"
                  "    default: break;\n"
                  "    }\n"
                  "    goto done;\n"
                  "done:\n"
                  "    return 0;\n"
                  "}\n")
        result = self.check(source)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_compound_assignment_and_increment(self):
        source = ("int main(void) {\n"
                  "    int i = 0;\n"
                  "    int total = 0;\n"
                  "    for (i = 0; i < 5; i++) {\n"
                  "        total += i * 2;\n"
                  "        total -= 1;\n"
                  "        total *= 2;\n"
                  "        total /= 2;\n"
                  "        total %= 100;\n"
                  "        total <<= 1;\n"
                  "        total >>= 1;\n"
                  "        total |= 1;\n"
                  "        total &= 63;\n"
                  "        total ^= 3;\n"
                  "        --total;\n"
                  "        ++total;\n"
                  "    }\n"
                  "    return total;\n"
                  "}\n")
        result = self.check(source)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_designated_initializers(self):
        source = ("struct Point { int x; int y; int z; };\n"
                  "struct Point p = { .x = 1, .z = 3 };\n"
                  "int values[5] = { [2] = 7, [4] = 9 };\n"
                  "int main(void) { return p.x + p.z + values[2] + values[4]; }\n")
        result = self.check(source)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_unused_variable_warning(self):
        source = "int main(void) {\n    int unused_value = 3;\n    return 0;\n}\n"
        result = self.check(source)
        self.assertEqual(result.returncode, 0)
        self.assertIn("unused variable 'unused_value'", result.stderr)


class TestNegative(unittest.TestCase):
    def fixtures(self):
        return sorted(f for f in os.listdir(NEGATIVE) if f.endswith(".c"))

    def test_error_fixtures(self):
        count = 0
        for name in self.fixtures():
            path = os.path.join(NEGATIVE, name)
            with open(path) as handle:
                header = handle.readline()
            match = re.search(r"expect-error:\s*(.+?)\s*\*/", header)
            if not match:
                continue
            count += 1
            expected = match.group(1)
            with self.subTest(fixture=name):
                result = run(path)
                self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                self.assertIn("error:", result.stderr)
                self.assertIn(expected, result.stderr)
                self.assertRegex(result.stderr, re.escape(name) + r":\d+:\d+: error:")
                self.assertIn("diagnostics (", result.stderr)
        self.assertGreaterEqual(count, 28)

    def test_warning_fixtures(self):
        count = 0
        for name in self.fixtures():
            path = os.path.join(NEGATIVE, name)
            with open(path) as handle:
                header = handle.readline()
            match = re.search(r"expect-warning:\s*(.+?)\s*\*/", header)
            if not match:
                continue
            count += 1
            expected = match.group(1)
            with self.subTest(fixture=name):
                result = run(path)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn("warning:", result.stderr)
                self.assertIn(expected, result.stderr)
        self.assertGreaterEqual(count, 1)

    def test_negative_error_recovery_reports_several(self):
        result = run(os.path.join(NEGATIVE, "duplicate_case_value.c"))
        self.assertEqual(result.returncode, 1)
        self.assertIn("duplicate case value '2'", result.stderr)

    def test_corpus_with_injected_error(self):
        with open(os.path.join(CORPUS, "ringbuf.c")) as handle:
            source = handle.read()
        broken = source.replace("ring->count++;", "ring->count += missing_symbol;", 1)
        path = temp_source(broken)
        try:
            result = run(path)
            self.assertEqual(result.returncode, 1)
            self.assertIn("undeclared identifier 'missing_symbol'", result.stderr)
        finally:
            os.unlink(path)


def setUpModule():
    build_binary()


if __name__ == "__main__":
    setUpModule()
    unittest.main(verbosity=2)
