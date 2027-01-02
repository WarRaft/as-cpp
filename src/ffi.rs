//! cpp/glue.cpp's C interface.

use std::ffi::{c_char, c_int, c_void};

#[repr(C)]
pub struct Engine {
    _private: [u8; 0],
}

#[repr(C)]
pub struct Generic {
    _private: [u8; 0],
}

#[repr(C)]
pub struct Section {
    pub name: *const c_char,
    pub text: *const c_char,
    pub len: usize,
}

pub type CallFn = unsafe extern "C" fn(host: *mut c_void, id: c_int, call: *mut Generic);
pub type IncludeFn = unsafe extern "C" fn(host: *mut c_void, include: *const c_char, from: *const c_char, name: *mut *const c_char, text: *mut *const c_char, len: *mut usize) -> c_int;

/// AngelScript's own: an engine, a thread (context), a function; run.cpp's.
macro_rules! opaque {
    ($($n:ident)*) => {$(
        #[repr(C)]
        pub struct $n {
            _private: [u8; 0],
        }
    )*};
}
opaque! { Raw Context Function Run Thread }

pub type LineFn = unsafe extern "C" fn(host: *mut c_void, ctx: *mut Context);

// cpp/run.cpp.
unsafe extern "C" {
    pub fn asc_raw(e: *mut Engine) -> *mut Raw;
    pub fn asc_handle_method(e: *mut Raw, ty: *const c_char, decl: *const c_char, kind: c_int) -> c_int;
    pub fn asc_run_new(e: *mut Raw, module: *const c_char) -> *mut Run;
    pub fn asc_run_free(r: *mut Run);
    pub fn asc_run_line(r: *mut Run, line: Option<LineFn>, host: *mut c_void);
    pub fn asc_global(e: *mut Raw, i: usize, ns: *mut *const c_char, name: *mut *const c_char, is_string: *mut c_int, size: *mut c_int) -> *mut c_void;
    pub fn asc_string_set(at: *mut c_void, text: *const c_char, len: usize);
    pub fn asc_string_get(at: *const c_void, len: *mut usize) -> *const c_char;
    pub fn asc_code(r: *mut Run, f: *mut Function) -> c_int;
    pub fn asc_function_of(r: *mut Run, code: c_int) -> *mut Function;
    pub fn asc_code_name(r: *mut Run, code: c_int) -> *const c_char;
    pub fn asc_find(r: *mut Run, name: *const c_char) -> c_int;
    pub fn asc_thread_new(r: *mut Run, code: c_int) -> *mut Thread;
    pub fn asc_thread_with(r: *mut Run, f: *mut Function, object: *mut c_void) -> *mut Thread;
    pub fn asc_arg_object(g: *mut Generic, i: u32) -> *mut c_void;
    pub fn asc_thread_free(t: *mut Thread);
    pub fn asc_thread_run(t: *mut Thread, limit: usize) -> c_int;
    pub fn asc_thread_return(t: *mut Thread) -> u32;
    pub fn asc_thread_context(t: *mut Thread) -> *mut Context;
    pub fn asc_globals(r: *mut Run, limit: usize, why: *mut *const c_char) -> c_int;
    pub fn asc_suspend();
    pub fn asc_abort();
    pub fn asc_exception(text: *const c_char);
    pub fn asc_where(ctx: *mut Context, level: u32, function: *mut *const c_char, section: *mut *const c_char, row: *mut c_int, col: *mut c_int) -> c_int;
    pub fn asc_place() -> u32;
    pub fn asc_exception_text(t: *mut Thread, function: *mut *const c_char, section: *mut *const c_char, row: *mut c_int, col: *mut c_int) -> *const c_char;
    pub fn asc_arg_bits(g: *mut Generic, i: u32, size: c_int) -> u64;
    pub fn asc_arg_handle(g: *mut Generic, i: u32) -> u32;
    pub fn asc_arg_string(g: *mut Generic, i: u32) -> *const c_void;
    pub fn asc_arg_function(g: *mut Generic, i: u32) -> *mut Function;
    pub fn asc_return_bits(g: *mut Generic, v: u64, size: c_int);
    pub fn asc_return_string(g: *mut Generic, text: *const c_char, len: usize);
    pub fn asc_return_function(g: *mut Generic, f: *mut Function);
    pub fn asc_save(r: *mut Run, threads: *const *mut Thread, n: usize, len: *mut usize, why: *mut *const c_char) -> *const c_char;
    pub fn asc_load(r: *mut Run, bytes: *const c_char, len: usize, threads: *mut *mut Thread, n: usize, why: *mut *const c_char) -> c_int;
}

unsafe extern "C" {
    pub fn asc_new(host: *mut c_void, call: CallFn, include: IncludeFn) -> *mut Engine;
    pub fn asc_free(e: *mut Engine);
    pub fn asc_options() -> *const c_char;
    pub fn asc_version() -> *const c_char;
    pub fn asc_engine_property(e: *mut Engine, property: c_int, value: usize);
    pub fn asc_namespace(e: *mut Engine, ns: *const c_char) -> c_int;
    pub fn asc_value_type(e: *mut Engine, name: *const c_char, size: c_int) -> c_int;
    pub fn asc_int_constructor(e: *mut Engine, ty: *const c_char) -> c_int;
    pub fn asc_funcdef(e: *mut Engine, decl: *const c_char) -> c_int;
    pub fn asc_typedef(e: *mut Engine, name: *const c_char, decl: *const c_char) -> c_int;
    pub fn asc_function(e: *mut Engine, decl: *const c_char, id: c_int) -> c_int;
    pub fn asc_method(e: *mut Engine, ty: *const c_char, decl: *const c_char, id: c_int) -> c_int;
    pub fn asc_property(e: *mut Engine, decl: *const c_char, is_string: c_int) -> c_int;
    pub fn asc_build(e: *mut Engine, module: *const c_char, sections: *const Section, n: usize, defines: *const *const c_char, ndefines: usize) -> c_int;
    pub fn asc_type_name(e: *mut Engine, n: usize) -> *const c_char;
    pub fn asc_predefined(e: *mut Engine) -> *const c_char;
    pub fn asc_message_count(e: *mut Engine) -> usize;
    pub fn asc_message_at(e: *mut Engine, i: usize, section: *mut *const c_char, row: *mut c_int, col: *mut c_int, ty: *mut c_int, text: *mut *const c_char);
    pub fn asc_clear_messages(e: *mut Engine);
    pub fn asc_return_default(call: *mut Generic);
}
