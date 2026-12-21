const db = require("./db");

async function createOrder(id, item) {
    await db.query("INSERT INTO orders (id, id_user) VALUES (@id, 1)", {id});
    await db.query("INSERT INTO order_lines (order_id, item) VALUES (@id, @item)", {id, item});
}

async function replaceSession(id, token) {
    await db.query("DELETE FROM user_session WHERE id_user = @id", {id});
    await db.query("INSERT INTO user_session (id_user, token) VALUES (@id, @token)", {id, token});
}

module.exports = {createOrder, replaceSession};
