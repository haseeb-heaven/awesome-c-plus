"""Functions: defaults, varargs, closures, decorators, generators, async."""
from functools import wraps

GLOBAL_COUNTER = 0


def plain(a, b=2, *args, **kwargs):
    return a + b + len(args) + len(kwargs)


def annotated(x: int, y: list[int] = None) -> int:
    return x * (y or [1])[0]


def closure_factory(base):
    def inner(value):
        nonlocal base
        base += value
        return base
    return inner


def outer():
    global GLOBAL_COUNTER
    GLOBAL_COUNTER += 1
    return GLOBAL_COUNTER


def generator(n):
    for i in range(n):
        if i % 2:
            yield i * i
    yield from range(3)


def deco(fn):
    @wraps(fn)
    def wrapper(*args, **kwargs):
        return fn(*args, **kwargs)
    return wrapper


@deco
@deco
def decorated(a, b):
    return a - b


def with_defaults(a, b=[], c={}, d=(1, 2)):
    return a, b, c, d


def keyword_only(a, *, key=None, flag=False):
    return a if flag else key


def local_import():
    import math
    from os import path as p
    return math.pi, p


async def fetch(url):
    async with session() as s:
        async for chunk in s.iterate():
            await process(chunk)
    return await finalize(url)


class Recur:
    def fact(self, n):
        return 1 if n <= 1 else n * self.fact(n - 1)

    def unsafe(self):
        return 1 / 0
