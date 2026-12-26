"""Classes, inheritance-free composition, properties and operators."""
from dataclasses import dataclass

BASE = 10


@dataclass
class Point:
    x: float = 0.0
    y: float = 0.0

    def length(self):
        return (self.x ** 2 + self.y ** 2) ** 0.5

    def __repr__(self):
        return f"Point({self.x}, {self.y})"


class Stack:
    """A tiny list-backed stack."""

    def __init__(self, *items):
        self.items = list(items)

    def push(self, item):
        self.items.append(item)
        return self

    def pop(self):
        if not self.items:
            raise IndexError("pop from empty stack")
        return self.items.pop()

    @property
    def size(self):
        return len(self.items)

    def __len__(self):
        return len(self.items)

    def __getitem__(self, index):
        return self.items[index]

    @staticmethod
    def empty():
        return Stack()

    @classmethod
    def from_list(cls, values):
        return cls(*values)


class Registry(dict):
    level = 1

    def add(self, name, value=0, **meta):
        self[name] = value
        return self


def make_registry():
    reg = Registry()
    reg.add("a", 1)
    reg.add("b", value=2, tag="x")
    return reg
