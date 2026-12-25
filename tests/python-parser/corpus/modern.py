"""Modern Python syntax: f-strings (PEP 701), match patterns (PEP 634),
template strings (PEP 750), lazy imports (PEP 810), type params (PEP 695)."""
lazy import os
lazy from os import path


type Point3 = tuple[int, int, int]
type Pair[T] = list[T]


def greet[T: str, *Ts, **P](name: T, values: list[Ts]) -> str:
    stamp = f"{name=} {values!r:>{10}} {name + '!'}"
    plain = f"{{not a field}}"
    p, q = [("%f" % float.fromhex("0." + x)) for x in (stamp[:16], stamp[16:32])]
    template = t"hello {name} at {path}"
    return f"{plain}{p[1:]}{q[:2]}{template}"


class Bag[T](dict):
    def pick(self, key: T):
        return self.get(key)


def classify(value):
    match value:
        case None:
            return "none"
        case 0 | 1:
            return "small"
        case [head, *tail]:
            return head
        case {"key": v, **extra}:
            return v
        case Point3(x=0, y=0):
            return "origin"
        case str() as text if len(text) > 2:
            return text
        case _:
            return "other"


def guarded():
    ok = 0 <= len("abc") < 10 == 3
    try:
        with (open("a") as fh, open("b") as other):
            return ok, fh, other
    except (OSError, ValueError):
        raise
