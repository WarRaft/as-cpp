// Before every C++ file here (build.rs, -include): what C++ leaves to the
// compiler, the processor or the system's library, made the same on all of
// ours. A map's script runs on every player's machine at once: the least
// difference is a desync.
#ifndef ASC_SAME_H
#define ASC_SAME_H

#include <cmath>
#include <math.h>
#include <cstdint>
#include <iterator>
#include <utility>
#include <vector>

// The functions IEEE 754 doesn't say to the bit (sqrt, floor, fmod ... it
// does): Rust's libm (src/math.rs), under the names the library calls.
#define ASC_1(N)                                                                                                       \
    extern "C" double asc_m_##N(double);                                                                               \
    extern "C" float asc_m_##N##f(float);                                                                              \
    inline double asc_##N(double x) { return asc_m_##N(x); }                                                           \
    inline float asc_##N(float x) { return asc_m_##N##f(x); }                                                          \
    inline float asc_##N##f(float x) { return asc_m_##N##f(x); }                                                       \
    namespace std { using ::asc_##N; }
#define ASC_2(N)                                                                                                       \
    extern "C" double asc_m_##N(double, double);                                                                       \
    extern "C" float asc_m_##N##f(float, float);                                                                       \
    inline double asc_##N(double x, double y) { return asc_m_##N(x, y); }                                              \
    inline float asc_##N(float x, float y) { return asc_m_##N##f(x, y); }                                              \
    inline double asc_##N(double x, int y) { return asc_m_##N(x, (double)y); }                                         \
    inline float asc_##N##f(float x, float y) { return asc_m_##N##f(x, y); }                                           \
    namespace std { using ::asc_##N; }
ASC_1(sin) ASC_1(cos) ASC_1(tan) ASC_1(asin) ASC_1(acos) ASC_1(atan)
ASC_1(sinh) ASC_1(cosh) ASC_1(tanh) ASC_1(log) ASC_1(log10)
ASC_2(atan2) ASC_2(pow)
#undef ASC_1
#undef ASC_2

// A real made an integer: past its range C++ says nothing (x86 and ARM
// differ). As x86 has it, where the original game runs: the lowest number.
inline int64_t asc_to_i64(double d) { return d >= -9223372036854775808.0 && d < 9223372036854775808.0 ? (int64_t)d : INT64_MIN; }
inline int32_t asc_to_i32(double d) { return d > -2147483649.0 && d < 2147483648.0 ? (int32_t)d : INT32_MIN; }
// (An unsigned's: below zero its bits.)
inline uint32_t asc_to_u32(double d) { return d < 0 ? (uint32_t)asc_to_i32(d) : (uint32_t)asc_to_i64(d); }
inline uint64_t asc_to_u64(double d) { return d >= 9223372036854775808.0 && d < 18446744073709551616.0 ? (uint64_t)d : (uint64_t)asc_to_i64(d); }

// std::sort leaves equal elements, and the order a script's comparison is
// called in, to the library: a merge sort, by insertion below 8.
template <typename It, typename Less>
void asc_sort(It from, It to, Less less) {
    typedef typename std::iterator_traits<It>::value_type T;
    auto n = to - from;
    if (n < 8) {
        for (decltype(n) i = 1; i < n; i++) {
            T x = std::move(from[i]);
            auto k = i;
            for (; k > 0 && less(x, from[k - 1]); k--) from[k] = std::move(from[k - 1]);
            from[k] = std::move(x);
        }
        return;
    }
    It mid = from + n / 2;
    asc_sort(from, mid, less);
    asc_sort(mid, to, less);
    std::vector<T> out;
    out.reserve((size_t)n);
    It a = from, b = mid;
    while (a != mid && b != to) out.push_back(less(*b, *a) ? std::move(*b++) : std::move(*a++));
    while (a != mid) out.push_back(std::move(*a++));
    while (b != to) out.push_back(std::move(*b++));
    for (decltype(n) i = 0; i < n; i++) from[i] = std::move(out[(size_t)i]);
}
template <typename It>
void asc_sort(It from, It to) {
    typedef typename std::iterator_traits<It>::value_type T;
    asc_sort(from, to, [](const T &a, const T &b) { return a < b; });
}

// (After every header above: the names in what's compiled next.)
#define sin asc_sin
#define cos asc_cos
#define tan asc_tan
#define asin asc_asin
#define acos asc_acos
#define atan asc_atan
#define sinh asc_sinh
#define cosh asc_cosh
#define tanh asc_tanh
#define log asc_log
#define log10 asc_log10
#define atan2 asc_atan2
#define pow asc_pow
#define sinf asc_sinf
#define cosf asc_cosf
#define tanf asc_tanf
#define asinf asc_asinf
#define acosf asc_acosf
#define atanf asc_atanf
#define sinhf asc_sinhf
#define coshf asc_coshf
#define tanhf asc_tanhf
#define logf asc_logf
#define log10f asc_log10f
#define atan2f asc_atan2f
#define powf asc_powf

#endif
