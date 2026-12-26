INSERT INTO t (a, b)
VALUES (1, 'x'), (2, 'y');
INSERT OR REPLACE INTO t (id, name)
VALUES (1, 'ada');
INSERT OR IGNORE INTO t (id)
VALUES (2);
INSERT INTO t
DEFAULT VALUES;
INSERT INTO t (a)
SELECT b
FROM u
WHERE c = 1;
INSERT INTO t (id, name)
VALUES (1, 'a')
ON CONFLICT (id) DO NOTHING;
INSERT INTO t (id, name)
VALUES (1, 'a')
ON CONFLICT (id) DO UPDATE SET
  name = excluded.name WHERE excluded.name <> '';
UPDATE t
SET a = 1,
  b = b + 1
WHERE id = 3;
UPDATE t
SET (a, b) = (SELECT x, y FROM u)
WHERE id = 1;
UPDATE t
SET a = 1
FROM u
WHERE u.id = t.id
RETURNING t.a;
DELETE FROM t
WHERE id IN (SELECT id FROM u)
RETURNING *;
DELETE FROM t
USING u
WHERE t.id = u.id AND u.flag = 0;
