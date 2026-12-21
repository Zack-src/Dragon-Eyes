def totals(cursor, rows):
    for row in rows:
        key = row["id"]
        cursor.execute("SELECT sum(total) FROM orders WHERE id_user = %s", (key,))
