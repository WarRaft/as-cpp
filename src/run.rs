//! A script run (cpp/run.cpp): built once, its functions started as threads
//! that natives may put to sleep, natives and the clock the [`Host`]'s. The
//! library knows nothing of the game; what a thread waits for is the host's.
//!
//! Every player's machine runs it at once: whatever a script can see is the
//! same everywhere (cpp/same.h), but for what tells the time.

use crate::wc3::{self, Registered};
use crate::{Engine, Include, Message, ffi};
use std::cell::{Cell, RefCell};
use std::ffi::{CStr, CString, c_char, c_int, c_void};

/// A value given to a native or by it.
#[derive(Debug, Clone, PartialEq)]
pub enum Value {
    Nothing,
    Int(i32),
    /// A real's bits (what isn't a number has one form).
    Real(u32),
    Bool(bool),
    Str(Vec<u8>),
    /// A handle's id.
    Handle(u32),
    /// A function by its number ([`Script::find`]), 0 none.
    Code(i32),
}

/// What a native does to the thread that called it.
#[derive(Debug, Clone, PartialEq)]
pub enum Stop {
    /// It waits, the native giving this back.
    Sleep(Value),
    /// It ends.
    Abort,
    /// It ends by an exception (a script may catch it).
    Exception(String),
}

pub trait Host {
    /// The native registered `id`-th ([`Script::natives`]) called.
    fn native(&mut self, script: &Script, id: usize, args: Vec<Value>) -> Result<Value, Stop>;
    /// `print`.
    fn print(&mut self, _text: &str) {}
    /// JASS's `StringHash`.
    fn string_hash(&mut self, _text: &[u8]) -> i32 {
        0
    }
    /// `std::sleep`, `TriggerSleepAction(double)`: seconds.
    fn sleep(&mut self, _script: &Script, _seconds: f64) -> Result<(), Stop> {
        Err(Stop::Sleep(Value::Nothing))
    }
    /// `createThread`, or `createCoRoutine` (`beside`: one of the running
    /// thread's): the thread, not begun; whether it's taken.
    fn create(&mut self, _script: &Script, _thread: Thread, _beside: bool) -> bool {
        false
    }
    /// `yield`: whether the thread waits for its turn (else it goes on).
    fn yields(&mut self) -> bool {
        false
    }
    /// `std::chrono`'s time, nanoseconds: the same for every player.
    fn time(&mut self) -> i64 {
        0
    }
}

/// How a run of a thread ended.
#[derive(Debug, Clone, PartialEq)]
pub enum Outcome {
    /// Done: what it gave back (a bool, an int, a handle's id).
    Done(u32),
    /// It sleeps: run it again to go on.
    Slept,
    /// Its statements reached the limit.
    Limit,
    Aborted,
    /// An exception: what, and where.
    Exception(String),
}

#[derive(Debug, Clone, Copy, PartialEq)]
enum Kind {
    Nothing,
    Int,
    Real,
    Bool,
    Str,
    Handle,
    Code,
}

fn kind(jass: &str) -> Kind {
    match jass {
        "nothing" => Kind::Nothing,
        "integer" => Kind::Int,
        "real" => Kind::Real,
        "boolean" => Kind::Bool,
        "string" => Kind::Str,
        "code" => Kind::Code,
        _ => Kind::Handle,
    }
}

/// A script built, to be run. (Of one thread of the program: it isn't Send.)
pub struct Script {
    run: *mut ffi::Run,
    engine: Engine,
    natives: Vec<(Registered, Vec<Kind>, Kind)>,
    /// The host running now (a native may run the script again: the one
    /// inside), and whether its native put the thread to sleep.
    host: Cell<Option<*mut (dyn Host + 'static)>>,
    slept: Cell<bool>,
    said: RefCell<Vec<String>>,
}

/// A function of the script being run.
pub struct Thread {
    raw: *mut ffi::Thread,
    /// It ended while asleep (a sleep its last statement): this is given back
    /// when it's gone on with.
    done: Option<u32>,
}

impl Drop for Thread {
    fn drop(&mut self) {
        unsafe { ffi::asc_thread_free(self.raw) }
    }
}

fn text(p: *const c_char) -> String {
    if p.is_null() { String::new() } else { unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned() }
}

/// A hash of where the script running now calls the host: the same in
/// every game of one script (0: no script runs).
pub fn place() -> u32 {
    unsafe { ffi::asc_place() }
}

fn place_text(function: *const c_char, section: *const c_char, row: c_int, col: c_int) -> String {
    format!("{}:{row}:{col} in {}", text(section), text(function))
}

const MODULE: &str = "war3map";
/// AngelScript's `asEP_INIT_GLOBAL_VARS_AFTER_BUILD`.
const INIT_GLOBALS: i32 = 9;

/// A real's bits: what isn't a number has other bits on x86 than on ARM.
fn real(bits: u32) -> u32 {
    if f32::from_bits(bits).is_nan() { 0xFFC0_0000 } else { bits }
}

impl Script {
    /// `sections` (name, text) built with `jass`'s types, natives and globals
    /// ([`wc3::register`]), as [`Engine::build`]; None if it doesn't build,
    /// and what the compiler said.
    pub fn new(jass: &[(&str, &str)], sections: &[(&str, &[u8])], defines: &[&str], include: &mut Include) -> (Option<Box<Script>>, Vec<Message>) {
        let mut engine = Engine::new();
        // Its globals' first values call natives: when it's run.
        engine.property(INIT_GLOBALS, 0);
        let (natives, _) = wc3::register(&mut engine, jass);
        let (built, messages) = engine.build(MODULE, sections, defines, include);
        if !built {
            return (None, messages);
        }
        let run = unsafe { ffi::asc_run_new(ffi::asc_raw(engine.raw), c"war3map".as_ptr()) };
        let natives = natives
            .into_iter()
            .map(|r| {
                let params = r.native.params.iter().map(|(t, _)| kind(t)).collect();
                let returns = kind(&r.native.returns);
                (r, params, returns)
            })
            .collect();
        let mut s = Box::new(Script { run, engine, natives, host: Cell::new(None), slept: Cell::new(false), said: RefCell::default() });
        let at = &*s as *const Script as usize;
        // (The script outlives its engine's calls: they're made as it runs.)
        s.engine.on_call(move |id, call| unsafe { (*(at as *const Script)).called(id, call) });
        (Some(s), messages)
    }

    /// The natives a script may call, by their ids.
    pub fn natives(&self) -> impl Iterator<Item = &Registered> {
        self.natives.iter().map(|(r, ..)| r)
    }

    pub fn native(&self, id: usize) -> &Registered {
        &self.natives[id].0
    }

    /// Each of `Jass::`'s globals set to what `value` gives of its name (its
    /// first value is common.j's, the host's to know).
    pub fn set_globals(&mut self, mut value: impl FnMut(&str) -> Option<Value>) {
        for i in 0.. {
            let (mut ns, mut name, mut is_string, mut size) = (std::ptr::null(), std::ptr::null(), 0, 0);
            let at = unsafe { ffi::asc_global(ffi::asc_raw(self.engine.raw), i, &mut ns, &mut name, &mut is_string, &mut size) };
            if at.is_null() {
                return;
            }
            if text(ns) != "Jass" {
                continue;
            }
            let Some(v) = value(&text(name)) else { continue };
            let bits = match v {
                Value::Str(s) if is_string != 0 => {
                    unsafe { ffi::asc_string_set(at, s.as_ptr() as *const c_char, s.len()) };
                    continue;
                }
                Value::Int(i) => i as u32,
                Value::Real(r) => real(r),
                Value::Bool(b) => b as u32,
                Value::Handle(h) => h,
                _ => continue,
            };
            if is_string == 0 {
                unsafe { std::ptr::copy_nonoverlapping(&bits as *const u32 as *const u8, at as *mut u8, (size as usize).min(4)) };
            }
        }
    }

    /// The number of the function of this name (`main`, `A::f`) taking
    /// nothing.
    pub fn find(&self, name: &str) -> Option<i32> {
        let name = CString::new(name).ok()?;
        Some(unsafe { ffi::asc_find(self.run, name.as_ptr()) }).filter(|&f| f != 0)
    }

    /// A function's declaration, by its number.
    pub fn name(&self, code: i32) -> Option<String> {
        let p = unsafe { ffi::asc_code_name(self.run, code) };
        (!p.is_null()).then(|| text(p))
    }

    /// The function started (nothing run yet); None if it isn't one taking
    /// nothing.
    pub fn thread(&self, code: i32) -> Option<Thread> {
        let raw = unsafe { ffi::asc_thread_new(self.run, code) };
        (!raw.is_null()).then_some(Thread { raw, done: None })
    }

    fn within<T>(&self, host: &mut dyn Host, f: impl FnOnce() -> T) -> T {
        // The host lives through the call only; the one before is back after.
        let host = unsafe { std::mem::transmute::<*mut (dyn Host + '_), *mut (dyn Host + 'static)>(host as *mut dyn Host) };
        let before = (self.host.replace(Some(host)), self.slept.replace(false));
        let r = f();
        self.host.set(before.0);
        self.slept.set(before.1);
        r
    }

    /// The script's globals given their first values, in order (once, before
    /// any function): `limit` statements at most.
    pub fn globals(&self, host: &mut dyn Host, limit: usize) -> Result<(), String> {
        let mut why = std::ptr::null();
        let r = self.within(host, || unsafe { ffi::asc_globals(self.run, limit, &mut why) });
        match r {
            0 => Ok(()),
            2 => Err(format!("over {limit} statements")),
            _ => Err(text(why)),
        }
    }

    /// The thread run on till it ends or sleeps, `limit` statements at most.
    pub fn run(&self, t: &mut Thread, host: &mut dyn Host, limit: usize) -> Outcome {
        if let Some(v) = t.done.take() {
            return Outcome::Done(v);
        }
        self.within(host, || match unsafe { ffi::asc_thread_run(t.raw, limit) } {
            0 => {
                let v = unsafe { ffi::asc_thread_return(t.raw) };
                if self.slept.get() {
                    t.done = Some(v);
                    return Outcome::Slept;
                }
                Outcome::Done(v)
            }
            1 => Outcome::Slept,
            2 => Outcome::Limit,
            3 => Outcome::Aborted,
            _ => {
                let (mut f, mut s, mut row, mut col) = (std::ptr::null(), std::ptr::null(), 0, 0);
                let what = text(unsafe { ffi::asc_exception_text(t.raw, &mut f, &mut s, &mut row, &mut col) });
                Outcome::Exception(format!("{what} ({})", place_text(f, s, row, col)))
            }
        })
    }

    /// Where a thread is, the innermost call first.
    pub fn stack(&self, t: &Thread) -> Vec<String> {
        let ctx = unsafe { ffi::asc_thread_context(t.raw) };
        let mut out = Vec::new();
        loop {
            let (mut f, mut s, mut row, mut col) = (std::ptr::null(), std::ptr::null(), 0, 0);
            if unsafe { ffi::asc_where(ctx, out.len() as u32, &mut f, &mut s, &mut row, &mut col) } == 0 {
                return out;
            }
            out.push(place_text(f, s, row, col));
        }
    }

    /// The script's state with these threads asleep or not begun (`cpp/save.cpp`): globals,
    /// every object reached, the functions given as code (their numbers stay).
    pub fn save(&self, threads: &[&Thread]) -> Result<Vec<u8>, String> {
        let asleep: Vec<*mut ffi::Thread> = threads.iter().filter(|t| t.done.is_none()).map(|t| t.raw).collect();
        let (mut len, mut why) = (0, std::ptr::null());
        let p = unsafe { ffi::asc_save(self.run, asleep.as_ptr(), asleep.len(), &mut len, &mut why) };
        if p.is_null() {
            return Err(text(why));
        }
        let mut out = (threads.len() as u32).to_le_bytes().to_vec();
        for t in threads {
            out.push(t.done.is_some() as u8);
            out.extend(t.done.unwrap_or(0).to_le_bytes());
        }
        out.extend(unsafe { std::slice::from_raw_parts(p as *const u8, len) });
        Ok(out)
    }

    /// A state saved, made again in this script: the same one, just built,
    /// nothing of it run (after an error: of no use). Its threads, as given.
    pub fn load(&mut self, bytes: &[u8]) -> Result<Vec<Thread>, String> {
        let short = || "it ends too early".to_string();
        let n = u32::from_le_bytes(bytes.get(..4).ok_or_else(short)?.try_into().unwrap()) as usize;
        let state = bytes.get(4..n.checked_mul(5).ok_or_else(short)? + 4).ok_or_else(short)?;
        let done: Vec<Option<u32>> = state.chunks(5).map(|c| (c[0] != 0).then(|| u32::from_le_bytes(c[1..].try_into().unwrap()))).collect();
        let rest = &bytes[4 + n * 5..];
        let mut asleep = vec![std::ptr::null_mut(); done.iter().filter(|d| d.is_none()).count()];
        let mut why = std::ptr::null();
        if unsafe { ffi::asc_load(self.run, rest.as_ptr() as *const c_char, rest.len(), asleep.as_mut_ptr(), asleep.len(), &mut why) } != 0 {
            return Err(text(why));
        }
        let mut asleep = asleep.into_iter();
        Ok(done.into_iter().map(|d| if d.is_some() { Thread { raw: std::ptr::null_mut(), done: d } } else { Thread { raw: asleep.next().unwrap(), done: None } }).collect())
    }

    /// Functions called that do nothing here, each once.
    pub fn undone(&self) -> Vec<String> {
        std::mem::take(&mut self.said.borrow_mut())
    }

    unsafe fn called(&self, id: i32, g: *mut ffi::Generic) {
        let Some(host) = self.host.get() else {
            return unsafe { ffi::asc_return_default(g) };
        };
        let host = unsafe { &mut *host };
        if id < 0 {
            return unsafe { self.own((wc3::OWN - id) as usize, g, host) };
        }
        let (_, params, returns) = &self.natives[id as usize];
        let args = params.iter().enumerate().map(|(i, k)| unsafe { self.arg(g, i as u32, *k) }).collect();
        match host.native(self, id as usize, args) {
            Ok(v) => unsafe { self.give(g, *returns, v) },
            Err(stop) => unsafe {
                match &stop {
                    Stop::Sleep(v) => self.give(g, *returns, v.clone()),
                    _ => ffi::asc_return_default(g),
                }
                self.stop(stop);
            },
        }
    }

    unsafe fn stop(&self, stop: Stop) {
        unsafe {
            match stop {
                Stop::Sleep(_) => {
                    self.slept.set(true);
                    ffi::asc_suspend();
                }
                Stop::Abort => ffi::asc_abort(),
                Stop::Exception(e) => ffi::asc_exception(CString::new(e).unwrap_or_default().as_ptr()),
            }
        }
    }

    unsafe fn string(&self, g: *mut ffi::Generic, i: u32) -> Vec<u8> {
        unsafe {
            let mut len = 0;
            let p = ffi::asc_string_get(ffi::asc_arg_string(g, i), &mut len);
            std::slice::from_raw_parts(p as *const u8, len).to_vec()
        }
    }

    unsafe fn arg(&self, g: *mut ffi::Generic, i: u32, k: Kind) -> Value {
        unsafe {
            match k {
                Kind::Nothing => Value::Nothing,
                Kind::Int => Value::Int(ffi::asc_arg_bits(g, i, 4) as i32),
                Kind::Real => Value::Real(real(ffi::asc_arg_bits(g, i, 4) as u32)),
                Kind::Bool => Value::Bool(ffi::asc_arg_bits(g, i, 1) != 0),
                Kind::Str => Value::Str(self.string(g, i)),
                Kind::Handle => Value::Handle(ffi::asc_arg_handle(g, i)),
                Kind::Code => Value::Code(ffi::asc_code(self.run, ffi::asc_arg_function(g, i))),
            }
        }
    }

    unsafe fn give(&self, g: *mut ffi::Generic, k: Kind, v: Value) {
        unsafe {
            match (k, v) {
                (Kind::Nothing, _) => {}
                (Kind::Int, Value::Int(i)) => ffi::asc_return_bits(g, i as u32 as u64, 4),
                (Kind::Real, Value::Real(r)) => ffi::asc_return_bits(g, r as u64, 4),
                (Kind::Bool, Value::Bool(b)) => ffi::asc_return_bits(g, b as u64, 1),
                (Kind::Str, Value::Str(s)) => ffi::asc_return_string(g, s.as_ptr() as *const c_char, s.len()),
                (Kind::Handle, Value::Handle(h)) => ffi::asc_return_bits(g, h as u64, 4),
                (Kind::Code, Value::Code(f)) => ffi::asc_return_function(g, ffi::asc_function_of(self.run, f)),
                _ => ffi::asc_return_default(g),
            }
        }
    }

    /// UjAPI's own function ([`wc3::FUNCTIONS`], then [`wc3::STD`]).
    unsafe fn own(&self, n: usize, g: *mut ffi::Generic, host: &mut dyn Host) {
        let decl = wc3::FUNCTIONS.get(n).copied().or_else(|| wc3::STD.get(n - wc3::FUNCTIONS.len()).map(|(_, d)| *d)).unwrap_or_default();
        let name = decl.split('(').next().unwrap_or_default().rsplit(' ').next().unwrap_or_default();
        let int = |v: i64| unsafe { ffi::asc_return_bits(g, v as u64, if decl.starts_with("int64") { 8 } else { 4 }) };
        unsafe {
            match name {
                "print" => host.print(&String::from_utf8_lossy(&self.string(g, 0))),
                "FourCC" => int(self.string(g, 0).iter().take(4).fold(0u32, |n, b| n << 8 | *b as u32) as i64),
                // (UjAPI's: 0 for an empty one; the other the same, unsigned.)
                "hash" | "hash64" => {
                    let text = self.string(g, 0);
                    let v = if text.is_empty() { 0 } else { host.string_hash(&text) };
                    int(if name == "hash" { v as i64 } else { v as u32 as i64 })
                }
                "GetCallbackAddress" | "GetBoolexprAddress" => int(ffi::asc_code(self.run, ffi::asc_arg_function(g, 0)) as i64),
                "get_ns" => int(host.time()),
                "get_us" => int(host.time() / 1000),
                "get_ms" => int(host.time() / 1_000_000),
                "sleep" | "sleep_ns" | "sleep_us" | "sleep_ms" | "TriggerSleepAction" => {
                    let whole = || ffi::asc_arg_bits(g, 0, 4) as u32 as f64;
                    let seconds = match name {
                        "sleep_ns" => whole() / 1e9,
                        "sleep_us" => whole() / 1e6,
                        "sleep_ms" => whole() / 1e3,
                        _ if decl.contains("double") => f64::from_bits(ffi::asc_arg_bits(g, 0, 8)),
                        _ => f32::from_bits(ffi::asc_arg_bits(g, 0, 4) as u32) as f64,
                    };
                    if let Err(stop) = host.sleep(self, seconds) {
                        self.stop(stop);
                    }
                }
                "yield" => {
                    if host.yields() {
                        self.stop(Stop::Sleep(Value::Nothing));
                    }
                }
                "createThread" | "createCoRoutine" => {
                    let raw = ffi::asc_thread_with(self.run, ffi::asc_arg_function(g, 0), ffi::asc_arg_object(g, 1));
                    if raw.is_null() || !host.create(self, Thread { raw, done: None }, name == "createCoRoutine") {
                        self.say(decl);
                    }
                }
                "enable_string_caching" => {}
                // Not here (a command of the system never): said once.
                _ => {
                    ffi::asc_return_default(g);
                    self.say(decl);
                }
            }
        }
    }

    fn say(&self, decl: &str) {
        let mut said = self.said.borrow_mut();
        if !said.iter().any(|s| s == decl) {
            said.push(decl.into());
        }
    }
}

impl Drop for Script {
    fn drop(&mut self) {
        // The functions held, the contexts: before the engine.
        unsafe { ffi::asc_run_free(self.run) }
    }
}

/// (For a debugger: each statement of every thread told to `line`.)
impl Script {
    /// # Safety
    /// `host` lives as long as the script, or till another is set.
    pub unsafe fn on_line(&self, line: Option<ffi::LineFn>, host: *mut c_void) {
        unsafe { ffi::asc_run_line(self.run, line, host) }
    }
}
