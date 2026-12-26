WITH recent AS (
  SELECT id, total
  FROM orders
  WHERE created_at > '2026-01-01'
)
SELECT count(*)
FROM recent;
WITH RECURSIVE cnt (x) AS (
  SELECT 1
  UNION ALL
  SELECT x + 1
  FROM cnt
  WHERE x < 10
)
SELECT x
FROM cnt;
WITH a AS (
  SELECT 1 AS x
),
b AS (
  SELECT 2 AS y
)
SELECT x, y
FROM a
CROSS JOIN b;
WITH totals AS MATERIALIZED (
  SELECT emp_id, sum(amount) AS total
  FROM orders
  GROUP BY emp_id
),
ranked AS NOT MATERIALIZED (
  SELECT emp_id, rank() OVER (ORDER BY total DESC) AS rk
  FROM totals
)
SELECT *
FROM ranked;
WITH moved AS (
  SELECT id
  FROM orders
  WHERE status = 'open'
)
UPDATE orders
SET status = 'closed'
WHERE id IN (SELECT id FROM moved)
RETURNING id;
WITH gone AS (
  SELECT id
  FROM tags
  WHERE tag = 'spam'
)
DELETE FROM tags
WHERE id IN (SELECT id FROM gone);
WITH seed (a, b) AS (
  VALUES (1, 2), (3, 4)
)
INSERT INTO pairs
SELECT a, b
FROM seed;
