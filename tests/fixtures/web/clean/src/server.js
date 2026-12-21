import { execFile } from 'node:child_process';
import DOMPurify from 'dompurify';

const ACTIVE = 'date_end > now()';
const columns = 'id, name';

export async function list(db, ids, fields) {
    await db.query(`SELECT ${columns} FROM license WHERE ${ACTIVE}`);
    await db.query(`SELECT id FROM license WHERE id IN (${ids.map((_, i) => `$${i + 1}`).join(', ')})`, ids);
    for (const table of ['session', 'config']) {
        await db.query(`DELETE FROM ${table} WHERE id_user = $1`, fields);
    }
    await db.query('SELECT id FROM license WHERE id = $1', ids);
    execFile('ping', [ids[0]]);
}

export function Post({ body }) {
    const label = `Select a file from ${body.folder}`;
    const match = /a(b)/.exec(label);
    return <div title={match?.[1]} dangerouslySetInnerHTML={{ __html: DOMPurify.sanitize(body) }} />;
}

async function load() {
    try {
        await fetch('/api');
    } catch {
        // Hors ligne : la page garde son contenu.
    }
}

async function persist() {
    await fetch('/api', { method: 'POST' });
}

export function start() {
    load();
    void persist();
    persist().catch(console.error);
}
