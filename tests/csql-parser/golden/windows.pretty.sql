SELECT id, emp_id, amount, row_number() OVER (PARTITION BY emp_id ORDER BY amount DESC) AS rn
FROM orders;
SELECT id, sum(amount) OVER (ORDER BY id ROWS BETWEEN 1 PRECEDING AND CURRENT ROW) AS running
FROM orders;
SELECT id, avg(amount) OVER (w) AS avg_amount
FROM orders
WINDOW w AS (PARTITION BY emp_id ORDER BY id RANGE BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW);
SELECT id, lag(amount, 1, 0) OVER (ORDER BY id) AS prev, lead(amount) OVER (ORDER BY id) AS next
FROM orders;
SELECT id, first_value(amount) OVER (PARTITION BY emp_id ORDER BY id) AS first, last_value(amount) OVER (PARTITION BY emp_id ORDER BY id ROWS BETWEEN UNBOUNDED PRECEDING AND UNBOUNDED FOLLOWING) AS last
FROM orders;
SELECT id, count(*) OVER () AS total, sum(amount) OVER (PARTITION BY status) AS by_status
FROM orders;
SELECT id, rank() OVER (ORDER BY amount DESC NULLS LAST) AS rk
FROM orders;
SELECT id, amount, sum(amount) OVER (ORDER BY id GROUPS BETWEEN 1 PRECEDING AND 1 FOLLOWING EXCLUDE CURRENT ROW) AS grouped_sum
FROM orders;
