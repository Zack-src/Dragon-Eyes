const PER_PAGE = 25;

export function list(db, { from, where = [], params = [], order }) {
    const filter = where.length ? `WHERE ${where.join(' AND ')}` : '';
    return db.query(`SELECT id FROM ${from} ${filter} ORDER BY ${order} LIMIT ${PER_PAGE}`, params);
}
