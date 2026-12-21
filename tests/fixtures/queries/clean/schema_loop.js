const db = require("./db");

async function volumes(tables) {
    for (const table of tables) {
        await db.query(`SELECT count(*) FROM ${table} WHERE name = $1`, [table]);
    }
}

module.exports = {volumes};
