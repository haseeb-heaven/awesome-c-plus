"""Comprehensions, lambdas, slicing and expression forms."""
nums = list(range(12))
squares = [n * n for n in nums]
evens = [n for n in nums if n % 2 == 0]
pairs = [(a, b) for a in range(3) for b in range(3) if a != b]
nested = [[row[i] for row in [[1, 2], [3, 4]]] for i in range(2)]
mapping = {n: n ** 2 for n in nums if n < 5}
unique = {n % 4 for n in nums}
gen = (n * 2 for n in nums if n > 2)
combo = [x for pair in pairs for x in pair]
lambdas = sorted(nums, key=lambda n: -n)
scaled = list(map(lambda v: v + 1, filter(lambda v: v % 2, nums)))
chooser = lambda a, b=1, *rest, **kw: a if a > b else b
minimum = min(nums, default=0)
tri = nums[::-1]
window = nums[2:8:2]
last = nums[-1]
first_three = nums[:3]
matrix = [[1, 2], [3, 4]]
cell = matrix[0][1]
flag = (nums[0] < 0) if nums else True
value = None
if (n := len(nums)) > 10:
    value = n
total = sum(x for x in nums if x)
joined = [y for x in pairs if x for y in x if y]
literal_set = {1, 2, 3}
base_dict = {"b": 2}
literal_dict = {"a": 1, **base_dict}
unpacked = [*nums[:2], *range(3)]
d = {**literal_dict, "c": 3}
assert all(x >= 0 for x in nums)
