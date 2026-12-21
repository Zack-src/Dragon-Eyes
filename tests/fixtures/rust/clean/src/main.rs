struct Counter {
    value: u32,
}

impl Counter {
    pub fn bump(&mut self) -> u32 {
        self.step()
    }

    fn step(&mut self) -> u32 {
        self.value += 1;
        self.value
    }
}

pub fn exported() -> u32 {
    1
}

#[test]
#[cfg_attr(miri, ignore)] // lent sous miri
fn checks_bump() {
    assert_eq!(run(), 1);
}

fn run() -> u32 {
    let mut counter = Counter { value: 0 };
    counter.bump()
}

fn _assert_send() {}

fn main() {
    let count = run();
    if count > 2 {
        exported();
    } else if count > 1 {
        exported();
    }
    db.query("SELECT * FROM users WHERE id = $1", count);
}
