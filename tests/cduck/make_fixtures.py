#!/usr/bin/env python3
"""Regenerates the CSV/Parquet fixtures used by tests/cduck.

Only needed when fixtures change; the generated files are committed so the
test-suite itself needs nothing beyond Python's standard library. Requires
`pyarrow` for the Parquet fixtures.
"""
from pathlib import Path

HERE = Path(__file__).resolve().parent / "fixtures"
HERE.mkdir(parents=True, exist_ok=True)

EMPLOYEES = [
    (1, "Alice", "eng", 120000.0, True),
    (2, "Bob", "eng", 100000.0, True),
    (3, "Carol", "sales", 90000.0, False),
    (4, "Dan", "sales", 95000.0, True),
    (5, "Eve", "eng", None, False),
    (6, "Frank", "ops", 70000.5, True),
    (7, "Grace", "eng", 135000.0, True),
    (8, "Heidi", "sales", None, True),
    (9, "Ivan", "ops", 65000.0, False),
    (10, "Judy", "eng", 115000.0, True),
    (11, "Mallory", "sales", 88000.0, True),
    (12, "Niaj", "ops", 72000.0, False),
]

DEPARTMENTS = [
    ("eng", "Berlin", 1000000),
    ("sales", "Paris", 500000),
    ("hr", "London", 200000),
    ("ops", "Austin", 300000),
]


def write_csv(name, header, rows):
    lines = [",".join(header)]
    for row in rows:
        cells = []
        for v in row:
            if v is None:
                cells.append("")
            elif isinstance(v, bool):
                cells.append("true" if v else "false")
            elif isinstance(v, str) and ("," in v or '"' in v or "\n" in v):
                cells.append('"' + v.replace('"', '""') + '"')
            else:
                cells.append(str(v))
        lines.append(",".join(cells))
    (HERE / name).write_text("\n".join(lines) + "\n")


def main():
    write_csv("employees.csv", ["id", "name", "dept", "salary", "active"], EMPLOYEES)
    write_csv("departments.csv", ["dept", "location", "budget"], DEPARTMENTS)

    regions = ["north", "south", "east", "west"]
    products = ["widget", "gadget", "doohickey", "thingamajig"]
    sales = []
    for i in range(1, 81):
        region = regions[i % 4]
        product = products[(i * 7) % 4]
        units = (i * 13) % 50 + 1
        price = round(9.99 + ((i * 37) % 900) / 10.0, 2)
        discount = None if i % 11 == 0 else round((i % 5) * 0.05, 2)
        sales.append((i, region, product, units, price, discount))
    write_csv("sales.csv", ["id", "region", "product", "units", "price", "discount"], sales)

    try:
        import pyarrow as pa
        import pyarrow.parquet as pq
    except ImportError:
        print("pyarrow missing: Parquet fixtures not regenerated")
        return

    emp_tbl = pa.table({
        "id": pa.array([r[0] for r in EMPLOYEES], pa.int64()),
        "name": pa.array([r[1] for r in EMPLOYEES], pa.string()),
        "dept": pa.array([r[2] for r in EMPLOYEES], pa.string()),
        "salary": pa.array([r[3] for r in EMPLOYEES], pa.float64()),
        "active": pa.array([r[4] for r in EMPLOYEES], pa.bool_()),
    })
    # multiple row groups, dictionary encoding + snappy (Arrow defaults)
    pq.write_table(emp_tbl, HERE / "employees.parquet", row_group_size=5, compression="snappy", use_dictionary=True)
    # single row group, plain encoding, uncompressed
    pq.write_table(emp_tbl, HERE / "employees_plain.parquet", row_group_size=12, compression="NONE", use_dictionary=False)

    sales_tbl = pa.table({
        "id": pa.array([r[0] for r in sales], pa.int32()),
        "region": pa.array([r[1] for r in sales], pa.string()),
        "product": pa.array([r[2] for r in sales], pa.string()),
        "units": pa.array([r[3] for r in sales], pa.int32()),
        "price": pa.array([r[4] for r in sales], pa.float64()),
        "discount": pa.array([r[5] for r in sales], pa.float64()),
        "weight": pa.array([round(0.5 + (r[0] % 7) * 0.125, 3) for r in sales], pa.float32()),
    })
    pq.write_table(sales_tbl, HERE / "sales.parquet", row_group_size=25, compression="snappy", use_dictionary=True)

    # unsupported codec for the negative test
    pq.write_table(emp_tbl, HERE / "employees_gzip.parquet", compression="GZIP")
    # malformed file for the negative test
    (HERE / "bad_magic.parquet").write_bytes(b"not a parquet file at all")
    print("fixtures written to", HERE)


if __name__ == "__main__":
    main()
