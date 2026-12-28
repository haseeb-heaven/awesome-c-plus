#!/usr/bin/env python3
"""JavaScript engine tests for cplus-browser (Wave 2, fc_js).

Covers the `--js-run <file.js>` runner (lexer/parser/interpreter/builtins)
and script execution during `render`: inline scripts, external <script src>,
document.write, DOM mutation before paint and console capture.

Run: python3 -m pytest tests/cplus-browser/test_js.py
"""
import os
import struct
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
BIN = os.path.join(APP, "bin", "cplus-browser")
PAGES = os.path.join(HERE, "fixtures", "js")
JS_MUTATE = os.path.join(PAGES, "js_mutate.html")
JS_MUTATE_NOJS = os.path.join(PAGES, "js_mutate_nojs.html")
JS_EXTERNAL = os.path.join(PAGES, "js_external.html")


def ensure_built():
    if os.path.isfile(BIN) and os.access(BIN, os.X_OK):
        return
    subprocess.run(["bash", os.path.join(APP, "build.sh"), "--release"], check=True)


def run_cli(*args):
    ensure_built()
    return subprocess.run([BIN, *args], capture_output=True, text=True)


def run_js(tmp_path, source, name="prog.js"):
    path = tmp_path / name
    path.write_text(source)
    return run_cli("--js-run", str(path))


def png_size(path):
    with open(path, "rb") as fh:
        head = fh.read(24)
    assert head[:8] == b"\x89PNG\r\n\x1a\n"
    return struct.unpack(">II", head[16:24])


# --------------------------------------------------------------- --js-run ----

def test_help_documents_js_run():
    p = run_cli("--help")
    assert p.returncode == 0
    assert "--js-run" in p.stdout


def test_js_run_arithmetic_and_operators(tmp_path):
    p = run_js(tmp_path, """
console.log(1 + 2 * 3, 10 % 3, 2 ** 8, 7 / 2);
console.log("a" + 1, 5 == "5", 5 === "5", null == undefined);
console.log(true && "left", false || "right", null ?? "def");
console.log(typeof 1, typeof "s", typeof undefined, typeof null, typeof console.log);
var x = 4; x += 3; x++; console.log(x, x > 5 ? "big" : "small");
""")
    assert p.returncode == 0, p.stderr
    lines = p.stdout.strip().splitlines()
    assert lines[0] == "7 1 256 3.5"
    assert lines[1] == "a1 true false true"
    assert lines[2] == "left right def"
    assert lines[3] == "number string undefined object function"
    assert lines[4] == "8 big"


def test_js_run_control_flow_and_functions(tmp_path):
    p = run_js(tmp_path, """
function fact(n) { if (n <= 1) return 1; return n * fact(n - 1); }
console.log("fact", fact(6));
var sum = 0;
for (var i = 0; i < 10; i++) { if (i === 5) continue; sum += i; }
console.log("sum", sum);
var i2 = 0, total = 0;
while (i2 < 4) { total += i2; i2++; }
do { total += 100; } while (false);
console.log("loops", total);
function makeAdder(a) { return function (b) { return a + b; }; }
console.log("closure", makeAdder(10)(5));
var sq = (x) => x * x;
console.log("arrow", sq(9));
try { throw new Error("boom"); } catch (e) { console.log("caught", e.message, e instanceof Error); } finally { console.log("finally"); }
switch (2) { case 1: console.log("one"); break; case 2: console.log("two"); break; default: console.log("other"); }
""")
    assert p.returncode == 0, p.stderr
    out = p.stdout
    assert "fact 720" in out
    assert "sum 40" in out
    assert "loops 106" in out
    assert "closure 15" in out
    assert "arrow 81" in out
    assert "caught boom true" in out
    assert "finally" in out
    assert "two" in out


def test_js_run_objects_prototypes_and_classes_of_values(tmp_path):
    p = run_js(tmp_path, """
function Person(name) { this.name = name; }
Person.prototype.greet = function () { return "hi " + this.name; };
var p = new Person("Ada");
console.log(p.greet(), p instanceof Person, p.hasOwnProperty("name"), p.hasOwnProperty("greet"));
var base = { foo: 1 };
var child = Object.create(base);
child.bar = 2;
console.log(child.foo, child.bar, Object.keys(child).join(","));
var obj = { a: 1, b: "two", add: function (n) { return this.a + n; } };
console.log(obj.add(10), obj.b, obj["a"]);
var acc = { n: 1, get dbl() { return this.n * 2; }, set dbl(v) { this.n = v; } };
acc.dbl = 21;
console.log(acc.dbl, acc.n);
""")
    assert p.returncode == 0, p.stderr
    assert "hi Ada true true false" in p.stdout
    assert "1 2 bar" in p.stdout
    assert "11 two 1" in p.stdout
    assert "42 21" in p.stdout


def test_js_run_arrays(tmp_path):
    p = run_js(tmp_path, """
var a = [1, 2, 3, 4];
console.log(a.length, a.map(function (x) { return x * 2; }).join("-"));
console.log(a.filter(x => x > 2).join(","), a.reduce((s, x) => s + x, 0));
a.push(5); a.pop(); a.unshift(0); a.shift();
console.log(a.join(","), a.slice(1, 3).join(","), a.indexOf(3), a.includes(9));
var b = [3, 1, 2]; b.sort((x, y) => x - y); b.reverse();
console.log(b.join(","), b.some(x => x > 2), b.every(x => x > 0), b.find(x => x < 2));
var c = [1]; c.splice(1, 0, 9, 8);
console.log(c.join(","), c.concat([7]).join("|"), Array.isArray(c));
var s = 0; a.forEach(function (v, i) { s += v + i; }); console.log("forEach", s);
""")
    assert p.returncode == 0, p.stderr
    out = p.stdout
    assert "4 2-4-6-8" in out
    assert "3,4 10" in out
    assert "1,2,3,4 2,3 2 false" in out
    assert "3,2,1 true true 1" in out
    assert "1,9,8 1|9|8|7 true" in out
    assert "forEach 16" in out


def test_js_run_strings_numbers_math_and_json(tmp_path):
    p = run_js(tmp_path, """
var s = "  Hello World  ";
console.log(s.trim().toUpperCase(), s.trim().toLowerCase(), s.length);
console.log("abcdef".slice(1, 4), "abcdef".indexOf("cd"), "abcdef".charAt(2), "abcdef".split("").length);
console.log("a-b-c".split("-").join("+"), "xy".repeat(3), "5".padStart(3, "0"));
console.log("The quick fox".replace("quick", "slow"), "abc".includes("bc"), "abc".startsWith("a"));
console.log((3.14159).toFixed(2), (255).toString(16), Math.abs(-4), Math.floor(2.9), Math.ceil(1.1));
console.log(Math.round(1.5), Math.trunc(1.9), Math.sqrt(81), Math.pow(2, 5), Math.max(1, 9, 3), Math.min(1, 9, 3));
console.log(parseInt("42px"), parseFloat("3.5x"), parseInt("ff", 16), isNaN("nope"), Number("12"));
var o = { name: "test", list: [1, 2, { ok: true }], n: null };
var js = JSON.stringify(o);
console.log(js);
var back = JSON.parse(js);
console.log(back.name, back.list.length, back.list[2].ok, back.n);
""")
    assert p.returncode == 0, p.stderr
    out = p.stdout
    assert "HELLO WORLD hello world 15" in out
    assert "bcd 2 c 6" in out
    assert "a+b+c xyxyxy 005" in out
    assert "The slow fox true true" in out
    assert "3.14 ff 4 2 2" in out
    assert "2 1 9 32 9 1" in out
    assert "42 3.5 255 true 12" in out
    assert '{"name":"test","list":[1,2,{"ok":true}],"n":null}' in out
    assert "test 3 true null" in out


def test_js_run_template_literals_getters_and_this(tmp_path):
    p = run_js(tmp_path, """
var name = "world";
console.log(`hello ${name} ${1 + 2} ${`nested ${name.toUpperCase()}`}`);
var obj = { v: 3, double() { return this.v * 2; } };
console.log(obj.double());
var counter = (function () { var n = 0; return function () { return ++n; }; })();
console.log(counter(), counter());
var arr = [1, 2, 3];
for (var v of arr) console.log("of", v);
for (var k in { x: 1, y: 2 }) console.log("in", k);
""")
    assert p.returncode == 0, p.stderr
    out = p.stdout
    assert "hello world 3 nested WORLD" in out
    assert "6" in out
    assert "1 2" in out
    assert "of 1" in out and "of 3" in out
    assert "in x" in out and "in y" in out


def test_js_run_uncaught_exception_exits_nonzero(tmp_path):
    p = run_js(tmp_path, 'throw new Error("kaboom");')
    assert p.returncode != 0
    assert "Uncaught" in p.stderr
    assert "kaboom" in p.stderr


def test_js_run_syntax_error_exits_nonzero(tmp_path):
    p = run_js(tmp_path, "var x = ;")
    assert p.returncode != 0
    assert "SyntaxError" in p.stderr


def test_js_run_missing_file_exits_nonzero(tmp_path):
    p = run_cli("--js-run", str(tmp_path / "does-not-exist.js"))
    assert p.returncode != 0


# ------------------------------------------------------- render execution ----

def test_render_executes_inline_script_and_mutates_dom(tmp_path):
    out_js = tmp_path / "js.png"
    out_nojs = tmp_path / "nojs.png"
    p1 = run_cli("render", JS_MUTATE, "-o", str(out_js))
    p2 = run_cli("render", JS_MUTATE_NOJS, "-o", str(out_nojs))
    assert p1.returncode == 0, p1.stderr
    assert p2.returncode == 0, p2.stderr
    w1, h1 = png_size(out_js)
    w2, h2 = png_size(out_nojs)
    assert w1 == w2
    assert h1 > h2 + 200, (h1, h2)
    assert out_js.read_bytes() != out_nojs.read_bytes()


def test_render_runs_external_scripts_in_order_and_captures_console(tmp_path):
    out = tmp_path / "ext.png"
    p = run_cli("render", JS_EXTERNAL, "-o", str(out))
    assert p.returncode == 0, p.stderr
    assert out.is_file()
    assert "external script loaded" in p.stdout
    assert "inline after external updated by external script" in p.stdout
    assert "p count 2" in p.stdout


# ------------------------------------------------ JS level 2: regexp etc ----

def test_js_run_regexp_literals_and_class(tmp_path):
    p = run_js(tmp_path, """
var m = /(\\d+)-(\\w+)/.exec("id 42-abc!");
console.log("exec", m[0], m[1], m[2], m.index);
var re = /hello/i;
console.log("test", re.test("HeLLo"), re.test("world"), re.source, re.ignoreCase);
console.log("replace", "a1b2c3".replace(/\\d/g, "#"), "a1b2".replace(/\\d/, "#"));
console.log("callback", "x=1,y=2".replace(/(\\w)=(\\d)/g, function (all, k, v) { return k + ":" + (Number(v) * 10); }));
console.log("split", "a, b ,c".split(/\\s*,\\s*/).join("|"));
console.log("groups", "foo=bar".replace(/(\\w+)=(\\w+)/, "$2=$1"));
console.log("match", "a1b22c333".match(/\\d+/g).join(","), "abc".search(/b/));
var ci = new RegExp("ab+", "gi");
console.log("ctor", ci.test("xABB"), ci.global, ci.flags);
""")
    assert p.returncode == 0, p.stderr
    out = p.stdout
    assert "exec 42-abc 42 abc 3" in out
    assert "test true false hello true" in out
    assert "replace a#b#c# a#b2" in out
    assert "callback x:10,y:20" in out
    assert "split a|b|c" in out
    assert "groups bar=foo" in out
    assert "match 1,22,333 1" in out
    assert "ctor true true gi" in out


def test_js_run_classes_inheritance_super_and_getters(tmp_path):
    p = run_js(tmp_path, """
class Animal {
  constructor(name) { this.name = name; }
  speak() { return this.name + " makes a sound"; }
  static kind() { return "animal"; }
  get upper() { return this.name.toUpperCase(); }
}
class Dog extends Animal {
  constructor(name) { super(name); this.legs = 4; }
  speak() { return super.speak() + " (woof)"; }
}
var d = new Dog("Rex");
console.log("class", d.speak(), d.legs, d.upper, Dog.kind(), Animal.kind());
console.log("proto", d instanceof Dog, d instanceof Animal, Object.getPrototypeOf(Dog.prototype) === Animal.prototype);
var expr = class { constructor(v) { this.v = v; } get doubled() { return this.v * 2; } };
var e = new expr(21);
console.log("expr", e.doubled);
""")
    assert p.returncode == 0, p.stderr
    out = p.stdout
    assert "class Rex makes a sound (woof) 4 REX animal animal" in out
    assert "proto true true true" in out
    assert "expr 42" in out


def test_js_run_defaults_rest_destructuring_and_iteration(tmp_path):
    p = run_js(tmp_path, """
function greet(name = "world", ...rest) { return name + ":" + rest.join("-"); }
console.log("params", greet(), greet("Ada", 1, 2));
var {a, b: bb, c = 7} = {a: 1, b: 2};
var [x, y = 9, ...zs] = [5, undefined, 3, 4];
console.log("destr", a, bb, c, x, y, zs.join(","));
function pair({left, right}) { return right + "-" + left; }
console.log("param-destr", pair({left: "L", right: "R"}));
var obj = {one: 1, two: 2};
var {one, ...others} = obj;
console.log("restobj", one, Object.keys(others).join(","));
var iterable = {
  from: 1, to: 3,
  [Symbol.iterator]() {
    var cur = this.from, last = this.to;
    return { next() { return cur <= last ? { value: cur++, done: false } : { value: undefined, done: true }; } };
  }
};
var sum = 0;
for (var v of iterable) sum += v;
console.log("iterable", sum, typeof Symbol.iterator);
var [p, q] = iterable;
console.log("destr-iter", p, q);
""")
    assert p.returncode == 0, p.stderr
    out = p.stdout
    assert "params world: Ada:1-2" in out
    assert "destr 1 2 7 5 9 3,4" in out
    assert "param-destr R-L" in out
    assert "restobj 1 two" in out
    assert "iterable 6 symbol" in out


def test_js_run_promises_timers_async_await_ordering(tmp_path):
    p = run_js(tmp_path, """
console.log("start");
setTimeout(function () { console.log("timeout0"); }, 0);
Promise.resolve(1).then(function (v) { console.log("then", v); return v + 1; })
  .then(function (v) { console.log("then2", v); });
queueMicrotask(function () { console.log("micro"); });
async function f(v) { var a = await Promise.resolve(v); console.log("awaited", a); return a * 2; }
f(21).then(function (r) { console.log("async-result", r); });
async function order() { console.log("a"); await null; console.log("b"); }
order();
console.log("sync-end");
var id = setInterval(function () { console.log("interval"); clearInterval(id); }, 5);
new Promise(function (resolve, reject) { reject(new Error("nope")); })
  .catch(function (e) { console.log("caught", e.message); });
Promise.all([Promise.resolve(1), Promise.resolve(2)]).then(function (arr) { console.log("all", arr.join(",")); });
""")
    assert p.returncode == 0, p.stderr
    lines = p.stdout.strip().splitlines()
    assert lines[0] == "start"
    assert lines[1] == "a"
    assert lines[2] == "sync-end"
    assert "micro" in lines
    assert "b" in lines
    assert "then 1" in lines
    assert "then2 2" in lines
    assert "awaited 21" in lines
    assert "async-result 42" in lines
    assert "caught nope" in lines
    assert "all 1,2" in lines
    assert "interval" in lines
    # promises and microtasks settle before timers
    assert lines.index("sync-end") < lines.index("then 1")
    assert lines.index("then2 2") < lines.index("timeout0")


def test_render_events_domcontentloaded_mutates_dom(tmp_path):
    out_js = tmp_path / "events.png"
    out_nojs = tmp_path / "events_nojs.png"
    p1 = run_cli("render", os.path.join(PAGES, "js_events.html"), "-o", str(out_js))
    p2 = run_cli("render", os.path.join(PAGES, "js_events_nojs.html"), "-o", str(out_nojs))
    assert p1.returncode == 0, p1.stderr
    assert p2.returncode == 0, p2.stderr
    w1, h1 = png_size(out_js)
    w2, h2 = png_size(out_nojs)
    assert w1 == w2
    assert h1 > h2 + 200, (h1, h2)
    assert out_js.read_bytes() != out_nojs.read_bytes()


def test_render_innerhtml_parsing_and_error_reporting(tmp_path):
    html = tmp_path / "inner.html"
    out = tmp_path / "inner.png"
    html.write_text("""<!DOCTYPE html><html><body>
<div id="host"></div>
<script>
var host = document.getElementById("host");
host.innerHTML = "<p>one</p><p>two</p><p>three</p>";
console.log("inner p count", host.querySelectorAll("p").length);
console.log("inner html", host.innerHTML);
throw new Error("page boom");
</script>
</body></html>""")
    p = run_cli("render", str(html), "-o", str(out))
    assert p.returncode == 0, p.stderr
    assert out.is_file()
    assert "inner p count 3" in p.stdout
    assert "Uncaught" in p.stderr and "page boom" in p.stderr
    assert "inline-script:" in p.stderr


def test_render_fetch_and_xhr_data_urls(tmp_path):
    html = tmp_path / "net.html"
    out = tmp_path / "net.png"
    html.write_text("""<!DOCTYPE html><html><body>
<h1 id="out">loading</h1>
<script>
fetch("data:text/plain,hello%20fetch").then(function (r) {
  console.log("fetch status", r.ok, r.status);
  return r.text();
}).then(function (t) { console.log("fetch text", t); document.getElementById("out").textContent = t; });
var xhr = new XMLHttpRequest();
xhr.onload = function () { console.log("xhr", xhr.status, xhr.responseText); };
xhr.onreadystatechange = function () { if (xhr.readyState === 4) console.log("xhr state", xhr.readyState); };
xhr.open("GET", "data:text/plain,xhr%20body");
xhr.send();
fetch("data:application/json,%7B%22answer%22%3A42%7D").then(function (r) { return r.json(); })
  .then(function (j) { console.log("json answer", j.answer); });
</script>
</body></html>""")
    p = run_cli("render", str(html), "-o", str(out))
    assert p.returncode == 0, p.stderr
    assert out.is_file()
    assert "fetch status true 200" in p.stdout
    assert "fetch text hello fetch" in p.stdout
    assert "xhr 200 xhr body" in p.stdout
    assert "xhr state 4" in p.stdout
    assert "json answer 42" in p.stdout


def test_render_location_history_and_click_event(tmp_path):
    html = tmp_path / "loc.html"
    out = tmp_path / "loc.png"
    html.write_text("""<!DOCTYPE html><html><body>
<button id="btn">Go</button><div id="log"></div>
<script>
history.pushState({page: 2}, "", "/next/page?x=1#frag");
console.log("location", location.pathname, location.search, location.hash);
document.getElementById("btn").addEventListener("click", function (e) {
  console.log("clicked", e.type, e.target.id);
  document.getElementById("log").textContent = "clicked " + e.target.id;
});
var btn = document.getElementById("btn");
btn.click();
var prevented = false;
btn.addEventListener("click", function (e) { e.preventDefault(); prevented = true; });
btn.click();
console.log("prevented", prevented);
</script>
</body></html>""")
    p = run_cli("render", str(html), "-o", str(out))
    assert p.returncode == 0, p.stderr
    assert out.is_file()
    assert "location /next/page ?x=1 #frag" in p.stdout
    assert "clicked click btn" in p.stdout
    assert "prevented true" in p.stdout
