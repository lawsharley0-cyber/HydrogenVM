// HydrogenVM — <math.h>. Uses the host libm (iOS passes floats in core
// registers, which the ABI wrapper takes care of).
#include "runtime/Support.hpp"
#include "runtime/Process.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Hydrogen::Runtime {
namespace {

#define D1(name, expr) double d_##name(Ctx&, double a) { return expr; }
#define D2(name, expr) double d_##name(Ctx&, double a, double b) { return expr; }
#define F1(name, expr) float f_##name(Ctx&, float a) { return expr; }
#define F2(name, expr) float f_##name(Ctx&, float a, float b) { return expr; }

D1(sin, std::sin(a)) D1(cos, std::cos(a)) D1(tan, std::tan(a)) D1(asin, std::asin(a)) D1(acos, std::acos(a))
D1(atan, std::atan(a)) D1(sinh, std::sinh(a)) D1(cosh, std::cosh(a)) D1(tanh, std::tanh(a)) D1(asinh, std::asinh(a))
D1(acosh, std::acosh(a)) D1(atanh, std::atanh(a)) D1(exp, std::exp(a)) D1(exp2, std::exp2(a)) D1(expm1, std::expm1(a))
D1(log, std::log(a)) D1(log2, std::log2(a)) D1(log10, std::log10(a)) D1(log1p, std::log1p(a)) D1(sqrt, std::sqrt(a))
D1(cbrt, std::cbrt(a)) D1(fabs, std::fabs(a)) D1(floor, std::floor(a)) D1(ceil, std::ceil(a)) D1(round, std::round(a))
D1(trunc, std::trunc(a)) D1(rint, std::rint(a)) D1(nearbyint, std::nearbyint(a)) D1(logb, std::logb(a)) D1(erf, std::erf(a))
D1(erfc, std::erfc(a)) D1(tgamma, std::tgamma(a)) D1(lgamma, std::lgamma(a))
D2(atan2, std::atan2(a, b)) D2(pow, std::pow(a, b)) D2(fmod, std::fmod(a, b)) D2(hypot, std::hypot(a, b))
D2(fmin, std::fmin(a, b)) D2(fmax, std::fmax(a, b)) D2(copysign, std::copysign(a, b)) D2(remainder, std::remainder(a, b))
D2(fdim, std::fdim(a, b)) D2(nextafter, std::nextafter(a, b))
F1(sin, std::sin(a)) F1(cos, std::cos(a)) F1(tan, std::tan(a)) F1(asin, std::asin(a)) F1(acos, std::acos(a))
F1(atan, std::atan(a)) F1(sinh, std::sinh(a)) F1(cosh, std::cosh(a)) F1(tanh, std::tanh(a)) F1(exp, std::exp(a))
F1(exp2, std::exp2(a)) F1(log, std::log(a)) F1(log2, std::log2(a)) F1(log10, std::log10(a)) F1(sqrt, std::sqrt(a))
F1(cbrt, std::cbrt(a)) F1(fabs, std::fabs(a)) F1(floor, std::floor(a)) F1(ceil, std::ceil(a)) F1(round, std::round(a))
F1(trunc, std::trunc(a)) F1(rint, std::rint(a)) F1(log1p, std::log1p(a)) F1(expm1, std::expm1(a)) F1(nearbyint, std::nearbyint(a))
F2(atan2, std::atan2(a, b)) F2(pow, std::pow(a, b)) F2(fmod, std::fmod(a, b)) F2(hypot, std::hypot(a, b))
F2(fmin, std::fmin(a, b)) F2(fmax, std::fmax(a, b)) F2(copysign, std::copysign(a, b)) F2(remainder, std::remainder(a, b))

int32_t lround_d(Ctx&, double a) { return int32_t(std::lround(a)); }
int32_t lround_f(Ctx&, float a) { return int32_t(std::lround(a)); }
int32_t lrint_d(Ctx&, double a) { return int32_t(std::lrint(a)); }
int32_t lrint_f(Ctx&, float a) { return int32_t(std::lrint(a)); }
// A value that does not fit answers as VCVT does on ARM: the nearest limit, and 0 for NaN.
int64_t llround_d(Ctx&, double a) {
    if (std::isnan(a)) return 0;
    if (std::fabs(a) >= 0x1p63) return a < 0 ? INT64_MIN : INT64_MAX;
    return std::llround(a);
}
int64_t llround_f(Ctx& x, float a) { return llround_d(x, a); }
int64_t llrint_d(Ctx&, double a) { return std::isfinite(a) ? std::llrint(a) : 0; }
int64_t llrint_f(Ctx&, float a) { return std::isfinite(a) ? std::llrint(a) : 0; }

// ---- the less common half of <math.h>; long double is double on 32-bit ARM
F1(asinh, std::asinh(a)) F1(acosh, std::acosh(a)) F1(atanh, std::atanh(a)) F1(erf, std::erf(a)) F1(erfc, std::erfc(a))
F1(tgamma, std::tgamma(a)) F1(lgamma, std::lgamma(a)) F1(logb, std::logb(a))
F2(fdim, std::fdim(a, b)) F2(nextafter, std::nextafter(a, b))
D1(j0, ::j0(a)) D1(j1, ::j1(a)) D1(y0, ::y0(a)) D1(y1, ::y1(a)) D1(significand, a == 0 || !std::isfinite(a) ? a : std::scalbn(a, -std::ilogb(a)))
D2(scalb, std::isfinite(b) ? (b == std::rint(b) ? std::scalbn(a, int(std::clamp(b, -5000.0, 5000.0))) : std::nan("")) : (b > 0 ? a * b : a / -b))
double jn_d(Ctx&, int32_t n, double a) { return ::jn(n, a); }
double yn_d(Ctx&, int32_t n, double a) { return ::yn(n, a); }
double fma_d(Ctx&, double a, double b, double c) { return std::fma(a, b, c); }
float fma_f(Ctx&, float a, float b, float c) { return std::fma(a, b, c); }
double nan_d(Ctx&, GuestPtr) { return std::nan(""); }
float nan_f(Ctx&, GuestPtr) { return std::nanf(""); }
float nexttoward_f(Ctx&, float a, double b) { return std::nexttoward(a, static_cast<long double>(b)); }
int32_t finite_d(Ctx&, double a) { return std::isfinite(a) ? 1 : 0; }
// Darwin: FP_ILOGB0 and FP_ILOGBNAN are both INT_MIN.
int32_t ilogb_d(Ctx&, double a) { return a == 0 || std::isnan(a) ? INT32_MIN : std::isinf(a) ? INT32_MAX : std::ilogb(a); }
int32_t ilogb_f(Ctx& x, float a) { return ilogb_d(x, a); }
// remquo also stores the low 31 bits of the quotient, with its sign.
double remquo_d(Ctx& x, double a, double b, GuestPtr quo) {
    const double r = std::remainder(a, b);
    int32_t q = 0;
    if (std::isfinite(a) && std::isfinite(b) && b != 0) {
        const double scale = std::fabs(b) > 0x1p900 ? 0x1p-200 : 1, d = std::fabs(b) * scale;   // so that nothing below overflows
        const double low = std::fmod(std::fabs(a) * scale, d * 0x1p31);   // exact; keeps the low bits of the quotient
        const double n = std::rint((low - (std::signbit(a) ? -r : r) * scale) / d);
        q = int32_t(uint32_t(int64_t(n)) & 0x7FFFFFFFu);
        if (std::signbit(a) != std::signbit(b)) q = -q;
    }
    if (quo) x.mem.write<int32_t>(quo, q);
    return r;
}
float remquo_f(Ctx& x, float a, float b, GuestPtr quo) { return float(remquo_d(x, a, b, quo)); }
double lgamma_r_d(Ctx& x, double a, GuestPtr sign) {
    if (sign) x.mem.write<int32_t>(sign, a < 0 && a != std::floor(a) && std::fmod(std::floor(a), 2.0) != 0 ? -1 : 1);
    return std::lgamma(a);
}
float lgamma_r_f(Ctx& x, float a, GuestPtr sign) { return float(lgamma_r_d(x, a, sign)); }

// ---- Accelerate (vDSP): the few vector routines apps use on recorded sound. Talking John
// measures the microphone level with vDSP_maxmgv and scales and converts samples with
// vDSP_vsmul and vDSP_vfix16; without them it never heard the player and its recording and
// playback did not work. Strides are in elements; a stride of 0 or a negative one, or a
// count the guest could not hold, does nothing.
constexpr uint32_t kVdspMax = 16u << 20;
bool vdspOk(int32_t stride, uint32_t n) { return stride > 0 && stride <= 4096 && n > 0 && n <= kVdspMax; }
void vdsp_maxmgv(Ctx& x, GuestPtr a, int32_t ia, GuestPtr c, uint32_t n) {
    if (!c) return;
    float best = 0.0f;
    if (a && vdspOk(ia, n))
        for (uint32_t i = 0; i < n; ++i) best = std::max(best, std::fabs(x.mem.read<float>(a + i * uint32_t(ia) * 4)));
    x.mem.write<float>(c, best);
}
void vdsp_maxv(Ctx& x, GuestPtr a, int32_t ia, GuestPtr c, uint32_t n) {
    if (!c) return;
    float best = -INFINITY;
    if (a && vdspOk(ia, n))
        for (uint32_t i = 0; i < n; ++i) best = std::max(best, x.mem.read<float>(a + i * uint32_t(ia) * 4));
    x.mem.write<float>(c, best);
}
void vdsp_vsmul(Ctx& x, GuestPtr a, int32_t ia, GuestPtr b, GuestPtr c, int32_t ic, uint32_t n) {
    if (!a || !b || !c || !vdspOk(ia, n) || !vdspOk(ic, n)) return;
    const float k = x.mem.read<float>(b);
    for (uint32_t i = 0; i < n; ++i) x.mem.write<float>(c + i * uint32_t(ic) * 4, x.mem.read<float>(a + i * uint32_t(ia) * 4) * k);
}
void vdsp_vfix16(Ctx& x, GuestPtr a, int32_t ia, GuestPtr c, int32_t ic, uint32_t n) {
    if (!a || !c || !vdspOk(ia, n) || !vdspOk(ic, n)) return;
    for (uint32_t i = 0; i < n; ++i) {
        const float v = x.mem.read<float>(a + i * uint32_t(ia) * 4);
        // Truncation toward zero; out-of-range values saturate (the ARM conversion does).
        const int16_t out = !(v == v) ? 0 : v >= 32767.0f ? 32767 : v <= -32768.0f ? -32768 : int16_t(v);
        x.mem.write<int16_t>(c + i * uint32_t(ic) * 2, out);
    }
}
void vdsp_vflt16(Ctx& x, GuestPtr a, int32_t ia, GuestPtr c, int32_t ic, uint32_t n) {
    if (!a || !c || !vdspOk(ia, n) || !vdspOk(ic, n)) return;
    for (uint32_t i = 0; i < n; ++i) x.mem.write<float>(c + i * uint32_t(ic) * 4, float(x.mem.read<int16_t>(a + i * uint32_t(ia) * 2)));
}
double ldexp_d(Ctx&, double a, int32_t e) { return std::ldexp(a, e); }
float ldexp_f(Ctx&, float a, int32_t e) { return std::ldexp(a, e); }
double frexp_d(Ctx& x, double a, GuestPtr e) { int ex; const double r = std::frexp(a, &ex); x.mem.write<int32_t>(e, ex); return r; }
float frexp_f(Ctx& x, float a, GuestPtr e) { int ex; const float r = std::frexp(a, &ex); x.mem.write<int32_t>(e, ex); return r; }
double modf_d(Ctx& x, double a, GuestPtr ip) { double i; const double r = std::modf(a, &i); uint64_t b; std::memcpy(&b, &i, 8); x.mem.write<uint64_t>(ip, b); return r; }
float modf_f(Ctx& x, float a, GuestPtr ip) { float i; const float r = std::modf(a, &i); uint32_t b; std::memcpy(&b, &i, 4); x.mem.write<uint32_t>(ip, b); return r; }
void sincos_d(Ctx& x, double a, GuestPtr s, GuestPtr c) {
    const double sv = std::sin(a), cv = std::cos(a);
    uint64_t b; std::memcpy(&b, &sv, 8); x.mem.write<uint64_t>(s, b); std::memcpy(&b, &cv, 8); x.mem.write<uint64_t>(c, b);
}
void sincos_f(Ctx& x, float a, GuestPtr s, GuestPtr c) {
    const float sv = std::sin(a), cv = std::cos(a);
    uint32_t b; std::memcpy(&b, &sv, 4); x.mem.write<uint32_t>(s, b); std::memcpy(&b, &cv, 4); x.mem.write<uint32_t>(c, b);
}
// ARMv7 iOS returns this 8-byte aggregate through the hidden r0 pointer;
// the float argument is in r1. A uint64_t return has a different ABI.
void sincosf_stret(Ctx& x, GuestPtr out, float a) {
    const float sv = std::sin(a), cv = std::cos(a);
    uint32_t sb, cb;
    std::memcpy(&sb, &sv, 4);
    std::memcpy(&cb, &cv, 4);
    x.mem.write<uint32_t>(out, sb);
    x.mem.write<uint32_t>(out + 4, cb);
}
// struct __sincos_ret { double __sinval, __cosval; } is 16 bytes, returned via sret pointer in r0.
void sincos_stret(Ctx& x, GuestPtr out, double a) {
    const double sv = std::sin(a), cv = std::cos(a);
    uint64_t sb, cb;
    std::memcpy(&sb, &sv, 8);
    std::memcpy(&cb, &cv, 8);
    x.mem.write<uint64_t>(out, sb);
    x.mem.write<uint64_t>(out + 8, cb);
}
double exp10_d(Ctx&, double a) { return std::pow(10.0, a); }
float exp10_f(Ctx&, float a) { return std::pow(10.0f, a); }
int32_t isnan_d(Ctx&, double a) { return std::isnan(a); }
int32_t isinf_d(Ctx&, double a) { return std::isinf(a) ? (a > 0 ? 1 : -1) : 0; }
int32_t isnan_f(Ctx&, float a) { return std::isnan(a); }
int32_t isinf_f(Ctx&, float a) { return std::isinf(a) ? (a > 0 ? 1 : -1) : 0; }
int32_t fpclassify_d(Ctx&, double a) {
    // Darwin FP_* values: NAN 1, INFINITE 2, ZERO 3, NORMAL 4, SUBNORMAL 5
    switch (std::fpclassify(a)) { case FP_NAN: return 1; case FP_INFINITE: return 2; case FP_ZERO: return 3; case FP_SUBNORMAL: return 5; default: return 4; }
}
int32_t fpclassify_f(Ctx& x, float a) { return fpclassify_d(x, a); }

} // namespace

// <fenv.h> on 32-bit ARM Darwin: fenv_t is { uint32_t __fpscr; uint32_t __reserved[3]; } and
// the environment is the FPSCR (rounding mode, flush-to-zero, default NaN, exception flags).
// Clumsy Ninja's FMOD saves and restores it around its mixer; the stubs left fenv_t garbage.
namespace {
constexpr uint32_t kFeFlags = 0x9F;            // IOC DZC OFC UFC IXC IDC (cumulative flags)
constexpr uint32_t kFeRounding = 3u << 22;     // RMode
int32_t fe_getenv(Ctx& x, GuestPtr env) { if (!env) return -1; x.mem.write<uint32_t>(env, x.cpu.fpscr); for (int i = 1; i < 4; ++i) x.mem.write<uint32_t>(env + i * 4, 0); return 0; }
int32_t fe_setenv(Ctx& x, GuestPtr env) {
    // FE_DFL_ENV is a pointer to a default environment; a null pointer is treated the same way.
    x.cpu.fpscr = env ? x.mem.read<uint32_t>(env) : 0;
    return 0;
}
int32_t fe_holdexcept(Ctx& x, GuestPtr env) { fe_getenv(x, env); x.cpu.fpscr &= ~kFeFlags; return 0; }
int32_t fe_updateenv(Ctx& x, GuestPtr env) { const uint32_t raised = x.cpu.fpscr & kFeFlags; fe_setenv(x, env); x.cpu.fpscr |= raised; return 0; }
int32_t fe_getround(Ctx& x) { return int32_t(x.cpu.fpscr & kFeRounding); }
int32_t fe_setround(Ctx& x, int32_t mode) {
    if (uint32_t(mode) & ~kFeRounding) return -1;
    x.cpu.fpscr = (x.cpu.fpscr & ~kFeRounding) | uint32_t(mode);
    return 0;
}
int32_t fe_testexcept(Ctx& x, int32_t mask) { return int32_t(x.cpu.fpscr & uint32_t(mask) & kFeFlags); }
int32_t fe_clearexcept(Ctx& x, int32_t mask) { x.cpu.fpscr &= ~(uint32_t(mask) & kFeFlags); return 0; }
int32_t fe_raiseexcept(Ctx& x, int32_t mask) { x.cpu.fpscr |= uint32_t(mask) & kFeFlags; return 0; }
int32_t fe_getexceptflag(Ctx& x, GuestPtr out, int32_t mask) { if (!out) return -1; x.mem.write<uint16_t>(out, uint16_t(x.cpu.fpscr & uint32_t(mask) & kFeFlags)); return 0; }
int32_t fe_setexceptflag(Ctx& x, GuestPtr in, int32_t mask) {
    if (!in) return -1;
    const uint32_t m = uint32_t(mask) & kFeFlags;
    x.cpu.fpscr = (x.cpu.fpscr & ~m) | (x.mem.read<uint16_t>(in) & m);
    return 0;
}
}  // namespace

void registerLibcMath(Process& p) {
    p.def<&fpclassify_d>("___fpclassify");   // long double is double on 32-bit ARM
    p.def<&fe_getenv>("_fegetenv");
    supportDef<&fe_setenv>(p, "_fesetenv", SupportStatus::Real, "Loads the FPSCR from fenv_t (FE_DFL_ENV/NULL: default); always succeeds, as on ARM");
    supportDef<&fe_holdexcept>(p, "_feholdexcept", SupportStatus::Real, "Saves the FPSCR and clears its exception flags; exceptions never trap on this FPU");
    supportDef<&fe_updateenv>(p, "_feupdateenv", SupportStatus::Real, "Restores the saved FPSCR and re-raises the flags raised meanwhile");
    p.def<&fe_getround>("_fegetround");
    p.def<&fe_setround>("_fesetround");
    p.def<&fe_testexcept>("_fetestexcept");
    supportDef<&fe_clearexcept>(p, "_feclearexcept", SupportStatus::Real, "Clears the requested FPSCR cumulative exception flags");
    supportDef<&fe_raiseexcept>(p, "_feraiseexcept", SupportStatus::Real, "Sets the requested FPSCR cumulative exception flags (no trap, as exceptions are untrapped)");
    p.def<&fe_getexceptflag>("_fegetexceptflag");
    p.def<&fe_setexceptflag>("_fesetexceptflag");
    p.defineDataBlock("__FE_DFL_ENV", 16);   // FE_DFL_ENV: default rounding, no flags (all zero)
#define RD(n) p.def<&d_##n>("_" #n);
#define RF(n) p.def<&f_##n>("_" #n "f");
    RD(sin) RD(cos) RD(tan) RD(asin) RD(acos) RD(atan) RD(sinh) RD(cosh) RD(tanh) RD(asinh) RD(acosh) RD(atanh)
    RD(exp) RD(exp2) RD(expm1) RD(log) RD(log2) RD(log10) RD(log1p) RD(sqrt) RD(cbrt) RD(fabs) RD(floor) RD(ceil)
    RD(round) RD(trunc) RD(rint) RD(nearbyint) RD(logb) RD(erf) RD(erfc) RD(tgamma) RD(lgamma)
    RD(atan2) RD(pow) RD(fmod) RD(hypot) RD(fmin) RD(fmax) RD(copysign) RD(remainder) RD(fdim) RD(nextafter)
    RF(sin) RF(cos) RF(tan) RF(asin) RF(acos) RF(atan) RF(sinh) RF(cosh) RF(tanh) RF(exp) RF(exp2) RF(log) RF(log2)
    RF(log10) RF(sqrt) RF(cbrt) RF(fabs) RF(floor) RF(ceil) RF(round) RF(trunc) RF(rint) RF(log1p) RF(expm1) RF(nearbyint)
    RF(atan2) RF(pow) RF(fmod) RF(hypot) RF(fmin) RF(fmax) RF(copysign) RF(remainder)
#undef RD
#undef RF
    p.def<&lround_d>("_lround");
    p.def<&lround_f>("_lroundf");
    p.def<&lrint_d>("_lrint");
    p.def<&lrint_f>("_lrintf");
    p.def<&llround_d>("_llround");
    p.def<&llrint_d>("_llrint");
    p.def<&llrint_f>("_llrintf");
    p.def<&llround_f>("_llroundf");   // Tiny Wings (#394)
#define RF(n) p.def<&f_##n>("_" #n "f");
#define RD(n) p.def<&d_##n>("_" #n);
    RF(asinh) RF(acosh) RF(atanh) RF(erf) RF(erfc) RF(tgamma) RF(lgamma) RF(logb) RF(fdim) RF(nextafter)
    RD(j0) RD(j1) RD(y0) RD(y1) RD(scalb) RD(significand)
#undef RF
#undef RD
    p.def<&jn_d>("_jn");
    p.def<&yn_d>("_yn");
    p.def<&fma_d>("_fma");
    p.def<&fma_f>("_fmaf");
    p.def<&nan_d>("_nan");
    p.def<&nan_f>("_nanf");
    p.def<&d_nextafter>("_nexttoward");
    p.def<&nexttoward_f>("_nexttowardf");
    p.def<&finite_d>("_finite");
    p.def<&ilogb_d>("_ilogb");
    p.def<&ilogb_f>("_ilogbf");
    p.def<&remquo_d>("_remquo");
    p.def<&remquo_f>("_remquof");
    p.def<&lgamma_r_d>("_lgamma_r");
    p.def<&lgamma_r_f>("_lgammaf_r");
    p.def<&d_lgamma>("_gamma");
    p.def<&d_remainder>("_drem");
    p.def<&ldexp_d>("_scalbln");
    p.def<&ldexp_f>("_scalblnf");
    p.def<&vdsp_maxmgv>("_vDSP_maxmgv");
    p.def<&vdsp_maxv>("_vDSP_maxv");
    p.def<&vdsp_vsmul>("_vDSP_vsmul");
    p.def<&vdsp_vfix16>("_vDSP_vfix16");
    p.def<&vdsp_vflt16>("_vDSP_vflt16");
    p.def<&ldexp_d>("_ldexp");
    p.def<&ldexp_d>("_scalbn");
    p.def<&ldexp_f>("_ldexpf");
    p.def<&ldexp_f>("_scalbnf");
    p.def<&frexp_d>("_frexp");
    p.def<&frexp_f>("_frexpf");
    p.def<&modf_d>("_modf");
    p.def<&modf_f>("_modff");
    p.def<&sincos_d>("___sincos");
    p.def<&sincos_f>("___sincosf");
    p.def<&sincos_stret>("___sincos_stret");
    p.def<&sincosf_stret>("___sincosf_stret");
    p.def<&exp10_d>("___exp10");
    p.def<&exp10_f>("___exp10f");
    p.def<&isnan_d>("___isnand");
    p.def<&isinf_d>("___isinfd");
    p.def<&isnan_f>("___isnanf");
    p.def<&isinf_f>("___isinff");
    p.def<&fpclassify_d>("___fpclassifyd");
    p.def<&fpclassify_f>("___fpclassifyf");
    p.def<&d_sqrt>("___sqrt");
    // long double is double on 32-bit ARM, so the ...l functions are the double ones.
    for (const char* n : {"acos", "acosh", "asin", "asinh", "atan", "atan2", "atanh", "cbrt", "ceil", "copysign", "cos", "cosh", "erf", "erfc",
                          "exp", "exp2", "expm1", "fabs", "fdim", "floor", "fma", "fmax", "fmin", "fmod", "frexp", "hypot", "ilogb", "ldexp",
                          "lgamma", "llrint", "llround", "log", "log10", "log1p", "log2", "logb", "lrint", "lround", "modf", "nan", "nearbyint",
                          "nextafter", "nexttoward", "pow", "remainder", "remquo", "rint", "round", "scalbln", "scalbn", "sin", "sinh", "sqrt",
                          "tan", "tanh", "tgamma", "trunc"})
        if (!p.lookupSymbol("_" + std::string(n) + "l")) p.defineData("_" + std::string(n) + "l", *p.lookupSymbol("_" + std::string(n)));
}

} // namespace Hydrogen::Runtime
