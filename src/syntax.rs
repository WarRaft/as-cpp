//! What AngelScript's own compiler says of a script alone (nothing of the
//! host registered but its standard add-ons: `string`, `array<T>`,
//! `dictionary`, math), and which of it is its parser's: to hold another
//! reading of the language (as-rs) against the original.
//!
//! AngelScript parses a function's body only when it compiles it, after
//! the declarations: a script whose declarations are wrong says nothing of
//! its bodies' syntax. Its parser knows the types (`T x;` a declaration
//! only when `T` is a type).

use crate::{Engine, Kind, Message};

/// The parser's messages (`as_texts.h`), by how they start ("Identifier
/// '%s' is not a data type" below: the compiler's says "... in global
/// namespace" or "... in namespace").
const PARSER: [&str; 21] = [
    "Auto is not allowed here",
    "Expected '",
    "Expected constant",
    "Expected data type",
    "Expected expression value",
    "Expected identifier",
    "Expected a list enclosed by",
    "Expected method or property",
    "Expected one of: ",
    "Expected operator",
    "Expected post operator",
    "Expected pre operator",
    "Expected string",
    "Instead found ",
    "Detected named argument with old syntax",
    "Non-terminated string literal",
    "Unexpected end of file",
    "Unexpected token '",
    "Unexpected variable declaration",
    "While parsing ",
    "The script section is empty",
];

/// Whether `m` is AngelScript's parser's (a syntax error, or what it
/// adds to one).
pub fn is_syntax(m: &Message) -> bool {
    PARSER.iter().any(|p| m.text.starts_with(p)) || (m.text.starts_with("Identifier '") && m.text.ends_with("' is not a data type"))
}

/// `script` built alone (character literals off: `'a'` a string, as
/// AngelScript has it): all it says ("Compiling void f()" before what's
/// said of `f`'s body: whether bodies were read at all).
pub fn check(script: &str) -> Vec<Message> {
    let mut e = Engine::new();
    e.build("check", &[("script.as", script.as_bytes())], &[], &mut |_, _| None).1
}

/// Whether the compiler got to the functions' bodies (it reads them only
/// when the declarations compile).
pub fn bodies_read(messages: &[Message]) -> bool {
    messages.iter().any(|m| m.kind == Kind::Information && m.text.starts_with("Compiling "))
        || !messages.iter().any(|m| m.kind == Kind::Error)
}

/// The syntax errors in `check`'s messages.
pub fn syntax_errors(messages: &[Message]) -> Vec<&Message> {
    messages.iter().filter(|m| m.kind == Kind::Error && is_syntax(m)).collect()
}
