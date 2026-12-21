const newCode = (bytes) => bytes.map((b) => 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789'[b & 31]).join('');

export async function createCodes(db, bytes) {
    await db.query('INSERT INTO voucher (code_hash) VALUES ($1)', [sha256(newCode(bytes))]);
}
export async function redeem(db, req) {
    const code = req.body.code.toUpperCase();
    await db.query('UPDATE voucher SET used = true WHERE code_hash = $1', [sha256(code)]);
}
