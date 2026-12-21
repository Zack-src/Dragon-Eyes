const db = require("./db");

async function ordersOfUsers(users) {
    const result = [];
    for (const user of users) {
        result.push(await db.query("SELECT id, total FROM orders WHERE id_user = @id", {id: user.id}));
    }
    return result;
}

async function names(ids) {
    const sql = "SELECT name FROM users WHERE id = ?";
    return Promise.all(ids.map((id) => db.query(sql, [id])));
}

module.exports = {ordersOfUsers, names};
