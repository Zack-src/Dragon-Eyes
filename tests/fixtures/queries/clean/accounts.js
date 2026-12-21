const db = require("./db");

async function createOrder(client, id) {
    await client.query("INSERT INTO orders (id) VALUES (@id)", {id});
    await client.query("INSERT INTO order_lines (order_id) VALUES (@id)", {id});
}

async function upsert(id, exists) {
    if (exists) {
        await db.query("UPDATE user_session SET seen = 1 WHERE id_user = @id", {id});
    } else {
        await db.query("INSERT INTO user_session (id_user) VALUES (@id)", {id});
    }
}

async function unrelated(id) {
    await db.query("UPDATE users SET seen = 1 WHERE id = @id", {id});
    await db.query("INSERT INTO audit (message) VALUES (@id)", {id});
}

module.exports = {createOrder, upsert, unrelated};
