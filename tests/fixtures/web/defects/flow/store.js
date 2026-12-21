import { db } from '../server/db.js';

export function findBy(column, value) {
    return db.query(`SELECT * FROM users WHERE ${column} = $1`, [value]);
}

export function list({ order, params }) {
    return db.query(`SELECT id FROM users ORDER BY ${order}`, params);
}
