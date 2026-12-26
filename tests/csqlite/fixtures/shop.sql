-- Fixture database used by the csqlite integration tests.
CREATE TABLE customers (
  id INTEGER PRIMARY KEY,
  name TEXT NOT NULL,
  city TEXT,
  tier TEXT DEFAULT 'basic'
);
CREATE TABLE orders (
  id INTEGER PRIMARY KEY,
  customer_id INTEGER NOT NULL,
  amount REAL NOT NULL,
  status TEXT DEFAULT 'open'
);
CREATE TABLE products (
  sku TEXT PRIMARY KEY,
  title TEXT NOT NULL,
  price REAL,
  stock INTEGER DEFAULT 0
);
CREATE INDEX idx_orders_customer ON orders(customer_id);
CREATE INDEX idx_orders_status ON orders(status);
CREATE INDEX idx_products_price ON products(price);
INSERT INTO customers (name, city, tier) VALUES
  ('Ada', 'London', 'gold'),
  ('Grace', 'New York', 'gold'),
  ('Linus', 'Helsinki', 'basic'),
  ('Margaret', 'New York', 'silver'),
  ('Ken', 'London', NULL);
INSERT INTO orders (customer_id, amount, status) VALUES
  (1, 120.5, 'shipped'), (1, 80.0, 'open'), (2, 250.0, 'shipped'), (2, 40.25, 'open'),
  (3, 15.0, 'cancelled'), (3, 60.0, 'open'), (4, 99.99, 'shipped'), (4, 12.5, 'open'),
  (1, 33.0, 'open');
INSERT INTO products (sku, title, price, stock) VALUES
  ('A-1', 'Keyboard', 59.0, 12), ('A-2', 'Mouse', 25.0, 40), ('B-1', 'Monitor', 220.0, 5), ('B-2', 'Cable', 9.5, 100);
