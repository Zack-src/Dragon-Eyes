import { readFile } from 'node:fs/promises';
import { findBy, list } from './store.js';

export function search(req) {
    const column = req.query.column;
    return findBy(column.trim(), 1);
}

export function sorted(req) {
    return list({ order: req.query.sort, params: [] });
}

export async function download(req) {
    const name = req.params.name;
    return readFile(`/srv/files/${name}`);
}

export function login(password) {
    console.log('connexion', password);
}
