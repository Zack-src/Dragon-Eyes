export async function register(db, name, email) {
    const taken = await db.query('SELECT 1 FROM "user" WHERE lower(username) = lower($1)', [name]);
    if (taken.rowCount) return false;
    await db.query('INSERT INTO "user" (username, email) VALUES ($1, $2)', [name, email]);
    return true;
}

export async function addTag(db, label, owner) {
    const found = await db.query('SELECT id FROM tag WHERE label = $1 AND owner = $2', [label, owner]);
    if (!found.rowCount) await db.query('INSERT INTO tag (label, owner) VALUES ($1, $2)', [label, owner]);
}
