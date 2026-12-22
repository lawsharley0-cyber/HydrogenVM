// HydrogenVM — the rest of libSystem's C library: functions a game can import that no game had
// needed yet when the other files here were written. A missing one stops the game at its first
// call (Tiny Wings at llroundf, #394; Dead Space at fcvt, #624), so this file closes the gap in one
// go: sorting and searching, wide characters, uuid_*, OSAtomic queues, thread attributes, locale
// variants and small POSIX calls. Math is in Math.cpp, streams are in Stdio.cpp. Android games find
// these by the same names, unless Bionic.cpp or BionicExtra.cpp has its own.
#include "runtime/Support.hpp"
#include "runtime/Process.hpp"
#include "DarwinErrno.hpp"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <cwctype>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <sys/times.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace Hydrogen::Runtime {
namespace {

inline void setErrno(Ctx& x, int e) { if (const uint32_t a = x.proc.currentThread().errnoAddr) x.mem.write<uint32_t>(a, uint32_t(e)); }
int32_t hostResult(Ctx& x, int r) { if (r < 0) setErrno(x, darwinErrno(errno)); return r; }
// Another library function by its exported name, with this call's thread.
// Host memory for `n` guest bytes. Past the end of the 4 GB there is no page that could fault, so that is checked here.
uint8_t* span(Ctx& x, GuestPtr p, uint64_t n) {
    if (n && uint64_t(p) + n > Memory::GuestArena::kArenaSize)
        throw CPU::GuestFault(CPU::Exit::MemFault, p, x.cpu.r[CPU::kPC], uint32_t(x.cpu.thumb), "invalid guest memory access (overflow)");
    return x.mem.host(p);
}
uint32_t lib(Ctx& x, const char* symbol, std::initializer_list<uint32_t> args) {
    return uint32_t(x.proc.callGuest(x.cpu, *x.proc.lookupSymbol(symbol), args));
}

// ------------------------------------------------------- sorting and searching ---

// Stable merge sort of guest records. `less0(a, b)` answers the guest comparator's int for two
// guest addresses. Works on a guest copy, so the comparator always sees whole records, and an
// inconsistent comparator can only give a wrong order, never an access outside the array.
template <typename Compare>
bool mergeSort(Ctx& x, GuestPtr base, uint32_t n, uint32_t width, Compare compare) {
    if (n < 2 || !width) return true;
    const uint64_t bytes = uint64_t(n) * width;
    if (bytes > 0x40000000u) return false;
    span(x, base, bytes);
    const uint32_t scratch = x.proc.heap().alloc(uint32_t(bytes));
    if (!scratch) return false;
    uint32_t from = base, to = scratch;
    for (uint64_t run = 1; run < n; run *= 2) {
        for (uint64_t lo = 0; lo < n; lo += run * 2) {
            const uint64_t mid = std::min<uint64_t>(lo + run, n), hi = std::min<uint64_t>(lo + run * 2, n);
            uint64_t a = lo, b = mid;
            for (uint64_t out = lo; out < hi; ++out) {
                const uint32_t pa = from + uint32_t(a * width), pb = from + uint32_t(b * width);
                const bool left = b >= hi || (a < mid && compare(pa, pb) <= 0);
                std::memcpy(x.mem.host(to + uint32_t(out * width)), x.mem.host(left ? pa : pb), width);
                ++(left ? a : b);
            }
        }
        std::swap(from, to);
    }
    if (from != base) std::memcpy(x.mem.host(base), x.mem.host(from), size_t(bytes));
    x.proc.heap().free(scratch);
    return true;
}
int32_t s_mergesort(Ctx& x, GuestPtr base, uint32_t n, uint32_t width, GuestPtr cmp) {
    if (width < 4) { setErrno(x, EINVAL); return -1; }   // as BSD: a record must hold a pointer
    if (mergeSort(x, base, n, width, [&](uint32_t a, uint32_t b) { return int32_t(x.proc.callGuest(x.cpu, cmp, {a, b})); })) return 0;
    setErrno(x, ENOMEM);
    return -1;
}
int32_t s_heapsort(Ctx& x, GuestPtr base, uint32_t n, uint32_t width, GuestPtr cmp) {
    if (!width) { setErrno(x, EINVAL); return -1; }
    if (mergeSort(x, base, n, width, [&](uint32_t a, uint32_t b) { return int32_t(x.proc.callGuest(x.cpu, cmp, {a, b})); })) return 0;
    setErrno(x, ENOMEM);
    return -1;
}
// The _b forms take a block; its code pointer is at offset 12 and gets the block first.
int32_t callBlock(Ctx& x, GuestPtr block, uint32_t a, uint32_t b) {
    return int32_t(x.proc.callGuest(x.cpu, x.mem.read<uint32_t>(block + 12), {block, a, b}));
}
void s_qsort_b(Ctx& x, GuestPtr base, uint32_t n, uint32_t width, GuestPtr block) {
    const auto compare = [&](uint32_t a, uint32_t b) { return callBlock(x, block, a, b); };
    if (mergeSort(x, base, n, width, compare)) return;
    // qsort can't fail: without memory for a merge it sorts in place (heapsort).
    span(x, base, uint64_t(n) * width);
    const auto at = [&](uint32_t i) { return base + i * width; };
    const auto swap = [&](uint32_t a, uint32_t b) { std::swap_ranges(x.mem.host(at(a)), x.mem.host(at(a)) + width, x.mem.host(at(b))); };
    for (uint32_t end = n, start = n / 2; end > 1;) {
        if (start) --start; else swap(--end, 0);
        for (uint64_t root = start, child; (child = 2 * root + 1) < end; root = child) {
            if (child + 1 < end && compare(at(uint32_t(child)), at(uint32_t(child + 1))) < 0) ++child;
            if (compare(at(uint32_t(root)), at(uint32_t(child))) >= 0) break;
            swap(uint32_t(root), uint32_t(child));
        }
    }
}
int32_t s_mergesort_b(Ctx& x, GuestPtr base, uint32_t n, uint32_t width, GuestPtr block) {
    if (mergeSort(x, base, n, width, [&](uint32_t a, uint32_t b) { return callBlock(x, block, a, b); })) return 0;
    setErrno(x, ENOMEM);
    return -1;
}
uint32_t s_bsearch_b(Ctx& x, GuestPtr key, GuestPtr base, uint32_t n, uint32_t width, GuestPtr block) {
    for (uint32_t lo = 0, hi = n; lo < hi;) {
        const uint32_t mid = lo + (hi - lo) / 2, at = base + mid * width;
        const int32_t c = callBlock(x, block, key, at);
        if (!c) return at;
        if (c < 0) hi = mid; else lo = mid + 1;
    }
    return 0;
}
uint32_t s_lfind(Ctx& x, GuestPtr key, GuestPtr base, GuestPtr count, uint32_t width, GuestPtr cmp) {
    const uint32_t n = x.mem.read<uint32_t>(count);
    for (uint32_t i = 0; i < n; ++i)
        if (!uint32_t(x.proc.callGuest(x.cpu, cmp, {key, base + i * width}))) return base + i * width;
    return 0;
}
uint32_t s_lsearch(Ctx& x, GuestPtr key, GuestPtr base, GuestPtr count, uint32_t width, GuestPtr cmp) {
    if (const uint32_t found = s_lfind(x, key, base, count, width, cmp)) return found;
    const uint32_t n = x.mem.read<uint32_t>(count), at = base + n * width;
    std::memcpy(span(x, at, width), span(x, key, width), width);
    x.mem.write<uint32_t>(count, n + 1);
    return at;
}
// struct qelem { next, prev }
void s_insque(Ctx& x, GuestPtr e, GuestPtr pred) {
    const uint32_t next = pred ? x.mem.read<uint32_t>(pred) : 0;
    x.mem.write<uint32_t>(e, next);
    x.mem.write<uint32_t>(e + 4, pred);
    if (pred) x.mem.write<uint32_t>(pred, e);
    if (next) x.mem.write<uint32_t>(next + 4, e);
}
void s_remque(Ctx& x, GuestPtr e) {
    const uint32_t next = x.mem.read<uint32_t>(e), prev = x.mem.read<uint32_t>(e + 4);
    if (next) x.mem.write<uint32_t>(next + 4, prev);
    if (prev) x.mem.write<uint32_t>(prev, next);
}

// ------------------------------------------------------------- bytes and strings ---

int32_t b_ffs(Ctx&, int32_t v) { return v ? __builtin_ctz(uint32_t(v)) + 1 : 0; }
int32_t b_ffsll(Ctx&, int64_t v) { return v ? __builtin_ctzll(uint64_t(v)) + 1 : 0; }
int32_t b_fls(Ctx&, int32_t v) { return v ? 32 - __builtin_clz(uint32_t(v)) : 0; }
int32_t b_flsll(Ctx&, int64_t v) { return v ? 64 - __builtin_clzll(uint64_t(v)) : 0; }
uint32_t b_memccpy(Ctx& x, GuestPtr d, GuestPtr s, int32_t c, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t v = x.mem.read<uint8_t>(s + i);
        x.mem.write<uint8_t>(d + i, v);
        if (v == uint8_t(c)) return d + i + 1;
    }
    return 0;
}
void b_memset_pattern8(Ctx& x, GuestPtr d, GuestPtr pattern, uint32_t n) {
    uint8_t p[8];
    std::memcpy(p, span(x, pattern, 8), 8);
    for (uint32_t i = 0; i < n; ++i) x.mem.write<uint8_t>(d + i, p[i & 7]);
}
uint32_t b_memmem(Ctx& x, GuestPtr hay, uint32_t hn, GuestPtr needle, uint32_t nn) {
    if (!nn || nn > hn) return 0;   // Darwin: an empty needle is not found
    const uint8_t *h = span(x, hay, hn), *k = span(x, needle, nn);
    const uint8_t* at = std::search(h, h + hn, k, k + nn);
    return at == h + hn ? 0 : hay + uint32_t(at - h);
}
uint32_t b_stpncpy(Ctx& x, GuestPtr d, GuestPtr s, uint32_t n) {
    uint32_t end = n;
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t v = end < i ? 0 : x.mem.read<uint8_t>(s + i);
        x.mem.write<uint8_t>(d + i, v);
        if (!v && end == n) end = i;
    }
    return d + end;
}
void b_swab(Ctx& x, GuestPtr s, GuestPtr d, int32_t n) {
    for (int32_t i = 0; i + 1 < n; i += 2) {
        const uint8_t a = x.mem.read<uint8_t>(s + uint32_t(i)), b = x.mem.read<uint8_t>(s + uint32_t(i) + 1);
        x.mem.write<uint8_t>(d + uint32_t(i), b);
        x.mem.write<uint8_t>(d + uint32_t(i) + 1, a);
    }
}
int32_t c_isblank(Ctx&, int32_t c) { return c == ' ' || c == '\t'; }
int32_t c_toascii(Ctx&, int32_t c) { return c & 0x7F; }
int32_t c_digittoint(Ctx&, int32_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    const int32_t lower = c | 0x20;
    return lower >= 'a' && lower <= 'f' ? lower - 'a' + 10 : 0;
}
int64_t c_imaxabs(Ctx&, int64_t v) { return v < 0 ? int64_t(-uint64_t(v)) : v; }
// lldiv_t / imaxdiv_t: two 64-bit numbers, returned through a hidden pointer.
void c_lldiv(Ctx& x, GuestPtr out, int64_t n, int64_t d) {
    const bool valid = d != 0 && !(n == INT64_MIN && d == -1);
    x.mem.write<int64_t>(out, valid ? n / d : 0);
    x.mem.write<int64_t>(out + 8, valid ? n % d : 0);
}

// The conversions here use one byte per character, as wcstombs and mbstowcs in String.cpp do.
int32_t m_mblen(Ctx& x, GuestPtr s, uint32_t n) {
    if (!s) return 0;
    return n ? (x.mem.read<uint8_t>(s) ? 1 : 0) : -1;
}
int32_t m_wctomb(Ctx& x, GuestPtr s, uint32_t wc) {
    if (!s) return 0;
    if (wc > 0xFF) { setErrno(x, 92 /* Darwin EILSEQ */); return -1; }
    x.mem.write<uint8_t>(s, uint8_t(wc));
    return 1;
}
int32_t m_mbsinit(Ctx&, GuestPtr) { return 1; }
uint32_t m_mbsrtowcs(Ctx& x, GuestPtr d, GuestPtr srcp, uint32_t n, GuestPtr) {
    const uint32_t s = x.mem.read<uint32_t>(srcp);
    for (uint32_t i = 0; !d || i < n; ++i) {
        const uint8_t c = x.mem.read<uint8_t>(s + i);
        if (d) x.mem.write<uint32_t>(d + i * 4, c);
        if (!c) { if (d) x.mem.write<uint32_t>(srcp, 0); return i; }
    }
    x.mem.write<uint32_t>(srcp, s + n);
    return n;
}
uint32_t m_wcsrtombs(Ctx& x, GuestPtr d, GuestPtr srcp, uint32_t n, GuestPtr) {
    const uint32_t s = x.mem.read<uint32_t>(srcp);
    for (uint32_t i = 0; !d || i < n; ++i) {
        const uint32_t c = x.mem.read<uint32_t>(s + i * 4);
        if (c > 0xFF) { setErrno(x, 92 /* Darwin EILSEQ */); return UINT32_MAX; }
        if (d) x.mem.write<uint8_t>(d + i, uint8_t(c));
        if (!c) { if (d) x.mem.write<uint32_t>(srcp, 0); return i; }
    }
    x.mem.write<uint32_t>(srcp, s + n * 4);
    return n;
}
// The bounded forms also stop after `most` source characters.
uint32_t m_mbsnrtowcs(Ctx& x, GuestPtr d, GuestPtr srcp, uint32_t most, uint32_t n, GuestPtr) {
    const uint32_t s = x.mem.read<uint32_t>(srcp);
    uint32_t i = 0;
    for (; i < most && (!d || i < n); ++i) {
        const uint8_t c = x.mem.read<uint8_t>(s + i);
        if (d) x.mem.write<uint32_t>(d + i * 4, c);
        if (!c) { if (d) x.mem.write<uint32_t>(srcp, 0); return i; }
    }
    if (d) x.mem.write<uint32_t>(srcp, s + i);
    return i;
}
uint32_t m_wcsnrtombs(Ctx& x, GuestPtr d, GuestPtr srcp, uint32_t most, uint32_t n, GuestPtr) {
    const uint32_t s = x.mem.read<uint32_t>(srcp);
    uint32_t i = 0;
    for (; i < most && (!d || i < n); ++i) {
        const uint32_t c = x.mem.read<uint32_t>(s + i * 4);
        if (c > 0xFF) { setErrno(x, 92 /* Darwin EILSEQ */); return UINT32_MAX; }
        if (d) x.mem.write<uint8_t>(d + i, uint8_t(c));
        if (!c) { if (d) x.mem.write<uint32_t>(srcp, 0); return i; }
    }
    if (d) x.mem.write<uint32_t>(srcp, s + i * 4);
    return i;
}

// --------------------------------------------------------------- wide strings ---

uint32_t wat(Ctx& x, GuestPtr s, uint32_t i) { return x.mem.read<uint32_t>(s + i * 4); }
uint32_t wlen(Ctx& x, GuestPtr s, uint32_t max = UINT32_MAX) { uint32_t n = 0; while (n < max && wat(x, s, n)) ++n; return n; }
bool inSet(Ctx& x, GuestPtr set, uint32_t c) { for (uint32_t i = 0, v; (v = wat(x, set, i)); ++i) if (v == c) return true; return false; }
uint32_t w_span(Ctx& x, GuestPtr s, GuestPtr set, bool inside) {
    uint32_t n = 0;
    for (uint32_t c; (c = wat(x, s, n)) && inSet(x, set, c) == inside; ++n) {}
    return n;
}
uint32_t w_wcsspn(Ctx& x, GuestPtr s, GuestPtr set) { return w_span(x, s, set, true); }
uint32_t w_wcscspn(Ctx& x, GuestPtr s, GuestPtr set) { return w_span(x, s, set, false); }
uint32_t w_wcspbrk(Ctx& x, GuestPtr s, GuestPtr set) {
    const uint32_t at = w_wcscspn(x, s, set);
    return wat(x, s, at) ? s + at * 4 : 0;
}
uint32_t w_wcstok(Ctx& x, GuestPtr s, GuestPtr sep, GuestPtr last) {
    if (!s && !(s = x.mem.read<uint32_t>(last))) return 0;
    s += w_wcsspn(x, s, sep) * 4;
    if (!wat(x, s, 0)) { x.mem.write<uint32_t>(last, 0); return 0; }
    const uint32_t end = s + w_wcscspn(x, s, sep) * 4;
    const bool more = x.mem.read<uint32_t>(end) != 0;
    if (more) x.mem.write<uint32_t>(end, 0);
    x.mem.write<uint32_t>(last, more ? end + 4 : 0);
    return s;
}
uint32_t w_wcsnlen(Ctx& x, GuestPtr s, uint32_t max) { return wlen(x, s, max); }
uint32_t w_wcsdup(Ctx& x, GuestPtr s) {
    const uint32_t bytes = (wlen(x, s) + 1) * 4, d = x.proc.heap().alloc(bytes);
    if (d) std::memcpy(x.mem.host(d), x.mem.host(s), bytes); else setErrno(x, ENOMEM);
    return d;
}
uint32_t w_wcpcpy(Ctx& x, GuestPtr d, GuestPtr s) {
    const uint32_t n = wlen(x, s);
    const uint64_t bytes = (uint64_t(n) + 1) * 4;
    std::memmove(span(x, d, bytes), span(x, s, bytes), size_t(bytes));
    return d + n * 4;
}
uint32_t w_wcpncpy(Ctx& x, GuestPtr d, GuestPtr s, uint32_t n) {
    const uint32_t len = wlen(x, s, n);
    for (uint32_t i = 0; i < n; ++i) x.mem.write<uint32_t>(d + i * 4, i < len ? wat(x, s, i) : 0);
    return d + len * 4;
}
uint32_t w_wcslcpy(Ctx& x, GuestPtr d, GuestPtr s, uint32_t size) {
    const uint32_t len = wlen(x, s);
    if (size) {
        const uint32_t n = std::min(len, size - 1);
        for (uint32_t i = 0; i < n; ++i) x.mem.write<uint32_t>(d + i * 4, wat(x, s, i));
        x.mem.write<uint32_t>(d + n * 4, 0);
    }
    return len;
}
uint32_t w_wcslcat(Ctx& x, GuestPtr d, GuestPtr s, uint32_t size) {
    const uint32_t have = wlen(x, d, size);
    return have + (have == size ? wlen(x, s) : w_wcslcpy(x, d + have * 4, s, size - have));
}
uint32_t wideLower(uint32_t c) { return uint32_t(std::towlower(wint_t(c))); }
int32_t w_wcsncasecmp(Ctx& x, GuestPtr a, GuestPtr b, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t p = wideLower(wat(x, a, i)), q = wideLower(wat(x, b, i));
        if (p != q) return p < q ? -1 : 1;
        if (!p) break;
    }
    return 0;
}
int32_t w_wcscasecmp(Ctx& x, GuestPtr a, GuestPtr b) { return w_wcsncasecmp(x, a, b, UINT32_MAX); }

// Classes of wide characters: ASCII and Latin-1 by the C locale's rules, everything above from the
// host's tables. A wctype_t is the index into kClasses plus one; 0 is an unknown name.
const char* const kClasses[] = {"alnum", "alpha", "blank", "cntrl", "digit", "graph", "lower", "print", "punct", "space", "upper", "xdigit"};
bool wideIs(uint32_t c, uint32_t type) {
    if (type == 0 || type > std::size(kClasses) || c == UINT32_MAX) return false;
    if (c < 0x80) {
        const int v = int(c);
        switch (type) {
        case 1: return std::isalnum(v); case 2: return std::isalpha(v); case 3: return v == ' ' || v == '\t';
        case 4: return std::iscntrl(v); case 5: return std::isdigit(v); case 6: return std::isgraph(v);
        case 7: return std::islower(v); case 8: return std::isprint(v); case 9: return std::ispunct(v);
        case 10: return std::isspace(v); case 11: return std::isupper(v); default: return std::isxdigit(v);
        }
    }
    return std::iswctype(wint_t(c), std::wctype(kClasses[type - 1])) != 0;
}
template <uint32_t Type> int32_t w_is(Ctx&, uint32_t c) { return wideIs(c, Type) ? 1 : 0; }
template <uint32_t Type> int32_t w_is_l(Ctx&, uint32_t c, GuestPtr) { return wideIs(c, Type) ? 1 : 0; }
template <uint32_t Type> int32_t c_is_l(Ctx&, uint32_t c, GuestPtr) { return c < 0x80 && wideIs(c, Type) ? 1 : 0; }
uint32_t w_wctype(Ctx& x, GuestPtr name) {
    const std::string want = x.proc.readCString(name);
    for (uint32_t i = 0; i < std::size(kClasses); ++i) if (want == kClasses[i]) return i + 1;
    return 0;
}
int32_t w_iswctype(Ctx&, uint32_t c, uint32_t type) { return wideIs(c, type) ? 1 : 0; }
uint32_t w_wctrans(Ctx& x, GuestPtr name) {
    const std::string want = x.proc.readCString(name);
    return want == "tolower" ? 1 : want == "toupper" ? 2 : 0;
}
uint32_t w_towctrans(Ctx&, uint32_t c, uint32_t how) { return how == 1 ? wideLower(c) : how == 2 ? uint32_t(std::towupper(wint_t(c))) : c; }
// Columns: 0 for NUL and combining marks, 2 for East Asian wide characters, -1 for controls.
int32_t w_wcwidth(Ctx&, uint32_t c) {
    if (!c) return 0;
    if (c < 0x20 || (c >= 0x7F && c < 0xA0)) return -1;
    if (c >= 0x300 && c < 0x370) return 0;
    const bool wide = (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0xA4CF && c != 0x303F) || (c >= 0xAC00 && c <= 0xD7A3) ||
                      (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE6F) || (c >= 0xFF00 && c <= 0xFF60) ||
                      (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x20000 && c <= 0x3FFFD);
    return wide ? 2 : 1;
}
int32_t w_wcswidth(Ctx& x, GuestPtr s, uint32_t n) {
    int32_t total = 0;
    for (uint32_t i = 0, c; i < n && (c = wat(x, s, i)); ++i) {
        const int32_t w = w_wcwidth(x, c);
        if (w < 0) return -1;
        total += w;
    }
    return total;
}

// -------------------------------------------------------------- locale variants ---
// There is one locale (see newlocale), so the _l forms are the plain functions minus one argument.

int32_t l_strtol(Ctx& x, GuestPtr s, GuestPtr e, int32_t base, GuestPtr) { return int32_t(lib(x, "_strtol", {s, e, uint32_t(base)})); }
uint32_t l_strtoul(Ctx& x, GuestPtr s, GuestPtr e, int32_t base, GuestPtr) { return lib(x, "_strtoul", {s, e, uint32_t(base)}); }
uint64_t l_strtoll(Ctx& x, GuestPtr s, GuestPtr e, int32_t base, GuestPtr) { return x.proc.callGuest(x.cpu, *x.proc.lookupSymbol("_strtoll"), {s, e, uint32_t(base)}); }
uint64_t l_strtoull(Ctx& x, GuestPtr s, GuestPtr e, int32_t base, GuestPtr) { return x.proc.callGuest(x.cpu, *x.proc.lookupSymbol("_strtoull"), {s, e, uint32_t(base)}); }
double parseDouble(Ctx& x, GuestPtr s, GuestPtr e) {
    const uint64_t bits = x.proc.callGuest(x.cpu, *x.proc.lookupSymbol("_strtod"), {s, e});
    double v; std::memcpy(&v, &bits, 8); return v;
}
double l_strtod(Ctx& x, GuestPtr s, GuestPtr e, GuestPtr) { return parseDouble(x, s, e); }
double l_atof(Ctx& x, GuestPtr s, GuestPtr) { return parseDouble(x, s, 0); }
float l_strtof(Ctx& x, GuestPtr s, GuestPtr e, GuestPtr) {
    const uint32_t bits = lib(x, "_strtof", {s, e});
    float v; std::memcpy(&v, &bits, 4); return v;
}
int32_t l_strcoll(Ctx& x, GuestPtr a, GuestPtr b, GuestPtr) { return int32_t(lib(x, "_strcoll", {a, b})); }
uint32_t l_strxfrm(Ctx& x, GuestPtr d, GuestPtr s, uint32_t n, GuestPtr) { return lib(x, "_strxfrm", {d, s, n}); }
uint32_t l_strftime(Ctx& x, GuestPtr d, uint32_t n, GuestPtr f, GuestPtr tm, GuestPtr) { return lib(x, "_strftime", {d, n, f, tm}); }
uint32_t l_localeconv(Ctx& x, GuestPtr) { return lib(x, "_localeconv", {}); }
uint32_t l_towlower(Ctx& x, uint32_t c, GuestPtr) { return lib(x, "_towlower", {c}); }
uint32_t l_towupper(Ctx& x, uint32_t c, GuestPtr) { return lib(x, "_towupper", {c}); }
int32_t l_wcscoll(Ctx& x, GuestPtr a, GuestPtr b, GuestPtr) { return int32_t(lib(x, "_wcscoll", {a, b})); }
uint32_t l_wcsxfrm(Ctx& x, GuestPtr d, GuestPtr s, uint32_t n, GuestPtr) { return lib(x, "_wcsxfrm", {d, s, n}); }
// Message catalogues: a phone has none installed for games, so the caller's own text is used.
uint32_t l_catopen(Ctx& x, GuestPtr, int32_t) { setErrno(x, 2 /* ENOENT */); return UINT32_MAX; }
uint32_t l_catgets(Ctx&, uint32_t, int32_t, int32_t, GuestPtr fallback) { return fallback; }
int32_t l_catclose(Ctx& x, uint32_t) { setErrno(x, 9 /* EBADF */); return -1; }
uint32_t l_nl_langinfo(Ctx& x, int32_t item, GuestPtr) { return lib(x, "_nl_langinfo", {uint32_t(item)}); }

// ------------------------------------------------------------------------ time ---

uint32_t t_asctime_r(Ctx& x, GuestPtr tm, GuestPtr out) {
    static const char kDays[] = "SunMonTueWedThuFriSat", kMonths[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    int32_t v[7];   // sec min hour mday mon year wday
    for (uint32_t i = 0; i < 7; ++i) v[i] = x.mem.read<int32_t>(tm + i * 4);
    const bool day = v[6] >= 0 && v[6] < 7, month = v[4] >= 0 && v[4] < 12;
    char text[64];
    std::snprintf(text, sizeof text, "%.3s %.3s%3d %.2d:%.2d:%.2d %d\n", day ? kDays + v[6] * 3 : "???",
                  month ? kMonths + v[4] * 3 : "???", v[3], v[2], v[1], v[0], 1900 + v[5]);
    text[25] = 0;   // the caller's buffer is 26 bytes by contract
    x.mem.copyIn(out, text, std::strlen(text) + 1);
    return out;
}
uint32_t staticText(Ctx& x) {
    static const char key = 0;
    uint32_t& out = x.proc.processSlot(&key);
    if (!out) out = x.proc.heap().allocZeroed(64);
    return out;
}
uint32_t t_asctime(Ctx& x, GuestPtr tm) { return t_asctime_r(x, tm, staticText(x)); }
uint32_t t_ctime_r(Ctx& x, GuestPtr when, GuestPtr out) {
    const uint32_t tm = x.proc.heap().allocZeroed(44);
    lib(x, "_localtime_r", {when, tm});
    t_asctime_r(x, tm, out);
    x.proc.heap().free(tm);
    return out;
}
int32_t t_timelocal(Ctx& x, GuestPtr tm) { return int32_t(lib(x, "_mktime", {tm})); }
// clock_t times(struct tms*): user, system, and the children's two, in 1/100 s.
uint32_t t_times(Ctx& x, GuestPtr out) {
    struct tms t{};
    const clock_t now = ::times(&t);
    const long hz = std::max(1L, ::sysconf(_SC_CLK_TCK));
    auto ticks = [&](clock_t v) { return uint32_t(int64_t(v) * 100 / hz); };
    if (out) {
        x.mem.write<uint32_t>(out, ticks(t.tms_utime));
        x.mem.write<uint32_t>(out + 4, ticks(t.tms_stime));
        x.mem.write<uint32_t>(out + 8, 0);
        x.mem.write<uint32_t>(out + 12, 0);
    }
    return ticks(now);
}

// ------------------------------------------------------------------------ uuid ---
// uuid_t is 16 bytes. Darwin prints capital letters unless the _lower form is asked for.

void u_random(Ctx& x, GuestPtr out) {
    lib(x, "_arc4random_buf", {out, 16});
    x.mem.write<uint8_t>(out + 6, uint8_t((x.mem.read<uint8_t>(out + 6) & 0x0F) | 0x40));
    x.mem.write<uint8_t>(out + 8, uint8_t((x.mem.read<uint8_t>(out + 8) & 0x3F) | 0x80));
}
struct UuidClock { explicit UuidClock(Process&) {} std::mutex mu; uint64_t last = 0; };
void u_time(Ctx& x, GuestPtr out) {
    // 100 ns steps since 1582, from the session's clock, so that a replay makes the same ones.
    uint64_t t = uint64_t(x.proc.wallNowNs()) / 100 + 0x01B21DD213814000ull;
    UuidClock& clock = x.proc.service<UuidClock>();
    { std::lock_guard<std::mutex> lk(clock.mu); if (t <= clock.last) t = clock.last + 1; clock.last = t; }
    lib(x, "_arc4random_buf", {out, 16});   // clock sequence and node
    const uint8_t head[8] = {uint8_t(t >> 24), uint8_t(t >> 16), uint8_t(t >> 8), uint8_t(t), uint8_t(t >> 40), uint8_t(t >> 32),
                             uint8_t(((t >> 56) & 0x0F) | 0x10), uint8_t(t >> 48)};
    x.mem.copyIn(out, head, 8);
    x.mem.write<uint8_t>(out + 8, uint8_t((x.mem.read<uint8_t>(out + 8) & 0x3F) | 0x80));
    x.mem.write<uint8_t>(out + 10, uint8_t(x.mem.read<uint8_t>(out + 10) | 1));   // not a real network card's address
}
void u_print(Ctx& x, GuestPtr in, GuestPtr out, const char* digits) {
    std::string text;
    for (uint32_t i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) text += '-';
        const uint8_t v = x.mem.read<uint8_t>(in + i);
        text += digits[v >> 4];
        text += digits[v & 15];
    }
    x.mem.copyIn(out, text.c_str(), text.size() + 1);
}
void u_unparse(Ctx& x, GuestPtr in, GuestPtr out) { u_print(x, in, out, "0123456789ABCDEF"); }
void u_unparse_lower(Ctx& x, GuestPtr in, GuestPtr out) { u_print(x, in, out, "0123456789abcdef"); }
int32_t u_parse(Ctx& x, GuestPtr in, GuestPtr out) {
    const std::string s = x.proc.readCString(in, 64);
    uint8_t v[16];
    if (s.size() != 36) return -1;
    for (size_t i = 0, n = 0; i < 36; ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (s[i] != '-') return -1; continue; }
        if (!std::isxdigit(uint8_t(s[i]))) return -1;
        const uint8_t d = uint8_t(std::isdigit(uint8_t(s[i])) ? s[i] - '0' : (s[i] | 0x20) - 'a' + 10);
        v[n / 2] = uint8_t(n % 2 ? v[n / 2] | d : d << 4);
        ++n;
    }
    x.mem.copyIn(out, v, 16);
    return 0;
}
void u_clear(Ctx& x, GuestPtr out) { std::memset(span(x, out, 16), 0, 16); }
void u_copy(Ctx& x, GuestPtr d, GuestPtr s) { std::memmove(span(x, d, 16), span(x, s, 16), 16); }
int32_t u_compare(Ctx& x, GuestPtr a, GuestPtr b) { return std::memcmp(span(x, a, 16), span(x, b, 16), 16); }
int32_t u_is_null(Ctx& x, GuestPtr a) { for (uint32_t i = 0; i < 16; ++i) if (x.mem.read<uint8_t>(a + i)) return 0; return 1; }

// -------------------------------------------------------------- OSAtomic queues ---
// OSQueueHead { opaque1, opaque2 }: a stack (last in, first out). OSFifoQueueHead { head, tail,
// lock }: a queue. The guest only passes the head's address, so one host lock per process keeps
// them atomic. `offset` is where an element keeps its link.

struct AtomicQueues { explicit AtomicQueues(Process&) {} std::mutex mu; };
void q_enqueue(Ctx& x, GuestPtr head, GuestPtr e, uint32_t offset) {
    std::lock_guard<std::mutex> lk(x.proc.service<AtomicQueues>().mu);
    x.mem.write<uint32_t>(e + offset, x.mem.read<uint32_t>(head));
    x.mem.write<uint32_t>(head, e);
}
uint32_t q_dequeue(Ctx& x, GuestPtr head, uint32_t offset) {
    std::lock_guard<std::mutex> lk(x.proc.service<AtomicQueues>().mu);
    const uint32_t e = x.mem.read<uint32_t>(head);
    if (e) x.mem.write<uint32_t>(head, x.mem.read<uint32_t>(e + offset));
    return e;
}
void q_fifoEnqueue(Ctx& x, GuestPtr head, GuestPtr e, uint32_t offset) {
    std::lock_guard<std::mutex> lk(x.proc.service<AtomicQueues>().mu);
    x.mem.write<uint32_t>(e + offset, 0);
    if (const uint32_t tail = x.mem.read<uint32_t>(head + 4)) x.mem.write<uint32_t>(tail + offset, e);
    else x.mem.write<uint32_t>(head, e);
    x.mem.write<uint32_t>(head + 4, e);
}
uint32_t q_fifoDequeue(Ctx& x, GuestPtr head, uint32_t offset) {
    std::lock_guard<std::mutex> lk(x.proc.service<AtomicQueues>().mu);
    const uint32_t e = x.mem.read<uint32_t>(head);
    if (!e) return 0;
    const uint32_t next = x.mem.read<uint32_t>(e + offset);
    x.mem.write<uint32_t>(head, next);
    if (!next) x.mem.write<uint32_t>(head + 4, 0);
    return e;
}

// --------------------------------------------------------------------- threads ---

// Attribute getters answer Darwin's defaults: the setters accept anything and change nothing.
template <uint32_t Default> int32_t p_getDefault(Ctx& x, GuestPtr, GuestPtr out) {
    if (!out) return EINVAL;
    x.mem.write<uint32_t>(out, Default);
    return 0;
}
int32_t p_acceptValue(Ctx&, GuestPtr attr, int32_t) { return attr ? 0 : EINVAL; }
int32_t p_acceptAttr(Ctx&, GuestPtr attr) { return attr ? 0 : EINVAL; }
int32_t p_atfork(Ctx&, GuestPtr, GuestPtr, GuestPtr) { return 0; }
int32_t p_isThreaded(Ctx&) { return 1; }
// Unnamed POSIX semaphores do not exist on Darwin: each call fails with ENOSYS there too.
int32_t p_unnamedSemaphore(Ctx& x) { setErrno(x, 78 /* Darwin ENOSYS */); return -1; }
int32_t p_yield3(Ctx&, uint32_t, int32_t, uint32_t) { std::this_thread::yield(); return 0; }

// ------------------------------------------------------------- files and users ---

std::string hostPath(Ctx& x, GuestPtr p) { return x.proc.hostPath(x.proc.readCString(p)); }
int32_t f_creat(Ctx& x, GuestPtr path, uint32_t mode) { return hostResult(x, ::open(hostPath(x, path).c_str(), O_CREAT | O_TRUNC | O_WRONLY, mode_t(mode | 0600))); }
int32_t f_truncate(Ctx& x, GuestPtr path, int64_t size) { return hostResult(x, ::truncate(hostPath(x, path).c_str(), off_t(size))); }
int32_t f_acceptFd(Ctx& x, int32_t fd) { return hostResult(x, ::fcntl(fd, F_GETFD) < 0 ? -1 : 0); }
int32_t f_acceptPath(Ctx& x, GuestPtr path) { struct stat st; return hostResult(x, ::lstat(hostPath(x, path).c_str(), &st)); }
uint32_t f_umask(Ctx& x, uint32_t mask) {
    static const char key = 0;
    uint32_t& stored = x.proc.processSlot(&key);   // mask + 1, so that 0 means "not set yet"
    const uint32_t old = stored ? stored - 1 : 022;
    stored = (mask & 0777) + 1;
    return old;
}
uint32_t f_dirname(Ctx& x, GuestPtr path) {
    std::string p = path ? x.proc.readCString(path) : "";
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    const size_t slash = p.rfind('/');
    if (slash == std::string::npos) p = ".";
    else { p.resize(slash); while (p.size() > 1 && p.back() == '/') p.pop_back(); if (p.empty()) p = "/"; }
    static const char key = 0;
    uint32_t& out = x.proc.processSlot(&key);
    if (!out) out = x.proc.heap().allocZeroed(1024);
    p.resize(std::min<size_t>(p.size(), 1023));
    x.mem.copyIn(out, p.c_str(), p.size() + 1);
    return out;
}
// The sandbox answers these with EPERM, and so does this process.
int32_t x_notPermitted(Ctx& x) { setErrno(x, EPERM); return -1; }
int32_t x_noChild(Ctx& x) { setErrno(x, ECHILD); return -1; }
int32_t u_getpgrp(Ctx& x) { return int32_t(lib(x, "_getpid", {})); }
int32_t u_getpgid(Ctx& x, int32_t) { return u_getpgrp(x); }
int32_t u_sync(Ctx&) { ::sync(); return 0; }

int32_t g_sigismember(Ctx& x, GuestPtr set, int32_t sig) {
    if (sig < 1 || sig > 32) { setErrno(x, EINVAL); return -1; }
    return int32_t((x.mem.read<uint32_t>(set) >> (sig - 1)) & 1);
}
int32_t g_sigpending(Ctx& x, GuestPtr set) { if (set) x.mem.write<uint32_t>(set, 0); return 0; }
uint32_t n_swap32(Ctx&, uint32_t v) { return __builtin_bswap32(v); }
uint32_t n_swap16(Ctx&, uint32_t v) { return __builtin_bswap16(uint16_t(v)); }
// char* getopt state lives in the exported variables, as in every C library.
struct Getopt { explicit Getopt(Process&) {} uint32_t place = 0; uint32_t optarg = 0, optind = 0, opterr = 0, optopt = 0, optreset = 0; };
int32_t o_getopt(Ctx& x, int32_t argc, GuestPtr argv, GuestPtr spec) {
    auto& g = x.proc.service<Getopt>();
    const std::string options = x.proc.readCString(spec);
    uint32_t index = x.mem.read<uint32_t>(g.optind);
    x.mem.write<uint32_t>(g.optarg, 0);
    if (x.mem.read<uint32_t>(g.optreset)) { x.mem.write<uint32_t>(g.optreset, 0); g.place = 0; }
    if (!g.place || !x.mem.read<uint8_t>(g.place)) {
        const uint32_t arg = int32_t(index) < argc ? x.mem.read<uint32_t>(argv + index * 4) : 0;
        if (!arg || x.mem.read<uint8_t>(arg) != '-' || !x.mem.read<uint8_t>(arg + 1)) { g.place = 0; return -1; }
        if (x.mem.read<uint8_t>(arg + 1) == '-' && !x.mem.read<uint8_t>(arg + 2)) { x.mem.write<uint32_t>(g.optind, index + 1); g.place = 0; return -1; }
        g.place = arg + 1;
    }
    const char c = char(x.mem.read<uint8_t>(g.place++));
    x.mem.write<uint32_t>(g.optopt, uint8_t(c));
    const size_t at = c == ':' ? std::string::npos : options.find(c);
    const bool last = !x.mem.read<uint8_t>(g.place);
    if (at == std::string::npos) { if (last) x.mem.write<uint32_t>(g.optind, index + 1); return '?'; }
    if (at + 1 >= options.size() || options[at + 1] != ':') { if (last) x.mem.write<uint32_t>(g.optind, index + 1); return c; }
    if (!last) x.mem.write<uint32_t>(g.optarg, g.place);
    else if (int32_t(++index) < argc) x.mem.write<uint32_t>(g.optarg, x.mem.read<uint32_t>(argv + index * 4));
    else { g.place = 0; x.mem.write<uint32_t>(g.optind, index); return options[0] == ':' ? ':' : '?'; }
    g.place = 0;
    x.mem.write<uint32_t>(g.optind, index + 1);
    return c;
}
int32_t z_check(Ctx&, GuestPtr) { return 1; }

} // namespace

void registerLibcExtra(Process& p) {
    const auto Real = SupportStatus::Real, Approx = SupportStatus::Approx;
#define R(F, NAME, WHAT) supportDef<&F>(p, "_" NAME, Real, WHAT)
#define A(F, NAME, WHAT) supportDef<&F>(p, "_" NAME, Approx, WHAT)
    R(s_mergesort, "mergesort", "stable merge sort, guest comparator");
    R(s_heapsort, "heapsort", "sorts with the guest comparator (order of equal records is unspecified)");
    R(s_qsort_b, "qsort_b", "sorts with a block comparator");
    R(s_mergesort_b, "mergesort_b", "stable sort with a block comparator");
    R(s_mergesort_b, "heapsort_b", "sorts with a block comparator");
    R(s_bsearch_b, "bsearch_b", "binary search with a block comparator");
    R(s_lfind, "lfind", "linear search");
    R(s_lsearch, "lsearch", "linear search, appends when absent");
    R(s_insque, "insque", "doubly linked list insert");
    R(s_remque, "remque", "doubly linked list remove");

    R(b_ffs, "ffs", "lowest set bit"); R(b_ffs, "ffsl", "lowest set bit"); R(b_ffsll, "ffsll", "lowest set bit, 64-bit");
    R(b_fls, "fls", "highest set bit"); R(b_fls, "flsl", "highest set bit"); R(b_flsll, "flsll", "highest set bit, 64-bit");
    R(b_memccpy, "memccpy", "copy until a byte"); R(b_memset_pattern8, "memset_pattern8", "fill with an 8-byte pattern");
    R(b_memmem, "memmem", "byte search"); R(b_stpncpy, "stpncpy", "bounded copy, returns the end"); R(b_swab, "swab", "swaps byte pairs");
    R(c_isblank, "isblank", "space or tab"); R(c_toascii, "toascii", "low 7 bits"); R(c_digittoint, "digittoint", "hex digit value");
    R(w_is<12>, "ishexnumber", "hex digit test"); R(c_imaxabs, "imaxabs", "64-bit absolute value");
    R(c_lldiv, "lldiv", "64-bit quotient and remainder"); R(c_lldiv, "imaxdiv", "64-bit quotient and remainder");
    p.defineData("_strtoimax", *p.lookupSymbol("_strtoll")); p.defineData("_strtoumax", *p.lookupSymbol("_strtoull"));
    p.defineData("_wcstoimax", *p.lookupSymbol("_wcstoll")); p.defineData("_wcstoumax", *p.lookupSymbol("_wcstoull"));
    p.defineData("_strtold", *p.lookupSymbol("_strtod")); p.defineData("_wcstold", *p.lookupSymbol("_wcstod"));   // long double is double
    A(m_mblen, "mblen", "one byte per character"); A(m_wctomb, "wctomb", "one byte per character"); A(m_mbsinit, "mbsinit", "one byte per character: no shift state");
    A(m_mbsrtowcs, "mbsrtowcs", "one byte per character"); A(m_wcsrtombs, "wcsrtombs", "one byte per character");

    R(w_wcsspn, "wcsspn", "wide span"); R(w_wcscspn, "wcscspn", "wide span of others"); R(w_wcspbrk, "wcspbrk", "first of a set");
    R(w_wcstok, "wcstok", "wide tokens"); R(w_wcsnlen, "wcsnlen", "bounded wide length"); R(w_wcsdup, "wcsdup", "wide copy on the heap");
    R(w_wcpcpy, "wcpcpy", "wide copy, returns the end"); R(w_wcpncpy, "wcpncpy", "bounded wide copy, returns the end");
    R(w_wcslcpy, "wcslcpy", "sized wide copy"); R(w_wcslcat, "wcslcat", "sized wide append");
    R(w_wcscasecmp, "wcscasecmp", "wide compare without case"); R(w_wcsncasecmp, "wcsncasecmp", "bounded wide compare without case");
    R(w_is<3>, "iswblank", "wide class"); R(w_is<4>, "iswcntrl", "wide class"); R(w_is<6>, "iswgraph", "wide class"); R(w_is<7>, "iswlower", "wide class");
    R(w_is<8>, "iswprint", "wide class"); R(w_is<9>, "iswpunct", "wide class"); R(w_is<11>, "iswupper", "wide class"); R(w_is<12>, "iswxdigit", "wide class");
    R(w_wctype, "wctype", "class names to indices"); R(w_iswctype, "iswctype", "wide class by index");
    R(w_wctrans, "wctrans", "tolower/toupper to indices"); R(w_towctrans, "towctrans", "wide case by index");
    A(w_wcwidth, "wcwidth", "0, 1 or 2 columns by block"); A(w_wcswidth, "wcswidth", "sum of wcwidth");

    R(l_strtol, "strtol_l", "one locale"); R(l_strtoul, "strtoul_l", "one locale"); R(l_strtoll, "strtoll_l", "one locale"); R(l_strtoull, "strtoull_l", "one locale");
    R(l_strtod, "strtod_l", "one locale"); R(l_strtod, "strtold_l", "one locale; long double is double"); R(l_strtof, "strtof_l", "one locale"); R(l_atof, "atof_l", "one locale");
    R(l_strcoll, "strcoll_l", "one locale"); R(l_strxfrm, "strxfrm_l", "one locale"); R(l_strftime, "strftime_l", "one locale"); R(l_nl_langinfo, "nl_langinfo_l", "one locale");
    R(l_localeconv, "localeconv_l", "one locale"); R(l_towlower, "towlower_l", "one locale"); R(l_towupper, "towupper_l", "one locale");
    R(l_wcscoll, "wcscoll_l", "one locale"); R(l_wcsxfrm, "wcsxfrm_l", "one locale");
    A(m_mbsnrtowcs, "mbsnrtowcs", "one byte per character"); A(m_wcsnrtombs, "wcsnrtombs", "one byte per character");
    R(l_catopen, "catopen", "no message catalogue is installed: ENOENT"); R(l_catgets, "catgets", "the caller's own text");
    R(l_catclose, "catclose", "no catalogue is ever open: EBADF");
#define CLASS_L(TYPE, NAME) R(c_is_l<TYPE>, "is" NAME "_l", "one locale"); R(w_is_l<TYPE>, "isw" NAME "_l", "one locale");
    CLASS_L(1, "alnum") CLASS_L(2, "alpha") CLASS_L(3, "blank") CLASS_L(4, "cntrl") CLASS_L(5, "digit") CLASS_L(6, "graph")
    CLASS_L(7, "lower") CLASS_L(8, "print") CLASS_L(9, "punct") CLASS_L(10, "space") CLASS_L(11, "upper") CLASS_L(12, "xdigit")
#undef CLASS_L

    R(t_asctime_r, "asctime_r", "C date text"); R(t_asctime, "asctime", "C date text"); R(t_ctime_r, "ctime_r", "C date text, local time");
    R(t_timelocal, "timelocal", "same as mktime"); A(t_times, "times", "host process times, no children");

    R(u_random, "uuid_generate", "version 4 from arc4random"); R(u_random, "uuid_generate_random", "version 4 from arc4random");
    A(u_time, "uuid_generate_time", "version 1; the node is random, not a network address");
    R(u_unparse, "uuid_unparse", "capital hex text"); R(u_unparse, "uuid_unparse_upper", "capital hex text"); R(u_unparse_lower, "uuid_unparse_lower", "hex text");
    R(u_parse, "uuid_parse", "text to 16 bytes"); R(u_clear, "uuid_clear", "zeroes"); R(u_copy, "uuid_copy", "16 bytes");
    R(u_compare, "uuid_compare", "byte order"); R(u_is_null, "uuid_is_null", "all zero");

    R(q_enqueue, "OSAtomicEnqueue", "LIFO list under one lock"); R(q_dequeue, "OSAtomicDequeue", "LIFO list under one lock");
    R(q_fifoEnqueue, "OSAtomicFifoEnqueue", "FIFO list under one lock"); R(q_fifoDequeue, "OSAtomicFifoDequeue", "FIFO list under one lock");

    A(p_getDefault<4096>, "pthread_attr_getguardsize", "Darwin default; the setter changes nothing");
    A(p_getDefault<1>, "pthread_attr_getinheritsched", "PTHREAD_INHERIT_SCHED, Darwin's default");
    A(p_getDefault<1>, "pthread_attr_getschedpolicy", "SCHED_OTHER, Darwin's default");
    A(p_getDefault<1>, "pthread_attr_getscope", "PTHREAD_SCOPE_SYSTEM, Darwin's only one");
    A(p_getDefault<2>, "pthread_condattr_getpshared", "PTHREAD_PROCESS_PRIVATE");
    A(p_getDefault<2>, "pthread_mutexattr_getpshared", "PTHREAD_PROCESS_PRIVATE");
    A(p_getDefault<2>, "pthread_rwlockattr_getpshared", "PTHREAD_PROCESS_PRIVATE");
    A(p_getDefault<0>, "pthread_mutexattr_getprotocol", "PTHREAD_PRIO_NONE");
    A(p_acceptValue, "pthread_attr_setguardsize", "accepted; stacks keep their own guard");
    A(p_acceptValue, "pthread_condattr_setpshared", "accepted; there is one process");
    A(p_acceptValue, "pthread_rwlockattr_setpshared", "accepted; there is one process");
    A(p_acceptValue, "pthread_mutexattr_setprioceiling", "accepted; no priority ceilings");
    R(p_acceptAttr, "pthread_rwlockattr_init", "no state"); R(p_acceptAttr, "pthread_rwlockattr_destroy", "no state");
    A(p_atfork, "pthread_atfork", "accepted; fork is not permitted, so nothing ever runs");
    R(p_isThreaded, "pthread_is_threaded_np", "an app always has more than one thread");
    for (const char* n : {"_sem_init", "_sem_destroy", "_sem_getvalue"})
        supportDef<&p_unnamedSemaphore>(p, n, Real, "ENOSYS, as on Darwin: only named semaphores exist");
    A(p_yield3, "thread_switch", "yields; the thread hint is not used"); A(p_yield3, "swtch_pri", "yields");

    R(f_creat, "creat", "opens for writing, emptied"); R(f_truncate, "truncate", "host file size"); R(f_dirname, "dirname", "parent path");
    A(f_acceptFd, "fchmod", "checks the descriptor; sandbox files keep their mode"); A(f_acceptFd, "fchown", "checks the descriptor; one owner");
    A(f_acceptPath, "chown", "checks the path; one owner"); A(f_acceptPath, "lchown", "checks the path; one owner");
    A(f_acceptFd, "futimes", "checks the descriptor; times are not set"); A(f_umask, "umask", "kept and returned, not applied");
    for (const char* n : {"_fork", "_vfork", "_execv", "_execve", "_execvp", "_execl", "_execle", "_execlp", "_chroot", "_ptrace",
                          "_setuid", "_setgid", "_seteuid", "_setegid", "_setreuid", "_setregid", "_mknod", "_settimeofday"})
        supportDef<&x_notPermitted>(p, n, Real, "EPERM, as in the iOS sandbox");
    for (const char* n : {"_waitpid", "_wait3", "_wait4"}) supportDef<&x_noChild>(p, n, Real, "ECHILD: an app has no child processes");
    R(u_getpgrp, "getpgrp", "an app leads its own group"); R(u_getpgid, "getpgid", "an app leads its own group"); R(u_getpgid, "getsid", "an app leads its own session");
    R(u_sync, "sync", "host sync");
    R(g_sigismember, "sigismember", "bit test"); A(g_sigpending, "sigpending", "no signal is ever held back");
    R(n_swap32, "htonl", "byte swap"); R(n_swap32, "ntohl", "byte swap"); R(n_swap16, "htons", "byte swap"); R(n_swap16, "ntohs", "byte swap");
    R(z_check, "malloc_zone_check", "the heap checks itself on every free");

    auto& g = p.service<Getopt>();
    g.optarg = p.defineDataBlock("_optarg", 4); g.optind = p.defineDataBlock("_optind", 4); g.opterr = p.defineDataBlock("_opterr", 4);
    g.optopt = p.defineDataBlock("_optopt", 4); g.optreset = p.defineDataBlock("_optreset", 4);
    p.mem().write<uint32_t>(g.optind, 1);
    p.mem().write<uint32_t>(g.opterr, 1);
    R(o_getopt, "getopt", "POSIX getopt over the exported opt* variables (no message text)");
    p.defineDataBlock("_in6addr_any", 16);
    p.mem().write<uint8_t>(p.defineDataBlock("_in6addr_loopback", 16) + 15, 1);
#undef R
#undef A
}

} // namespace Hydrogen::Runtime
