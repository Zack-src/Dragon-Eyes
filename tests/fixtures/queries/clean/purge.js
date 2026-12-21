const db = require("./db");

async function closeSession(id, filter) {
    await db.query("DELETE FROM user_session WHERE id_user = @id", {id});
    await db.query("DELETE FROM user_session" + filter);
    await db.query(`DELETE FROM user_session ${filter}`);
    await db.query("DELETE FROM #wanted");
    await db.query("DELETE FROM @wanted");
    await db.query("DELETE FROM import_staging");
    await db.query(`UPDATE labels SET name = 'x' ${filter}`);
    await db.query("UPDATE [L] SET [L].[type] = [R].[type] FROM list AS [L] JOIN retype AS [R] ON [R].[id] = [L].[id]");
    let sql = "UPDATE users SET seen = 1";
    if (id) sql += " WHERE id = @id";
    await db.query(sql, {id});
    showMessage("Delete from favorites");
}

async function clearAllSessions() {
    await db.query("DELETE FROM user_session");
}

module.exports = {closeSession, clearAllSessions};
