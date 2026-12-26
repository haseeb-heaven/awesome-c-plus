# cduck benchmark results

Measured on this Apple Silicon MacBook Pro (arm64), `cduck 1.0.0` release build (`c+ 0.3.3-alpha`), arm · macOS 27.2.1 · Python 3.15.3.

## Method

- Dataset generated deterministically (seed 42) by `benchmarks/cduck/bench.py`: `orders` 200,000 rows (8.6 MB CSV), `customers` 20,000 rows (0.6 MB CSV).
- **cduck**: one fresh CLI process per query (`cduck -F csv <SQL>`), median of 3 runs. Time covers CSV parsing + the full query + CSV output formatting.
- **SQLite 3.54** (Python `sqlite3`, in-memory): CSVs loaded once into typed tables (load 6971 ms, excluded from query time), median of 3 runs.
- **DuckDB** (Python module): CSVs loaded once into tables (load 268 ms, excluded), median of 3 runs.
- Ratios are cduck time divided by baseline time; values above 1.0 mean cduck is slower.

## Results

| Query | cduck median (ms) | SQLite median (ms) | vs SQLite | DuckDB median (ms) | vs DuckDB |
| --- | ---: | ---: | ---: | ---: | ---: |
| `filter_count` | 279.0 | 13.3 | 21.04x | 0.9 | 310.61x slower |
| `agg_group` | 360.0 | 155.7 | 2.31x | 22.8 | 15.77x slower |
| `agg_having_limit` | 304.3 | 150.6 | 2.02x | 43.5 | 6.99x slower |
| `join_agg` | 389.6 | 852.7 | 0.46x | 20.5 | 19.03x slower |
| `window_rank` | 486.2 | 77.8 | 6.25x | 6.5 | 74.45x slower |
| `distinct_sort` | 455.0 | 455.2 | 1.00x | 14.3 | 31.92x slower |

Ingestion baseline: `SELECT COUNT(*) FROM orders` takes **252.5 ms** in cduck (min 227.9, max 332.7 ms), which bounds how fast any query can be since the CSV is parsed per process.

## Queries

```sql
-- filter_count
SELECT COUNT(*) AS n FROM orders WHERE quantity > 10 AND price > 100;

-- agg_group
SELECT region, COUNT(*) AS n, SUM(quantity * price) AS revenue, AVG(price) AS avg_price FROM orders GROUP BY region ORDER BY revenue DESC;

-- agg_having_limit
SELECT cust_id, COUNT(*) AS n, SUM(quantity * price) AS spent FROM orders GROUP BY cust_id HAVING COUNT(*) >= 10 ORDER BY spent DESC LIMIT 10;

-- join_agg
SELECT c.segment, COUNT(*) AS n, SUM(o.quantity * o.price) AS revenue FROM orders o JOIN customers c ON o.cust_id = c.cust_id WHERE c.signup_year >= 2020 GROUP BY c.segment ORDER BY c.segment;

-- window_rank
SELECT order_id, cust_id, ROW_NUMBER() OVER (PARTITION BY cust_id ORDER BY price DESC, order_id) AS rn FROM orders WHERE quantity > 15 ORDER BY order_id LIMIT 20;

-- distinct_sort
SELECT DISTINCT region, product FROM orders ORDER BY region, product;

```

## Notes

- cduck is a from-scratch columnar engine that parses CSV text on every CLI invocation; SQLite and DuckDB are mature engines with decades of optimisation. When cduck is behind, the table says it is slower, and the multiple shows by how much.
- Add `-F json` or leave the default table format for different output costs; the benchmark uses CSV output for all three.
- `window_rank` sorts the filtered rows with a stable comparison per window partition; the limit is applied after the window pass.
- Reproduce with `python3 benchmarks/cduck/bench.py --write` (add DuckDB with `pip install duckdb` in the same interpreter).
