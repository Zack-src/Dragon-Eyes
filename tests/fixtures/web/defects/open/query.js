// Un appelant donne un nom qu'il reçoit : rien ne prouve que la requête soit fixe.
export function select(db, table) {
    return db.query(`SELECT id FROM ${table}`);
}

export function all(db) {
    return select(db, 'users');
}

export function any(db, name) {
    return select(db, name);
}
