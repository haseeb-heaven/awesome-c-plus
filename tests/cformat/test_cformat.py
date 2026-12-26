#!/usr/bin/env python3
"""End-to-end, golden, idempotency and negative tests for cformat.

Run with:  python3 -m pytest tests/cformat -q
The suite builds apps/cformat/bin/cformat when it is missing.
"""
import glob
import os
import shutil
import stat
import subprocess
import sys

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cformat")
BIN = os.path.join(APP, "bin", "cformat")
GOLDEN = os.path.join(HERE, "golden")


def ensure_built():
    if not os.path.isfile(BIN) or not os.access(BIN, os.X_OK):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True,
                       stdout=subprocess.DEVNULL)


def run(args, inp=None):
    ensure_built()
    data = inp.encode() if isinstance(inp, str) else inp
    return subprocess.run([BIN] + list(args), input=data, capture_output=True,
                          cwd=ROOT)


def fmt(text, *args):
    r = run(list(args), inp=text)
    assert r.returncode == 0, r.stderr.decode(errors="replace")
    return r.stdout.decode()


def write(tmp_path, name, text, binary=False):
    p = tmp_path / name
    if binary:
        p.write_bytes(text)
    else:
        p.write_text(text)
    return str(p)


def cplus_compiler():
    cand = [os.environ.get("CPLUS"), os.path.expanduser("~/.capy/work/cplus-sdk/bin/c+"),
            shutil.which("c+")]
    for c in cand:
        if c and os.path.isfile(c) and os.access(c, os.X_OK):
            return c
    return None


# ---------------------------------------------------------------- CLI basics

def test_help():
    r = run(["--help"])
    out = r.stdout.decode()
    assert r.returncode == 0
    assert "Usage:" in out and "cformat" in out
    for flag in ["--in-place", "--check", "--diff", "--style", "--indent",
                 "--width", "--align", "--max-blank-lines", "--line-ending",
                 "--selftest", "--version"]:
        assert flag in out, flag
    assert run(["-h"]).stdout == r.stdout


def test_version():
    r = run(["--version"])
    assert r.returncode == 0
    assert r.stdout.decode().startswith("cformat 1.0.0")
    assert run(["-V"]).stdout == r.stdout


def test_selftest():
    r = run(["--selftest"])
    out = r.stdout.decode()
    assert r.returncode == 0, out
    assert "0 failed" in out
    assert out.count("PASS ") >= 30


# --------------------------------------------------------------- golden files

def golden_cases():
    cases = []
    for path in sorted(glob.glob(os.path.join(GOLDEN, "*.in"))):
        name = os.path.basename(path)[:-3]
        default_expected = os.path.join(GOLDEN, name + ".expected")
        if os.path.isfile(default_expected):
            cases.append((name, path, default_expected, []))
        allman_expected = os.path.join(GOLDEN, name + ".allman.expected")
        if os.path.isfile(allman_expected):
            cases.append((name + "-allman", path, allman_expected,
                          ["--style", "allman"]))
    return cases


@pytest.mark.parametrize("name,src,expected,args", golden_cases(),
                         ids=lambda v: v if isinstance(v, str) else "")
def test_golden(name, src, expected, args):
    want = open(expected, "rb").read()
    got = run(args, inp=open(src, "rb").read())
    assert got.returncode == 0, got.stderr.decode()
    assert got.stdout == want, (
        "golden mismatch for %s\n--- got ---\n%s\n--- want ---\n%s" %
        (name, got.stdout.decode(), want.decode()))
    # formatting a file argument produces the same bytes
    r2 = run(args + [src])
    assert r2.returncode == 0 and r2.stdout == want


@pytest.mark.parametrize("name,src,expected,args", golden_cases(),
                         ids=lambda v: v if isinstance(v, str) else "")
def test_golden_idempotent(name, src, expected, args):
    once = open(expected, "rb").read()
    twice = run(args, inp=once)
    assert twice.returncode == 0
    assert twice.stdout == once, "second pass changed %s" % name


@pytest.mark.parametrize("name,src,expected,args", golden_cases(),
                         ids=lambda v: v if isinstance(v, str) else "")
def test_golden_check_clean(name, src, expected, args):
    r = run(args + ["--check", expected])
    assert r.returncode == 0, r.stderr.decode()
    assert r.stdout == b""


# ------------------------------------------------ idempotency on the real repo

def repo_cplus_sources():
    pats = ["apps/**/src/*.cp", "apps/**/src/*.hp", "games/**/src/*.cp",
            "games/**/src/*.hp", "apps/**/*.cp", "apps/**/*.hp"]
    seen = set()
    out = []
    for pat in pats:
        for p in glob.glob(os.path.join(ROOT, pat), recursive=True):
            if p in seen or "/cformat/" in p:
                continue
            seen.add(p)
            out.append(p)
    return sorted(out)


def test_idempotent_on_repo_sources():
    sources = repo_cplus_sources()
    assert len(sources) >= 20, "expected the showcase sources in the repo"
    ensure_built()
    for path in sources:
        data = open(path, "rb").read()
        r1 = subprocess.run([BIN], input=data, capture_output=True, cwd=ROOT)
        assert r1.returncode == 0, "%s: %s" % (path, r1.stderr.decode()[:200])
        r2 = subprocess.run([BIN], input=r1.stdout, capture_output=True, cwd=ROOT)
        assert r2.returncode == 0, path
        assert r2.stdout == r1.stdout, "not idempotent: %s" % path


def test_repo_sources_survive_format_and_compile():
    """A real C+ source keeps compiling after a formatting pass."""
    cplus = cplus_compiler()
    if not cplus:
        pytest.skip("c+ compiler not available")
    src = os.path.join(ROOT, "apps", "cformat", "..", "cgrep", "src", "cgrep.cp")
    if not os.path.isfile(src):
        pytest.skip("cgrep source not present")
    text = open(src, "rb").read()
    formatted = run([], inp=text)
    assert formatted.returncode == 0
    # keep the headers next to the formatted main file
    work = os.path.join(ROOT, "build", "cformat-compile-check")
    if os.path.isdir(work):
        shutil.rmtree(work)
    os.makedirs(work)
    src_dir = os.path.dirname(src)
    for f in glob.glob(os.path.join(src_dir, "*.hp")):
        shutil.copy(f, work)
    main_path = os.path.join(work, os.path.basename(src))
    open(main_path, "wb").write(formatted.stdout)
    out_bin = os.path.join(work, "cgrep-formatted")
    r = subprocess.run([cplus, "build", main_path, "--release", "--default",
                        "--no-werror", "--sanitize=none", "-I", work, "-o", out_bin],
                       capture_output=True)
    assert r.returncode == 0, (r.stdout + r.stderr).decode()[-2000:]
    shutil.rmtree(work, ignore_errors=True)


# -------------------------------------------------------------- --check / -i

def test_check_exit_codes(tmp_path):
    messy = "int main(void){return 0;}\n"
    clean = "int main(void) {\n    return 0;\n}\n"
    p = write(tmp_path, "messy.cp", messy)
    r = run(["--check", p])
    assert r.returncode == 1
    assert "would reformat" in r.stderr.decode() and p in r.stderr.decode()
    assert open(p).read() == messy, "--check must not modify the file"
    # quiet still returns 1 but prints nothing
    q = run(["--check", "-q", p])
    assert q.returncode == 1 and q.stderr == b""
    p2 = write(tmp_path, "clean.cp", clean)
    r2 = run(["--check", p2])
    assert r2.returncode == 0 and r2.stdout == b"" and r2.stderr == b""
    # stdin check
    assert run(["--check"], inp=messy).returncode == 1
    assert run(["--check"], inp=clean).returncode == 0


def test_diff_output(tmp_path):
    messy = "int main(void){int x=1+2;return x;}\n"
    p = write(tmp_path, "m.cp", messy)
    r = run(["--diff", p])
    assert r.returncode == 1
    out = r.stdout.decode()
    assert out.startswith("--- a/")
    assert "+++ b/" in out
    assert "@@ " in out
    assert "-int main(void){int x=1+2;return x;}" in out
    assert "+int main(void) {" in out
    assert open(p).read() == messy, "--diff must not modify the file"
    clean = fmt(messy)
    p2 = write(tmp_path, "c.cp", clean)
    r2 = run(["--diff", p2])
    assert r2.returncode == 0 and r2.stdout == b""
    # diff via stdin
    r3 = run(["--diff"], inp=messy)
    assert r3.returncode == 1 and "@@ " in r3.stdout.decode()


def test_in_place(tmp_path):
    messy = "int main(void){int x=1+2;return x;}\n"
    clean = fmt(messy)
    p = write(tmp_path, "m.cp", messy)
    os.chmod(p, 0o600)
    r = run(["-i", p])
    assert r.returncode == 0, r.stderr.decode()
    assert open(p).read() == clean
    assert stat.S_IMODE(os.stat(p).st_mode) == 0o600, "mode must be preserved"
    assert "formatted" in r.stderr.decode()
    # second run: nothing to do, quiet
    r2 = run(["--in-place", p])
    assert r2.returncode == 0 and r2.stderr == b""
    assert open(p).read() == clean
    # quiet mode does not print the per-file message
    p2 = write(tmp_path, "m2.cp", messy)
    r3 = run(["-i", "-q", p2])
    assert r3.returncode == 0 and r3.stderr == b""
    assert open(p2).read() == clean
    # no temp files are left behind
    assert not [f for f in os.listdir(tmp_path) if "cformat-tmp" in f]


def test_stdin_default_and_dash():
    src = "int f(void){return 1;}\n"
    want = "int f(void) {\n    return 1;\n}\n"
    assert fmt(src) == want
    assert fmt(src, "-") == want
    assert fmt("") == ""


def test_multiple_files(tmp_path):
    a = write(tmp_path, "a.cp", "int a=1;\n")
    b = write(tmp_path, "b.cp", "int b=2;\n")
    r = run([a, b])
    assert r.returncode == 0
    assert r.stdout.decode() == "int a = 1;\nint b = 2;\n"


def test_output_hygiene():
    out = fmt("int   a=1;   \n\n\n\nint b=2;\t\n")
    assert out == "int a = 1;\n\nint b = 2;\n"
    for line in out.splitlines():
        assert line == line.rstrip(), "trailing whitespace"
    assert out.endswith("\n")


# ------------------------------------------------------------------- options

def test_style_option():
    src = "if(x){y();}\n"
    assert fmt(src, "--style", "allman") == "if (x)\n{\n    y();\n}\n"
    assert fmt(src, "--style", "knr") == "if (x) {\n    y();\n}\n"


def test_indent_option():
    src = "if(x){y();}\n"
    assert fmt(src, "--indent", "2") == "if (x) {\n  y();\n}\n"
    assert fmt(src, "--indent", "8") == "if (x) {\n        y();\n}\n"


def test_width_option():
    src = "int total=compute_alpha(first_value,second_value,third_value);\n"
    wide = fmt(src, "--width", "200")
    assert wide == "int total = compute_alpha(first_value, second_value, third_value);\n"
    narrow = fmt(src, "--width", "40")
    assert all(len(l) <= 40 for l in narrow.splitlines()), narrow
    assert narrow.count("\n") > 1
    assert fmt(narrow, "--width", "40") == narrow


def test_align_option():
    src = "int a=1; // one\nlong_name=2; // two\n"
    aligned = fmt(src)
    assert aligned == "int a     = 1; // one\nlong_name = 2; // two\n"
    plain = fmt(src, "--align", "none")
    assert plain == "int a = 1; // one\nlong_name = 2; // two\n"
    no_assign = fmt(src, "--align", "comments")
    assert no_assign == "int a = 1;     // one\nlong_name = 2; // two\n"
    only_assign = fmt(src, "--align", "assignments")
    assert only_assign == aligned


def test_align_comments_only():
    src = "foo(a); // one\nlong_function_call(b); // two\n"
    out = fmt(src)
    assert out == "foo(a);                // one\nlong_function_call(b); // two\n"
    assert fmt(src, "--align", "comments") == out
    assert fmt(src, "--align", "none") == "foo(a); // one\nlong_function_call(b); // two\n"


def test_max_blank_lines():
    src = "int a=1;\n\n\n\nint b=2;\n"
    assert fmt(src) == "int a = 1;\n\nint b = 2;\n"
    assert fmt(src, "--max-blank-lines", "0") == "int a = 1;\nint b = 2;\n"
    assert fmt(src, "--max-blank-lines", "2") == "int a = 1;\n\n\nint b = 2;\n"


def test_line_endings(tmp_path):
    src = "int a=1;\nint b=2;\n"
    crlf = fmt(src, "--line-ending", "crlf").encode()
    assert crlf == b"int a = 1;\r\nint b = 2;\r\n"
    # CRLF input keeps CRLF by default (auto)
    p = write(tmp_path, "crlf.cp", b"int a=1;\r\nint b=2;\r\n", binary=True)
    r = run([p])
    assert r.returncode == 0 and r.stdout == b"int a = 1;\r\nint b = 2;\r\n"
    assert b"\r\n" not in fmt(crlf, "--line-ending", "lf").encode()
    # in-place on a CRLF file preserves its line endings
    r2 = run(["-i", p])
    assert r2.returncode == 0
    assert open(p, "rb").read() == b"int a = 1;\r\nint b = 2;\r\n"


def test_fmt_off_respected():
    src = ("int a=1;\n// fmt off\nint   b  =  2;\n// fmt on\nint c=3;\n")
    out = fmt(src)
    assert "int   b  =  2;" in out
    assert "int a = 1;" in out and "int c = 3;" in out
    assert fmt(out) == out


# -------------------------------------------------------------- diagnostics

def test_dump_tokens():
    src = 'int x = 1; // c\n#include <stdio.h>\nconst char *s = "a\\n";\n'
    r = run(["--dump-tokens"], inp=src)
    assert r.returncode == 0
    lines = r.stdout.decode().splitlines()
    assert "1:1 IDENT int" in lines
    assert "1:5 IDENT x" in lines
    assert "1:7 PUNCT =" in lines
    assert "1:9 NUMBER 1" in lines
    assert "1:12 LINE_COMMENT // c" in lines
    assert "2:1 PP #include <stdio.h>" in lines
    assert any("STRING \"a\\n\"" in l for l in lines)


def test_dump_tokens_error():
    r = run(["--dump-tokens"], inp='char *s = "oops;\n')
    assert r.returncode == 2
    assert "unterminated string literal" in r.stderr.decode()


def test_negative_cli_options():
    cases = [
        (["--bogus"], "unknown option '--bogus'"),
        (["--indent", "0"], "--indent"),
        (["--indent", "17"], "--indent"),
        (["--indent", "abc"], "--indent"),
        (["--indent"], "--indent"),
        (["--width", "5"], "--width"),
        (["--width"], "--width"),
        (["--style", "bsd"], "--style"),
        (["--style"], "--style"),
        (["--align", "maybe"], "--align"),
        (["--align"], "--align"),
        (["--max-blank-lines", "99"], "--max-blank-lines"),
        (["--line-ending", "cr"], "--line-ending"),
        (["-i"], "--in-place"),
        (["-i", "--check", "x.cp"], "cannot be combined"),
        (["-i", "--diff", "x.cp"], "cannot be combined"),
        (["--check", "--diff", "x.cp"], "cannot be combined"),
        (["-i", "-"], "standard input"),
    ]
    for args, needle in cases:
        r = run(args, inp="")
        assert r.returncode == 2, "args %r -> %d" % (args, r.returncode)
        assert needle in r.stderr.decode(), (args, r.stderr.decode())


def test_negative_files(tmp_path):
    r = run([str(tmp_path / "nope.cp")])
    assert r.returncode == 2
    assert "cannot read" in r.stderr.decode()
    r2 = run([str(tmp_path)])
    assert r2.returncode == 2
    assert "is a directory" in r2.stderr.decode()
    # an error on one file does not stop the others, and the exit code is 2
    good = write(tmp_path, "good.cp", "int a=1;\n")
    r3 = run([str(tmp_path / "nope.cp"), good])
    assert r3.returncode == 2
    assert r3.stdout.decode() == "int a = 1;\n"


def test_negative_lex_errors_leave_file_untouched(tmp_path):
    cases = [
        ("unterminated string literal", 'char *s = "abc;\nint a = 1;\n'),
        ("unterminated character literal", "char c = 'a;\n"),
        ("unterminated block comment", "int a = 1;\n/* never closed\nint b;\n"),
    ]
    for msg, body in cases:
        p = write(tmp_path, "bad.cp", body)
        r = run(["-i", p])
        assert r.returncode == 2, (msg, r.returncode)
        err = r.stderr.decode()
        assert msg in err, err
        assert "bad.cp:" in err, err
        assert open(p).read() == body, "a failing file must not be rewritten"
        # --check reports the error with exit 2, not the "needs formatting" 1
        assert run(["--check", p]).returncode == 2
        assert run([p]).returncode == 2


# ----------------------------------------------------------- compile and run

CPLUS_PROGRAM = r'''#include <stdio.h>

class Counter{
    int value;

    Counter(int start){
        this->value=start;
    }

    void add(int n){
        this->value+=n;
    }

    int get(void){
        return this->value;
    }
};

static int classify(int n){
    switch(n){
        case 0:return 10;
        case 1:
        case 2:return 20;
        default:{
            int bonus=n*2;
            return bonus;
        }
    }
}

static int sum_array(const int *values,int count){
    int total=0;
    for(int i=0;i<count;i++){
        total+=values[i];
    }
    return total;
}

int main(void){
    Counter c=Counter(5);
    for(int i=0;i<4;i++){
        c.add(i);
        if(i%2==0)c.add(1);
        else c.add(2);
    }
    int arr[3]={1,2,3};
    int *p=arr;
    int s=sum_array(arr,3);
    printf("%d %d %d %d\n",c.get(),classify(1),p[2],s);
    return 0;
}
'''


def test_formatted_program_compiles_and_runs(tmp_path):
    cplus = cplus_compiler()
    if not cplus:
        pytest.skip("c+ compiler not available")
    src_path = write(tmp_path, "prog_orig.cp", CPLUS_PROGRAM)
    raw = run([src_path])
    assert raw.returncode == 0
    formatted = raw.stdout.decode()
    assert formatted != CPLUS_PROGRAM, "fixture must be reformatted"
    assert "class Counter {\n" in formatted
    formatted_path = write(tmp_path, "prog_fmt.cp", formatted)
    # idempotent on the formatted program
    assert fmt(formatted) == formatted
    bins = []
    for name, path in [("orig", src_path), ("fmt", formatted_path)]:
        out_bin = os.path.join(str(tmp_path), "prog_" + name)
        r = subprocess.run([cplus, "build", path, "--release", "--default",
                            "--no-werror", "--sanitize=none", "-o", out_bin],
                           capture_output=True)
        assert r.returncode == 0, (r.stdout + r.stderr).decode()[-2000:]
        bins.append(out_bin)
    outs = []
    for b in bins:
        rr = subprocess.run([b], capture_output=True)
        assert rr.returncode == 0, rr.stderr.decode()
        outs.append(rr.stdout)
    assert outs[0] == outs[1], (outs[0], outs[1])
    assert outs[0].decode().strip() == "17 20 3 6"


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
