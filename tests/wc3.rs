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

/// Shifts as AngelScriptParser has them (held on the Windows VM): `>>`
/// keeps the sign bit, an unsigned's too, `>>>` fills with zeros, `<<<` is
/// `<<`, overloaded by `opUShl`. A wrong one divides by zero as the
/// globals are made, which the build says.
#[test]
fn shifts() {
    let of = |checks: &[&str]| {
        let all: String = checks.iter().map(|c| format!("    if (!({c})) bad++;\n")).collect();
        built(&format!(
            "class O {{ int opShr(int i) {{ return 1; }} int opUShr(int i) {{ return 2; }} int opShl(int i) {{ return 3; }} int opUShl(int i) {{ return 4; }} int opUShl_r(int i) {{ return 5; }} }}
int run() {{
    int bad = 0, s = 2, a = -16, b = -16, c = -16, d = 3;
    uint u = 0xF0000000;
    int64 l = -16;
    uint64 ul = 0xF000000000000000;
    int8 n = -16;
    b >>= 2; c >>>= 2; d <<<= 2;
    O o;
{all}    return bad;
}}
int zero = 0;
int bad = run();
int stop = bad == 0 ? 0 : 1 / zero;
void main() {{ }}"
        ))
    };
    let m = of(&[
        "(a >> s) == -4", "(a >>> s) == 1073741820", "(a << s) == -64", "(a <<< s) == -64",
        "(u >> s) == 0xFC000000", "(u >>> s) == 0x3C000000", "(u <<< s) == 0xC0000000",
        "(l >> s) == -4", "(l >>> s) == 4611686018427387900", "(l <<< s) == -64",
        "(ul >> s) == 0xFC00000000000000", "(ul >>> s) == 0x3C00000000000000",
        "(n >> s) == -4", "(n >>> s) == 1073741820",
        "b == -4", "c == 1073741820", "d == 12",
        // Constants, folded by the compiler.
        "(-16 >> 2) == -4", "(-16 >>> 2) == 1073741820", "(-16 <<< 2) == -64",
        "(uint(0xF0000000) >> 2) == 0xFC000000", "(int64(-16) >> 2) == -4", "(int64(-16) >>> 2) == 4611686018427387900",
        // UjAPI folds this one to the right (0): its bug, not taken.
        "(int64(3) <<< 2) == 12",
        "(1 + 1 <<< 2) == 8", "(256 >> 2 <<< 1) == 128",
        "(o >> 1) == 1", "(o >>> 1) == 2", "(o << 1) == 3", "(o <<< 1) == 4", "(1 <<< o) == 5",
    ]);
    assert!(m.is_empty(), "{m:?}");
    // The check itself sees a wrong one.
    assert!(!of(&["(a >> s) == 1073741820"]).is_empty());
    assert!(built("void main() { float f = 8.0f; int i = f <<< 1; }").iter().any(|m| m.text.contains("Illegal operation on 'float'")));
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

/// A type put between two of the game's by another file (`jvm.j`): the
/// game's goes where it's wanted, whichever file is first.
#[test]
fn a_type_between_two() {
    const MORE: &str = "type war3image extends agent\ntype widget extends war3image\nnative GetWar3ImageX takes war3image i returns real\n";
    for files in [[("common.j", COMMON), ("jvm.j", MORE)], [("jvm.j", MORE), ("common.j", COMMON)]] {
        let mut e = Engine::new();
        let (_, problems) = wc3::register(&mut e, &files);
        assert!(problems.is_empty(), "{problems:?}");
        let (_, m) = e.build("m", &[("s.as", b"void main() { unit u = nil; war3image i = u; agent a = u; float x = Jass::GetWar3ImageX(u); }".as_slice())], &[], &mut |_, _| None);
        let m: Vec<_> = m.into_iter().filter(|m| m.kind != Kind::Information).collect();
        assert!(m.is_empty(), "{m:?}");
    }
}

/// A native with no host answers zeros of its type's size: a handle is 4
/// bytes, and what's beside it in the stack stays (8 were written: a
/// neighbour lost, or past the stack's end, a crash now and then).
#[test]
fn a_default_answer_leaves_its_neighbours() {
    let mut e = Engine::new();
    let natives = "type timer extends handle\nnative CreateTimer takes nothing returns timer\nnative GetCount takes nothing returns integer\n";
    assert!(wc3::register(&mut e, &[("common.j", natives)]).1.is_empty());
    let script = "
int Beside(int a) {
    Jass::CreateTimer();
    return 1 / (a == 7 ? 1 : 0);
}
int BesideOwn(int a) {
    int b = 7;
    Jass::CreateTimer();
    return 1 / (a == 7 && b == 7 ? 1 : 0);
}
int kept = Beside(7) + BesideOwn(7);
";
    let mut none = |_: &str, _: &str| None;
    let said = e.build("war3map", &[("war3map.as", script.as_bytes())], &[], &mut none).1;
    assert!(said.iter().all(|m| !matches!(m.kind, Kind::Error)), "{:?}", said.iter().map(|m| &m.text).collect::<Vec<_>>());
}
