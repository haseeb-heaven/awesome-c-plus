"""Control flow: if/elif/else, loops, try/except, with, match."""
import os


def classify(value):
    if value < 0:
        result = "negative"
    elif value == 0:
        result = "zero"
    elif value < 10:
        result = "small"
    else:
        result = "large"
    return result


def loops(items):
    total = 0
    for i, item in enumerate(items):
        if item is None:
            continue
        for ch in str(item):
            total += ord(ch)
        else:
            total += 1
    else:
        total -= 1
    n = 0
    while n < 10:
        n += 1
        if n == 5:
            break
    else:
        n = -1
    return total, n


def handle(path):
    try:
        with open(path, "r") as fh:
            data = fh.read()
    except FileNotFoundError as exc:
        print("missing", exc)
        return None
    except (ValueError, TypeError):
        return ""
    else:
        return data
    finally:
        print("done")


def shapes(value):
    match value:
        case None:
            return "none"
        case 0 | 1:
            return "small"
        case [x, y]:
            return x + y
        case {"key": v}:
            return v
        case Point(0, 0):
            return "origin"
        case [head, *tail]:
            return head
        case other if other > 10:
            return "big"
        case _:
            return "other"


def raises(kind):
    if kind == 1:
        raise ValueError("bad value")
    elif kind == 2:
        raise RuntimeError from None
