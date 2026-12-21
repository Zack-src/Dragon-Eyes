const db = require("./db");

async function addUser(id, name) {
    await db.query("INSERT INTO [dbo].[users] ([id], [full_name]) VALUES (@id, @name)", {id, name});
}

async function pay(id, amount) {
    await db.query("UPDATE orders SET amount = @amount WHERE id = @id", {id, amount});
}

module.exports = {addUser, pay};
