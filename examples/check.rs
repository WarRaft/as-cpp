//! `cargo run --example check -- file.as`: what AngelScript's compiler
//! says of a script alone.
fn main() {
    let path = std::env::args().nth(1).expect("a script");
    let text = std::fs::read_to_string(&path).unwrap();
    for m in as_cpp::syntax::check(&text) {
        println!("{}:{}:{}: {:?}{} {}", m.section, m.row, m.col, m.kind, if as_cpp::syntax::is_syntax(&m) { " (syntax)" } else { "" }, m.text);
    }
}
