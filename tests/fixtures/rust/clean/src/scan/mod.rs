mod walk;

// Privée, mais visible de ses sous-modules.
fn shared(value: u32) -> u32 {
    value
}
