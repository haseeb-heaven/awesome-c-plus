SELECT id, name, salary
FROM employees
WHERE dept_id = 1
ORDER BY salary DESC;
SELECT d.name AS dept, count(*) AS n
FROM employees AS e
JOIN departments AS d ON d.id = e.dept_id
GROUP BY d.name
HAVING count(*) > 1;
SELECT e.name, m.name AS manager
FROM employees AS e
LEFT JOIN employees AS m ON m.id = e.manager_id;
SELECT *
FROM orders
WHERE id IN (SELECT order_id FROM items WHERE qty > 2) AND status NOT IN ('cancelled');
SELECT o.id, (SELECT count(*) FROM items AS i WHERE i.order_id = o.id) AS n_items
FROM orders AS o;
SELECT 1
UNION ALL
SELECT 2
UNION
SELECT 3
ORDER BY 1
LIMIT 2;
SELECT a
FROM t
EXCEPT
SELECT a
FROM u;
SELECT *
FROM (
  SELECT id, amount
  FROM orders
  WHERE amount > 10
) AS big
WHERE big.id > 1
ORDER BY big.id;
SELECT o.id, CASE WHEN o.amount > 50 THEN 'large' ELSE 'small' END AS size
FROM orders AS o;
