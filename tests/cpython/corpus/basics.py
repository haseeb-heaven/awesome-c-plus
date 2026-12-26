# Basic literals, operators and simple statements
x = 1
y = 2.5
z = "hello"
flag = True
nothing = None
big = 1_000_000
hexv = 0xFF
bins = 0b1010_1010
octv = 0o755
sci = 1.5e-3

total = x + y * 2 - 3 / 4
power = 2 ** 10
floordiv = 17 // 5
modulo = 17 % 5
shifted = (1 << 4) | (3 >> 1)
masked = 0xFF & ~0x0F ^ 0x01

text = "a" + 'b' + """c
multi-line"""
flag = not flag
both = flag and total > 0 or nothing is None
contained = "a" in text and "z" not in text
counter = 0
counter += 1
counter -= 2
counter *= 3
counter //= 2
d = {"k": 1, "nested": {"m": [1, 2, 3]}}
d["k"] = d.get("k", 0) + 1
pair = (1, 2)
single = (5,)
lst = [1, 2, 3, 4]
lst[0] = 10
lst[1:3] = [20, 30]
empty_tuple = ()
empty_list = []
empty_set = set()
empty_dict = {}
del lst[0]
assert total != 0, "total must not be zero"
