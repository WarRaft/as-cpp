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
