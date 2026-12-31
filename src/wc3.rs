//! JASS in AngelScript as UjAPI has it (held against its AngelScriptParser's
//! as.predefined: `as-check --predefined` writes ours alike): every handle
//! type a value type of its own (its id), made of an `int` and converted
//! to its parents and to `string` without a word, compared (`==`, `<`)
//! with its parents and `nil`; `nil` (`niltype`) every handle type's
//! nothing; natives and common.j's globals in `namespace Jass`, as they're
//! declared (`real` a `float`, `code` a function's handle: `CallbackFunc@`,
//! a filter's `BoolexprFunc@`); JASS's `integer`, `boolean`, `code` as
//! typedefs; UjAPI's own functions (`print`, `FourCC`, `std::` ...).

use crate::Engine;
use crate::jass::{Declarations, Native, declarations};

/// What a function given for `code` is: `bool` for `Condition` and
/// `Filter` (a boolexpr's), else nothing.
pub const CALLBACK: &str = "CallbackFunc";
pub const CONDITION: &str = "BoolexprFunc";
/// `nil`'s type.
pub const NIL: &str = "niltype";
/// A coroutine's or thread's function (`createCoRoutine`, `createThread`).
pub const COROUTINE: &str = "coroutine";
/// JASS's names UjAPI gives as typedefs: name, type.
pub const TYPEDEFS: [(&str, &str); 3] = [("integer", "int"), ("code", "uint"), ("boolean", "bool")];
/// UjAPI's own functions, outside `Jass::` (their ids go down from `OWN`,
/// then `STD`'s: src/run.rs does them).
pub const OWN: i32 = -2;
pub const FUNCTIONS: [&str; 7] = [
    "void yield()",
    "void createThread(coroutine@, dictionary@)",
    "void createCoRoutine(coroutine@, dictionary@)",
    "int FourCC(const string &in)",
    "void print(const string &in)",
    "int GetCallbackAddress(CallbackFunc@)",
    "int GetBoolexprAddress(BoolexprFunc@)",
];
/// UjAPI's `std::` functions: namespace, declaration.
pub const STD: [(&str, &str); 13] = [
    ("std", "void sleep_ns(uint time)"),
    ("std", "void sleep_us(uint time)"),
    ("std", "void sleep_ms(uint time)"),
    ("std", "void sleep(float time)"),
    ("std", "void sleep(double time)"),
    ("std", "void command(const string &in)"),
    ("std", "void enable_string_caching(bool)"),
    ("std::string", "int64 hash64(const string &in)"),
    ("std::string", "int hash(const string &in)"),
    ("std::chrono", "int64 get_ns()"),
    ("std::chrono", "int64 get_us()"),
    ("std::chrono", "int64 get_ms()"),
    ("Jass", "void TriggerSleepAction(double)"),
];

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
    out.extend([NIL, CALLBACK, CONDITION, COROUTINE].map(String::from));
    out.extend(TYPEDEFS.iter().map(|(n, _)| n.to_string()));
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

/// Does the type `t` extend `to`, by what `decls` say?
fn goes_up(decls: &[Declarations], t: &str, to: &str) -> bool {
    let mut at = t;
    for _ in 0..64 {
        match decls.iter().flat_map(|d| &d.types).find(|(n, _)| n == at) {
            Some((_, p)) if p == to => return true,
            Some((_, p)) => at = p,
            None => return false,
        }
    }
    false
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
            if t == "handle" {
                continue;
            }
            // One declared again with a type put between it and its parent
            // (`widget`: the game's an `agent`, `jvm.j`'s a `war3image`,
            // itself an `agent`) extends that.
            match parents.iter().position(|(n, _)| n == t) {
                None => parents.push((t.clone(), p.clone())),
                Some(i) if parents[i].1 != *p && goes_up(&decls, p, &parents[i].1) => parents[i].1 = p.clone(),
                Some(_) => {}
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
    // As UjAPI's: each type made of an int, a string, compared with
    // itself, then each parent (converted to it, and the parent compared
    // with it) and nil.
    let compared = |e: &mut Engine, t: &str, with: &str| -> Vec<Result<(), String>> {
        vec![e.handle_method(t, &format!("bool opEquals(const {with} &in) const"), 0), e.handle_method(t, &format!("int opCmp(const {with} &in) const"), 1)]
    };
    for t in &types {
        say!(e.int_constructor(t));
        say!(e.handle_method(t, "string opImplConv() const", 3));
        for r in compared(e, t, t) {
            say!(r);
        }
        for a in ancestors(t).into_iter().chain(std::iter::once(NIL.to_string())) {
            say!(e.handle_method(t, &format!("{a} opImplConv() const"), 2));
            for r in compared(e, t, &a) {
                say!(r);
            }
            if a != NIL {
                say!(e.handle_method(&a, &format!("bool opEquals(const {t} &in) const"), 0));
            }
        }
    }
    say!(e.int_constructor(NIL));
    say!(e.handle_method(NIL, "string opImplConv() const", 3));
    for r in compared(e, NIL, NIL) {
        say!(r);
    }
    for t in &types {
        say!(e.handle_method(NIL, &format!("bool opEquals(const {t} &in) const"), 0));
        say!(e.handle_method(NIL, &format!("{t} opImplConv() const"), 2));
    }
    say!(e.global(&format!("const {NIL} nil"), false));
    for (name, ty) in TYPEDEFS {
        say!(e.typedef(name, ty));
    }
    say!(e.funcdef(&format!("void {CALLBACK}()")));
    say!(e.funcdef(&format!("bool {CONDITION}()")));
    say!(e.funcdef(&format!("void {COROUTINE}(dictionary@)")));
    for (i, f) in FUNCTIONS.iter().enumerate() {
        say!(e.function(f, OWN - i as i32));
    }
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
        // (UjAPI has none of common.ai's.)
        let ai = files[file].0.to_ascii_lowercase().ends_with(".ai");
        for g in d.globals.iter().filter(|_| !ai) {
            if globals.contains(&g.name) {
                continue;
            }
            globals.push(g.name.clone());
            let ty = type_of(&g.ty);
            let decl = if g.array { format!("array<{ty}> {}", g.name) } else { format!("{}{ty} {}", if g.constant { "const " } else { "" }, g.name) };
            // An array isn't registered (common.ai has some): code naming
            // one is told so by the compiler, at its own line.
            if g.array {
                continue;
            }
            if let Err(err) = e.global(&decl, ty == "string") {
                problems.push(format!("{}:{}: {err}", files[file].0, g.line));
            }
        }
    }
    for (i, (ns, f)) in STD.iter().enumerate() {
        say!(e.namespace(ns));
        say!(e.function(f, OWN - (FUNCTIONS.len() + i) as i32));
    }
    say!(e.namespace(""));
    (natives, problems)
}
