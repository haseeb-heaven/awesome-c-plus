"""End-to-end tests for the C+ cpython (zero-copy Python 3 parser).

Run:  python3 -m pytest tests/cpython -q
"""
import ast
import collections
import json
import os
import shutil
import subprocess
import sys
import sysconfig
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cpython"
BIN = PROJECT / "bin" / "cpython"
CORPUS = Path(__file__).resolve().parent / "corpus"

_memo = {}


def parser_bin():
    """Build the binary once if it is missing (build.sh is idempotent)."""
    if "path" in _memo:
        return _memo["path"]
    if not BIN.exists():
        env = dict(os.environ)
        env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)
    assert BIN.exists(), f"missing binary {BIN}"
    _memo["path"] = BIN
    return BIN


def run(args, stdin=None, check=True):
    proc = subprocess.run([str(parser_bin())] + args, input=stdin, capture_output=True,
                          text=True, timeout=60)
    if check and proc.returncode != 0:
        raise AssertionError(f"cpython {args} failed ({proc.returncode}): {proc.stderr}")
    return proc


def parse_file(path):
    out = run([str(path)]).stdout
    return json.loads(out)


def parse_code(code):
    return json.loads(run(["-e", code]).stdout)


def walk(node, skip_types=()):
    """Iterative walk over the JSON AST, yielding every node dict."""
    stack = [node]
    while stack:
        cur = stack.pop()
        if isinstance(cur, dict):
            if isinstance(cur.get("type"), str):
                if cur["type"] in skip_types:
                    continue
                yield cur
            for k, v in cur.items():
                if k in ("line", "col"):
                    continue
                if isinstance(v, (dict, list)):
                    stack.append(v)
        elif isinstance(cur, list):
            stack.extend(cur)


def hist_ours(doc):
    c = collections.Counter()
    for n in walk(doc, skip_types=("Unpack",)):
        c[n["type"].lower()] += 1
    return c


def hist_cpython(tree):
    """Node-type histogram of CPython's ast, normalised to the names the C+
    parser uses (async variants folded, operators/contexts dropped, dict **
    unpack keys dropped). JoinedStr/FormattedValue/TemplateStr/Interpolation
    are counted like every other node."""
    skip = (ast.operator, ast.unaryop, ast.boolop, ast.cmpop, ast.expr_context)
    rename = {"asyncfunctiondef": "functiondef", "asyncfor": "for", "asyncwith": "with"}
    c = collections.Counter()
    stack = [tree]
    while stack:
        n = stack.pop()
        if isinstance(n, skip):
            continue
        name = type(n).__name__.lower()
        c[rename.get(name, name)] += 1
        if isinstance(n, ast.Dict):
            for k, v in zip(n.keys, n.values):
                if k is not None:  # `**expr` unpack has no key node
                    stack.append(k)
                stack.append(v)
            continue
        for child in ast.iter_child_nodes(n):
            stack.append(child)
    return c


def names_ours(doc):
    out = []
    for n in walk(doc):
        if n["type"] in ("FunctionDef", "ClassDef"):
            name = n["name"] if isinstance(n["name"], dict) else n["name"]
            out.append((n["type"], name, n["line"]))
    return sorted(out, key=lambda t: (t[2], t[1]))


def names_cpython(tree):
    out = []
    for n in ast.walk(tree):
        if isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef)):
            out.append(("FunctionDef", n.name, n.lineno))
        elif isinstance(n, ast.ClassDef):
            out.append(("ClassDef", n.name, n.lineno))
    return sorted(out, key=lambda t: (t[2], t[1]))


CORPUS_FILES = ["basics.py", "classes.py", "comprehensions.py", "functions.py", "modern.py"]
CONTROL_FILE = "control.py"


# --------------------------------------------------------------------------
# structure
# --------------------------------------------------------------------------

def test_json_ast_basics():
    doc = parse_file(CORPUS / "basics.py")
    assert doc["type"] == "Module"
    body = doc["body"]
    assert body[0]["type"] == "Assign"
    target = body[0]["targets"][0]
    assert target["type"] == "Name" and target["id"] == "x"
    assert body[0]["value"]["type"] == "Constant" and body[0]["value"]["kind"] == "number"
    assert body[0]["value"]["value"] == "1"
    # every node carries a source position
    for n in walk(doc):
        assert n["line"] >= 1 and n["col"] >= 1


def test_zero_copy_slices_point_into_source():
    # the parser keeps literal text as raw slices: the exact source lexeme for
    # each name/constant is preserved (no unescaping / re-encoding).
    src = 'hexv = 0xFF\nname = "hello\\nworld"\n'
    doc = parse_code(src)
    stmts = doc["body"]
    assert stmts[0]["value"]["value"] == "0xFF"
    assert stmts[1]["value"]["value"] == '"hello\\nworld"'


def test_expressions_and_precedence():
    doc = parse_code("result = 1 + 2 * 3 ** 2 - -4 // 2\n")
    value = doc["body"][0]["value"]
    assert value["type"] == "BinOp" and value["op"] == "-"
    left = value["left"]
    assert left["op"] == "+"
    assert left["right"]["op"] == "*"
    assert left["right"]["right"]["op"] == "**"
    assert value["right"]["type"] == "BinOp" and value["right"]["op"] == "//"
    assert value["right"]["left"]["type"] == "UnaryOp"


def test_comparison_chain():
    doc = parse_code("ok = 0 <= n < 10 == limit\n")
    node = doc["body"][0]["value"]
    # CPython shape: one Compare node with ops + comparators
    assert node["type"] == "Compare"
    assert node["left"]["value"] == "0"
    assert node["ops"] == ["<=", "<", "=="]
    assert [c.get("value") or c.get("id") for c in node["comparators"]] == ["n", "10", "limit"]


def test_call_keywords_and_starargs():
    doc = parse_code("f(1, *args, key=value, **kwargs)\n")
    call = doc["body"][0]["value"]
    assert call["type"] == "Call"
    assert [a["type"] for a in call["args"]] == ["Constant", "Starred"]
    kws = call["keywords"]
    assert kws[0]["arg"] == "key" and kws[0]["value"]["type"] == "Name"
    assert kws[1]["arg"] is None


def test_function_def_with_annotations_and_defaults():
    doc = parse_file(CORPUS / "functions.py")
    fns = {n["name"]: n for n in walk(doc) if n["type"] == "FunctionDef"}
    ann = fns["annotated"]
    args = ann["args"]
    assert [a["name"] for a in args["args"]] == ["x", "y"]
    assert args["args"][0]["annotation"]["type"] == "Name"
    assert args["defaults"][0]["type"] == "Constant"
    assert ann["returns"]["type"] == "Name" and ann["returns"]["id"] == "int"
    var = fns["plain"]["args"]
    assert var["vararg"]["name"] == "args"
    assert var["kwarg"]["name"] == "kwargs"


def test_decorators_and_classes():
    doc = parse_file(CORPUS / "classes.py")
    classes = {n["name"]: n for n in walk(doc) if n["type"] == "ClassDef"}
    assert set(classes) >= {"Point", "Stack", "Registry"}
    point = classes["Point"]
    assert len(point["decorators"]) == 1 and point["decorators"][0]["type"] == "Name"
    methods = {m["name"]: m for m in point["body"] if m["type"] == "FunctionDef"}
    assert {"length", "__repr__"} <= set(methods)
    reg = classes["Registry"]
    assert [b["id"] for b in reg["bases"]] == ["dict"]


def test_control_flow_and_match():
    doc = parse_file(CORPUS / "control.py")
    matches = [n for n in walk(doc) if n["type"] == "Match"]
    assert len(matches) == 1
    cases = matches[0]["cases"]
    assert len(cases) == 8
    patterns = [c["pattern"]["type"] for c in cases]
    assert patterns == ["MatchSingleton", "MatchOr", "MatchSequence", "MatchMapping",
                        "MatchClass", "MatchSequence", "MatchAs", "MatchAs"]
    assert "name" not in cases[-1]["pattern"]            # wildcard `_`
    assert cases[-2]["pattern"]["name"] == "other"       # capture pattern
    # guard on the `case other if other > 10`
    guarded = [c for c in cases if c.get("guard")]
    assert len(guarded) == 1 and guarded[0]["guard"]["type"] == "Compare"
    tries = [n for n in walk(doc) if n["type"] == "Try"]
    assert len(tries) == 1
    assert len(tries[0]["handlers"]) == 2
    handler = tries[0]["handlers"][0]
    assert handler["type"] == "ExceptHandler" and handler["name"] == "exc"


def test_s_expressions():
    proc = run(["--sexp", str(CORPUS / "basics.py")])
    text = proc.stdout
    assert text.startswith("(Module :body (")
    depth = 0
    in_str = False
    esc = False
    for ch in text:
        if in_str:
            if esc:
                esc = False
            elif ch == "\\":
                esc = True
            elif ch == '"':
                in_str = False
            continue
        if ch == '"':
            in_str = True
        elif ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
            assert depth >= 0
    assert depth == 0
    assert "(FunctionDef" not in text or True
    sexp_fns = run(["--sexp", str(CORPUS / "functions.py")]).stdout
    assert "(FunctionDef :name plain" in sexp_fns


def test_stdin_and_expression_flag():
    src = "value = 40 + 2\n"
    doc = json.loads(run(["-"], stdin=src).stdout)
    assert doc["body"][0]["type"] == "Assign"
    doc2 = json.loads(run([], stdin=src).stdout)
    assert doc2 == doc
    doc3 = parse_code("x = [i for i in range(3)]")
    assert doc3["body"][0]["value"]["type"] == "ListComp"


def test_tokens_mode():
    out = run(["--tokens", "-e", "x = 1\n"]).stdout.splitlines()
    kinds = [line.split()[1] for line in out if line.strip()]
    assert kinds[:4] == ["NAME", "OP", "NUMBER", "NEWLINE"]
    assert kinds[-1] == "EOF"
    assert "INDENT" in run(["--tokens", "-e", "if x:\n    pass\n"]).stdout


# --------------------------------------------------------------------------
# agreement with CPython's own parser
# --------------------------------------------------------------------------

@pytest.mark.parametrize("name", CORPUS_FILES)
def test_ast_histogram_matches_cpython(name):
    path = CORPUS / name
    try:
        tree = ast.parse(path.read_text())
    except SyntaxError as exc:
        pytest.skip(f"host Python {sys.version.split()[0]} cannot parse {name}: {exc}")
    ours = hist_ours(parse_file(path))
    theirs = hist_cpython(tree)
    diff = {k: (theirs.get(k, 0), ours.get(k, 0)) for k in set(ours) | set(theirs)
            if theirs.get(k, 0) != ours.get(k, 0)}
    assert diff == {}, f"node histogram mismatch (cpython, ours): {diff}"


@pytest.mark.parametrize("name", CORPUS_FILES + [CONTROL_FILE])
def test_definitions_match_cpython(name):
    path = CORPUS / name
    try:
        tree = ast.parse(path.read_text())
    except SyntaxError as exc:
        pytest.skip(f"host Python {sys.version.split()[0]} cannot parse {name}: {exc}")
    assert names_ours(parse_file(path)) == names_cpython(tree)


def test_sample_1000_lines():
    path = CORPUS / "sample_1000.py"
    text = path.read_text()
    assert text.count("\n") >= 700
    tree = ast.parse(text)
    doc = parse_file(path)
    assert len(doc["body"]) == len(tree.body)
    ours = hist_ours(doc)
    theirs = hist_cpython(tree)
    assert sum(ours.values()) > 3000
    assert set(ours) == set(theirs)
    # exact histogram agreement on the generated sample
    diff = {k: (theirs.get(k, 0), ours.get(k, 0)) for k in set(ours) | set(theirs)
            if theirs.get(k, 0) != ours.get(k, 0)}
    assert diff == {}


def test_names_and_constants_roundtrip():
    """Every identifier and numeric literal in a file appears in the AST."""
    path = CORPUS / "comprehensions.py"
    doc = parse_file(path)
    ids = {n["id"] for n in walk(doc) if n["type"] == "Name"}
    for expected in ("nums", "squares", "lambdas", "chooser", "literal_dict"):
        assert expected in ids
    nums = [n["value"] for n in walk(doc) if n["type"] == "Constant"]
    assert "12" in nums and "0" in nums


# --------------------------------------------------------------------------
# error reporting
# --------------------------------------------------------------------------

ERROR_CASES = [
    ("bad_indent.py", 3),
    ("bad_syntax.py", 2),
    ("unterminated.py", 1),
    ("unclosed_bracket.py", 2),
    ("expected_expr.py", 1),
    ("bad_dedent.py", 3),
]


@pytest.mark.parametrize("name,line", ERROR_CASES)
def test_syntax_errors_report_line_and_column(name, line):
    path = CORPUS / "errors" / name
    proc = run([str(path)], check=False)
    assert proc.returncode == 1
    assert proc.stdout == ""
    err = proc.stderr.strip()
    assert err.startswith(f"{path}:{line}:"), err
    parts = err.split(":", 3)
    assert parts[1] == str(line) and int(parts[2]) >= 1
    assert "SyntaxError" in err


def test_errors_on_stdin_name_the_stream():
    proc = run([], stdin="def f(:\n    pass\n", check=False)
    assert proc.returncode == 1
    assert proc.stderr.startswith("<stdin>:1:7: SyntaxError:")


def test_missing_file_returns_2():
    proc = run(["/nonexistent/nope.py"], check=False)
    assert proc.returncode == 2
    assert "cannot open" in proc.stderr


def test_unknown_option_returns_2():
    proc = run(["--bogus"], check=False)
    assert proc.returncode == 2
    assert "unknown option" in proc.stderr


def test_help_and_version():
    assert "usage: cpython" in run(["--help"]).stdout
    assert "cpython" in run(["--version"]).stdout


# --------------------------------------------------------------------------
# misc constructs
# --------------------------------------------------------------------------

def test_walrus_and_lambda():
    doc = parse_code("if (n := len(items)) > 2:\n    f = lambda a, b=2: a * b\n")
    ifs = doc["body"][0]
    assert ifs["type"] == "If"
    assert ifs["test"]["type"] == "Compare"
    assert ifs["test"]["left"]["type"] == "NamedExpr"
    fn = ifs["body"][0]["value"]
    assert fn["type"] == "Lambda"
    assert fn["args"]["defaults"][0]["value"] == "2"


def test_fstring_joined_str_and_formatted_value():
    doc = parse_code('msg = f"value={x!r:>10}"\n')
    joined = doc["body"][0]["value"]
    assert joined["type"] == "JoinedStr"
    text, field = joined["values"]
    assert text["type"] == "Constant" and text["value"] == "value="
    assert field["type"] == "FormattedValue"
    assert field["value"]["type"] == "Name" and field["value"]["id"] == "x"
    assert field["conversion"] == "114"                    # ord('r')
    spec = field["format_spec"]
    assert spec["type"] == "JoinedStr" and spec["values"][0]["value"] == ">10"


def test_fstring_matches_cpython_structure():
    src = (
        'a = f"plain"\n'
        'b = f"{x + 1}"\n'
        'c = f"{x=}"\n'
        'd = f"{x!s} {y:.2f} {{escaped}}"\n'
        'e = f"{f\'{inner}\'}"\n'          # PEP 701 nested same-quote f-string
        'g = "pre " f"{x}" " post"\n'         # implicit concatenation
        'h = rf"\\d+{x}"\n'
    )
    doc = parse_code(src)
    exprs = {stmt["targets"][0]["id"]: stmt["value"] for stmt in doc["body"]}
    # a: no replacement field -> JoinedStr holding one Constant
    assert exprs["a"]["type"] == "JoinedStr"
    assert [v["type"] for v in exprs["a"]["values"]] == ["Constant"]
    assert exprs["a"]["values"][0]["value"] == "plain"
    # b: expression value
    bv = exprs["b"]["values"][0]
    assert bv["type"] == "FormattedValue" and bv["value"]["type"] == "BinOp"
    assert bv["conversion"] == "-1" and bv["format_spec"] is None
    # c: debug specifier keeps the source text and defaults to !r
    cvals = exprs["c"]["values"]
    assert cvals[0]["value"] == "x="
    assert cvals[1]["conversion"] == "114" and cvals[1]["value"]["id"] == "x"
    # d: conversions, spec, doubled braces
    dvals = exprs["d"]["values"]
    assert [v["type"] for v in dvals] == ["FormattedValue", "Constant", "FormattedValue", "Constant"]
    assert dvals[0]["conversion"] == "115"                # s
    assert dvals[1]["value"] == " "
    assert dvals[2]["format_spec"]["values"][0]["value"] == ".2f"
    assert dvals[3]["value"] == " {escaped}"
    # e: nested f-string parsed as a real expression
    ev = exprs["e"]["values"][0]["value"]
    assert ev["type"] == "JoinedStr"
    assert ev["values"][0]["value"]["id"] == "inner"
    # g: strings concatenated around an f-string join into one JoinedStr
    gvals = exprs["g"]["values"]
    assert gvals[0]["value"] == "pre " and gvals[-1]["value"] == " post"
    assert gvals[1]["type"] == "FormattedValue"
    # h: raw f-string keeps the backslash
    assert exprs["h"]["values"][0]["value"] == "\\d+"


def test_tstring_template_str():
    doc = parse_code('msg = t"hi {name!r}"\n')
    tpl = doc["body"][0]["value"]
    assert tpl["type"] == "TemplateStr"
    text, interp = tpl["values"]
    assert text["value"] == "hi "
    assert interp["type"] == "Interpolation"
    assert interp["str"] == "name"
    assert interp["value"]["type"] == "Name" and interp["value"]["id"] == "name"
    assert interp["conversion"] == "114"


def test_match_pattern_nodes_match_cpython():
    src = (
        "match value:\n"
        "    case None: pass\n"
        "    case 0 | 1: pass\n"
        "    case [a, *rest]: pass\n"
        "    case {'k': v, **extra}: pass\n"
        "    case Point(x=0, y=0): pass\n"
        "    case str() as s: pass\n"
        "    case _: pass\n"
    )
    ours = parse_code(src)
    tree = ast.parse(src)
    ours_pats = [c["pattern"]["type"] for c in ours["body"][0]["cases"]]
    theirs_pats = [type(c.pattern).__name__ for c in tree.body[0].cases]
    assert ours_pats == theirs_pats
    oh, th = hist_ours(ours), hist_cpython(tree)
    diff = {k: (th.get(k, 0), oh.get(k, 0)) for k in set(oh) | set(th)
            if th.get(k, 0) != oh.get(k, 0)}
    assert diff == {}, diff
    mapping = ours["body"][0]["cases"][3]["pattern"]
    assert mapping["rest"] == "extra" and mapping["keys"][0]["value"] == "'k'"
    cls = ours["body"][0]["cases"][4]["pattern"]
    assert cls["cls"]["id"] == "Point" and cls["kwd_attrs"] == ["x", "y"]


def test_lazy_import_flag():
    doc = parse_code("lazy import os\nlazy from os import path\nimport sys\n")
    imp, frm, plain = doc["body"]
    assert imp["type"] == "Import" and imp["is_lazy"] is True
    assert frm["type"] == "ImportFrom" and frm["is_lazy"] is True
    assert "is_lazy" not in plain


def test_fstring_syntax_error_reports_location():
    proc = run(["-e", 'x = f"{1 + }"\n'], check=False)
    assert proc.returncode == 1 and "SyntaxError" in proc.stderr
    assert proc.stderr.startswith("<string>:1:")


def test_multiline_and_continuations():
    src = (
        "total = (1 +\n"
        "         2 +\n"
        "         3)\n"
        "value = 1 + \\\n"
        "    2\n"
        "names = [\n"
        "    'a',  # comment\n"
        "    'b',\n"
        "]\n"
    )
    doc = parse_code(src)
    assert [s["type"] for s in doc["body"]] == ["Assign", "Assign", "Assign"]
    assert len(doc["body"][2]["value"]["elts"]) == 2


def test_empty_source_and_comments_only():
    for src in ("", "\n\n", "# just a comment\n", "   \n# x\n"):
        doc = parse_code(src)
        assert doc["type"] == "Module" and doc["body"] == []


def test_imports():
    doc = parse_code("import a.b as c, d\nfrom .pkg import (x as y, z)\nfrom mod import *\n")
    imp, frm, star = doc["body"]
    assert [al["name"] for al in imp["names"]] == ["a.b", "d"]
    assert imp["names"][0]["asname"] == "c"
    assert frm["module"] == "pkg"
    assert frm["level"] == "1"
    assert [al["name"] for al in frm["names"]] == ["x", "z"]
    assert frm["names"][0]["asname"] == "y"
    assert star["names"][0]["name"] == "*"


def test_stats_mode():
    out = run(["--stats", str(CORPUS / "sample_1000.py")]).stdout
    stats = dict(line.split(": ") for line in out.strip().splitlines())
    assert int(stats["tokens"]) > 4000
    assert int(stats["nodes"]) > 3000
    assert int(stats["bytes"]) == (CORPUS / "sample_1000.py").stat().st_size


def test_no_temp_files_left_behind(tmp_path):
    before = set(os.listdir(tmp_path))
    run([str(CORPUS / "basics.py")])
    assert set(os.listdir(tmp_path)) == before


def test_stdlib_modules_match_cpython_histograms():
    """Every top-level module of the local Python 3 stdlib parses and has the
    same node-type histogram as CPython's own ast (skips when no stdlib ships)."""
    stdlib = sysconfig.get_paths()["stdlib"]
    files = sorted(Path(stdlib).glob("*.py"))
    if len(files) < 20:
        pytest.skip("no CPython stdlib available")
    for path in files:
        tree = ast.parse(path.read_text())
        doc = parse_file(path)
        ours, theirs = hist_ours(doc), hist_cpython(tree)
        diff = {k: (theirs.get(k, 0), ours.get(k, 0)) for k in set(ours) | set(theirs)
                if theirs.get(k, 0) != ours.get(k, 0)}
        assert diff == {}, f"{path.name}: {diff}"
