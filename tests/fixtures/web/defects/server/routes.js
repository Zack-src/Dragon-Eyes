import { exec } from 'node:child_process';
import { db } from './db.js';

export function search(req) {
    return db.query(`SELECT * FROM users WHERE name = '${req.query.name}'`);
}

export function remove(id) {
    return db.query('delete from users where id = ' + id);
}

export function byIds(ids) {
    return db.query(`SELECT * FROM users WHERE id IN (${ids.join()})`);
}

export function ping(host) {
    exec(`ping ${host}`);
}

export function compute(expression) {
    return eval(expression);
}

async function save(row) {
    await db.insert(row);
}

export function store(row) {
    save(row);
}
