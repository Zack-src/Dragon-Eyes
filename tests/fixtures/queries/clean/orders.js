const db = require("./db");

async function poll(id) {
    while (true) {
        await db.query("SELECT state FROM jobs WHERE id = @id", {id});
    }
}

async function retried(id) {
    for (let attempt = 0; attempt < 3; attempt++) {
        await db.query("SELECT state FROM jobs WHERE id = @attempt", {attempt});
    }
}

async function batched(ids) {
    for (let i = 0; i < ids.length; i += 500) {
        await db.query("SELECT name FROM users WHERE id IN (@ids)", {ids: ids.slice(i, i + 500)});
    }
}

async function once(ids) {
    const rows = await db.query("SELECT id, name FROM users WHERE id IN (@ids)", {ids});
    for (const row of rows) console.log(row.name);
    for (const name of ["a", "b"]) await db.query("SELECT id FROM users WHERE name = @name", {name});
    for (const row of rows) await db.query("SELECT count(*) FROM users", {});
    return ids.map((id) => rows.get(id));
}

module.exports = {poll, retried, batched, once};
