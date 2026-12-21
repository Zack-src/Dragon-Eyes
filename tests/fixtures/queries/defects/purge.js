const db = require("./db");

async function closeSession(id) {
    await db.query("DELETE FROM [dbo].[user_session]", {id});
}

async function renameUser(id, name) {
    const sql = `UPDATE users SET name = @name, seen = (SELECT max(at) FROM visits WHERE id = @id)`;
    await db.query(sql, {id, name});
}

module.exports = {closeSession, renameUser};
