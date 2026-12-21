const db = require("./db");

async function save(id, name) {
    await db.query("INSERT INTO users (id, name, nickname) VALUES (@id, @name, @name)", {id, name});
    await db.query("UPDATE orders SET total = 0 WHERE id = @id", {id});
    await db.query("INSERT INTO copies (other) VALUES (@id)", {id});
    await db.query("INSERT INTO elsewhere (anything) VALUES (@id)", {id});
}

module.exports = {save};
