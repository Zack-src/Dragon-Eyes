CREATE TABLE users (id INT, name TEXT)
GO
CREATE TABLE orders (id INT, total INT, UNIQUE (id));
ALTER TABLE users ADD seen INT, nickname TEXT;
CREATE TABLE copies AS SELECT * FROM orders;
