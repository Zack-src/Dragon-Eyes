// Lue en premier, mais le doublon naît dans register.js.
export function find(db, name) {
    return db.query('SELECT id FROM "user" WHERE lower(username) = lower($1)', [name]);
}
