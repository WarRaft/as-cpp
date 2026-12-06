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
    int id = u;
    uint uid = u;
    bool same = u == nil;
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
    for name in ["string", "array", "dictionary", "handle", "unit", "filterfunc", "nil_t", "CallbackFunc", "BoolexprFunc"] {
        assert!(t.iter().any(|n| n == name), "{name}: {t:?}");
    }
}
