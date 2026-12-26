-- cdbstudio sample: a tiny storefront database.
-- Create it with:
--   cdbstudio --db shop.db --create -q "$(cat samples/shop.sql)"
CREATE TABLE customers(
  id INTEGER PRIMARY KEY,
  name TEXT NOT NULL,
  email TEXT,
  city TEXT,
  joined TEXT
);
CREATE TABLE orders(
  id INTEGER PRIMARY KEY,
  customer_id INTEGER REFERENCES customers(id),
  product TEXT,
  qty INTEGER,
  total REAL,
  status TEXT
);
CREATE TABLE products(
  sku TEXT PRIMARY KEY,
  name TEXT NOT NULL,
  price REAL,
  stock INTEGER,
  category TEXT
);
INSERT INTO customers(name, email, city, joined) VALUES
  ('Ada Lovelace', 'ada@example.com', 'London', '2024-01-12'),
  ('Linus Torvalds', 'linus@example.com', 'Portland', '2024-02-03'),
  ('Grace Hopper', 'grace@example.com', 'New York', '2024-03-21'),
  ('Margaret Hamilton', 'margaret@example.com', 'Boston', '2024-04-15');
INSERT INTO orders(customer_id, product, qty, total, status) VALUES
  (1, 'Widget Pro', 3, 59.97, 'paid'),
  (1, 'Gadget Mini', 1, 19.99, 'paid'),
  (2, 'Widget Pro', 10, 199.90, 'pending'),
  (3, 'Sensor Kit', 2, 89.50, 'shipped'),
  (4, 'Gadget Mini', 5, 99.95, 'paid');
INSERT INTO products(sku, name, price, stock, category) VALUES
  ('WDG-PRO', 'Widget Pro', 19.99, 120, 'widgets'),
  ('GDG-MIN', 'Gadget Mini', 19.99, 64, 'gadgets'),
  ('SNS-KIT', 'Sensor Kit', 44.75, 18, 'sensors');
