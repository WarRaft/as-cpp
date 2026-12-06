//! JASS in AngelScript as UjAPI has it: every handle type a value type of
//! its own (its id), converted to its parents, to `int` and `uint`
//! without a word; `nil` every handle type's nothing; natives and
//! common.j's globals in `namespace Jass`, as they're declared (`real` a
//! `float`, `code` a function's handle: `CallbackFunc@`, a filter's
//! `BoolexprFunc@`); `print`.

use crate::Engine;
use crate::jass::{Declarations, Native, declarations};

/// What a function given for `code` is: `bool` for `Condition` and
/// `Filter` (a boolexpr's), else nothing.
pub const CALLBACK: &str = "CallbackFunc";
pub const CONDITION: &str = "BoolexprFunc";
/// `nil`'s type.
pub const NIL: &str = "nil_t";

/// AngelScript's engine properties (asEEngineProp).
pub const USE_CHARACTER_LITERALS: i32 = 5;
pub const ALLOW_MULTILINE_STRINGS: i32 = 6;

/// A native registered: its id is its index here.
#[derive(Debug, Clone, PartialEq)]
pub struct Registered {
    /// The file it's from (an index into what was given).
    pub file: usize,
    pub native: Native,
    /// Its AngelScript declaration.
    pub decl: String,
}

/// The types a script sees with the JASS files' (`register`'s `files`)
/// registered, without registering their natives: AngelScript's add-ons'
/// (`string`, `array`, `dictionary` ...), every JASS type, `nil`'s, the
/// funcdefs of `code`. For a parser that asks whether a name is a type
/// (as-rs's, as AngelScript's does).
pub fn types(files: &[(&str, &str)]) -> Vec<String> {
    let mut out = Engine::new().type_names();
    out.push("handle".into());
    for (_, text) in files {
        out.extend(declarations(text).types.into_iter().map(|(t, _)| t));
    }
    out.extend([NIL, CALLBACK, CONDITION].map(String::from));
    out.sort();
    out.dedup();
    out
}

/// A JASS type's AngelScript name.
pub fn type_of(jass: &str) -> &str {
    match jass {
        "integer" => "int",
        "real" => "float",
        "boolean" => "bool",
        "nothing" => "void",
        t => t,
    }
}

fn param(native: &str, ty: &str) -> String {
    match ty {
        "string" => "const string &in".into(),
        "code" if matches!(native, "Condition" | "Filter") => format!("{CONDITION}@"),
        "code" => format!("{CALLBACK}@"),
        t => type_of(t).into(),
    }
}

/// `native`'s AngelScript declaration.
pub fn decl(native: &Native) -> String {
    let ret = match native.returns.as_str() {
        "code" => format!("{CALLBACK}@"),
        t => type_of(t).to_string(),
    };
    let params: Vec<String> = native.params.iter().map(|(t, _)| param(&native.name, t)).collect();
    format!("{ret} {}({})", native.name, params.join(", "))
}

/// The JASS files' (`common.j`, then `UjAPI.j` ...: name, text) types,
/// natives and globals registered: the natives, by their ids. A name
/// declared again is left (the first one's); what can't be registered is
/// said, the rest registered all the same.
pub fn register(e: &mut Engine, files: &[(&str, &str)]) -> (Vec<Registered>, Vec<String>) {
    let mut problems = Vec::new();
    // 'hpea' a rawcode (as-cpp's patch of the character literals), a
    // string's line breaks its own.
    e.property(USE_CHARACTER_LITERALS, 1);
    e.property(ALLOW_MULTILINE_STRINGS, 1);
    let decls: Vec<Declarations> = files.iter().map(|(_, t)| declarations(t)).collect();
    fn said(problems: &mut Vec<String>, r: Result<(), String>) {
        if let Err(e) = r {
            problems.push(e);
        }
    }
    macro_rules! say {
        ($r:expr) => {
            said(&mut problems, $r)
        };
    }
    // Types: handle, then each in order (a parent before its children).
    let mut parents: Vec<(String, String)> = Vec::new();
    for d in &decls {
        for (t, p) in &d.types {
            if t != "handle" && !parents.iter().any(|(n, _)| n == t) {
                parents.push((t.clone(), p.clone()));
            }
        }
    }
    let types: Vec<String> = std::iter::once("handle".to_string()).chain(parents.iter().map(|(t, _)| t.clone())).collect();
    for t in &types {
        say!(e.value_type(t, 4));
    }
    say!(e.value_type(NIL, 4));
    let ancestors = |t: &str| {
        let mut out = Vec::new();
        let mut at = t.to_string();
        while let Some((_, p)) = parents.iter().find(|(n, _)| *n == at) {
            if out.contains(p) {
                break;
            }
            out.push(p.clone());
            at = p.clone();
        }
        out
    };
    for t in &types {
        say!(e.method(t, &format!("bool opEquals(const {t} &in) const"), -1));
        for a in ancestors(t) {
            say!(e.method(t, &format!("{a} opImplConv() const"), -1));
        }
        say!(e.method(t, "int opImplConv() const", -1));
        say!(e.method(t, "uint opImplConv() const", -1));
        say!(e.method(NIL, &format!("{t} opImplConv() const"), -1));
        // int → handle: here, if UjAPI takes it (an error for now; see
        // the README's "What's not known yet").
    }
    say!(e.global(&format!("const {NIL} nil"), false));
    say!(e.funcdef(&format!("void {CALLBACK}()")));
    say!(e.funcdef(&format!("bool {CONDITION}()")));
    say!(e.function("void print(const string &in)", -1));
    // Natives and globals: Jass::.
    say!(e.namespace("Jass"));
    let mut natives: Vec<Registered> = Vec::new();
    let mut globals: Vec<String> = Vec::new();
    for (file, d) in decls.iter().enumerate() {
        for n in &d.natives {
            if natives.iter().any(|r| r.native.name == n.name) {
                continue;
            }
            let decl = decl(n);
            let id = natives.len() as i32;
            match e.function(&decl, id) {
                Ok(()) => natives.push(Registered { file, native: n.clone(), decl }),
                Err(err) => problems.push(format!("{}:{}: {err}", files[file].0, n.line)),
            }
        }
        for g in &d.globals {
            if globals.contains(&g.name) {
                continue;
            }
            globals.push(g.name.clone());
            let ty = type_of(&g.ty);
            let decl = if g.array { format!("array<{ty}> {}", g.name) } else { format!("{}{ty} {}", if g.constant { "const " } else { "" }, g.name) };
            if g.array {
                problems.push(format!("{}:{}: {decl}: an array global isn't registered", files[file].0, g.line));
                continue;
            }
            if let Err(err) = e.global(&decl, ty == "string") {
                problems.push(format!("{}:{}: {err}", files[file].0, g.line));
            }
        }
    }
    say!(e.namespace(""));
    (natives, problems)
}
