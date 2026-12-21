def register(db, name, email):
    db.execute('SELECT 1 FROM "user" u WHERE lower(u.username) = lower(%s)', (name,))
    db.execute('INSERT INTO "user" (username, email) VALUES (%s, %s)', (name, email))


def quota(db, label):
    db.execute("SELECT count(*) FROM tag WHERE label = %s", (label,))
    db.execute("INSERT INTO tag (label, owner) VALUES (%s, 0)", (label,))


def add_tag(db, label, owner):
    db.execute("SELECT id FROM tag WHERE label = %s AND owner = %s", (label, owner))
    db.execute("INSERT INTO tag (label, owner) VALUES (%s, %s)", (label, owner))
