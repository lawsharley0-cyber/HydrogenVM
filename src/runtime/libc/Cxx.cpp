// HydrogenVM — the parts of the C++ runtime (libstdc++ / libc++abi) that
// apps import directly: operator new/delete, guard variables, atexit,
// exception entry points, SJLJ unwinder registration.
//
// Exceptions and the SJLJ unwinder live in Unwind.cpp.
#include <atomic>
#include "runtime/Process.hpp"
#include <cxxabi.h>

namespace Hydrogen::Runtime {
namespace {

uint32_t x_new(Ctx& x, uint32_t n) {
    const uint32_t a = x.proc.heap().alloc(n);
    if (!a) throw std::runtime_error("operator new: out of guest memory");
    return a;
}
uint32_t x_new_nothrow(Ctx& x, uint32_t n, GuestPtr) { return x.proc.heap().alloc(n); }
void x_delete(Ctx& x, GuestPtr p) { x.proc.heap().free(p); }
void x_delete2(Ctx& x, GuestPtr p, GuestPtr) { x.proc.heap().free(p); }

// Arrays of objects (Itanium C++ ABI 3.3.3, and ARM's 3.2.2): `padding` bytes before the first element hold
// the size of one element and, last, the count.
void each(Ctx& x, uint32_t fn, std::initializer_list<uint32_t> args) { if (fn) x.proc.callGuest(x.cpu, fn, args); }
void x_vec_dtor(Ctx& x, GuestPtr a, uint32_t n, uint32_t size, uint32_t dtor) {
    while (dtor && n--) each(x, dtor, {a + n * size});
}
void x_vec_ctor(Ctx& x, GuestPtr a, uint32_t n, uint32_t size, uint32_t ctor, uint32_t) {
    for (uint32_t i = 0; ctor && i < n; ++i) each(x, ctor, {a + i * size});
}
void x_vec_cctor(Ctx& x, GuestPtr to, GuestPtr from, uint32_t n, uint32_t size, uint32_t ctor, uint32_t) {
    for (uint32_t i = 0; ctor && i < n; ++i) each(x, ctor, {to + i * size, from + i * size});
}
uint32_t vecNew(Ctx& x, uint32_t n, uint32_t size, uint32_t padding, uint32_t ctor, uint32_t alloc) {
    const uint64_t bytes = uint64_t(n) * size + padding;
    if (bytes > 0x7FFFFFFFu) throw std::runtime_error("operator new[]: out of guest memory");
    uint32_t a = alloc ? uint32_t(x.proc.callGuest(x.cpu, alloc, {uint32_t(bytes)})) : x_new(x, uint32_t(bytes));
    if (!a) return 0;
    a += padding;
    if (padding >= 8) x.mem.write<uint32_t>(a - 8, size);
    if (padding) x.mem.write<uint32_t>(a - 4, n);
    x_vec_ctor(x, a, n, size, ctor, 0);
    return a;
}
uint32_t x_vec_new(Ctx& x, uint32_t n, uint32_t size, uint32_t padding, uint32_t ctor, uint32_t) { return vecNew(x, n, size, padding, ctor, 0); }
uint32_t x_vec_new2(Ctx& x, uint32_t n, uint32_t size, uint32_t padding, uint32_t ctor, uint32_t, uint32_t alloc, uint32_t) {
    return vecNew(x, n, size, padding, ctor, alloc);
}
template <bool Sized> void x_vec_delete2(Ctx& x, GuestPtr a, uint32_t size, uint32_t padding, uint32_t dtor, uint32_t dealloc) {
    if (!a) return;
    const uint32_t n = padding ? x.mem.read<uint32_t>(a - 4) : 0;
    x_vec_dtor(x, a, n, size, dtor);
    if (!dealloc) x.proc.heap().free(a - padding);
    else if (Sized) each(x, dealloc, {a - padding, n * size + padding});
    else each(x, dealloc, {a - padding});
}
void x_vec_delete(Ctx& x, GuestPtr a, uint32_t size, uint32_t padding, uint32_t dtor) { x_vec_delete2<false>(x, a, size, padding, dtor, 0); }

// Guard variables: byte 0 set = initialised. We serialise with one lock;
// recursion from the same thread is a program error anyway.
struct Guards { explicit Guards(Process&) {} std::recursive_mutex mu; };
int32_t x_guard_acquire(Ctx& x, GuestPtr g) {
    if (x.mem.read<uint8_t>(g) & 1) return 0;
    x.proc.service<Guards>().mu.lock();
    if (x.mem.read<uint8_t>(g) & 1) { x.proc.service<Guards>().mu.unlock(); return 0; }
    return 1;
}
void x_guard_release(Ctx& x, GuestPtr g) { x.mem.write<uint8_t>(g, 1); x.proc.service<Guards>().mu.unlock(); }
void x_guard_abort(Ctx& x, GuestPtr) { x.proc.service<Guards>().mu.unlock(); }


void x_void1(Ctx&, GuestPtr) {}
// std::set_terminate / set_unexpected keep the handler and return the previous one (crash
// reporters such as HockeyApp install theirs at launch; Terraria 1.2 stopped on the stub).
// std::terminate calls the installed handler first, as libc++abi does.
struct TerminateHandlers { explicit TerminateHandlers(Process&) {} std::atomic<uint32_t> terminate{0}, unexpected{0}; };
TerminateHandlers& TH(Ctx& x) { return x.proc.service<TerminateHandlers>(); }
uint32_t x_setTerminate(Ctx& x, uint32_t h) { return TH(x).terminate.exchange(h); }
uint32_t x_getTerminate(Ctx& x) { return TH(x).terminate.load(); }
uint32_t x_setUnexpected(Ctx& x, uint32_t h) { return TH(x).unexpected.exchange(h); }
uint32_t x_getUnexpected(Ctx& x) { return TH(x).unexpected.load(); }
void x_terminate(Ctx& x) {
    if (const uint32_t h = TH(x).terminate.exchange(0)) x.proc.callGuest(x.cpu, h, {});   // a handler must not return
    throw std::runtime_error("std::terminate() called");
}
void x_pure_virtual(Ctx&) { throw std::runtime_error("pure virtual function called"); }
void x_throw_msg(Ctx& x, GuestPtr msg) {
    throw std::runtime_error("C++ library error: " + (msg ? x.proc.readCString(msg) : std::string("(no message)")));
}
uint32_t x_demangle(Ctx& x, GuestPtr mangled, GuestPtr buf, GuestPtr lenp, GuestPtr statusp) {
    int st = 0;
    char* d = abi::__cxa_demangle(x.proc.readCString(mangled).c_str(), nullptr, nullptr, &st);
    if (statusp) x.mem.write<int32_t>(statusp, st);
    if (!d || st) { std::free(d); return 0; }
    const std::string s = d;
    std::free(d);
    if (buf) x.proc.heap().free(buf);
    const uint32_t out = x.proc.allocCString(s);
    if (lenp) x.mem.write<uint32_t>(lenp, uint32_t(s.size() + 1));
    return out;
}

} // namespace

void registerCxxRuntime(Process& p) {
    for (const char* n : {"__Znwj", "__Znaj", "__Znwm", "__Znam"}) p.def<&x_new>(n);
    for (const char* n : {"__ZnwjRKSt9nothrow_t", "__ZnajRKSt9nothrow_t", "__ZnwmRKSt9nothrow_t", "__ZnamRKSt9nothrow_t"}) p.def<&x_new_nothrow>(n);
    for (const char* n : {"__ZdlPv", "__ZdaPv"}) p.def<&x_delete>(n);
    for (const char* n : {"__ZdlPvRKSt9nothrow_t", "__ZdaPvRKSt9nothrow_t", "__ZdlPvj", "__ZdaPvj"}) p.def<&x_delete2>(n);
    p.defineDataBlock("__ZSt7nothrow", 4);
    p.defineDataBlock("___dso_handle", 4);
    p.def<&x_guard_acquire>("___cxa_guard_acquire");
    p.def<&x_guard_release>("___cxa_guard_release");
    p.def<&x_guard_abort>("___cxa_guard_abort");
    p.def<&x_void1>("___cxa_finalize");
    p.def<&x_terminate>("__ZSt9terminatev");
    p.def<&x_setTerminate>("__ZSt13set_terminatePFvvE");
    p.def<&x_getTerminate>("__ZSt13get_terminatev");
    p.def<&x_setUnexpected>("__ZSt14set_unexpectedPFvvE");
    p.def<&x_getUnexpected>("__ZSt14get_unexpectedv");
    p.def<&x_terminate>("___cxa_call_unexpected");
    p.def<&x_vec_ctor>("___cxa_vec_ctor");
    p.def<&x_vec_cctor>("___cxa_vec_cctor");
    p.def<&x_vec_dtor>("___cxa_vec_dtor");
    p.def<&x_vec_dtor>("___cxa_vec_cleanup");
    p.def<&x_vec_new>("___cxa_vec_new");
    p.def<&x_vec_new2>("___cxa_vec_new2");
    p.def<&x_vec_new2>("___cxa_vec_new3");
    p.def<&x_vec_delete>("___cxa_vec_delete");
    p.def<&x_vec_delete2<false>>("___cxa_vec_delete2");
    p.def<&x_vec_delete2<true>>("___cxa_vec_delete3");
    p.def<&x_pure_virtual>("___cxa_pure_virtual");
    p.def<&x_pure_virtual>("___cxa_deleted_virtual");
    p.def<&x_demangle>("___cxa_demangle");
    for (const char* n : {"__ZSt20__throw_length_errorPKc", "__ZSt19__throw_logic_errorPKc", "__ZSt20__throw_out_of_rangePKc",
                          "__ZSt24__throw_out_of_range_fmtPKcz", "__ZSt24__throw_invalid_argumentPKc", "__ZSt21__throw_runtime_errorPKc",
                          "__ZSt19__throw_range_errorPKc", "__ZSt20__throw_domain_errorPKc", "__ZSt22__throw_overflow_errorPKc",
                          "__ZSt23__throw_underflow_errorPKc", "__ZSt19__throw_ios_failurePKc"})
        p.def<&x_throw_msg>(n);
    // These take no argument, so there is no text to read.
    p.def<+[](Ctx&) { throw std::runtime_error("C++ library error: std::bad_alloc (out of memory)"); }>("__ZSt17__throw_bad_allocv");
    p.def<+[](Ctx&) { throw std::runtime_error("C++ library error: std::bad_cast"); }>("__ZSt16__throw_bad_castv");
    p.def<+[](Ctx&) { throw std::runtime_error("C++ library error: std::bad_exception"); }>("__ZSt21__throw_bad_exceptionv");
    p.def<+[](Ctx&) { throw std::runtime_error("C++ library error: std::bad_typeid"); }>("__ZSt18__throw_bad_typeidv");
    p.def<+[](Ctx&) { throw std::runtime_error("C++ library error: std::bad_function_call (an empty std::function)"); }>("__ZSt25__throw_bad_function_callv");
    p.def<+[](Ctx&) { throw std::runtime_error("C++ library error: std::bad_typeid (typeid of a null pointer)"); }>("___cxa_bad_typeid");
    p.def<+[](Ctx&) { throw std::runtime_error("C++ library error: std::bad_cast (failed dynamic_cast to a reference)"); }>("___cxa_bad_cast");
    // Exception-object destructors with nothing to release.
    for (const char* n : {"__ZNSt8bad_castD1Ev", "__ZNSt8bad_castD2Ev", "__ZNSt10bad_typeidD1Ev", "__ZNSt10bad_typeidD2Ev"})
        p.def<+[](Ctx&, GuestPtr self) { return self; }>(n);
}

} // namespace Hydrogen::Runtime
