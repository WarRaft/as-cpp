//! Scripts built with JASS's natives registered as UjAPI has them.

use as_cpp::{Engine, Kind, Message, wc3};

const COMMON: &str = "type agent extends handle
type widget extends agent
type unit extends widget
type ability extends agent
type boolexpr extends agent
type filterfunc extends boolexpr
globals
    constant integer bj_X = 1
endglobals
native GetUnitX takes unit u returns real
native I2S takes integer i returns string
native SetUnitName takes unit u, string s returns nothing
native Filter takes code func returns filterfunc
native TimerStart takes agent t, real r, boolean b, code f returns nothing
";

/// `script` built: its errors and warnings.
fn built(script: &str) -> Vec<Message> {
    let mut e = Engine::new();
    let (natives, problems) = wc3::register(&mut e, &[("common.j", COMMON)]);
    assert!(problems.is_empty(), "{problems:?}");
    assert_eq!(natives.len(), 5);
    let (_, m) = e.build("m", &[("s.as", script.as_bytes())], &[], &mut |_, _| None);
    m.into_iter().filter(|m| m.kind != Kind::Information).collect()
}

#[test]
fn natives_handles_nil_and_rawcodes() {
    let m = built(
        "bool F() { return true; }
void G() { }
void main() {
    unit u = nil;
    widget w = u;
    unit v = 5;
    string s = u;
    bool same = u == nil && w == u && u != v;
    bool less = u < v;
    float x = Jass::GetUnitX(u);
    Jass::SetUnitName(u, \"a\" + Jass::I2S(Jass::bj_X));
    filterfunc f = Jass::Filter(@F);
    Jass::TimerStart(nil, 1.0f, false, @G);
    int a = 'hpea';
    int64 b = 'abcdefgh';
}",
    );
    assert!(m.is_empty(), "{m:?}");
}

/// As UjAPI's AngelScriptParser says (held on the Windows VM): a handle
/// isn't an `int` (an `int` is a handle); a table or dictionary takes a
/// handle and an `int` alike; `std::`, `FourCC`, coroutines, `grid`;
/// JASS's typedefs.
#[test]
fn as_ujapi_has_it() {
    let m = built("void main() { unit u = nil; int id = u; }");
    assert!(m.iter().any(|m| m.kind == Kind::Error && m.text.contains("'unit' to 'int'")), "{m:?}");
    let m = built(
        "void T(dictionary@ a) { }
table t = { };
void main() {
    unit u = nil;
    t[0] = u;
    t.set(0, u);
    t[1] = 5;
    t.set(1, 5);
    int i = int(t[1]);
    unit back = unit(t[0]);
    dictionary d = { };
    d[\"a\"] = u;
    uint seven = 7;
    d.set(\"b\", seven);
    array<uint64> keys = t.getKeys();
    int64 h = std::string::hash64(\"x\") + std::chrono::get_ms();
    std::sleep(0.5f);
    integer n = FourCC(\"hpea\");
    boolean b = true;
    createThread(T, dictionary = { {\"first\", 1} });
    grid<int> g(2, 2);
    Jass::TimerStart(nil, 1.0f, false, function() { yield(); });
}",
    );
    assert!(m.is_empty(), "{m:?}");
}

/// A 32-bit unsigned constant (a colour) becomes an `int` without a
/// warning, as UjAPI has it; a 64-bit one still warns.
#[test]
fn a_colour_is_an_int() {
    let m = built("void main() { int c = 0xFFFF00FF; }");
    assert!(m.is_empty(), "{m:?}");
    let m = built("void main() { int64 c = 0xFFFFFFFFFFFFFFFF; }");
    assert!(m.iter().any(|m| m.kind == Kind::Warning && m.text.contains("changed sign")), "{m:?}");
}

#[test]
fn a_handle_is_not_another() {
    let m = built("void main() { ability a = nil; unit u = a; }");
    assert!(m.iter().any(|m| m.kind == Kind::Error && m.text.contains("'ability' to 'unit'")), "{m:?}");
    let m = built("void main() { widget w = nil; unit u = w; }");
    assert!(m.iter().any(|m| m.kind == Kind::Error), "a parent isn't its child: {m:?}");
}

#[test]
fn includes_given_by_the_host() {
    let mut e = Engine::new();
    wc3::register(&mut e, &[("common.j", COMMON)]);
    let mut asked = Vec::new();
    let (ok, m) = e.build("m", &[("s.as", b"#include \"AS\\\\a.as\"\nvoid main() { f(); }\n")], &[], &mut |inc, _| {
        asked.push(inc.to_string());
        Some(("a.as".into(), b"void f() { int y = missing; }".to_vec()))
    });
    assert!(!ok);
    assert_eq!(asked, ["AS\\\\a.as"]);
    assert!(m.iter().any(|m| m.section == "a.as" && m.row == 1 && m.text.contains("missing")), "{m:?}");
}

/// The types a script sees: the add-ons', JASS's, nil's, the funcdefs.
#[test]
fn types_seen() {
    let t = wc3::types(&[("common.j", COMMON)]);
    for name in ["string", "array", "dictionary", "table", "tableValue", "grid", "any", "handle", "unit", "filterfunc", "niltype", "CallbackFunc", "BoolexprFunc", "coroutine", "integer"] {
        assert!(t.iter().any(|n| n == name), "{name}: {t:?}");
    }
}
