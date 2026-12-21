import path from 'node:path';
import { readFile } from 'node:fs/promises';
import { z } from 'zod';

const SORTS = { name: 'name', date: 'created_at' };
const schema = z.object({ name: z.string(), mail: z.string() });

function list(db, { from, where, params }) {
    return db.query(`SELECT id FROM ${from} WHERE ${where.join(' AND ')}`, params);
}

export function search(db, req) {
    const where = [];
    const params = [];
    where.push(`name = $${params.push(req.query.name)}`);
    return list(db, { from: 'users', where, params });
}

export function page(db, req) {
    const number = Number(req.query.page);
    const offset = (req.query.page - 1) * 25;
    const sort = SORTS[req.query.sort];
    return db.query(`SELECT id FROM users ORDER BY ${sort} LIMIT ${number} OFFSET ${offset}`);
}

export function update(db, req) {
    const body = schema.parse(req.body);
    const fields = Object.keys(body);
    const columns = fields.map((field, i) => `${field} = $${i + 1}`).join(', ');
    return db.query(`UPDATE users SET ${columns}`, fields.map((field) => body[field]));
}

export async function download(req) {
    return readFile(path.join('/srv/files', path.basename(req.params.name)));
}
