//! What AngelScript's math calls (cpp/same.h), by the `libm` crate: the same
//! to the bit on every system, as the system's own functions aren't.

macro_rules! math {
    ($($name:ident $namef:ident = $f:ident $ff:ident ($($x:ident),*);)*) => {$(
        #[unsafe(no_mangle)]
        extern "C" fn $name($($x: f64),*) -> f64 {
            libm::$f($($x),*)
        }
        #[unsafe(no_mangle)]
        extern "C" fn $namef($($x: f32),*) -> f32 {
            libm::$ff($($x),*)
        }
    )*};
}

math! {
    asc_m_sin asc_m_sinf = sin sinf (x);
    asc_m_cos asc_m_cosf = cos cosf (x);
    asc_m_tan asc_m_tanf = tan tanf (x);
    asc_m_asin asc_m_asinf = asin asinf (x);
    asc_m_acos asc_m_acosf = acos acosf (x);
    asc_m_atan asc_m_atanf = atan atanf (x);
    asc_m_sinh asc_m_sinhf = sinh sinhf (x);
    asc_m_cosh asc_m_coshf = cosh coshf (x);
    asc_m_tanh asc_m_tanhf = tanh tanhf (x);
    asc_m_log asc_m_logf = log logf (x);
    asc_m_log10 asc_m_log10f = log10 log10f (x);
    asc_m_atan2 asc_m_atan2f = atan2 atan2f (x, y);
    asc_m_pow asc_m_powf = pow powf (x, y);
}
