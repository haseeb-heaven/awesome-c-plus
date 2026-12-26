SELECT 1 + 2 * 3, (1 + 2) * 3, 10 % 3, -5, +4, ~1, 1 << 2, 8 >> 1, 6 & 3, 6 | 3, 2 || 3;
SELECT 'a' || 'b', 'it''s', 0x1F, 1.5e-3, .5, 1_000, TRUE, FALSE, NULL;
SELECT a = 1, a <> 1, a != 1, a < 1, a <= 1, a > 1, a >= 1
FROM t;
SELECT a IS NULL, a IS NOT NULL, a IS TRUE, a IS NOT FALSE, a IS DISTINCT FROM b, a IS NOT DISTINCT FROM b
FROM t;
SELECT a BETWEEN 1 AND 10, a NOT BETWEEN 2 AND 5, a BETWEEN SYMMETRIC 10 AND 1
FROM t;
SELECT a IN (1, 2, 3), a NOT IN (SELECT id FROM u)
FROM t;
SELECT a LIKE 'x%', a NOT LIKE 'y_', a ILIKE 'z%', a GLOB '*', a REGEXP '^[0-9]+$', a LIKE 'x!%' ESCAPE '!'
FROM t;
SELECT CASE WHEN a > 0 THEN 'pos' WHEN a < 0 THEN 'neg' ELSE 'zero' END, CASE a WHEN 1 THEN 'one' ELSE 'other' END
FROM t;
SELECT CAST(a AS INTEGER), TRY_CAST(b AS REAL), CAST(c AS TEXT), CAST(d AS DECIMAL(10, 2))
FROM t;
SELECT a COLLATE NOCASE, EXTRACT(YEAR FROM created_at)
FROM t;
SELECT count(*), count(DISTINCT a), sum(a) FILTER (WHERE a > 0), percentile_cont(0.5) WITHIN GROUP (ORDER BY a)
FROM t;
SELECT f(x := 1, y := 2), g(DISTINCT a, b ORDER BY c DESC)
FROM t;
SELECT EXISTS (SELECT 1 FROM u WHERE u.id = t.id), NOT EXISTS (SELECT 1 FROM u)
FROM t;
SELECT (1, 2), (1, 2) = (3, 4), a
FROM t;
SELECT *
FROM t
WHERE (a = 1 OR b = 2) AND NOT c = 3;
SELECT a -> 'key', a ->> 'key'
FROM t;
SELECT CURRENT_TIMESTAMP, CURRENT_DATE, CURRENT_TIME, CURRENT_USER
FROM t;
SELECT *
FROM t
WHERE a = ? AND b = :name AND c = @other AND d = $4 AND e = ?1;
