import { list } from './store.js';

const COLUMNS = ['name', 'mail'];

export function users(db, query) {
    const where = [];
    const params = [];
    if (query.name) where.push(`name = $${params.push(query.name)}`);
    return list(db, { from: 'users', where, params, order: 'id DESC' });
}

export function update(db, values) {
    const fields = COLUMNS.filter((column) => column in values);
    return db.query(`UPDATE users SET ${fields.map((field, i) => `${field} = $${i + 1}`).join(', ')}`);
}

for (const [action, when] of [['disable', 'IS NULL'], ['enable', 'IS NOT NULL']]) {
    console.info(action, `UPDATE codes SET used = true WHERE date ${when}`);
}
