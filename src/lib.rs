//! AngelScript, the C++ library (angelscript/, built by build.rs), for
//! Warcraft III: an engine with JASS's natives in it as UjAPI has them
//! ([`wc3`]), and a script built by AngelScript's own compiler, its
//! messages what's wrong with it.

pub mod ffi;
pub mod jass;
pub mod syntax;
pub mod wc3;

use std::ffi::{CStr, CString, c_char, c_int, c_void};

/// What the compiler says.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    Error,
    Warning,
    Information,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Message {
    /// The section (a file's name, as it was given or included).
    pub section: String,
    /// From 1; 0 when it's not of a place.
    pub row: u32,
    pub col: u32,
    pub kind: Kind,
    pub text: String,
}

/// An #include asked for: `(include, from)` → the section's name and text.
pub type Include<'a> = dyn FnMut(&str, &str) -> Option<(String, Vec<u8>)> + 'a;

struct Host {
    /// The host's function called by a registered one's id (none: its
    /// return is zeros).
    call: Option<Box<dyn FnMut(i32, *mut ffi::Generic) + Send>>,
    include: Option<*mut Include<'static>>,
    /// The last include's name and text, alive till the next.
    last: (CString, Vec<u8>),
}

unsafe extern "C" fn on_call(host: *mut c_void, id: c_int, call: *mut ffi::Generic) {
    let h = unsafe { &mut *(host as *mut Host) };
    match &mut h.call {
        Some(f) => f(id, call),
        None => unsafe { ffi::asc_return_default(call) },
    }
}

unsafe extern "C" fn on_include(host: *mut c_void, include: *const c_char, from: *const c_char, name: *mut *const c_char, text: *mut *const c_char, len: *mut usize) -> c_int {
    let h = unsafe { &mut *(host as *mut Host) };
    let Some(f) = h.include else { return -1 };
    let (inc, fr) = unsafe { (CStr::from_ptr(include).to_string_lossy(), CStr::from_ptr(from).to_string_lossy()) };
    match unsafe { (*f)(&inc, &fr) } {
        Some((n, t)) => {
            h.last = (CString::new(n).unwrap_or_default(), t);
            unsafe {
                *name = h.last.0.as_ptr();
                *text = h.last.1.as_ptr() as *const c_char;
                *len = h.last.1.len();
            }
            0
        }
        None => -1,
    }
}

/// An AngelScript engine: `string`, `array<T>`, `dictionary` and math
/// (AngelScript's add-ons) in it, and what's registered.
pub struct Engine {
    raw: *mut ffi::Engine,
    host: Box<Host>,
}

fn c(s: &str) -> CString {
    CString::new(s).unwrap_or_default()
}

impl Default for Engine {
    fn default() -> Self {
        Self::new()
    }
}

impl Engine {
    pub fn new() -> Engine {
        let mut host = Box::new(Host { call: None, include: None, last: (CString::default(), Vec::new()) });
        let raw = unsafe { ffi::asc_new(&mut *host as *mut Host as *mut c_void, on_call, on_include) };
        assert!(!raw.is_null(), "AngelScript's engine not made");
        Engine { raw, host }
    }

    /// The names of the types registered: object types (`string`,
    /// `array`, the host's), funcdefs, typedefs, enums.
    pub fn type_names(&self) -> Vec<String> {
        let mut out = Vec::new();
        loop {
            let name = unsafe { ffi::asc_type_name(self.raw, out.len()) };
            if name.is_null() {
                return out;
            }
            out.push(unsafe { CStr::from_ptr(name) }.to_string_lossy().into_owned());
        }
    }

    /// AngelScript's version (`2.40.0 WIP`).
    pub fn version() -> String {
        unsafe { CStr::from_ptr(ffi::asc_version()) }.to_string_lossy().into_owned()
    }

    /// AngelScript's options built in (` AS_MAX_PORTABILITY ...`).
    pub fn options() -> String {
        unsafe { CStr::from_ptr(ffi::asc_options()) }.to_string_lossy().into_owned()
    }

    /// The host's functions: a registered function called, by its id.
    pub fn on_call(&mut self, f: impl FnMut(i32, *mut ffi::Generic) + Send + 'static) {
        self.host.call = Some(Box::new(f));
    }

    /// An engine property (`asEEngineProp`) set.
    pub fn property(&mut self, property: i32, value: usize) {
        unsafe { ffi::asc_engine_property(self.raw, property, value) }
    }

    fn result(&mut self, r: c_int, what: &str) -> Result<i32, String> {
        if r >= 0 {
            unsafe { ffi::asc_clear_messages(self.raw) };
            return Ok(r);
        }
        let said: Vec<String> = self.messages().into_iter().map(|m| m.text).collect();
        unsafe { ffi::asc_clear_messages(self.raw) };
        Err(format!("{what}: {r}{}", if said.is_empty() { String::new() } else { format!(" ({})", said.join("; ")) }))
    }

    /// Where what's registered next goes (`""` the global namespace).
    pub fn namespace(&mut self, ns: &str) -> Result<(), String> {
        let r = unsafe { ffi::asc_namespace(self.raw, c(ns).as_ptr()) };
        self.result(r, &format!("namespace {ns}")).map(|_| ())
    }

    /// A value type of `size` bytes of plain data.
    pub fn value_type(&mut self, name: &str, size: i32) -> Result<(), String> {
        let r = unsafe { ffi::asc_value_type(self.raw, c(name).as_ptr(), size) };
        self.result(r, &format!("type {name}")).map(|_| ())
    }

    pub fn funcdef(&mut self, decl: &str) -> Result<(), String> {
        let r = unsafe { ffi::asc_funcdef(self.raw, c(decl).as_ptr()) };
        self.result(r, decl).map(|_| ())
    }

    pub fn typedef(&mut self, name: &str, decl: &str) -> Result<(), String> {
        let r = unsafe { ffi::asc_typedef(self.raw, c(name).as_ptr(), c(decl).as_ptr()) };
        self.result(r, name).map(|_| ())
    }

    /// A global function, its calls the host's by `id`.
    pub fn function(&mut self, decl: &str, id: i32) -> Result<(), String> {
        let r = unsafe { ffi::asc_function(self.raw, c(decl).as_ptr(), id) };
        self.result(r, decl).map(|_| ())
    }

    /// A method of a registered type, its calls the host's by `id`.
    pub fn method(&mut self, ty: &str, decl: &str, id: i32) -> Result<(), String> {
        let r = unsafe { ffi::asc_method(self.raw, c(ty).as_ptr(), c(decl).as_ptr(), id) };
        self.result(r, &format!("{ty}::{decl}")).map(|_| ())
    }

    /// A global variable (`const race RACE_HUMAN`), the engine's storage.
    pub fn global(&mut self, decl: &str, is_string: bool) -> Result<(), String> {
        let r = unsafe { ffi::asc_property(self.raw, c(decl).as_ptr(), is_string as c_int) };
        self.result(r, decl).map(|_| ())
    }

    fn messages(&self) -> Vec<Message> {
        let n = unsafe { ffi::asc_message_count(self.raw) };
        (0..n)
            .map(|i| {
                let (mut section, mut row, mut col, mut ty, mut text) = (std::ptr::null(), 0, 0, 0, std::ptr::null());
                unsafe { ffi::asc_message_at(self.raw, i, &mut section, &mut row, &mut col, &mut ty, &mut text) };
                let s = |p: *const c_char| unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned();
                Message { section: s(section), row: row.max(0) as u32, col: col.max(0) as u32, kind: [Kind::Error, Kind::Warning, Kind::Information].get(ty as usize).copied().unwrap_or(Kind::Error), text: s(text) }
            })
            .collect()
    }

    /// A module built of `sections` (name, text), its #includes by
    /// `include`, `defines` for #if: whether it built, and what the
    /// compiler said.
    pub fn build(&mut self, module: &str, sections: &[(&str, &[u8])], defines: &[&str], include: &mut Include) -> (bool, Vec<Message>) {
        let names: Vec<CString> = sections.iter().map(|(n, _)| c(n)).collect();
        let raw: Vec<ffi::Section> = sections.iter().zip(&names).map(|((_, t), n)| ffi::Section { name: n.as_ptr(), text: t.as_ptr() as *const c_char, len: t.len() }).collect();
        let defs: Vec<CString> = defines.iter().map(|d| c(d)).collect();
        let defp: Vec<*const c_char> = defs.iter().map(|d| d.as_ptr()).collect();
        // The callback lives through the call only.
        let f: *mut Include = include;
        self.host.include = Some(unsafe { std::mem::transmute::<*mut Include, *mut Include<'static>>(f) });
        let r = unsafe { ffi::asc_build(self.raw, c(module).as_ptr(), raw.as_ptr(), raw.len(), defp.as_ptr(), defp.len()) };
        self.host.include = None;
        let messages = self.messages();
        unsafe { ffi::asc_clear_messages(self.raw) };
        (r >= 0, messages)
    }
}

// One thread at a time: what's registered and built, the host's functions
// (Send), an include's callback only while it builds.
unsafe impl Send for Engine {}

impl Drop for Engine {
    fn drop(&mut self) {
        unsafe { ffi::asc_free(self.raw) }
    }
}
