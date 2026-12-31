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
    /// Those of `createThread`, `createCoRoutine`.
    made: Vec<as_cpp::run::Thread>,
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
    fn sleep(&mut self, _: &Script, seconds: f64) -> Result<(), Stop> {
        self.said.push(format!("sleeps {seconds}"));
        Err(Stop::Sleep(Value::Nothing))
    }
    fn create(&mut self, _: &Script, thread: as_cpp::run::Thread, beside: bool) -> bool {
        self.said.push(format!("made {beside}"));
        self.made.push(thread);
        true
    }
    fn yields(&mut self) -> bool {
        true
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

/// `main` and what it gives as code, each run to its end in turns; saved and
/// loaded into a new script after `at` turns (never: `usize::MAX`).
fn turns(text: &str, at: usize) -> (Vec<String>, usize) {
    let (mut s, mut g) = script(text);
    let mut threads = vec![];
    // Begun as soon as made, as the game does: only those asleep are saved.
    let mut begun = vec![s.find("main").unwrap()];
    let mut n = 0;
    loop {
        while let Some(c) = begun.pop() {
            let mut t = s.thread(c).unwrap();
            if s.run(&mut t, &mut g, 1_000_000) == Outcome::Slept {
                threads.push(t);
            }
            begun.append(&mut g.code);
        }
        // (These begin at a turn of theirs: saved not begun too.)
        threads.append(&mut g.made);
        if n == at {
            let bytes = s.save(&threads.iter().collect::<Vec<_>>()).unwrap_or_else(|e| panic!("saved at {at}: {e}"));
            let (new, m) = Script::new(&[("common.j", JASS)], &[("war3map.as", text.as_bytes())], &[], &mut |_, _| None);
            let mut new = new.unwrap_or_else(|| panic!("{m:#?}"));
            new.set_globals(|n| match n {
                "RACE_HUMAN" => Some(Value::Handle(1)),
                "MAX" => Some(Value::Int(16)),
                "PI2" => Some(Value::Real(1.5f32.to_bits())),
                _ => None,
            });
            let loaded = new.load(&bytes).unwrap_or_else(|e| panic!("loaded at {at}: {e}"));
            // The same state saved again is the same bytes.
            let again = new.save(&loaded.iter().collect::<Vec<_>>()).unwrap();
            let same = again.iter().zip(&bytes).take_while(|(a, b)| a == b).count();
            assert!(again == bytes, "at {at}: saved again it differs from {same}: {:?} {:?}", String::from_utf8_lossy(&bytes[same.saturating_sub(40)..]), String::from_utf8_lossy(&again[same.saturating_sub(40)..]));
            for (a, b) in threads.iter().zip(&loaded) {
                assert_eq!(s.stack(a), new.stack(b), "at {at}");
            }
            // The old one's threads go before it does.
            drop(std::mem::replace(&mut threads, loaded));
            s = new;
        }
        if threads.is_empty() {
            return (g.said, n);
        }
        let mut t = threads.remove(0);
        match s.run(&mut t, &mut g, 1_000_000) {
            Outcome::Slept => threads.push(t),
            Outcome::Done(_) => {}
            o => panic!("at {at}, turn {n}: {o:?} {:?}", g.said),
        }
        begun.append(&mut g.code);
        n += 1;
    }
}

/// Saved at each of its turns it goes on as if it weren't.
fn saved(text: &str) -> Vec<String> {
    let (said, n) = turns(text, usize::MAX);
    assert!(n > 1);
    for at in 0..n {
        assert_eq!(turns(text, at).0, said, "saved at {at}");
    }
    said
}

#[test]
fn saved_values() {
    let said = saved(r#"
        enum E { One = 1, Two }
        int count = 3; string name = "global"; double d = 0.1; E e = Two; unit made = Jass::Spawn('hfoo', 1, true, "x"); bool flag;
        void f(int a, string b, float c, int64 big) {
            uint8 small = 200; string local = b + a; race r = Jass::RACE_HUMAN; unit none;
            for (int i = 0; i < 3; i++) {
                string s = "i" + i;
                Jass::TriggerSleepAction(1.0f);
                count += i; name += s; flag = !flag;
                Jass::Say(s + " " + local + " " + c + " " + big + " " + small + " " + count + " " + name + " " + d + " " + int(e) + " " + (r == Jass::RACE_HUMAN) + (none == nil) + flag + Jass::Name(made));
            }
        }
        void main() { f(7, "arg", 1.25f, 5000000000); if (count > 0) { string inner = "in"; Jass::TriggerSleepAction(1.0f); Jass::Say(inner); } }"#);
    assert_eq!(said.len(), 5, "{said:?}");
}

#[test]
fn saved_objects() {
    saved(r#"
        interface Named { string who(); }
        class Base : Named { int n; Base@ next; string who() { return "base" + n; } }
        class More : Base { string more; array<int> list; More(int n) { this.n = n; more = "m" + n; list = {n, n + 1}; }
            string who() override { return "more" + n + more + list.length(); }
            void act() { Jass::TriggerSleepAction(1.0f); n++; list.insertLast(n); Jass::Say(who()); } }
        class Holder { More inside = More(9); Named@ named; dictionary d; }
        Base@ ring; Holder holder; array<Named@> all; array<array<string>> deep = {{"a", "b"}, {}, {"c"}};
        array<string> texts = {"x", "", "z"}; dictionary dict; table tab; any@ some; ref anyref; weakref<More> weak; grid<int> g(2, 3, 5);
        void main() {
            More a(1), b(2);
            @a.next = b; @b.next = a; @ring = a; @holder.named = b; all.insertLast(a); all.insertLast(holder.inside); all.insertLast(null);
            dict["int"] = 5; dict["text"] = "text"; dict["obj"] = @b; dict["real"] = 1.5; holder.d["deep"] = deep;
            tab[3] = 7; tab[1] = "one"; any x; x.store(@a); @some = x; @anyref = @b; @weak = @a; g[1, 2] = 8;
            Jass::Action(CallbackFunc(a.act)); Jass::Action(CallbackFunc(holder.inside.act));
            for (int i = 0; i < 4; i++) {
                Jass::TriggerSleepAction(1.0f);
                Base@ p = ring; string s;
                for (int k = 0; k < 3; k++) { s += p.who(); @p = p.next; }
                for (uint k = 0; k < all.length(); k++) s += all[k] is null ? "null" : all[k].who();
                s += deep[0][1] + deep[1].length() + texts[2] + texts.length();
                More@ o; dict.get("obj", @o); s += o.who() + (o is b);
                s += int(dict["int"]) + string(dict["text"]) + float(dict["real"]) + int(tab[3]) + string(tab[1]);
                More@ got; some.retrieve(@got); s += (got is a); More@ cast_ = cast<More>(anyref); s += (cast_ is b);
                More@ w = weak; s += (w is a); s += g[1, 2] + g[0, 0];
                array<array<string>> back; holder.d.get("deep", back); s += back[2][0];
                deep[1].insertLast("n" + i); g[0, 0] = g[0, 0] + 1; texts.insertLast("t");
                Jass::Say(s);
            }
        }"#);
}

#[test]
fn saved_references() {
    saved(r#"
        class A { int n = 1; string s = "a"; array<int> list = {1, 2}; }
        A global; int number = 4; string text = "g"; array<string> names = {"n0", "n1"};
        void deeper(int &out o, string &in s, A &inout a, const string &in c) { o = 5; string l = s + c; Jass::TriggerSleepAction(1.0f); o += 1; a.n += 10; a.s += l; Jass::TriggerSleepAction(1.0f); o *= 2; }
        A build(int n) { A a; a.n = n; Jass::TriggerSleepAction(1.0f); a.n++; return a; }
        string word(const string &in s) { Jass::TriggerSleepAction(1.0f); return s + "!"; }
        int add(int a, int b) { Jass::TriggerSleepAction(1.0f); return a + b; }
        void change(array<string> &inout l) { l[0] += "+"; Jass::TriggerSleepAction(1.0f); l[1] += "-"; }
        funcdef int Two(int, int);
        void main() {
            int x = 0; A local;
            deeper(x, "literal", local, text); Jass::Say("" + x + local.n + local.s);
            deeper(number, local.s, global, names[1]); Jass::Say("" + number + global.n + global.s);
            A made = build(3); Jass::Say("" + made.n);
            Jass::Say(word("w") + word(text) + add(add(1, 2), add(3, number)));
            change(names); Jass::Say(names[0] + names[1]);
            Two@ two = @add; Two@ closure = function(a, b) { Jass::TriggerSleepAction(1.0f); return a * b; };
            Jass::Say("" + (two(2, 3) + closure(4, 5) * two(1, 1)));
        }"#);
}

#[test]
fn saved_by_another_script_is_told() {
    let (s, _) = script("int a = 1; void main() { a++; }");
    let bytes = s.save(&[]).unwrap();
    for (text, other) in [("string a; void main() {}", "a global of another type"), ("int a; int b; void main() {}", "another script's globals")] {
        let (mut o, _) = script(text);
        assert_eq!(o.load(&bytes).err().as_deref(), Some(other));
    }
    let (mut o, _) = script("int a = 1; void main() { a++; }");
    for n in 0..bytes.len() {
        assert!(o.load(&bytes[..n]).is_err());
    }
}

/// Loading runs nothing of the script: no constructor, no destructor.
#[test]
fn saved_runs_nothing() {
    let said = saved(r#"
        class C { int n; string s; C() { n = 1; Jass::Say("made"); } C(int n) { this.n = n; s = "s" + n; Jass::Say("made " + n); }
            C(const C &in o) { n = o.n; s = o.s + "c"; Jass::Say("copied"); } ~C() { Jass::Say("gone " + n + s); }
            C& opAssign(const C &in o) { n = o.n; s = o.s; return this; } }
        class Outer { C inside(7); C@ held = C(8); array<C> list(2); Outer@ self() { return this; } }
        C@ first; Outer outer; grid<C> cells(2, 1); dictionary d;
        void main() {
            // Seen by its own handle before its owner is.
            @first = outer.inside; C local(5); { C block(6); Jass::TriggerSleepAction(1.0f); }
            d["c"] = C(9); outer.list.insertLast(local); @outer.held = null;
            for (int i = 0; i < 3; i++) { C each(20 + i); Jass::TriggerSleepAction(1.0f); first.n++; cells[1, 0].n += i; Jass::Say("" + outer.inside.n + cells[1, 0].n + outer.list[2].s); }
            d.deleteAll(); @first = null;
        }"#);
    assert!(said.iter().any(|s| s == "gone 6s6") && said.iter().any(|s| s == "gone 9s9c" || s == "gone 9s9"), "{said:?}");
}

#[test]
fn saved_threads() {
    let said = saved(r#"
        class C { int n = 1; void co(dictionary@ d) { yield(); n += int(d["n"]); Jass::Num(n); } }
        C c;
        void co(dictionary@ d) { for (int i = 0; i < 2; i++) { Jass::Say(string(d["name"]) + i); yield(); d["name"] = string(d["name"]) + "+"; } }
        void thread(dictionary@ d) { createCoRoutine(co, d); createCoRoutine(co, dictionary = {{"name", "own"}}); createCoRoutine(coroutine(c.co), dictionary = {{"n", 5}}); std::sleep_ms(500); Jass::Say("thread " + string(d["name"])); }
        void other(dictionary@ d) { yield(); Jass::Say("other " + (d is null)); }
        void main() { createThread(thread, dictionary = {{"name", "a"}}); createThread(other, null); std::sleep(0.5f); Jass::TriggerSleepAction(0.25); Jass::Say("main"); }"#);
    assert!(said.iter().any(|s| s == "own0") && said.iter().any(|s| s == "sleeps 0.25"), "{said:?}");
}
