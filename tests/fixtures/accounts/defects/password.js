export async function askReset(db, id, hash) {
    await db.query("INSERT INTO user_token (id_user, type, token_hash) VALUES ($1, 'password_reset', $2)", [id, hash]);
}
export async function useReset(db, token, hash) {
    const t = await db.query('UPDATE user_token SET date_used = now() WHERE token_hash = $1 RETURNING id_user', [token]);
    await db.query('UPDATE account SET password_hash = $2 WHERE id = $1', [t.id_user, hash]);
}
export async function changePassword(db, req, hash) {
    await db.query('UPDATE account SET password_hash = $2 WHERE id = $1', [req.user.id, hash]);
}
