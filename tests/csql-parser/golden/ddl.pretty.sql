CREATE TABLE items (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  sku TEXT NOT NULL UNIQUE,
  qty INTEGER DEFAULT 0 CHECK (qty >= 0),
  price DECIMAL(10, 2),
  note VARCHAR(255) COLLATE NOCASE
);
CREATE TABLE IF NOT EXISTS orders (
  id BIGINT PRIMARY KEY,
  customer_id INTEGER REFERENCES customers (id) ON DELETE CASCADE ON UPDATE SET NULL,
  total DOUBLE PRECISION,
  created_at TIMESTAMP WITH TIME ZONE DEFAULT CURRENT_TIMESTAMP,
  CONSTRAINT orders_total_positive CHECK (total >= 0),
  FOREIGN KEY (customer_id) REFERENCES customers (id),
  UNIQUE (id, customer_id)
);
CREATE TEMP TABLE tmp
AS SELECT id
FROM items
WHERE qty > 0;
CREATE VIEW active_items (id, sku)
AS SELECT id, sku
FROM items
WHERE qty > 0;
CREATE OR REPLACE VIEW v
AS SELECT 1 AS one;
CREATE UNIQUE INDEX IF NOT EXISTS idx_items_sku ON items (sku);
CREATE INDEX idx_items_qty ON items (qty DESC, price) WHERE qty > 0;
DROP TABLE IF EXISTS old_items;
DROP VIEW IF EXISTS active_items;
DROP INDEX IF EXISTS idx_items_qty;
ALTER TABLE items
ADD COLUMN color TEXT DEFAULT 'red';
ALTER TABLE items
RENAME COLUMN color TO colour;
ALTER TABLE items
RENAME TO products;
ALTER TABLE products
DROP COLUMN colour;
CREATE SCHEMA IF NOT EXISTS analytics;
CREATE SEQUENCE IF NOT EXISTS seq_items;
TRUNCATE TABLE staging;
PRAGMA foreign_keys=ON;
PRAGMA table_info='items';
ATTACH 'other.db' AS other;
DETACH other;
