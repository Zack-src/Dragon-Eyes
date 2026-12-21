fn never_called() -> u32 {
    1
}

fn find(db: &Db, name: &str) {
    db.query(&format!("SELECT * FROM users WHERE name = '{}'", name));
}

fn deep(a: bool, b: bool, c: bool, d: bool, e: bool, f: bool, g: bool) -> bool {
    if a {
        if b {
            if c {
                if d {
                    if e {
                        return f || g;
                    }
                }
            }
        }
    }
    false
}

fn main() {
    let password = "S3cr3t-Pa55w0rd!";
    find(&Db, password);
    deep(true, true, true, true, true, true, true);
}
