CREATE TABLE [dbo].[users] ([id] INT PRIMARY KEY, [name] NVARCHAR(50), [seen] DATETIME);
CREATE TABLE orders (id INT, id_user INT, total INT, CONSTRAINT pk PRIMARY KEY (id));
