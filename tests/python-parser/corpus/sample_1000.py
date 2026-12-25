"""Generated sample module for the python-parser corpus.

This file is produced by tests/python-parser/gen_sample.py and is checked in so
tests and benchmarks parse a stable, sizeable input.
"""
from __future__ import annotations

import math
import os.path
from collections import defaultdict, OrderedDict as OD

MODULE_NAME = "sample_1000"
LIMITS = {"small": 10, "medium": 100, "large": 1000}
FLAGS = {"verbose", "strict", "dry-run"}


def compute_0(items, scale=2, *extra, offset=0, **options):
    """Compute a weighted total for batch 0."""
    total = 0
    for idx, value in enumerate(items):
        if value < 0:
            continue
        elif value % 2 == 0:
            total += value * scale + idx
        else:
            total -= value // (scale or 1)
    results = [x ** 2 for x in items if x > offset]
    pairs = {k: v for k, v in options.items() if k != "secret"}
    label = f"batch-0" if total else "empty"
    data = (total, len(results), label, pairs)
    return data[0] + data[1] if data else 0


class Worker0:
    """A small worker class for batch 0."""

    kind = "worker"
    retries = 0

    def __init__(self, name, limit=3):
        self.name = name
        self.limit = limit
        self.state = {"done": 0, "failed": 0}

    def run(self, tasks):
        for task in tasks:
            try:
                if task is None:
                    raise ValueError("empty task")
                self.state["done"] += 1
            except ValueError as exc:
                self.state["failed"] += 1
                continue
            finally:
                pass
        return self.state

    @property
    def summary(self):
        return {"name": self.name, "done": self.state["done"]}

    def __repr__(self):
        return f"Worker0({self.name!r}, limit={self.limit})"


def pipeline_0(records):
    out = []
    for record in records:
        if not record or "id" not in record:
            continue
        row = (record["id"], record.get("score", 0))
        out.append(row)
    return sorted(out, key=lambda pair: pair[1], reverse=True)


def compute_1(items, scale=2, *extra, offset=0, **options):
    """Compute a weighted total for batch 1."""
    total = 0
    for idx, value in enumerate(items):
        if value < 0:
            continue
        elif value % 3 == 0:
            total += value * scale + idx
        else:
            total -= value // (scale or 1)
    results = [x ** 2 for x in items if x > offset]
    pairs = {k: v for k, v in options.items() if k != "secret"}
    label = f"batch-1" if total else "empty"
    data = (total, len(results), label, pairs)
    return data[0] + data[1] if data else 0


class Worker1:
    """A small worker class for batch 1."""

    kind = "worker"
    retries = 1

    def __init__(self, name, limit=4):
        self.name = name
        self.limit = limit
        self.state = {"done": 0, "failed": 0}

    def run(self, tasks):
        for task in tasks:
            try:
                if task is None:
                    raise ValueError("empty task")
                self.state["done"] += 1
            except ValueError as exc:
                self.state["failed"] += 1
                continue
            finally:
                pass
        return self.state

    @property
    def summary(self):
        return {"name": self.name, "done": self.state["done"]}

    def __repr__(self):
        return f"Worker1({self.name!r}, limit={self.limit})"


def pipeline_1(records):
    out = []
    for record in records:
        if not record or "id" not in record:
            continue
        row = (record["id"], record.get("score", 0))
        out.append(row)
    return sorted(out, key=lambda pair: pair[1], reverse=True)


def compute_2(items, scale=2, *extra, offset=0, **options):
    """Compute a weighted total for batch 2."""
    total = 0
    for idx, value in enumerate(items):
        if value < 0:
            continue
        elif value % 4 == 0:
            total += value * scale + idx
        else:
            total -= value // (scale or 1)
    results = [x ** 2 for x in items if x > offset]
    pairs = {k: v for k, v in options.items() if k != "secret"}
    label = f"batch-2" if total else "empty"
    data = (total, len(results), label, pairs)
    return data[0] + data[1] if data else 0


class Worker2:
    """A small worker class for batch 2."""

    kind = "worker"
    retries = 2

    def __init__(self, name, limit=5):
        self.name = name
        self.limit = limit
        self.state = {"done": 0, "failed": 0}

    def run(self, tasks):
        for task in tasks:
            try:
                if task is None:
                    raise ValueError("empty task")
                self.state["done"] += 1
            except ValueError as exc:
                self.state["failed"] += 1
                continue
            finally:
                pass
        return self.state

    @property
    def summary(self):
        return {"name": self.name, "done": self.state["done"]}

    def __repr__(self):
        return f"Worker2({self.name!r}, limit={self.limit})"


def pipeline_2(records):
    out = []
    for record in records:
        if not record or "id" not in record:
            continue
        row = (record["id"], record.get("score", 0))
        out.append(row)
    return sorted(out, key=lambda pair: pair[1], reverse=True)


def compute_3(items, scale=2, *extra, offset=0, **options):
    """Compute a weighted total for batch 3."""
    total = 0
    for idx, value in enumerate(items):
        if value < 0:
            continue
        elif value % 5 == 0:
            total += value * scale + idx
        else:
            total -= value // (scale or 1)
    results = [x ** 2 for x in items if x > offset]
    pairs = {k: v for k, v in options.items() if k != "secret"}
    label = f"batch-3" if total else "empty"
    data = (total, len(results), label, pairs)
    return data[0] + data[1] if data else 0


class Worker3:
    """A small worker class for batch 3."""

    kind = "worker"
    retries = 3

    def __init__(self, name, limit=6):
        self.name = name
        self.limit = limit
        self.state = {"done": 0, "failed": 0}

    def run(self, tasks):
        for task in tasks:
            try:
                if task is None:
                    raise ValueError("empty task")
                self.state["done"] += 1
            except ValueError as exc:
                self.state["failed"] += 1
                continue
            finally:
                pass
        return self.state

    @property
    def summary(self):
        return {"name": self.name, "done": self.state["done"]}

    def __repr__(self):
        return f"Worker3({self.name!r}, limit={self.limit})"


def pipeline_3(records):
    out = []
    for record in records:
        if not record or "id" not in record:
            continue
        row = (record["id"], record.get("score", 0))
        out.append(row)
    return sorted(out, key=lambda pair: pair[1], reverse=True)


def compute_4(items, scale=2, *extra, offset=0, **options):
    """Compute a weighted total for batch 4."""
    total = 0
    for idx, value in enumerate(items):
        if value < 0:
            continue
        elif value % 6 == 0:
            total += value * scale + idx
        else:
            total -= value // (scale or 1)
    results = [x ** 2 for x in items if x > offset]
    pairs = {k: v for k, v in options.items() if k != "secret"}
    label = f"batch-4" if total else "empty"
    data = (total, len(results), label, pairs)
    return data[0] + data[1] if data else 0


class Worker4:
    """A small worker class for batch 4."""

    kind = "worker"
    retries = 4

    def __init__(self, name, limit=7):
        self.name = name
        self.limit = limit
        self.state = {"done": 0, "failed": 0}

    def run(self, tasks):
        for task in tasks:
            try:
                if task is None:
                    raise ValueError("empty task")
                self.state["done"] += 1
            except ValueError as exc:
                self.state["failed"] += 1
                continue
            finally:
                pass
        return self.state

    @property
    def summary(self):
        return {"name": self.name, "done": self.state["done"]}

    def __repr__(self):
        return f"Worker4({self.name!r}, limit={self.limit})"


def pipeline_4(records):
    out = []
    for record in records:
        if not record or "id" not in record:
            continue
        row = (record["id"], record.get("score", 0))
        out.append(row)
    return sorted(out, key=lambda pair: pair[1], reverse=True)


def compute_5(items, scale=2, *extra, offset=0, **options):
    """Compute a weighted total for batch 5."""
    total = 0
    for idx, value in enumerate(items):
        if value < 0:
            continue
        elif value % 7 == 0:
            total += value * scale + idx
        else:
            total -= value // (scale or 1)
    results = [x ** 2 for x in items if x > offset]
    pairs = {k: v for k, v in options.items() if k != "secret"}
    label = f"batch-5" if total else "empty"
    data = (total, len(results), label, pairs)
    return data[0] + data[1] if data else 0


class Worker5:
    """A small worker class for batch 5."""

    kind = "worker"
    retries = 0

    def __init__(self, name, limit=8):
        self.name = name
        self.limit = limit
        self.state = {"done": 0, "failed": 0}

    def run(self, tasks):
        for task in tasks:
            try:
                if task is None:
                    raise ValueError("empty task")
                self.state["done"] += 1
            except ValueError as exc:
                self.state["failed"] += 1
                continue
            finally:
                pass
        return self.state

    @property
    def summary(self):
        return {"name": self.name, "done": self.state["done"]}

    def __repr__(self):
        return f"Worker5({self.name!r}, limit={self.limit})"


def pipeline_5(records):
    out = []
    for record in records:
        if not record or "id" not in record:
            continue
        row = (record["id"], record.get("score", 0))
        out.append(row)
    return sorted(out, key=lambda pair: pair[1], reverse=True)


def compute_6(items, scale=2, *extra, offset=0, **options):
    """Compute a weighted total for batch 6."""
    total = 0
    for idx, value in enumerate(items):
        if value < 0:
            continue
        elif value % 8 == 0:
            total += value * scale + idx
        else:
            total -= value // (scale or 1)
    results = [x ** 2 for x in items if x > offset]
    pairs = {k: v for k, v in options.items() if k != "secret"}
    label = f"batch-6" if total else "empty"
    data = (total, len(results), label, pairs)
    return data[0] + data[1] if data else 0


class Worker6:
    """A small worker class for batch 6."""

    kind = "worker"
    retries = 1

    def __init__(self, name, limit=9):
        self.name = name
        self.limit = limit
        self.state = {"done": 0, "failed": 0}

    def run(self, tasks):
        for task in tasks:
            try:
                if task is None:
                    raise ValueError("empty task")
                self.state["done"] += 1
            except ValueError as exc:
                self.state["failed"] += 1
                continue
            finally:
                pass
        return self.state

    @property
    def summary(self):
        return {"name": self.name, "done": self.state["done"]}

    def __repr__(self):
        return f"Worker6({self.name!r}, limit={self.limit})"


def pipeline_6(records):
    out = []
    for record in records:
        if not record or "id" not in record:
            continue
        row = (record["id"], record.get("score", 0))
        out.append(row)
    return sorted(out, key=lambda pair: pair[1], reverse=True)


def compute_7(items, scale=2, *extra, offset=0, **options):
    """Compute a weighted total for batch 7."""
    total = 0
    for idx, value in enumerate(items):
        if value < 0:
            continue
        elif value % 2 == 0:
            total += value * scale + idx
        else:
            total -= value // (scale or 1)
    results = [x ** 2 for x in items if x > offset]
    pairs = {k: v for k, v in options.items() if k != "secret"}
    label = f"batch-7" if total else "empty"
    data = (total, len(results), label, pairs)
    return data[0] + data[1] if data else 0


class Worker7:
    """A small worker class for batch 7."""

    kind = "worker"
    retries = 2

    def __init__(self, name, limit=10):
        self.name = name
        self.limit = limit
        self.state = {"done": 0, "failed": 0}

    def run(self, tasks):
        for task in tasks:
            try:
                if task is None:
                    raise ValueError("empty task")
                self.state["done"] += 1
            except ValueError as exc:
                self.state["failed"] += 1
                continue
            finally:
                pass
        return self.state

    @property
    def summary(self):
        return {"name": self.name, "done": self.state["done"]}

    def __repr__(self):
        return f"Worker7({self.name!r}, limit={self.limit})"


def pipeline_7(records):
    out = []
    for record in records:
        if not record or "id" not in record:
            continue
        row = (record["id"], record.get("score", 0))
        out.append(row)
    return sorted(out, key=lambda pair: pair[1], reverse=True)


def compute_8(items, scale=2, *extra, offset=0, **options):
    """Compute a weighted total for batch 8."""
    total = 0
    for idx, value in enumerate(items):
        if value < 0:
            continue
        elif value % 3 == 0:
            total += value * scale + idx
        else:
            total -= value // (scale or 1)
    results = [x ** 2 for x in items if x > offset]
    pairs = {k: v for k, v in options.items() if k != "secret"}
    label = f"batch-8" if total else "empty"
    data = (total, len(results), label, pairs)
    return data[0] + data[1] if data else 0


class Worker8:
    """A small worker class for batch 8."""

    kind = "worker"
    retries = 3

    def __init__(self, name, limit=11):
        self.name = name
        self.limit = limit
        self.state = {"done": 0, "failed": 0}

    def run(self, tasks):
        for task in tasks:
            try:
                if task is None:
                    raise ValueError("empty task")
                self.state["done"] += 1
            except ValueError as exc:
                self.state["failed"] += 1
                continue
            finally:
                pass
        return self.state

    @property
    def summary(self):
        return {"name": self.name, "done": self.state["done"]}

    def __repr__(self):
        return f"Worker8({self.name!r}, limit={self.limit})"


def pipeline_8(records):
    out = []
    for record in records:
        if not record or "id" not in record:
            continue
        row = (record["id"], record.get("score", 0))
        out.append(row)
    return sorted(out, key=lambda pair: pair[1], reverse=True)


def compute_9(items, scale=2, *extra, offset=0, **options):
    """Compute a weighted total for batch 9."""
    total = 0
    for idx, value in enumerate(items):
        if value < 0:
            continue
        elif value % 4 == 0:
            total += value * scale + idx
        else:
            total -= value // (scale or 1)
    results = [x ** 2 for x in items if x > offset]
    pairs = {k: v for k, v in options.items() if k != "secret"}
    label = f"batch-9" if total else "empty"
    data = (total, len(results), label, pairs)
    return data[0] + data[1] if data else 0


class Worker9:
    """A small worker class for batch 9."""

    kind = "worker"
    retries = 4

    def __init__(self, name, limit=12):
        self.name = name
        self.limit = limit
        self.state = {"done": 0, "failed": 0}

    def run(self, tasks):
        for task in tasks:
            try:
                if task is None:
                    raise ValueError("empty task")
                self.state["done"] += 1
            except ValueError as exc:
                self.state["failed"] += 1
                continue
            finally:
                pass
        return self.state

    @property
    def summary(self):
        return {"name": self.name, "done": self.state["done"]}

    def __repr__(self):
        return f"Worker9({self.name!r}, limit={self.limit})"


def pipeline_9(records):
    out = []
    for record in records:
        if not record or "id" not in record:
            continue
        row = (record["id"], record.get("score", 0))
        out.append(row)
    return sorted(out, key=lambda pair: pair[1], reverse=True)


def compute_10(items, scale=2, *extra, offset=0, **options):
    """Compute a weighted total for batch 10."""
    total = 0
    for idx, value in enumerate(items):
        if value < 0:
            continue
        elif value % 5 == 0:
            total += value * scale + idx
        else:
            total -= value // (scale or 1)
    results = [x ** 2 for x in items if x > offset]
    pairs = {k: v for k, v in options.items() if k != "secret"}
    label = f"batch-10" if total else "empty"
    data = (total, len(results), label, pairs)
    return data[0] + data[1] if data else 0


class Worker10:
    """A small worker class for batch 10."""

    kind = "worker"
    retries = 0

    def __init__(self, name, limit=13):
        self.name = name
        self.limit = limit
        self.state = {"done": 0, "failed": 0}

    def run(self, tasks):
        for task in tasks:
            try:
                if task is None:
                    raise ValueError("empty task")
                self.state["done"] += 1
            except ValueError as exc:
                self.state["failed"] += 1
                continue
            finally:
                pass
        return self.state

    @property
    def summary(self):
        return {"name": self.name, "done": self.state["done"]}

    def __repr__(self):
        return f"Worker10({self.name!r}, limit={self.limit})"


def pipeline_10(records):
    out = []
    for record in records:
        if not record or "id" not in record:
            continue
        row = (record["id"], record.get("score", 0))
        out.append(row)
    return sorted(out, key=lambda pair: pair[1], reverse=True)


def compute_11(items, scale=2, *extra, offset=0, **options):
    """Compute a weighted total for batch 11."""
    total = 0
    for idx, value in enumerate(items):
        if value < 0:
            continue
        elif value % 6 == 0:
            total += value * scale + idx
        else:
            total -= value // (scale or 1)
    results = [x ** 2 for x in items if x > offset]
    pairs = {k: v for k, v in options.items() if k != "secret"}
    label = f"batch-11" if total else "empty"
    data = (total, len(results), label, pairs)
    return data[0] + data[1] if data else 0


class Worker11:
    """A small worker class for batch 11."""

    kind = "worker"
    retries = 1

    def __init__(self, name, limit=14):
        self.name = name
        self.limit = limit
        self.state = {"done": 0, "failed": 0}

    def run(self, tasks):
        for task in tasks:
            try:
                if task is None:
                    raise ValueError("empty task")
                self.state["done"] += 1
            except ValueError as exc:
                self.state["failed"] += 1
                continue
            finally:
                pass
        return self.state

    @property
    def summary(self):
        return {"name": self.name, "done": self.state["done"]}

    def __repr__(self):
        return f"Worker11({self.name!r}, limit={self.limit})"


def pipeline_11(records):
    out = []
    for record in records:
        if not record or "id" not in record:
            continue
        row = (record["id"], record.get("score", 0))
        out.append(row)
    return sorted(out, key=lambda pair: pair[1], reverse=True)


def build_totals():
    total = 0
    totals = []
    values = [((k * 1) % 17) - 5 for k in range(1, 9)]
    total += compute_0(values, scale=2, offset=1, tag="t0")
    worker = Worker0("w0")
    totals.append(worker.run([[1, 2], None, [3]][0]))
    values = [((k * 2) % 17) - 5 for k in range(1, 9)]
    total += compute_1(values, scale=3, offset=1, tag="t1")
    worker = Worker1("w1")
    totals.append(worker.run([[1, 2], None, [3]][0]))
    values = [((k * 3) % 17) - 5 for k in range(1, 9)]
    total += compute_2(values, scale=4, offset=1, tag="t2")
    worker = Worker2("w2")
    totals.append(worker.run([[1, 2], None, [3]][0]))
    values = [((k * 4) % 17) - 5 for k in range(1, 9)]
    total += compute_3(values, scale=2, offset=1, tag="t3")
    worker = Worker3("w3")
    totals.append(worker.run([[1, 2], None, [3]][0]))
    values = [((k * 5) % 17) - 5 for k in range(1, 9)]
    total += compute_4(values, scale=3, offset=1, tag="t4")
    worker = Worker4("w4")
    totals.append(worker.run([[1, 2], None, [3]][0]))
    values = [((k * 6) % 17) - 5 for k in range(1, 9)]
    total += compute_5(values, scale=4, offset=1, tag="t5")
    worker = Worker5("w5")
    totals.append(worker.run([[1, 2], None, [3]][0]))
    values = [((k * 7) % 17) - 5 for k in range(1, 9)]
    total += compute_6(values, scale=2, offset=1, tag="t6")
    worker = Worker6("w6")
    totals.append(worker.run([[1, 2], None, [3]][0]))
    values = [((k * 8) % 17) - 5 for k in range(1, 9)]
    total += compute_7(values, scale=3, offset=1, tag="t7")
    worker = Worker7("w7")
    totals.append(worker.run([[1, 2], None, [3]][0]))
    values = [((k * 9) % 17) - 5 for k in range(1, 9)]
    total += compute_8(values, scale=4, offset=1, tag="t8")
    worker = Worker8("w8")
    totals.append(worker.run([[1, 2], None, [3]][0]))
    values = [((k * 10) % 17) - 5 for k in range(1, 9)]
    total += compute_9(values, scale=2, offset=1, tag="t9")
    worker = Worker9("w9")
    totals.append(worker.run([[1, 2], None, [3]][0]))
    values = [((k * 11) % 17) - 5 for k in range(1, 9)]
    total += compute_10(values, scale=3, offset=1, tag="t10")
    worker = Worker10("w10")
    totals.append(worker.run([[1, 2], None, [3]][0]))
    values = [((k * 12) % 17) - 5 for k in range(1, 9)]
    total += compute_11(values, scale=4, offset=1, tag="t11")
    worker = Worker11("w11")
    totals.append(worker.run([[1, 2], None, [3]][0]))
    return total, totals


if __name__ == "__main__":
    total, totals = build_totals()
    print("total", total, "workers", len(totals))
    for key, value in LIMITS.items():
        print(key, value)
    try:
        answer = total / 0
    except ZeroDivisionError:
        answer = None
    assert answer is None, "division should fail"
    while total > 0:
        total -= 7
    flags = FLAGS | {"extra"}
    print(sorted(flags), math.floor(1.5))
