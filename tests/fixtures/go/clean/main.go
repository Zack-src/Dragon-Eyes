package main

import "database/sql"

func main() {
	run(nil, 3)
}

func run(db *sql.DB, id int) {
	// Les valeurs sont liées, pas collées.
	db.Query("SELECT * FROM users WHERE id = $1", id)
	if id > 2 {
		helper(id)
	} else if id > 1 {
		helper(id + 1)
	} else if id > 0 {
		helper(id + 2)
	} else {
		helper(0)
	}
	s := server{}
	s.start()
}
