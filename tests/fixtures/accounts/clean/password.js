export async function askReset(db, id, hash) {
    await db.query("INSERT INTO user_token (id_user, type, token_hash) VALUES ($1, 'password_reset', $2)", [id, hash]);
}
export async function changePassword(db, req, hash) {
    await db.query('UPDATE account SET password_hash = $2 WHERE id = $1', [req.user.id, hash]);
    await db.query('DELETE FROM user_token WHERE id_user = $1', [req.user.id]);
}
export async function closeAccount(db, id) {
    await db.query("UPDATE account SET password_hash = '!' WHERE id = $1", [id]);
}
