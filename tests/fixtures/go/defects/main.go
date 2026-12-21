package main

import (
	"database/sql"
	"fmt"
)

func neverCalled() int {
	return 1
}

func find(db *sql.DB, name string) {
	db.Query("SELECT * FROM users WHERE name = '" + name + "'")
	db.QueryContext(ctx, fmt.Sprintf("DELETE FROM users WHERE id = %s", name))
}

func deep(a, b, c, d, e, f, g bool) bool {
	if a {
		if b {
			if c {
				if d {
					if e {
						return f || g
					}
				}
			}
		}
	}
	return false
}

func main() {
	password := "S3cr3t-Pa55w0rd!"
	find(nil, password)
	deep(true, true, true, true, true, true, true)
}
