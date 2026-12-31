//! A script run: natives, handles, sleeps, functions given as code, the
//! limit, exceptions; and what must be the same on every system.

use as_cpp::run::{Host, Outcome, Script, Stop, Value};

const JASS: &str = "type agent extends handle
type widget extends agent
type unit extends widget
type race extends handle
type trigger extends agent
type boolexpr extends agent
globals
    constant race RACE_HUMAN = ConvertRace(1)
    constant integer MAX = 16
    constant real PI2 = 1.5
endglobals
native Spawn takes integer id, real x, boolean b, string s returns unit
native Name takes unit u returns string
native Life takes widget w returns real
native Say takes string s returns nothing
native Num takes integer i returns nothing
native Bits takes real r returns nothing
native Action takes code c returns nothing
native Filter takes code c returns boolexpr
native TriggerSleepAction takes real r returns nothing
native Run takes code c returns nothing
";

#[derive(Default)]
struct Game {
    said: Vec<String>,
    code: Vec<i32>,
}

impl Host for Game {
    fn native(&mut self, script: &Script, id: usize, args: Vec<Value>) -> Result<Value, Stop> {
        let name = script.natives().nth(id).unwrap().native.name.clone();
        Ok(match (name.as_str(), args.as_slice()) {
            ("Spawn", a) => {
                self.said.push(format!("{a:?}"));
                Value::Handle(0x100007)
            }
            ("Name", [Value::Handle(h)]) => Value::Str(format!("unit {h:x}").into()),
            ("Life", _) => Value::Real(100.5f32.to_bits()),
            ("Say", [Value::Str(s)]) => {
                self.said.push(String::from_utf8(s.clone()).unwrap());
                Value::Nothing
            }
            ("Num", [Value::Int(i)]) => {
                self.said.push(i.to_string());
                Value::Nothing
            }
            ("Bits", [Value::Real(r)]) => {
                self.said.push(format!("{r:08x}"));
                Value::Nothing
            }
            ("Action", [Value::Code(c)]) => {
                self.code.push(*c);
                Value::Nothing
            }
            ("Filter", [Value::Code(c)]) => {
                self.code.push(*c);
                Value::Handle(0x100009)
            }
            ("TriggerSleepAction", _) => return Err(Stop::Sleep(Value::Nothing)),
            ("Run", [Value::Code(c)]) => {
                let mut t = script.thread(*c).unwrap();
                assert_eq!(script.run(&mut t, self, 1000), Outcome::Done(0));
                Value::Nothing
            }
            n => panic!("{n:?}"),
        })
    }
    fn print(&mut self, text: &str) {
        self.said.push(format!("print {text}"));
    }
}

fn script(text: &str) -> (Box<Script>, Game) {
    let (s, m) = Script::new(&[("common.j", JASS)], &[("war3map.as", text.as_bytes())], &[], &mut |_, _| None);
    let mut s = s.unwrap_or_else(|| panic!("{m:#?}"));
    s.set_globals(|n| match n {
        "RACE_HUMAN" => Some(Value::Handle(1)),
        "MAX" => Some(Value::Int(16)),
        "PI2" => Some(Value::Real(1.5f32.to_bits())),
        _ => None,
    });
    let mut g = Game::default();
    s.globals(&mut g, 100_000).unwrap();
    (s, g)
}

fn run(text: &str) -> Vec<String> {
    let (s, mut g) = script(text);
    let mut t = s.thread(s.find("main").unwrap()).unwrap();
    assert_eq!(s.run(&mut t, &mut g, 1_000_000), Outcome::Done(0), "{:?}", g.said);
    g.said
}

#[test]
fn natives_and_handles() {
    let said = run(r#"
        unit made = Jass::Spawn('hfoo', 1.5f, true, "x");
        void main() {
            unit u = made; widget w = u; unit none; int zero; Jass::Num(zero);
            Jass::Say(Jass::Name(u));
            Jass::Num(u == made ? 1 : 0); Jass::Num(w == u ? 1 : 0); Jass::Num(none == nil ? 1 : 0); Jass::Num(u == nil ? 1 : 0);
            Jass::Bits(Jass::Life(w));
            Jass::Num(Jass::MAX); Jass::Bits(Jass::PI2);
            Jass::Num(Jass::RACE_HUMAN == race(1) ? 1 : 0);
            Jass::Num(FourCC("hpea") == 'hpea' ? 1 : 0);
            array<unit> all; all.insertLast(u); Jass::Num(all.find(made));
            print("" + 0.5f);
        }"#);
    assert_eq!(said, ["[Int(1751543663), Real(1069547520), Bool(true), Str([120])]", "0", "unit 100007", "1", "1", "1", "0", "42c90000", "16", "3fc00000", "1", "1", "0", "print 0.5"]);
}

#[test]
fn sleeps() {
    let (s, mut g) = script(r#"
        class A { int n = 5; void go() { for (int i = 0; i < 2; i++) { string s = "at " + i; Jass::TriggerSleepAction(1.0f); Jass::Say(s + " " + n); } } }
        void main() { A a; a.go(); Jass::TriggerSleepAction(1.0f); }"#);
    let mut t = s.thread(s.find("main").unwrap()).unwrap();
    assert_eq!(s.run(&mut t, &mut g, 1000), Outcome::Slept);
    assert!(g.said.is_empty() && s.stack(&t).len() == 2, "{:?}", s.stack(&t));
    assert_eq!(s.run(&mut t, &mut g, 1000), Outcome::Slept);
    assert_eq!(g.said, ["at 0 5"]);
    assert_eq!(s.run(&mut t, &mut g, 1000), Outcome::Slept);
    // Its last statement a sleep: it ends only when it wakes.
    assert_eq!(s.run(&mut t, &mut g, 1000), Outcome::Done(0));
    assert_eq!(g.said, ["at 0 5", "at 1 5"]);
}

#[test]
fn functions_as_code() {
    let (s, mut g) = script(r#"
        class A { int n; A(int n) { this.n = n; } void f() { Jass::Num(n); } }
        void f() { Jass::Say("f"); }
        bool yes() { return true; }
        void main() {
            A@ a = A(3), b = A(4);
            Jass::Action(@f); Jass::Action(CallbackFunc(a.f)); Jass::Action(CallbackFunc(a.f)); Jass::Action(CallbackFunc(b.f));
            Jass::Action(function() { Jass::Say("closure"); });
            Jass::Filter(@yes); Jass::Action(null);
            Jass::Run(@f); Jass::Run(CallbackFunc(b.f));
        }"#);
    let mut t = s.thread(s.find("main").unwrap()).unwrap();
    assert_eq!(s.run(&mut t, &mut g, 1000), Outcome::Done(0));
    assert_eq!(g.said, ["f", "4"]);
    let code = g.code.clone();
    assert!(code[1] == code[2] && code[1] != code[3] && code[6] == 0, "{code:?}");
    drop(t);
    for (c, end) in [(code[0], 0), (code[3], 0), (code[4], 0), (code[5], 1)] {
        let mut t = s.thread(c).unwrap();
        assert_eq!(s.run(&mut t, &mut g, 1000), Outcome::Done(end));
    }
    assert_eq!(g.said, ["f", "4", "f", "4", "closure"]);
}

#[test]
fn ends() {
    let (s, mut g) = script("void main() { while (true) {} } void zero() { int a = 0; Jass::Num(5 / a); } class A { int n; } void none() { A@ a; a.n = 1; } void caught() { try { none(); } catch { Jass::Say(\"caught\"); } }");
    let mut go = |f: &str| {
        let mut t = s.thread(s.find(f).unwrap()).unwrap();
        s.run(&mut t, &mut g, 1000)
    };
    assert_eq!(go("main"), Outcome::Limit);
    assert_eq!(go("zero"), Outcome::Exception("Divide by zero (war3map.as:1:58 in void zero())".into()));
    assert!(matches!(go("none"), Outcome::Exception(e) if e.starts_with("Null pointer access")));
    assert_eq!(go("caught"), Outcome::Done(0));
    assert_eq!(g.said, ["caught"]);
}

/// Bits written down once: every system gives them.
#[test]
fn the_same_everywhere() {
    let said = run(r#"
        class P { int k; int n; P() {} P(int k, int n) { this.k = k; this.n = n; } int opCmp(const P &in o) const { return k - o.k; } }
        void main() {
            float big = 1e20f, zero = 0, x = 0.7f; double d = 0.7;
            Jass::Num(int(big)); Jass::Num(int(-big)); Jass::Num(int(uint(big))); Jass::Num(int(uint(-5.5f))); Jass::Num(int(uint(3e9f)));
            Jass::Num(int(int64(big) >> 32)); Jass::Num(int(1e20f));
            Jass::Bits(sin(x)); Jass::Bits(cos(x)); Jass::Bits(tan(x)); Jass::Bits(atan2(x, 3.0f)); Jass::Bits(pow(x, 2.3f)); Jass::Bits(x ** 2.3f); Jass::Bits(log(x));
            Jass::Bits(float(sin(d) * 1e3)); Jass::Bits(float(d ** 3)); Jass::Bits(sqrt(-x)); Jass::Bits(big * big);
            float y = x * x + x; Jass::Bits(y);
            array<P> a; for (int i = 0; i < 40; i++) a.insertLast(P(i * 7 % 5, i));
            array<P@> h; for (uint i = 0; i < a.length(); i++) h.insertLast(@a[i]);
            h.sort(function(l, r) { return l.k < r.k; });
            string s; for (uint i = 0; i < h.length(); i++) s += h[i].n + " "; Jass::Say(s);
            a.sortAsc(); s = ""; for (uint i = 0; i < a.length(); i++) s += a[i].n + " "; Jass::Say(s);
            dictionary t; for (int i = 0; i < 12; i++) t.set("k" + (i * 7 % 12), i);
            s = ""; auto keys = t.getKeys(); for (uint i = 0; i < keys.length(); i++) s += keys[i] + " "; Jass::Say(s);
            Jass::Say("" + 1e20f + " " + 0.1f + " " + d / 3);
        }"#);
    let order: Vec<usize> = said[20].split_whitespace().map(|n| n.parse().unwrap()).collect();
    assert!(order.windows(2).all(|w| (w[0] * 7 % 5, w[0]) < (w[1] * 7 % 5, w[1])), "equal ones as they were: {order:?}");
    // (A sort by a function is the array's own, not a stable one.)
    assert_eq!(said[19], "0 5 10 15 20 25 30 35 8 13 3 18 23 28 33 38 16 11 21 1 26 6 31 36 24 19 4 9 29 14 34 39 32 27 17 7 12 37 2 22 ");
    assert_eq!(said[..7], ["-2147483648", "-2147483648", "0", "-5", "-1294967296", "-2147483648", "-2147483648"]);
    assert_eq!(said[7..19].join(" "), "3f24eb73 3f43ccb3 3f57a036 3e6abbc7 3ee16beb 3ee16beb beb69e1a 44210dee 3eaf9db2 ffc00000 7f800000 3f9851eb");
    assert_eq!(said[21], "k0 k1 k10 k11 k2 k3 k4 k5 k6 k7 k8 k9 ");
    assert_eq!(said[22], "1e+20 0.1 0.233333");
}
