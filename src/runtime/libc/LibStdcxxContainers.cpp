// HydrogenVM — GCC 4.2 libstdc++ containers that apps import: the
// copy-on-write std::string, the red-black tree under std::map / std::set,
// and std::list node splicing.
//
// std::string is one pointer to the characters, preceded by a _Rep header
// {size_t length; size_t capacity; int refcount}. refcount 0 = one owner,
// n > 0 = n + 1 owners (copies share the buffer), -1 = "leaked" (someone holds
// a mutable reference/iterator, so it can't be shared). The empty string
// shares _Rep::_S_empty_rep_storage and is never freed. Apps' inline code
// reads and writes these fields directly, so the layout and rules match GCC.
//
// Every mutation here builds a fresh buffer (simple, always correct for COW);
// the app's own inline fast paths may still modify unshared buffers in place.
#include "runtime/Process.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace Hydrogen::Runtime {
namespace {

constexpr uint32_t kHdr = 12;
constexpr uint32_t kNpos = 0xFFFFFFFFu;
constexpr uint32_t kMaxSize = 0x3FFFFFFCu;   // ((npos - sizeof(_Rep)) / 1 - 1) / 4

struct Strings { explicit Strings(Process&) {} uint32_t emptyRep = 0; uint32_t emptyWRep = 0; };
uint32_t emptyData(Ctx& x) { return x.proc.service<Strings>().emptyRep + kHdr; }
uint32_t emptyWData(Ctx& x) { return x.proc.service<Strings>().emptyWRep + kHdr; }

[[noreturn]] void outOfRange(const char* where) { throw std::runtime_error(std::string("std::out_of_range: ") + where); }
[[noreturn]] void lengthError(const char* where) { throw std::runtime_error(std::string("std::length_error: ") + where); }

uint32_t len(Ctx& x, uint32_t data) { return data ? x.mem.read<uint32_t>(data - kHdr) : 0; }
std::string bytes(Ctx& x, uint32_t p, uint32_t n) {
    std::string s(n, '\0');
    if (n && p) std::memcpy(s.data(), x.mem.host(p), n);
    return s;
}
std::string value(Ctx& x, GuestPtr self) { const uint32_t d = x.mem.read<uint32_t>(self); return bytes(x, d, len(x, d)); }

uint32_t newRep(Ctx& x, uint32_t capacity) {
    if (capacity > kMaxSize) lengthError("basic_string::_S_create");
    const uint32_t rep = x.proc.heap().alloc(kHdr + capacity + 1);
    if (!rep) throw std::runtime_error("std::string: out of guest memory");
    x.mem.write<uint32_t>(rep, 0);
    x.mem.write<uint32_t>(rep + 4, capacity);
    x.mem.write<uint32_t>(rep + 8, 0);
    x.mem.write<uint8_t>(rep + kHdr, 0);
    return rep;
}
// A new buffer holding `s` (capacity at least `minCap`); returns the data pointer.
uint32_t make(Ctx& x, const std::string& s, uint32_t minCap = 0) {
    if (s.empty() && !minCap) return emptyData(x);
    const uint32_t rep = newRep(x, std::max<uint32_t>(uint32_t(s.size()), minCap));
    x.mem.write<uint32_t>(rep, uint32_t(s.size()));
    if (!s.empty()) std::memcpy(x.mem.host(rep + kHdr), s.data(), s.size());
    x.mem.write<uint8_t>(rep + kHdr + uint32_t(s.size()), 0);
    return rep + kHdr;
}
void dispose(Ctx& x, uint32_t data) {
    if (!data || data == emptyData(x)) return;
    const uint32_t rep = data - kHdr;
    const int32_t rc = int32_t(x.mem.read<uint32_t>(rep + 8));
    if (rc <= 0) {   // the only owner, also when it was marked unshareable
        x.proc.heap().free(rep);
    } else {
        x.mem.write<uint32_t>(rep + 8, uint32_t(rc - 1));
    }
}
// A reference to `data` for a new owner: shares it, or copies a leaked buffer.
uint32_t grab(Ctx& x, uint32_t data) {
    if (!data || data == emptyData(x)) return emptyData(x);
    const int32_t rc = int32_t(x.mem.read<uint32_t>(data - kHdr + 8));
    if (rc < 0) return make(x, bytes(x, data, len(x, data)));
    x.mem.write<uint32_t>(data - kHdr + 8, uint32_t(rc + 1));
    return data;
}
// Replace *self with `s` (the old buffer is released).
void set(Ctx& x, GuestPtr self, const std::string& s, uint32_t minCap = 0) {
    const uint32_t old = x.mem.read<uint32_t>(self);
    x.mem.write<uint32_t>(self, make(x, s, minCap));
    dispose(x, old);
}
uint32_t clip(uint32_t size, uint32_t pos, uint32_t n) { return std::min(n, size - pos); }
void checkPos(uint32_t pos, uint32_t size, const char* where) { if (pos > size) outOfRange(where); }

// ---- constructors / destructor
void c_cstr(Ctx& x, GuestPtr self, GuestPtr s, GuestPtr) {
    x.mem.write<uint32_t>(self, make(x, s ? x.proc.readCString(s) : ""));
}
void c_buf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t n, GuestPtr) { x.mem.write<uint32_t>(self, make(x, bytes(x, s, n))); }
void c_copy(Ctx& x, GuestPtr self, GuestPtr other) { x.mem.write<uint32_t>(self, grab(x, x.mem.read<uint32_t>(other))); }
void c_sub(Ctx& x, GuestPtr self, GuestPtr other, uint32_t pos, uint32_t n) {
    const std::string v = value(x, other);
    checkPos(pos, uint32_t(v.size()), "basic_string::basic_string");
    x.mem.write<uint32_t>(self, make(x, v.substr(pos, clip(uint32_t(v.size()), pos, n))));
}
void d_str(Ctx& x, GuestPtr self) { dispose(x, x.mem.read<uint32_t>(self)); }

// ---- modifiers (all return *this)
uint32_t m_assignBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t n) { set(x, self, bytes(x, s, n)); return self; }
uint32_t m_assignStr(Ctx& x, GuestPtr self, GuestPtr other) {
    const uint32_t mine = x.mem.read<uint32_t>(self), theirs = x.mem.read<uint32_t>(other);
    if (mine != theirs) { x.mem.write<uint32_t>(self, grab(x, theirs)); dispose(x, mine); }
    return self;
}
uint32_t m_appendBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t n) { std::string v = value(x, self); v += bytes(x, s, n); set(x, self, v); return self; }
uint32_t m_appendStr(Ctx& x, GuestPtr self, GuestPtr other) { std::string v = value(x, self); v += value(x, other); set(x, self, v); return self; }
uint32_t m_appendChars(Ctx& x, GuestPtr self, uint32_t n, uint32_t c) { std::string v = value(x, self); v.append(n, char(c)); set(x, self, v); return self; }
void m_pushBack(Ctx& x, GuestPtr self, uint32_t c) {
    const uint32_t d = x.mem.read<uint32_t>(self);
    const bool empty = d == emptyData(x);
    const uint32_t n = len(x, d);
    const uint32_t cap = empty ? 0 : x.mem.read<uint32_t>(d - kHdr + 4);
    const int32_t ref = empty ? 0 : int32_t(x.mem.read<uint32_t>(d - kHdr + 8));
    if (!empty && ref <= 0 && n + 1 <= cap) {
        // Unshared with room: append in place (and the string becomes sharable again).
        x.mem.write<uint8_t>(d + n, uint8_t(c));
        x.mem.write<uint8_t>(d + n + 1, 0);
        x.mem.write<uint32_t>(d - kHdr, n + 1);
        x.mem.write<uint32_t>(d - kHdr + 8, 0);
        return;
    }
    std::string v = value(x, self);
    v.push_back(char(c));
    // Grow geometrically so repeated push_back stays linear.
    set(x, self, v, std::max<uint32_t>(uint32_t(v.size()), std::min<uint32_t>(cap * 2, kMaxSize)));
}
uint32_t m_insertBuf(Ctx& x, GuestPtr self, uint32_t pos, GuestPtr s, uint32_t n) {
    std::string v = value(x, self);
    checkPos(pos, uint32_t(v.size()), "basic_string::insert");
    v.insert(pos, bytes(x, s, n));
    set(x, self, v);
    return self;
}
// insert(pos, const char*): Hungry Shark built strings with it; the stub left them short and a
// later insert(pos, str, pos2, n) then threw out_of_range.
uint32_t m_insertCStr(Ctx& x, GuestPtr self, uint32_t pos, GuestPtr s) {
    const std::string add = s ? x.proc.readCString(s) : std::string();
    return m_insertBuf(x, self, pos, s, uint32_t(add.size()));
}
uint32_t m_erase(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n);
void m_leakHard(Ctx& x, GuestPtr self);
// erase(first, last) with iterators (char*): returns an iterator to the same position in the
// (possibly new) buffer.
uint32_t m_eraseRange(Ctx& x, GuestPtr self, uint32_t first, uint32_t last) {
    const uint32_t d = x.mem.read<uint32_t>(self);
    const uint32_t size = len(x, d);
    if (first < d || last < first || last > d + size) outOfRange("basic_string::erase");
    m_erase(x, self, first - d, last - first);
    m_leakHard(x, self);
    return x.mem.read<uint32_t>(self) + (first - d);
}
uint32_t m_insertSub(Ctx& x, GuestPtr self, uint32_t pos, GuestPtr other, uint32_t pos2, uint32_t n) {
    std::string v = value(x, self);
    const std::string o = value(x, other);
    checkPos(pos, uint32_t(v.size()), "basic_string::insert");
    checkPos(pos2, uint32_t(o.size()), "basic_string::insert");
    v.insert(pos, o.substr(pos2, clip(uint32_t(o.size()), pos2, n)));
    set(x, self, v);
    return self;
}
uint32_t m_erase(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n) {
    std::string v = value(x, self);
    checkPos(pos, uint32_t(v.size()), "basic_string::erase");
    v.erase(pos, clip(uint32_t(v.size()), pos, n));
    set(x, self, v);
    return self;
}
uint32_t m_replace(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n1, GuestPtr s, uint32_t n2) {
    std::string v = value(x, self);
    checkPos(pos, uint32_t(v.size()), "basic_string::replace");
    v.replace(pos, clip(uint32_t(v.size()), pos, n1), bytes(x, s, n2));
    set(x, self, v);
    return self;
}
// _M_replace_aux(pos, n1, n2, c): n1 characters at pos become n2 copies of c.
uint32_t m_replaceAux(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n1, uint32_t n2, uint32_t c) {
    std::string v = value(x, self);
    checkPos(pos, uint32_t(v.size()), "basic_string::_M_replace_aux");
    v.replace(pos, clip(uint32_t(v.size()), pos, n1), std::string(n2, char(c)));
    set(x, self, v);
    return self;
}
// _M_mutate(pos, len1, len2): make room — len1 characters at pos become len2 uninitialised ones.
void m_mutate(Ctx& x, GuestPtr self, uint32_t pos, uint32_t len1, uint32_t len2) {
    std::string v = value(x, self);
    pos = std::min<uint32_t>(pos, uint32_t(v.size()));
    v.replace(pos, clip(uint32_t(v.size()), pos, len1), std::string(len2, '\0'));
    set(x, self, v);
}
void m_resize(Ctx& x, GuestPtr self, uint32_t n, uint32_t c) { std::string v = value(x, self); v.resize(n, char(c)); set(x, self, v); }
void m_resizeN(Ctx& x, GuestPtr self, uint32_t n) { m_resize(x, self, n, 0); }
void m_reserve(Ctx& x, GuestPtr self, uint32_t n) {
    const uint32_t d = x.mem.read<uint32_t>(self);
    const uint32_t cap = d == emptyData(x) ? 0 : x.mem.read<uint32_t>(d - kHdr + 4);
    const int32_t rc = d == emptyData(x) ? 0 : int32_t(x.mem.read<uint32_t>(d - kHdr + 8));
    if (n <= cap && rc <= 0) return;
    const std::string v = value(x, self);
    set(x, self, v, std::max<uint32_t>(n, uint32_t(v.size())));
}
void m_swap(Ctx& x, GuestPtr self, GuestPtr other) {
    for (GuestPtr s : {self, other}) {   // leaked buffers become shareable again
        const uint32_t d = x.mem.read<uint32_t>(s);
        if (d != emptyData(x) && int32_t(x.mem.read<uint32_t>(d - kHdr + 8)) < 0) x.mem.write<uint32_t>(d - kHdr + 8, 0);
    }
    const uint32_t a = x.mem.read<uint32_t>(self), b = x.mem.read<uint32_t>(other);
    x.mem.write<uint32_t>(self, b);
    x.mem.write<uint32_t>(other, a);
}
// _M_leak_hard(): give *this its own buffer and mark it unshareable.
void m_leakHard(Ctx& x, GuestPtr self) {
    uint32_t d = x.mem.read<uint32_t>(self);
    if (d == emptyData(x)) return;
    if (int32_t(x.mem.read<uint32_t>(d - kHdr + 8)) > 0) { set(x, self, value(x, self)); d = x.mem.read<uint32_t>(self); }
    if (d != emptyData(x)) x.mem.write<uint32_t>(d - kHdr + 8, uint32_t(-1));
}

// ---- constructors / assignment / accessors added for libstdc++-heavy apps
void c_default(Ctx& x, GuestPtr self) { x.mem.write<uint32_t>(self, emptyData(x)); }
void c_fill(Ctx& x, GuestPtr self, uint32_t n, uint32_t c, GuestPtr) { x.mem.write<uint32_t>(self, make(x, std::string(n, char(c)))); }
uint32_t m_assignC(Ctx& x, GuestPtr self, GuestPtr s) { set(x, self, x.proc.readCString(s)); return self; }
uint32_t m_assignChar(Ctx& x, GuestPtr self, uint32_t c) { set(x, self, std::string(1, char(c))); return self; }
uint32_t m_appendC(Ctx& x, GuestPtr self, GuestPtr s) { std::string v = value(x, self); v += x.proc.readCString(s); set(x, self, v); return self; }
uint32_t m_plusC(Ctx& x, GuestPtr self, GuestPtr s) { return m_appendC(x, self, s); }
uint32_t m_plusStr(Ctx& x, GuestPtr self, GuestPtr o) { std::string v = value(x, self); v += value(x, o); set(x, self, v); return self; }
uint32_t m_plusChar(Ctx& x, GuestPtr self, uint32_t c) { std::string v = value(x, self); v.push_back(char(c)); set(x, self, v); return self; }
uint32_t m_replaceStr(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, GuestPtr o) {
    std::string v = value(x, self);
    const uint32_t size = uint32_t(v.size());
    if (pos > size) outOfRange("basic_string::replace");
    v.replace(pos, clip(size, pos, n), value(x, o));
    set(x, self, v);
    return self;
}
uint32_t q_size(Ctx& x, GuestPtr self) { return len(x, x.mem.read<uint32_t>(self)); }
uint32_t q_empty(Ctx& x, GuestPtr self) { return len(x, x.mem.read<uint32_t>(self)) == 0; }
uint32_t q_cstr(Ctx& x, GuestPtr self) { return x.mem.read<uint32_t>(self); }   // data pointer (NUL-terminated)
// begin()/end(): iterators are char*. const versions return the shared buffer; the mutable
// versions leak the string first (the caller may write through the iterator).
uint32_t q_beginConst(Ctx& x, GuestPtr self) { return x.mem.read<uint32_t>(self); }
uint32_t q_endConst(Ctx& x, GuestPtr self) { const uint32_t d = x.mem.read<uint32_t>(self); return d + len(x, d); }
uint32_t q_begin(Ctx& x, GuestPtr self) { m_leakHard(x, self); return x.mem.read<uint32_t>(self); }
uint32_t q_end(Ctx& x, GuestPtr self) { m_leakHard(x, self); const uint32_t d = x.mem.read<uint32_t>(self); return d + len(x, d); }
uint32_t q_findCStr(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos) {
    const size_t r = value(x, self).find(x.proc.readCString(s), pos);
    return r == std::string::npos ? kNpos : uint32_t(r);
}
uint32_t q_findStr(Ctx& x, GuestPtr self, GuestPtr o, uint32_t pos) {
    const size_t r = value(x, self).find(value(x, o), pos);
    return r == std::string::npos ? kNpos : uint32_t(r);
}
uint32_t q_rfindCStr(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos) {
    const size_t r = value(x, self).rfind(x.proc.readCString(s), pos == kNpos ? std::string::npos : pos);
    return r == std::string::npos ? kNpos : uint32_t(r);
}
uint32_t q_findStrDefault(Ctx& x, GuestPtr self, GuestPtr o) { return q_findStr(x, self, o, 0); }

// ---- queries
uint32_t q_findBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos, uint32_t n) {
    const size_t r = value(x, self).find(bytes(x, s, n), pos);
    return r == std::string::npos ? kNpos : uint32_t(r);
}
uint32_t q_findChar(Ctx& x, GuestPtr self, uint32_t c, uint32_t pos) {
    const size_t r = value(x, self).find(char(c), pos);
    return r == std::string::npos ? kNpos : uint32_t(r);
}
uint32_t q_rfindBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos, uint32_t n) {
    const size_t r = value(x, self).rfind(bytes(x, s, n), pos == kNpos ? std::string::npos : pos);
    return r == std::string::npos ? kNpos : uint32_t(r);
}
uint32_t q_rfindChar(Ctx& x, GuestPtr self, uint32_t c, uint32_t pos) {
    const size_t r = value(x, self).rfind(char(c), pos == kNpos ? std::string::npos : pos);
    return r == std::string::npos ? kNpos : uint32_t(r);
}
// compare as libstdc++ does it: traits::compare over min(size(), other size) bytes, then the
// sizes. Only those bytes are read. (Copying both whole strings first read a string's full
// claimed length: Minion Rush 1.0.0 compares a string whose size field is garbage against a
// short one, which a phone gets away with and HydrogenVM faulted on, past the end of memory.)
int32_t compareSpans(Ctx& x, uint32_t a, uint32_t la, uint32_t b, uint32_t lb) {
    const uint32_t n = std::min(la, lb);
    int r = (n && a && b) ? std::memcmp(x.mem.host(a), x.mem.host(b), n) : 0;
    if (r == 0) r = la < lb ? -1 : la > lb ? 1 : 0;
    return r < 0 ? -1 : r > 0;
}
int32_t q_compareC(Ctx& x, GuestPtr self, GuestPtr s) {
    const uint32_t d = x.mem.read<uint32_t>(self);
    const std::string c = x.proc.readCString(s);
    const uint32_t ld = len(x, d), n = std::min<uint32_t>(ld, uint32_t(c.size()));
    int r = n ? std::memcmp(x.mem.host(d), c.data(), n) : 0;
    if (r == 0) r = ld < c.size() ? -1 : ld > c.size() ? 1 : 0;
    return r < 0 ? -1 : r > 0;
}
int32_t q_compareStr(Ctx& x, GuestPtr self, GuestPtr other) {
    const uint32_t a = x.mem.read<uint32_t>(self), b = x.mem.read<uint32_t>(other);
    return compareSpans(x, a, len(x, a), b, len(x, b));
}
int32_t q_compareSubStr(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, GuestPtr other) {
    const std::string v = value(x, self);
    checkPos(pos, uint32_t(v.size()), "basic_string::compare");
    const int r = v.compare(pos, clip(uint32_t(v.size()), pos, n), value(x, other));
    return r < 0 ? -1 : r > 0;
}
int32_t q_compareSubC(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, GuestPtr s) {
    const std::string v = value(x, self);
    checkPos(pos, uint32_t(v.size()), "basic_string::compare");
    const int r = v.compare(pos, clip(uint32_t(v.size()), pos, n), x.proc.readCString(s));
    return r < 0 ? -1 : r > 0;
}
uint32_t q_copy(Ctx& x, GuestPtr self, GuestPtr s, uint32_t n, uint32_t pos) {
    const std::string v = value(x, self);
    checkPos(pos, uint32_t(v.size()), "basic_string::copy");
    const uint32_t count = std::min(n, uint32_t(v.size()) - pos);
    if (count > 0) std::memcpy(x.mem.host(s), v.data() + pos, count);
    return count;
}
uint32_t m_assignSub(Ctx& x, GuestPtr self, GuestPtr other, uint32_t pos, uint32_t n) {
    const std::string o = value(x, other);
    checkPos(pos, uint32_t(o.size()), "basic_string::assign");
    set(x, self, o.substr(pos, clip(uint32_t(o.size()), pos, n)));
    return self;
}
uint32_t q_findFirstOfBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos, uint32_t n) {
    const size_t r = value(x, self).find_first_of(bytes(x, s, n), pos);
    return r == std::string::npos ? kNpos : uint32_t(r);
}
uint32_t q_findLastOfBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos, uint32_t n) {
    const size_t r = value(x, self).find_last_of(bytes(x, s, n), pos == kNpos ? std::string::npos : pos);
    return r == std::string::npos ? kNpos : uint32_t(r);
}
uint32_t q_findFirstNotOfBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos, uint32_t n) {
    const size_t r = value(x, self).find_first_not_of(bytes(x, s, n), pos);
    return r == std::string::npos ? kNpos : uint32_t(r);
}
// The find_*_of overloads libstdc++ 4.2 declares inline but some builds still
// import: (const char*, pos), (const string&, pos) and (char, pos).
enum class FindOp { FirstOf, LastOf, FirstNotOf, LastNotOf };
template <FindOp op> uint32_t findSet(const std::string& v, const std::string& set, uint32_t pos) {
    const size_t p = pos == kNpos ? std::string::npos : pos;
    size_t r = std::string::npos;
    if constexpr (op == FindOp::FirstOf) r = v.find_first_of(set, p);
    else if constexpr (op == FindOp::LastOf) r = v.find_last_of(set, p);
    else if constexpr (op == FindOp::FirstNotOf) r = v.find_first_not_of(set, p);
    else r = v.find_last_not_of(set, p);
    return r == std::string::npos ? kNpos : uint32_t(r);
}
template <FindOp op> uint32_t q_findSetC(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos) {
    return findSet<op>(value(x, self), s ? x.proc.readCString(s) : std::string(), pos);
}
template <FindOp op> uint32_t q_findSetStr(Ctx& x, GuestPtr self, GuestPtr o, uint32_t pos) {
    return findSet<op>(value(x, self), value(x, o), pos);
}
template <FindOp op> uint32_t q_findSetChar(Ctx& x, GuestPtr self, uint32_t c, uint32_t pos) {
    return findSet<op>(value(x, self), std::string(1, char(c)), pos);
}
uint32_t q_findFirstNotOfChar(Ctx& x, GuestPtr self, uint32_t c, uint32_t pos) {
    const size_t r = value(x, self).find_first_not_of(char(c), pos);
    return r == std::string::npos ? kNpos : uint32_t(r);
}
uint32_t q_findLastNotOfBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos, uint32_t n) {
    const size_t r = value(x, self).find_last_not_of(bytes(x, s, n), pos == kNpos ? std::string::npos : pos);
    return r == std::string::npos ? kNpos : uint32_t(r);
}
// std::string substr(pos, n) const — returned through r0; this in r1.
void q_substr(Ctx& x) {
    const uint32_t ret = x.cpu.r[0], self = x.cpu.r[1], pos = x.cpu.r[2], n = x.cpu.r[3];
    const std::string v = value(x, self);
    checkPos(pos, uint32_t(v.size()), "basic_string::substr");
    x.mem.write<uint32_t>(ret, make(x, v.substr(pos, clip(uint32_t(v.size()), pos, n))));
    x.cpu.r[0] = ret;
}

// ---- _Rep
// _Rep* _Rep::_S_create(size_type capacity, size_type old_capacity, const allocator&)
uint32_t r_create(Ctx& x, uint32_t cap, uint32_t oldCap, GuestPtr) {
    if (cap > oldCap && cap < 2 * oldCap) cap = 2 * oldCap;
    return newRep(x, cap);
}
void r_destroy(Ctx& x, GuestPtr rep, GuestPtr) { if (rep && rep + kHdr != emptyData(x) && rep + kHdr != emptyWData(x)) x.proc.heap().free(rep); }
void r_dispose(Ctx& x, GuestPtr rep, GuestPtr) {
    if (!rep) return;
    dispose(x, rep + kHdr);
}
uint32_t r_refcopy(Ctx& x, GuestPtr rep) {
    if (rep) {
        const int32_t rc = int32_t(x.mem.read<uint32_t>(rep + 8));
        if (rc >= 0) x.mem.write<uint32_t>(rep + 8, uint32_t(rc + 1));
    }
    return rep + kHdr;
}
uint32_t r_refdata(Ctx& x, GuestPtr rep) { return rep ? rep + kHdr : 0; }
// _Rep::_M_set_length_and_sharable(n): inline in libstdc++, out of line in some
// builds (Army of Darkness Defense). The shared empty rep is never written.
template <uint32_t CharSize> void r_setLengthAndSharable(Ctx& x, GuestPtr rep, uint32_t n) {
    if (!rep) return;
    const uint32_t empty = CharSize == 1 ? emptyData(x) - kHdr : emptyWData(x) - kHdr;
    if (rep == empty) return;
    x.mem.write<uint32_t>(rep + 8, 0);   // sharable
    x.mem.write<uint32_t>(rep, n);       // length
    if (CharSize == 1) x.mem.write<uint8_t>(rep + kHdr + n, 0);
    else x.mem.write<uint32_t>(rep + kHdr + n * 4, 0);
}
template <uint32_t CharSize> void r_setSharable(Ctx& x, GuestPtr rep) {
    const uint32_t empty = CharSize == 1 ? emptyData(x) - kHdr : emptyWData(x) - kHdr;
    if (rep && rep != empty) x.mem.write<uint32_t>(rep + 8, 0);
}
template <uint32_t CharSize> void r_setLeaked(Ctx& x, GuestPtr rep) {
    const uint32_t empty = CharSize == 1 ? emptyData(x) - kHdr : emptyWData(x) - kHdr;
    if (rep && rep != empty) x.mem.write<uint32_t>(rep + 8, 0xFFFFFFFFu);
}
uint32_t r_emptyRep(Ctx& x) { return x.proc.service<Strings>().emptyRep; }

// Out-of-line members some Unity 4 / GCC builds import instead of inlining.
// _M_data() is the data pointer, the same as c_str()/data().
// _M_check_length(n1, n2, s): throw if size-n1 + n2 exceeds max_size, as GCC 4.2.
// basic_string::_S_empty_rep() is the same storage as _Rep::_S_empty_rep().
// _S_copy_chars is a memcpy; the iterator overload is the same ABI (a wrapped pointer).
void m_checkLength(Ctx& x, GuestPtr self, uint32_t n1, uint32_t n2, GuestPtr msg) {
    const uint32_t size = q_size(x, self);
    if (kMaxSize - (size - n1) < n2)
        lengthError(msg ? x.proc.readCString(msg).c_str() : "basic_string::_M_check_length");
}
void s_copyChars(Ctx& x, GuestPtr dest, GuestPtr first, GuestPtr last) {
    if (!dest || last <= first) return;
    const uint32_t n = last - first;
    std::memcpy(x.mem.host(dest), x.mem.host(first), n);
}
uint32_t m_insertStr(Ctx& x, GuestPtr self, uint32_t pos, GuestPtr other) {
    const std::string o = value(x, other);
    return m_insertBuf(x, self, pos, x.mem.read<uint32_t>(other), uint32_t(o.size()));
}
uint32_t m_replaceIterators(Ctx& x, GuestPtr self, uint32_t i1, uint32_t i2, GuestPtr k1, GuestPtr k2) {
    const uint32_t d = x.mem.read<uint32_t>(self);
    if (i1 < d || i2 < i1 || k2 < k1) return self;
    return m_replace(x, self, i1 - d, i2 - i1, k1, k2 - k1);
}


// --------------------------------------------------------------- std::wstring
// std::basic_string<wchar_t, std::char_traits<wchar_t>, std::allocator<wchar_t>>
// On 32-bit Darwin ARM, sizeof(wchar_t) == 4. _Rep header is 12 bytes
// {length_in_wchars, capacity_in_wchars, refcount} followed by (capacity + 1) * 4 bytes.
constexpr uint32_t kWMaxSize = 0x0FFFFFFCu;

std::u32string wchars(Ctx& x, uint32_t p, uint32_t n) {
    std::u32string s(n, U'\0');
    for (uint32_t i = 0; i < n; ++i) s[i] = char32_t(x.mem.read<uint32_t>(p + i * 4));
    return s;
}
std::u32string readWCString(Ctx& x, uint32_t p) {
    std::u32string s;
    if (!p) return s;
    for (uint32_t i = 0; i < (1u << 20); ++i) {
        const uint32_t c = x.mem.read<uint32_t>(p + i * 4);
        if (!c) break;
        s.push_back(char32_t(c));
    }
    return s;
}
std::u32string wvalue(Ctx& x, GuestPtr self) {
    const uint32_t d = x.mem.read<uint32_t>(self);
    return (!d || d == emptyWData(x)) ? std::u32string{} : wchars(x, d, len(x, d));
}
uint32_t newWRep(Ctx& x, uint32_t capacity) {
    if (capacity > kWMaxSize) lengthError("basic_string<wchar_t>::_S_create");
    const uint32_t rep = x.proc.heap().alloc(kHdr + (capacity + 1) * 4);
    if (!rep) throw std::runtime_error("std::wstring: out of guest memory");
    x.mem.write<uint32_t>(rep, 0);
    x.mem.write<uint32_t>(rep + 4, capacity);
    x.mem.write<uint32_t>(rep + 8, 0);
    x.mem.write<uint32_t>(rep + kHdr, 0);
    return rep;
}
uint32_t wmake(Ctx& x, const std::u32string& s, uint32_t minCap = 0) {
    if (s.empty() && !minCap) return emptyWData(x);
    const uint32_t rep = newWRep(x, std::max<uint32_t>(uint32_t(s.size()), minCap));
    x.mem.write<uint32_t>(rep, uint32_t(s.size()));
    for (size_t i = 0; i < s.size(); ++i) x.mem.write<uint32_t>(rep + kHdr + uint32_t(i * 4), uint32_t(s[i]));
    x.mem.write<uint32_t>(rep + kHdr + uint32_t(s.size() * 4), 0);
    return rep + kHdr;
}
void wdispose(Ctx& x, uint32_t data) {
    if (!data || data == emptyWData(x)) return;
    const uint32_t rep = data - kHdr;
    const int32_t rc = int32_t(x.mem.read<uint32_t>(rep + 8));
    if (rc <= 0) {   // the only owner, also when it was marked unshareable
        x.proc.heap().free(rep);
    } else {
        x.mem.write<uint32_t>(rep + 8, uint32_t(rc - 1));
    }
}
uint32_t wgrab(Ctx& x, uint32_t data) {
    if (!data || data == emptyWData(x)) return emptyWData(x);
    const int32_t rc = int32_t(x.mem.read<uint32_t>(data - kHdr + 8));
    if (rc < 0) return wmake(x, wchars(x, data, len(x, data)));
    x.mem.write<uint32_t>(data - kHdr + 8, uint32_t(rc + 1));
    return data;
}
void wset(Ctx& x, GuestPtr self, const std::u32string& s, uint32_t minCap = 0) {
    const uint32_t old = x.mem.read<uint32_t>(self);
    x.mem.write<uint32_t>(self, wmake(x, s, minCap));
    wdispose(x, old);
}

void wc_default(Ctx& x, GuestPtr self) { x.mem.write<uint32_t>(self, emptyWData(x)); }
void wc_fill(Ctx& x, GuestPtr self, uint32_t n, uint32_t c, GuestPtr) { x.mem.write<uint32_t>(self, wmake(x, std::u32string(n, char32_t(c)))); }
void wc_cstr(Ctx& x, GuestPtr self, GuestPtr s, GuestPtr) { x.mem.write<uint32_t>(self, wmake(x, readWCString(x, s))); }
void wc_buf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t n, GuestPtr) { x.mem.write<uint32_t>(self, wmake(x, wchars(x, s, n))); }
void wc_copy(Ctx& x, GuestPtr self, GuestPtr other) { x.mem.write<uint32_t>(self, wgrab(x, x.mem.read<uint32_t>(other))); }
void wc_sub(Ctx& x, GuestPtr self, GuestPtr other, uint32_t pos, uint32_t n) {
    const std::u32string v = wvalue(x, other);
    checkPos(pos, uint32_t(v.size()), "basic_string<wchar_t>::basic_string");
    x.mem.write<uint32_t>(self, wmake(x, v.substr(pos, clip(uint32_t(v.size()), pos, n))));
}
void wd_str(Ctx& x, GuestPtr self) { wdispose(x, x.mem.read<uint32_t>(self)); }

uint32_t wm_assignBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t n) { wset(x, self, wchars(x, s, n)); return self; }
uint32_t wm_assignC(Ctx& x, GuestPtr self, GuestPtr s) { wset(x, self, readWCString(x, s)); return self; }
uint32_t wm_assignStr(Ctx& x, GuestPtr self, GuestPtr other) {
    const uint32_t mine = x.mem.read<uint32_t>(self), theirs = x.mem.read<uint32_t>(other);
    if (mine != theirs) { x.mem.write<uint32_t>(self, wgrab(x, theirs)); wdispose(x, mine); }
    return self;
}
uint32_t wm_appendBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t n) { std::u32string v = wvalue(x, self); v += wchars(x, s, n); wset(x, self, v); return self; }
uint32_t wm_appendC(Ctx& x, GuestPtr self, GuestPtr s) { std::u32string v = wvalue(x, self); v += readWCString(x, s); wset(x, self, v); return self; }
uint32_t wm_appendStr(Ctx& x, GuestPtr self, GuestPtr other) { std::u32string v = wvalue(x, self); v += wvalue(x, other); wset(x, self, v); return self; }
uint32_t wm_appendChars(Ctx& x, GuestPtr self, uint32_t n, uint32_t c) { std::u32string v = wvalue(x, self); v.append(n, char32_t(c)); wset(x, self, v); return self; }
void wm_pushBack(Ctx& x, GuestPtr self, uint32_t c) {
    std::u32string v = wvalue(x, self);
    v.push_back(char32_t(c));
    wset(x, self, v);
}
uint32_t wm_insertBuf(Ctx& x, GuestPtr self, uint32_t pos, GuestPtr s, uint32_t n) {
    std::u32string v = wvalue(x, self);
    checkPos(pos, uint32_t(v.size()), "basic_string<wchar_t>::insert");
    v.insert(pos, wchars(x, s, n));
    wset(x, self, v);
    return self;
}
uint32_t wm_insertSub(Ctx& x, GuestPtr self, uint32_t pos, GuestPtr other, uint32_t pos2, uint32_t n) {
    std::u32string v = wvalue(x, self);
    const std::u32string o = wvalue(x, other);
    checkPos(pos, uint32_t(v.size()), "basic_string<wchar_t>::insert");
    checkPos(pos2, uint32_t(o.size()), "basic_string<wchar_t>::insert");
    v.insert(pos, o.substr(pos2, clip(uint32_t(o.size()), pos2, n)));
    wset(x, self, v);
    return self;
}
uint32_t wm_erase(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n);
void wm_leakHard(Ctx& x, GuestPtr self);
// _M_replace_aux(pos, n1, n2, c) for wchar_t: append(n, c), insert(pos, n, c), resize grow
// (PopCap's XML parser in PvZ uses them; the stub broke parsing resources.xml).
uint32_t wm_replaceAux(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n1, uint32_t n2, uint32_t c) {
    std::u32string v = wvalue(x, self);
    checkPos(pos, uint32_t(v.size()), "basic_string<wchar_t>::_M_replace_aux");
    v.replace(pos, clip(uint32_t(v.size()), pos, n1), std::u32string(n2, char32_t(c)));
    wset(x, self, v);
    return self;
}
// erase(first, last) with iterators (wchar_t*, 4 bytes each).
uint32_t wm_eraseRange(Ctx& x, GuestPtr self, uint32_t first, uint32_t last) {
    const uint32_t d = x.mem.read<uint32_t>(self);
    const uint32_t size = len(x, d);
    if (first < d || last < first || last > d + size * 4 || (first - d) % 4 || (last - first) % 4) outOfRange("basic_string<wchar_t>::erase");
    wm_erase(x, self, (first - d) / 4, (last - first) / 4);
    wm_leakHard(x, self);
    return x.mem.read<uint32_t>(self) + (first - d);
}
uint32_t wm_erase(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n) {
    std::u32string v = wvalue(x, self);
    checkPos(pos, uint32_t(v.size()), "basic_string<wchar_t>::erase");
    v.erase(pos, clip(uint32_t(v.size()), pos, n));
    wset(x, self, v);
    return self;
}
uint32_t wm_replace(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n1, GuestPtr s, uint32_t n2) {
    std::u32string v = wvalue(x, self);
    checkPos(pos, uint32_t(v.size()), "basic_string<wchar_t>::replace");
    v.replace(pos, clip(uint32_t(v.size()), pos, n1), wchars(x, s, n2));
    wset(x, self, v);
    return self;
}
void wm_mutate(Ctx& x, GuestPtr self, uint32_t pos, uint32_t len1, uint32_t len2) {
    std::u32string v = wvalue(x, self);
    pos = std::min<uint32_t>(pos, uint32_t(v.size()));
    v.replace(pos, clip(uint32_t(v.size()), pos, len1), std::u32string(len2, U'\0'));
    wset(x, self, v);
}
void wm_resize(Ctx& x, GuestPtr self, uint32_t n, uint32_t c) { std::u32string v = wvalue(x, self); v.resize(n, char32_t(c)); wset(x, self, v); }
void wm_resizeN(Ctx& x, GuestPtr self, uint32_t n) { wm_resize(x, self, n, 0); }
void wm_reserve(Ctx& x, GuestPtr self, uint32_t n) {
    const uint32_t d = x.mem.read<uint32_t>(self);
    const uint32_t cap = d == emptyWData(x) ? 0 : x.mem.read<uint32_t>(d - kHdr + 4);
    const int32_t rc = d == emptyWData(x) ? 0 : int32_t(x.mem.read<uint32_t>(d - kHdr + 8));
    if (n <= cap && rc <= 0) return;
    const std::u32string v = wvalue(x, self);
    wset(x, self, v, std::max<uint32_t>(n, uint32_t(v.size())));
}
void wm_leakHard(Ctx& x, GuestPtr self) {
    uint32_t d = x.mem.read<uint32_t>(self);
    if (d == emptyWData(x)) return;
    if (int32_t(x.mem.read<uint32_t>(d - kHdr + 8)) > 0) { wset(x, self, wvalue(x, self)); d = x.mem.read<uint32_t>(self); }
    if (d != emptyWData(x)) x.mem.write<uint32_t>(d - kHdr + 8, uint32_t(-1));
}
uint32_t wq_beginConst(Ctx& x, GuestPtr self) { return x.mem.read<uint32_t>(self); }
uint32_t wq_endConst(Ctx& x, GuestPtr self) { const uint32_t d = x.mem.read<uint32_t>(self); return d + len(x, d) * 4; }
uint32_t wq_begin(Ctx& x, GuestPtr self) { wm_leakHard(x, self); return x.mem.read<uint32_t>(self); }
uint32_t wq_end(Ctx& x, GuestPtr self) { wm_leakHard(x, self); const uint32_t d = x.mem.read<uint32_t>(self); return d + len(x, d) * 4; }
uint32_t wq_findBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos, uint32_t n) {
    const size_t r = wvalue(x, self).find(wchars(x, s, n), pos);
    return r == std::u32string::npos ? kNpos : uint32_t(r);
}
uint32_t wq_rfindBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos, uint32_t n) {
    const size_t r = wvalue(x, self).rfind(wchars(x, s, n), pos == kNpos ? std::u32string::npos : pos);
    return r == std::u32string::npos ? kNpos : uint32_t(r);
}
uint32_t wq_findChar(Ctx& x, GuestPtr self, uint32_t c, uint32_t pos) {
    const size_t r = wvalue(x, self).find(char32_t(c), pos);
    return r == std::u32string::npos ? kNpos : uint32_t(r);
}
uint32_t wq_rfindChar(Ctx& x, GuestPtr self, uint32_t c, uint32_t pos) {
    const size_t r = wvalue(x, self).rfind(char32_t(c), pos == kNpos ? std::u32string::npos : pos);
    return r == std::u32string::npos ? kNpos : uint32_t(r);
}
uint32_t wq_findFirstOfBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos, uint32_t n) {
    const size_t r = wvalue(x, self).find_first_of(wchars(x, s, n), pos);
    return r == std::u32string::npos ? kNpos : uint32_t(r);
}
uint32_t wq_findLastOfBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos, uint32_t n) {
    const size_t r = wvalue(x, self).find_last_of(wchars(x, s, n), pos == kNpos ? std::u32string::npos : pos);
    return r == std::u32string::npos ? kNpos : uint32_t(r);
}
uint32_t wq_findFirstNotOfBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos, uint32_t n) {
    const size_t r = wvalue(x, self).find_first_not_of(wchars(x, s, n), pos);
    return r == std::u32string::npos ? kNpos : uint32_t(r);
}
uint32_t wq_findLastNotOfBuf(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos, uint32_t n) {
    const size_t r = wvalue(x, self).find_last_not_of(wchars(x, s, n), pos == kNpos ? std::u32string::npos : pos);
    return r == std::u32string::npos ? kNpos : uint32_t(r);
}
int32_t wq_compareC(Ctx& x, GuestPtr self, GuestPtr s) { const int r = wvalue(x, self).compare(readWCString(x, s)); return r < 0 ? -1 : r > 0; }
int32_t wq_compareStr(Ctx& x, GuestPtr self, GuestPtr other) { const int r = wvalue(x, self).compare(wvalue(x, other)); return r < 0 ? -1 : r > 0; }
void wq_substr(Ctx& x) {
    const uint32_t ret = x.cpu.r[0], self = x.cpu.r[1], pos = x.cpu.r[2], n = x.cpu.r[3];
    const std::u32string v = wvalue(x, self);
    checkPos(pos, uint32_t(v.size()), "basic_string<wchar_t>::substr");
    x.mem.write<uint32_t>(ret, wmake(x, v.substr(pos, clip(uint32_t(v.size()), pos, n))));
    x.cpu.r[0] = ret;
}
uint32_t wr_create(Ctx& x, uint32_t cap, uint32_t oldCap, GuestPtr) {
    if (cap > oldCap && cap < 2 * oldCap) cap = 2 * oldCap;
    return newWRep(x, cap);
}
void wr_destroy(Ctx& x, GuestPtr rep, GuestPtr) { if (rep && rep + kHdr != emptyWData(x)) x.proc.heap().free(rep); }
void wr_dispose(Ctx& x, GuestPtr rep, GuestPtr) {
    if (!rep) return;
    wdispose(x, rep + kHdr);
}
uint32_t wr_emptyRep(Ctx& x) { return x.proc.service<Strings>().emptyWRep; }

// ------------------------------------------- the rest of basic_string, for char and wchar_t
// What libstdc++ 4.2 exports beyond the above and some games call out of line. Each works on a host
// copy of the text; `put` then gives the guest a fresh buffer of its own.
template <bool Wide> struct Text;
template <> struct Text<false> {
    using Str = std::string;
    static constexpr uint32_t size = 1, maxSize = kMaxSize;
    static Str get(Ctx& x, GuestPtr self) { return value(x, self); }
    static Str from(Ctx& x, GuestPtr a, uint32_t n) { return bytes(x, a, n); }
    static Str cstr(Ctx& x, GuestPtr a) { return x.proc.readCString(a); }
    static Str fill(uint32_t n, uint32_t c) { return Str(n, char(c)); }
    static uint32_t build(Ctx& x, const Str& s, uint32_t cap = 0) { return make(x, s, cap); }
    static void put(Ctx& x, GuestPtr self, const Str& s) { set(x, self, s); }
    static void leak(Ctx& x, GuestPtr self) { m_leakHard(x, self); }
    static uint32_t share(Ctx& x, uint32_t data) { return grab(x, data); }
    static uint32_t none(Ctx& x) { return emptyData(x); }
};
template <> struct Text<true> {
    using Str = std::u32string;
    static constexpr uint32_t size = 4, maxSize = kWMaxSize;
    static Str get(Ctx& x, GuestPtr self) { return wvalue(x, self); }
    static Str from(Ctx& x, GuestPtr a, uint32_t n) { return wchars(x, a, n); }
    static Str cstr(Ctx& x, GuestPtr a) { return readWCString(x, a); }
    static Str fill(uint32_t n, uint32_t c) { return Str(n, char32_t(c)); }
    static uint32_t build(Ctx& x, const Str& s, uint32_t cap = 0) { return wmake(x, s, cap); }
    static void put(Ctx& x, GuestPtr self, const Str& s) { wset(x, self, s); }
    static void leak(Ctx& x, GuestPtr self) { wm_leakHard(x, self); }
    static uint32_t share(Ctx& x, uint32_t data) { return wgrab(x, data); }
    static uint32_t none(Ctx& x) { return emptyWData(x); }
};
uint32_t dataOf(Ctx& x, GuestPtr self) { return x.mem.read<uint32_t>(self); }
// n characters at pos become `with`.
template <bool W> uint32_t splice(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, const typename Text<W>::Str& with, const char* where) {
    auto v = Text<W>::get(x, self);
    checkPos(pos, uint32_t(v.size()), where);
    v.replace(pos, clip(uint32_t(v.size()), pos, n), with);
    Text<W>::put(x, self, v);
    return self;
}
template <bool W> typename Text<W>::Str part(Ctx& x, GuestPtr other, uint32_t pos, uint32_t n, const char* where) {
    const auto o = Text<W>::get(x, other);
    checkPos(pos, uint32_t(o.size()), where);
    return o.substr(pos, clip(uint32_t(o.size()), pos, n));
}
// Iterators are pointers to characters; one that is returned stays valid, so the buffer is not shared.
template <bool W> uint32_t posOf(Ctx& x, GuestPtr self, uint32_t it) { return (it - dataOf(x, self)) / Text<W>::size; }
template <bool W> uint32_t iteratorAt(Ctx& x, GuestPtr self, uint32_t pos) { Text<W>::leak(x, self); return dataOf(x, self) + pos * Text<W>::size; }

template <bool W> void s_ctorRange(Ctx& x, GuestPtr self, uint32_t first, uint32_t last, GuestPtr) {
    x.mem.write<uint32_t>(self, Text<W>::build(x, Text<W>::from(x, first, last > first ? (last - first) / Text<W>::size : 0)));
}
template <bool W> uint32_t s_replaceFill(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, uint32_t count, uint32_t c) { return splice<W>(x, self, pos, n, Text<W>::fill(count, c), "basic_string::replace"); }
template <bool W> uint32_t s_replaceC(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, GuestPtr s) { return splice<W>(x, self, pos, n, Text<W>::cstr(x, s), "basic_string::replace"); }
template <bool W> uint32_t s_replaceStr(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, GuestPtr o) { return splice<W>(x, self, pos, n, Text<W>::get(x, o), "basic_string::replace"); }
template <bool W> uint32_t s_replaceSub(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, GuestPtr o, uint32_t pos2, uint32_t n2) {
    return splice<W>(x, self, pos, n, part<W>(x, o, pos2, n2, "basic_string::replace"), "basic_string::replace");
}
template <bool W> uint32_t replaceBetween(Ctx& x, GuestPtr self, uint32_t i1, uint32_t i2, const typename Text<W>::Str& with) {
    return splice<W>(x, self, posOf<W>(x, self, i1), (i2 - i1) / Text<W>::size, with, "basic_string::replace");
}
template <bool W> uint32_t s_itReplaceStr(Ctx& x, GuestPtr self, uint32_t i1, uint32_t i2, GuestPtr o) { return replaceBetween<W>(x, self, i1, i2, Text<W>::get(x, o)); }
template <bool W> uint32_t s_itReplaceBuf(Ctx& x, GuestPtr self, uint32_t i1, uint32_t i2, GuestPtr s, uint32_t n) { return replaceBetween<W>(x, self, i1, i2, Text<W>::from(x, s, n)); }
template <bool W> uint32_t s_itReplaceC(Ctx& x, GuestPtr self, uint32_t i1, uint32_t i2, GuestPtr s) { return replaceBetween<W>(x, self, i1, i2, Text<W>::cstr(x, s)); }
template <bool W> uint32_t s_itReplaceFill(Ctx& x, GuestPtr self, uint32_t i1, uint32_t i2, uint32_t n, uint32_t c) { return replaceBetween<W>(x, self, i1, i2, Text<W>::fill(n, c)); }
template <bool W> uint32_t s_itReplaceRange(Ctx& x, GuestPtr self, uint32_t i1, uint32_t i2, uint32_t k1, uint32_t k2) {
    return replaceBetween<W>(x, self, i1, i2, Text<W>::from(x, k1, k2 > k1 ? (k2 - k1) / Text<W>::size : 0));
}
template <bool W> uint32_t s_insertFill(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, uint32_t c) { return splice<W>(x, self, pos, 0, Text<W>::fill(n, c), "basic_string::insert"); }
template <bool W> uint32_t s_insertC(Ctx& x, GuestPtr self, uint32_t pos, GuestPtr s) { return splice<W>(x, self, pos, 0, Text<W>::cstr(x, s), "basic_string::insert"); }
template <bool W> uint32_t s_insertStr(Ctx& x, GuestPtr self, uint32_t pos, GuestPtr o) { return splice<W>(x, self, pos, 0, Text<W>::get(x, o), "basic_string::insert"); }
template <bool W> uint32_t s_itInsert(Ctx& x, GuestPtr self, uint32_t it, uint32_t c) {
    const uint32_t pos = posOf<W>(x, self, it);
    s_insertFill<W>(x, self, pos, 1, c);
    return iteratorAt<W>(x, self, pos);
}
template <bool W> void s_itInsertFill(Ctx& x, GuestPtr self, uint32_t it, uint32_t n, uint32_t c) { s_insertFill<W>(x, self, posOf<W>(x, self, it), n, c); }
template <bool W> uint32_t s_itErase(Ctx& x, GuestPtr self, uint32_t it) {
    const uint32_t pos = posOf<W>(x, self, it);
    splice<W>(x, self, pos, 1, {}, "basic_string::erase");
    return iteratorAt<W>(x, self, pos);
}
template <bool W> uint32_t s_appendSub(Ctx& x, GuestPtr self, GuestPtr o, uint32_t pos, uint32_t n) { Text<W>::put(x, self, Text<W>::get(x, self) + part<W>(x, o, pos, n, "basic_string::append")); return self; }
template <bool W> uint32_t s_assignSub(Ctx& x, GuestPtr self, GuestPtr o, uint32_t pos, uint32_t n) { Text<W>::put(x, self, part<W>(x, o, pos, n, "basic_string::assign")); return self; }
template <bool W> uint32_t s_assignFill(Ctx& x, GuestPtr self, uint32_t n, uint32_t c) { Text<W>::put(x, self, Text<W>::fill(n, c)); return self; }
template <bool W> uint32_t s_assignChar(Ctx& x, GuestPtr self, uint32_t c) { return s_assignFill<W>(x, self, 1, c); }
template <bool W> void s_clear(Ctx& x, GuestPtr self) { Text<W>::put(x, self, {}); }
uint32_t wm_plusChar(Ctx& x, GuestPtr self, uint32_t c) { wm_pushBack(x, self, c); return self; }

// text[i] and at(i) for writing: the string gets a buffer of its own first, or the write would
// change its copies too. [] checks nothing: text[text.size()] is the final 0.
template <bool W> uint32_t s_index(Ctx& x, GuestPtr self, uint32_t i) { return iteratorAt<W>(x, self, i); }
template <bool W> uint32_t s_at(Ctx& x, GuestPtr self, uint32_t i) {
    if (i >= q_size(x, self)) outOfRange("basic_string::at");
    return iteratorAt<W>(x, self, i);
}
template <bool W> uint32_t s_indexConst(Ctx& x, GuestPtr self, uint32_t i) { return dataOf(x, self) + i * Text<W>::size; }
template <bool W> uint32_t s_atConst(Ctx& x, GuestPtr self, uint32_t i) {
    if (i >= q_size(x, self)) outOfRange("basic_string::at");
    return s_indexConst<W>(x, self, i);
}
template <bool W> uint32_t s_copyOut(Ctx& x, GuestPtr self, GuestPtr to, uint32_t n, uint32_t pos) {
    const uint32_t size = q_size(x, self);
    checkPos(pos, size, "basic_string::copy");
    n = clip(size, pos, n);
    const uint64_t bytes = uint64_t(n) * Text<W>::size;
    if (n) std::memmove(hostSpan(x, to, bytes), hostSpan(x, dataOf(x, self) + pos * Text<W>::size, bytes), size_t(bytes));
    return n;
}
enum class Seek { Find, RFind, FirstOf, LastOf, FirstNotOf, LastNotOf };
template <bool W, Seek how> uint32_t seek(Ctx& x, GuestPtr self, const typename Text<W>::Str& what, uint32_t pos) {
    const auto v = Text<W>::get(x, self);
    const size_t p = pos == kNpos ? v.npos : pos;
    size_t r;
    if constexpr (how == Seek::Find) r = v.find(what, p);
    else if constexpr (how == Seek::RFind) r = v.rfind(what, p);
    else if constexpr (how == Seek::FirstOf) r = v.find_first_of(what, p);
    else if constexpr (how == Seek::LastOf) r = v.find_last_of(what, p);
    else if constexpr (how == Seek::FirstNotOf) r = v.find_first_not_of(what, p);
    else r = v.find_last_not_of(what, p);
    return r == v.npos ? kNpos : uint32_t(r);
}
template <bool W, Seek how> uint32_t s_seekC(Ctx& x, GuestPtr self, GuestPtr s, uint32_t pos) { return seek<W, how>(x, self, Text<W>::cstr(x, s), pos); }
template <bool W, Seek how> uint32_t s_seekStr(Ctx& x, GuestPtr self, GuestPtr o, uint32_t pos) { return seek<W, how>(x, self, Text<W>::get(x, o), pos); }
template <bool W, Seek how> uint32_t s_seekChar(Ctx& x, GuestPtr self, uint32_t c, uint32_t pos) { return seek<W, how>(x, self, Text<W>::fill(1, c), pos); }
template <bool W> int32_t comparePart(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, const typename Text<W>::Str& with) {
    const int r = part<W>(x, self, pos, n, "basic_string::compare").compare(with);
    return r < 0 ? -1 : r > 0;
}
template <bool W> int32_t s_comparePartBuf(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, GuestPtr s, uint32_t n2) { return comparePart<W>(x, self, pos, n, Text<W>::from(x, s, n2)); }
template <bool W> int32_t s_comparePartC(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, GuestPtr s) { return comparePart<W>(x, self, pos, n, Text<W>::cstr(x, s)); }
template <bool W> int32_t s_comparePartStr(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, GuestPtr o) { return comparePart<W>(x, self, pos, n, Text<W>::get(x, o)); }
template <bool W> int32_t s_comparePartSub(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, GuestPtr o, uint32_t pos2, uint32_t n2) {
    return comparePart<W>(x, self, pos, n, part<W>(x, o, pos2, n2, "basic_string::compare"));
}
// Reverse iterators hold the position after their character and come back through a hidden pointer.
template <bool W> uint32_t s_rbegin(Ctx& x, GuestPtr ret, GuestPtr self) { x.mem.write<uint32_t>(ret, iteratorAt<W>(x, self, q_size(x, self))); return ret; }
template <bool W> uint32_t s_rend(Ctx& x, GuestPtr ret, GuestPtr self) { x.mem.write<uint32_t>(ret, iteratorAt<W>(x, self, 0)); return ret; }
template <bool W> uint32_t s_rbeginConst(Ctx& x, GuestPtr ret, GuestPtr self) { x.mem.write<uint32_t>(ret, dataOf(x, self) + q_size(x, self) * Text<W>::size); return ret; }
uint32_t s_rendConst(Ctx& x, GuestPtr ret, GuestPtr self) { x.mem.write<uint32_t>(ret, dataOf(x, self)); return ret; }
uint32_t s_getAllocator(Ctx&, GuestPtr ret, GuestPtr) { return ret; }   // std::allocator holds nothing

// "text" + string, letter + string, string + string: a new string through r0.
template <bool W> uint32_t s_sum(Ctx& x, GuestPtr ret, const typename Text<W>::Str& v) { x.mem.write<uint32_t>(ret, Text<W>::build(x, v)); return ret; }
template <bool W> uint32_t s_plusC(Ctx& x, GuestPtr ret, GuestPtr a, GuestPtr b) { return s_sum<W>(x, ret, Text<W>::cstr(x, a) + Text<W>::get(x, b)); }
template <bool W> uint32_t s_plusChar(Ctx& x, GuestPtr ret, uint32_t c, GuestPtr b) { return s_sum<W>(x, ret, Text<W>::fill(1, c) + Text<W>::get(x, b)); }
template <bool W> uint32_t s_plusStr(Ctx& x, GuestPtr ret, GuestPtr a, GuestPtr b) { return s_sum<W>(x, ret, Text<W>::get(x, a) + Text<W>::get(x, b)); }

// Members of the implementation, exported because its templates are.
uint32_t s_rep(Ctx& x, GuestPtr self) { return dataOf(x, self) - kHdr; }
uint32_t s_capacity(Ctx& x, GuestPtr self) { return x.mem.read<uint32_t>(s_rep(x, self) + 4); }
template <bool W> uint32_t s_maxSize(Ctx&, GuestPtr) { return Text<W>::maxSize; }
uint32_t s_check(Ctx& x, GuestPtr self, uint32_t pos, GuestPtr where) {
    if (pos > q_size(x, self)) outOfRange(where ? x.proc.readCString(where).c_str() : "basic_string::_M_check");
    return pos;
}
uint32_t s_limit(Ctx& x, GuestPtr self, uint32_t pos, uint32_t n) { return clip(q_size(x, self), pos, n); }
void ws_checkLength(Ctx& x, GuestPtr self, uint32_t n1, uint32_t n2, GuestPtr where) {
    if (kWMaxSize - (q_size(x, self) - n1) < n2) lengthError(where ? x.proc.readCString(where).c_str() : "basic_string::_M_check_length");
}
template <bool W> uint32_t s_disjunct(Ctx& x, GuestPtr self, GuestPtr s) { const uint32_t d = dataOf(x, self); return s < d || d + q_size(x, self) * Text<W>::size < s; }
uint32_t s_setData(Ctx& x, GuestPtr self, GuestPtr data) { x.mem.write<uint32_t>(self, data); return data; }
template <bool W> void s_leak(Ctx& x, GuestPtr self) { Text<W>::leak(x, self); }
template <bool W> void s_move(Ctx& x, GuestPtr to, GuestPtr from, uint32_t n) {
    const uint64_t bytes = uint64_t(n) * Text<W>::size;
    if (n) std::memmove(hostSpan(x, to, bytes), hostSpan(x, from, bytes), size_t(bytes));
}
template <bool W> void s_fill(Ctx& x, GuestPtr to, uint32_t n, uint32_t c) {
    for (uint32_t i = 0; i < n; ++i) { if (W) x.mem.write<uint32_t>(to + i * 4, c); else x.mem.write<uint8_t>(to + i, uint8_t(c)); }
}
template <bool W> uint32_t s_construct(Ctx& x, uint32_t n, uint32_t c, GuestPtr) { return Text<W>::build(x, Text<W>::fill(n, c)); }
uint32_t r_isLeaked(Ctx& x, GuestPtr rep) { return int32_t(x.mem.read<uint32_t>(rep + 8)) < 0; }
uint32_t r_isShared(Ctx& x, GuestPtr rep) { return int32_t(x.mem.read<uint32_t>(rep + 8)) > 0; }
template <bool W> uint32_t r_grab(Ctx& x, GuestPtr rep, GuestPtr, GuestPtr) { return Text<W>::share(x, rep + kHdr); }
template <bool W> uint32_t r_clone(Ctx& x, GuestPtr rep, GuestPtr, uint32_t more) {
    const uint32_t n = x.mem.read<uint32_t>(rep);
    return Text<W>::build(x, Text<W>::from(x, rep + kHdr, n), n + more);
}

void registerRestOfString(Process& p) {
    const std::string plusC = "__ZStplIcSt11char_traitsIcESaIcEESbIT_T0_T1_E", plusW = "__ZStplIwSt11char_traitsIwESaIwEESbIT_T0_T1_E";
    p.def<&s_plusC<false>>(plusC + "PKS3_RKS6_"); p.def<&s_plusC<true>>(plusW + "PKS3_RKS6_");
    p.def<&s_plusChar<false>>(plusC + "S3_RKS6_"); p.def<&s_plusChar<true>>(plusW + "S3_RKS6_");
    p.def<&s_plusStr<false>>(plusC + "RKS6_S8_"); p.def<&s_plusStr<true>>(plusW + "RKS6_S8_");
    const uint32_t npos = p.defineDataBlock("__ZNSs4nposE", 4), wnpos = p.defineDataBlock("__ZNSbIwSt11char_traitsIwESaIwEE4nposE", 4);
    p.mem().write<uint32_t>(npos, kNpos);
    p.mem().write<uint32_t>(wnpos, kNpos);
#define S(fn, name) p.def<&fn>("__ZNSs" name)
#define SC(fn, name) p.def<&fn>("__ZNKSs" name)
#define W(fn, name) p.def<&fn>("__ZNSbIwSt11char_traitsIwESaIwEE" name)
#define WC(fn, name) p.def<&fn>("__ZNKSbIwSt11char_traitsIwESaIwEE" name)
#define IT "N9__gnu_cxx17__normal_iteratorIPcSsEE"
#define WIT "N9__gnu_cxx17__normal_iteratorIPwS2_EE"
    S(c_default, "C1ERKSaIcE"); S(c_default, "C2ERKSaIcE"); W(wc_default, "C1ERKS1_"); W(wc_default, "C2ERKS1_");
    S(c_sub, "C1ERKSsmmRKSaIcE"); S(c_sub, "C2ERKSsmmRKSaIcE"); W(wc_sub, "C1ERKS2_mmRKS1_"); W(wc_sub, "C2ERKS2_mmRKS1_");
    S(s_ctorRange<false>, "C1IPcEET_S1_RKSaIcE"); S(s_ctorRange<false>, "C2IPcEET_S1_RKSaIcE");
    S(s_ctorRange<false>, "C1IPKcEET_S2_RKSaIcE"); S(s_ctorRange<false>, "C2IPKcEET_S2_RKSaIcE");
    S(s_ctorRange<false>, "C1I" IT "EET_S4_RKSaIcE"); S(s_ctorRange<false>, "C2I" IT "EET_S4_RKSaIcE");
    W(s_ctorRange<true>, "C1IPwEET_S5_RKS1_"); W(s_ctorRange<true>, "C2IPwEET_S5_RKS1_");
    W(s_ctorRange<true>, "C1IPKwEET_S6_RKS1_"); W(s_ctorRange<true>, "C2IPKwEET_S6_RKS1_");
    W(s_ctorRange<true>, "C1I" WIT "EET_S8_RKS1_"); W(s_ctorRange<true>, "C2I" WIT "EET_S8_RKS1_");

    S(s_replaceFill<false>, "7replaceEmmmc"); W(s_replaceFill<true>, "7replaceEmmmw");
    W(s_replaceC<true>, "7replaceEmmPKw"); W(s_replaceStr<true>, "7replaceEmmRKS2_");
    S(s_replaceSub<false>, "7replaceEmmRKSsmm"); W(s_replaceSub<true>, "7replaceEmmRKS2_mm");
    S(s_itReplaceStr<false>, "7replaceE" IT "S2_RKSs"); W(s_itReplaceStr<true>, "7replaceE" WIT "S6_RKS2_");
    S(s_itReplaceBuf<false>, "7replaceE" IT "S2_PKcm"); W(s_itReplaceBuf<true>, "7replaceE" WIT "S6_PKwm");
    S(s_itReplaceC<false>, "7replaceE" IT "S2_PKc"); W(s_itReplaceC<true>, "7replaceE" WIT "S6_PKw");
    S(s_itReplaceFill<false>, "7replaceE" IT "S2_mc"); W(s_itReplaceFill<true>, "7replaceE" WIT "S6_mw");
    S(s_itReplaceRange<false>, "7replaceE" IT "S2_S1_S1_"); W(s_itReplaceRange<true>, "7replaceE" WIT "S6_S5_S5_");
    S(s_itReplaceRange<false>, "7replaceE" IT "S2_S2_S2_"); W(s_itReplaceRange<true>, "7replaceE" WIT "S6_S6_S6_");
    W(s_itReplaceRange<true>, "7replaceE" WIT "S6_PKwS8_"); W(s_itReplaceRange<true>, "7replaceE" WIT "S6_NS4_IPKwS2_EES9_");
    S(s_insertFill<false>, "6insertEmmc"); W(s_insertFill<true>, "6insertEmmw");
    W(s_insertC<true>, "6insertEmPKw"); W(s_insertStr<true>, "6insertEmRKS2_");
    S(s_itInsert<false>, "6insertE" IT "c"); W(s_itInsert<true>, "6insertE" WIT "w");
    S(s_itInsertFill<false>, "6insertE" IT "mc"); W(s_itInsertFill<true>, "6insertE" WIT "mw");
    S(s_itErase<false>, "5eraseE" IT); W(s_itErase<true>, "5eraseE" WIT);
    S(s_appendSub<false>, "6appendERKSsmm"); W(s_appendSub<true>, "6appendERKS2_mm");
    S(m_assignC, "6assignEPKc"); S(s_assignFill<false>, "6assignEmc"); W(s_assignFill<true>, "6assignEmw"); W(s_assignSub<true>, "6assignERKS2_mm");
    W(s_assignChar<true>, "aSEw"); W(wm_appendC, "pLEPKw"); W(wm_appendStr, "pLERKS2_"); W(wm_plusChar, "pLEw");
    W(s_clear<true>, "5clearEv"); W(m_swap, "4swapERS2_");

    S(s_index<false>, "ixEm"); W(s_index<true>, "ixEm"); SC(s_indexConst<false>, "ixEm"); WC(s_indexConst<true>, "ixEm");
    S(s_at<false>, "2atEm"); W(s_at<true>, "2atEm"); SC(s_atConst<false>, "2atEm"); WC(s_atConst<true>, "2atEm");
    WC(s_copyOut<true>, "4copyEPwmm");
    SC((s_seekStr<false, Seek::RFind>), "5rfindERKSsm"); WC((s_seekStr<true, Seek::RFind>), "5rfindERKS2_m"); WC((s_seekC<true, Seek::RFind>), "5rfindEPKwm");
    WC((s_seekStr<true, Seek::Find>), "4findERKS2_m"); WC((s_seekC<true, Seek::Find>), "4findEPKwm");
    WC((s_seekStr<true, Seek::FirstOf>), "13find_first_ofERKS2_m"); WC((s_seekC<true, Seek::FirstOf>), "13find_first_ofEPKwm"); WC((s_seekChar<true, Seek::FirstOf>), "13find_first_ofEwm");
    WC((s_seekStr<true, Seek::LastOf>), "12find_last_ofERKS2_m"); WC((s_seekC<true, Seek::LastOf>), "12find_last_ofEPKwm"); WC((s_seekChar<true, Seek::LastOf>), "12find_last_ofEwm");
    WC((s_seekStr<true, Seek::FirstNotOf>), "17find_first_not_ofERKS2_m"); WC((s_seekC<true, Seek::FirstNotOf>), "17find_first_not_ofEPKwm"); WC((s_seekChar<true, Seek::FirstNotOf>), "17find_first_not_ofEwm");
    WC((s_seekStr<true, Seek::LastNotOf>), "16find_last_not_ofERKS2_m"); WC((s_seekC<true, Seek::LastNotOf>), "16find_last_not_ofEPKwm"); WC((s_seekChar<true, Seek::LastNotOf>), "16find_last_not_ofEwm");
    SC(s_comparePartBuf<false>, "7compareEmmPKcm"); WC(s_comparePartBuf<true>, "7compareEmmPKwm"); WC(s_comparePartC<true>, "7compareEmmPKw"); WC(s_comparePartStr<true>, "7compareEmmRKS2_");
    SC(s_comparePartSub<false>, "7compareEmmRKSsmm"); WC(s_comparePartSub<true>, "7compareEmmRKS2_mm");
    S(s_rend<false>, "4rendEv"); W(s_rend<true>, "4rendEv"); W(s_rbegin<true>, "6rbeginEv");
    SC(s_rbeginConst<false>, "6rbeginEv"); WC(s_rbeginConst<true>, "6rbeginEv"); SC(s_rendConst, "4rendEv"); WC(s_rendConst, "4rendEv");
    SC(s_getAllocator, "13get_allocatorEv"); WC(s_getAllocator, "13get_allocatorEv");
    SC(s_capacity, "8capacityEv"); WC(s_capacity, "8capacityEv"); SC(s_maxSize<false>, "8max_sizeEv"); WC(s_maxSize<true>, "8max_sizeEv");

    SC(s_rep, "6_M_repEv"); WC(s_rep, "6_M_repEv"); WC(q_cstr, "7_M_dataEv"); WC(wq_beginConst, "9_M_ibeginEv"); WC(wq_endConst, "7_M_iendEv");
    SC(s_check, "8_M_checkEmPKc"); WC(s_check, "8_M_checkEmPKc"); SC(s_limit, "8_M_limitEmm"); WC(s_limit, "8_M_limitEmm");
    WC(ws_checkLength, "15_M_check_lengthEmmPKc"); SC(s_disjunct<false>, "11_M_disjunctEPKc"); WC(s_disjunct<true>, "11_M_disjunctEPKw");
    S(s_setData, "7_M_dataEPc"); W(s_setData, "7_M_dataEPw"); S(s_leak<false>, "7_M_leakEv"); W(s_leak<true>, "7_M_leakEv");
    S(s_move<false>, "7_M_copyEPcPKcm"); W(s_move<true>, "7_M_copyEPwPKwm"); S(s_move<false>, "7_M_moveEPcPKcm"); W(s_move<true>, "7_M_moveEPwPKwm");
    S(s_fill<false>, "9_M_assignEPcmc"); W(s_fill<true>, "9_M_assignEPwmw");
    S(s_copyChars, "13_S_copy_charsEPcS_S_"); W(s_copyChars, "13_S_copy_charsEPwS3_S3_"); W(s_copyChars, "13_S_copy_charsEPwPKwS5_");
    S(s_copyChars, "13_S_copy_charsEPcN9__gnu_cxx17__normal_iteratorIPKcSsEES4_"); W(s_copyChars, "13_S_copy_charsEPwN9__gnu_cxx17__normal_iteratorIPKwS2_EES8_");
    W(s_copyChars, "13_S_copy_charsEPwN9__gnu_cxx17__normal_iteratorIS3_S2_EES6_");
    S(s_construct<false>, "12_S_constructEmcRKSaIcE"); W(s_construct<true>, "12_S_constructEmwRKS1_"); W(wr_emptyRep, "12_S_empty_repEv");
    W(s_setData, "12_Alloc_hiderC1EPwRKS1_"); W(s_setData, "12_Alloc_hiderC2EPwRKS1_");
    SC(r_isLeaked, "4_Rep12_M_is_leakedEv"); WC(r_isLeaked, "4_Rep12_M_is_leakedEv"); SC(r_isShared, "4_Rep12_M_is_sharedEv"); WC(r_isShared, "4_Rep12_M_is_sharedEv");
    S(r_setSharable<1>, "4_Rep15_M_set_sharableEv"); W(r_setSharable<4>, "4_Rep15_M_set_sharableEv");
    S(r_grab<false>, "4_Rep7_M_grabERKSaIcES2_"); W(r_grab<true>, "4_Rep7_M_grabERKS1_S5_"); S(r_clone<false>, "4_Rep8_M_cloneERKSaIcEm"); W(r_clone<true>, "4_Rep8_M_cloneERKS1_m");
#undef S
#undef SC
#undef W
#undef WC
#undef IT
#undef WIT
}

// ---------------------------------------------------------------- std::list
// _List_node_base { next; prev; }
void l_hook(Ctx& x, GuestPtr self, GuestPtr pos) {
    const uint32_t prev = x.mem.read<uint32_t>(pos + 4);
    x.mem.write<uint32_t>(self, pos);
    x.mem.write<uint32_t>(self + 4, prev);
    x.mem.write<uint32_t>(prev, self);
    x.mem.write<uint32_t>(pos + 4, self);
}
void l_unhook(Ctx& x, GuestPtr self) {
    const uint32_t next = x.mem.read<uint32_t>(self), prev = x.mem.read<uint32_t>(self + 4);
    x.mem.write<uint32_t>(prev, next);
    x.mem.write<uint32_t>(next + 4, prev);
}
// Moves [first, last) in front of this.
void l_transfer(Ctx& x, GuestPtr self, GuestPtr first, GuestPtr last) {
    if (self == last) return;
    auto next = [&](uint32_t n) { return x.mem.read<uint32_t>(n); };
    auto prev = [&](uint32_t n) { return x.mem.read<uint32_t>(n + 4); };
    auto setNext = [&](uint32_t n, uint32_t v) { x.mem.write<uint32_t>(n, v); };
    auto setPrev = [&](uint32_t n, uint32_t v) { x.mem.write<uint32_t>(n + 4, v); };
    setNext(prev(last), self);
    setNext(prev(first), last);
    setNext(prev(self), first);
    const uint32_t tmp = prev(self);
    setPrev(self, prev(last));
    setPrev(last, prev(first));
    setPrev(first, tmp);
    (void)next;
}
// static void swap(_List_node_base& a, _List_node_base& b): exchanges two lists' contents.
void l_swap(Ctx& x, GuestPtr a, GuestPtr b) {
    auto next = [&](uint32_t n) { return x.mem.read<uint32_t>(n); };
    auto prev = [&](uint32_t n) { return x.mem.read<uint32_t>(n + 4); };
    auto link = [&](uint32_t head) {   // make the first and last nodes point back at head
        x.mem.write<uint32_t>(next(head) + 4, head);
        x.mem.write<uint32_t>(prev(head), head);
    };
    auto clear = [&](uint32_t head) { x.mem.write<uint32_t>(head, head); x.mem.write<uint32_t>(head + 4, head); };
    const bool aHas = next(a) != a, bHas = next(b) != b;
    if (aHas && bHas) {
        const uint32_t an = next(a), ap = prev(a);
        x.mem.write<uint32_t>(a, next(b)); x.mem.write<uint32_t>(a + 4, prev(b));
        x.mem.write<uint32_t>(b, an); x.mem.write<uint32_t>(b + 4, ap);
        link(a); link(b);
    } else if (aHas) {
        x.mem.write<uint32_t>(b, next(a)); x.mem.write<uint32_t>(b + 4, prev(a));
        link(b); clear(a);
    } else if (bHas) {
        x.mem.write<uint32_t>(a, next(b)); x.mem.write<uint32_t>(a + 4, prev(b));
        link(a); clear(b);
    }
}

// ----------------------------------------------------------- red-black tree
// _Rb_tree_node_base { int color (red 0, black 1); parent; left; right; }
// The header node: parent = root, left = leftmost, right = rightmost.
struct Tree {
    Ctx& x;
    static constexpr uint32_t kRed = 0, kBlack = 1;
    uint32_t color(uint32_t n) const { return x.mem.read<uint32_t>(n); }
    uint32_t parent(uint32_t n) const { return x.mem.read<uint32_t>(n + 4); }
    uint32_t left(uint32_t n) const { return x.mem.read<uint32_t>(n + 8); }
    uint32_t right(uint32_t n) const { return x.mem.read<uint32_t>(n + 12); }
    void setColor(uint32_t n, uint32_t v) { x.mem.write<uint32_t>(n, v); }
    void setParent(uint32_t n, uint32_t v) { x.mem.write<uint32_t>(n + 4, v); }
    void setLeft(uint32_t n, uint32_t v) { x.mem.write<uint32_t>(n + 8, v); }
    void setRight(uint32_t n, uint32_t v) { x.mem.write<uint32_t>(n + 12, v); }
    uint32_t minimum(uint32_t n) const { while (left(n)) n = left(n); return n; }
    uint32_t maximum(uint32_t n) const { while (right(n)) n = right(n); return n; }

    // `root` is the header's parent field (address header + 4).
    void rotateLeft(uint32_t n, uint32_t rootRef) {
        const uint32_t y = right(n);
        setRight(n, left(y));
        if (left(y)) setParent(left(y), n);
        setParent(y, parent(n));
        if (n == x.mem.read<uint32_t>(rootRef)) x.mem.write<uint32_t>(rootRef, y);
        else if (n == left(parent(n))) setLeft(parent(n), y);
        else setRight(parent(n), y);
        setLeft(y, n);
        setParent(n, y);
    }
    void rotateRight(uint32_t n, uint32_t rootRef) {
        const uint32_t y = left(n);
        setLeft(n, right(y));
        if (right(y)) setParent(right(y), n);
        setParent(y, parent(n));
        if (n == x.mem.read<uint32_t>(rootRef)) x.mem.write<uint32_t>(rootRef, y);
        else if (n == right(parent(n))) setRight(parent(n), y);
        else setLeft(parent(n), y);
        setRight(y, n);
        setParent(n, y);
    }
};

uint32_t t_increment(Ctx& x, GuestPtr n) {
    Tree t{x};
    if (t.right(n)) return t.minimum(t.right(n));
    uint32_t y = t.parent(n);
    while (n == t.right(y)) { n = y; y = t.parent(y); }
    return t.right(n) != y ? y : n;
}
uint32_t t_decrement(Ctx& x, GuestPtr n) {
    Tree t{x};
    if (t.color(n) == Tree::kRed && t.parent(t.parent(n)) == n) return t.right(n);   // header -> rightmost
    if (t.left(n)) return t.maximum(t.left(n));
    uint32_t y = t.parent(n);
    while (n == t.left(y)) { n = y; y = t.parent(y); }
    return y;
}

void t_insertRebalance(Ctx& x, int32_t insertLeft, GuestPtr n, GuestPtr p, GuestPtr header) {
    Tree t{x};
    const uint32_t rootRef = header + 4;
    t.setParent(n, p);
    t.setLeft(n, 0);
    t.setRight(n, 0);
    t.setColor(n, Tree::kRed);
    if (insertLeft & 0xFF) {
        t.setLeft(p, n);   // also makes leftmost = n when p == header
        if (p == header) { x.mem.write<uint32_t>(rootRef, n); t.setRight(header, n); }
        else if (p == t.left(header)) t.setLeft(header, n);
    } else {
        t.setRight(p, n);
        if (p == t.right(header)) t.setRight(header, n);
    }
    while (n != x.mem.read<uint32_t>(rootRef) && t.color(t.parent(n)) == Tree::kRed) {
        const uint32_t xpp = t.parent(t.parent(n));
        if (t.parent(n) == t.left(xpp)) {
            const uint32_t y = t.right(xpp);
            if (y && t.color(y) == Tree::kRed) {
                t.setColor(t.parent(n), Tree::kBlack); t.setColor(y, Tree::kBlack); t.setColor(xpp, Tree::kRed);
                n = xpp;
            } else {
                if (n == t.right(t.parent(n))) { n = t.parent(n); t.rotateLeft(n, rootRef); }
                t.setColor(t.parent(n), Tree::kBlack); t.setColor(xpp, Tree::kRed);
                t.rotateRight(xpp, rootRef);
            }
        } else {
            const uint32_t y = t.left(xpp);
            if (y && t.color(y) == Tree::kRed) {
                t.setColor(t.parent(n), Tree::kBlack); t.setColor(y, Tree::kBlack); t.setColor(xpp, Tree::kRed);
                n = xpp;
            } else {
                if (n == t.left(t.parent(n))) { n = t.parent(n); t.rotateRight(n, rootRef); }
                t.setColor(t.parent(n), Tree::kBlack); t.setColor(xpp, Tree::kRed);
                t.rotateLeft(xpp, rootRef);
            }
        }
    }
    t.setColor(x.mem.read<uint32_t>(rootRef), Tree::kBlack);
}

// Unlinks z, rebalances, and returns the node to free (always z).
uint32_t t_rebalanceForErase(Ctx& x, GuestPtr z, GuestPtr header) {
    Tree t{x};
    const uint32_t rootRef = header + 4, leftRef = header + 8, rightRef = header + 12;
    auto rd = [&](uint32_t a) { return x.mem.read<uint32_t>(a); };
    auto wr = [&](uint32_t a, uint32_t v) { x.mem.write<uint32_t>(a, v); };
    uint32_t y = z, xn = 0, xParent = 0;
    if (!t.left(y)) xn = t.right(y);
    else if (!t.right(y)) xn = t.left(y);
    else { y = t.minimum(t.right(y)); xn = t.right(y); }
    if (y != z) {
        // z has two children: y is z's successor; relink y in z's place.
        t.setParent(t.left(z), y);
        t.setLeft(y, t.left(z));
        if (y != t.right(z)) {
            xParent = t.parent(y);
            if (xn) t.setParent(xn, t.parent(y));
            t.setLeft(t.parent(y), xn);
            t.setRight(y, t.right(z));
            t.setParent(t.right(z), y);
        } else {
            xParent = y;
        }
        if (rd(rootRef) == z) wr(rootRef, y);
        else if (t.left(t.parent(z)) == z) t.setLeft(t.parent(z), y);
        else t.setRight(t.parent(z), y);
        t.setParent(y, t.parent(z));
        const uint32_t c = t.color(y); t.setColor(y, t.color(z)); t.setColor(z, c);
        y = z;
    } else {
        xParent = t.parent(y);
        if (xn) t.setParent(xn, t.parent(y));
        if (rd(rootRef) == z) wr(rootRef, xn);
        else if (t.left(t.parent(z)) == z) t.setLeft(t.parent(z), xn);
        else t.setRight(t.parent(z), xn);
        if (rd(leftRef) == z) wr(leftRef, !t.right(z) ? t.parent(z) : t.minimum(xn));
        if (rd(rightRef) == z) wr(rightRef, !t.left(z) ? t.parent(z) : t.maximum(xn));
    }
    if (t.color(y) != Tree::kRed) {
        while (xn != rd(rootRef) && (!xn || t.color(xn) == Tree::kBlack)) {
            if (xn == t.left(xParent)) {
                uint32_t w = t.right(xParent);
                if (t.color(w) == Tree::kRed) {
                    t.setColor(w, Tree::kBlack); t.setColor(xParent, Tree::kRed);
                    t.rotateLeft(xParent, rootRef);
                    w = t.right(xParent);
                }
                if ((!t.left(w) || t.color(t.left(w)) == Tree::kBlack) && (!t.right(w) || t.color(t.right(w)) == Tree::kBlack)) {
                    t.setColor(w, Tree::kRed);
                    xn = xParent;
                    xParent = t.parent(xParent);
                } else {
                    if (!t.right(w) || t.color(t.right(w)) == Tree::kBlack) {
                        t.setColor(t.left(w), Tree::kBlack); t.setColor(w, Tree::kRed);
                        t.rotateRight(w, rootRef);
                        w = t.right(xParent);
                    }
                    t.setColor(w, t.color(xParent)); t.setColor(xParent, Tree::kBlack);
                    if (t.right(w)) t.setColor(t.right(w), Tree::kBlack);
                    t.rotateLeft(xParent, rootRef);
                    break;
                }
            } else {
                uint32_t w = t.left(xParent);
                if (t.color(w) == Tree::kRed) {
                    t.setColor(w, Tree::kBlack); t.setColor(xParent, Tree::kRed);
                    t.rotateRight(xParent, rootRef);
                    w = t.left(xParent);
                }
                if ((!t.right(w) || t.color(t.right(w)) == Tree::kBlack) && (!t.left(w) || t.color(t.left(w)) == Tree::kBlack)) {
                    t.setColor(w, Tree::kRed);
                    xn = xParent;
                    xParent = t.parent(xParent);
                } else {
                    if (!t.left(w) || t.color(t.left(w)) == Tree::kBlack) {
                        t.setColor(t.right(w), Tree::kBlack); t.setColor(w, Tree::kRed);
                        t.rotateLeft(w, rootRef);
                        w = t.left(xParent);
                    }
                    t.setColor(w, t.color(xParent)); t.setColor(xParent, Tree::kBlack);
                    if (t.left(w)) t.setColor(t.left(w), Tree::kBlack);
                    t.rotateRight(xParent, rootRef);
                    break;
                }
            }
        }
        if (xn) t.setColor(xn, Tree::kBlack);
    }
    return y;
}

} // namespace

// Shared with the stream code: build / read a guest std::string or std::wstring.
uint32_t guestStringData(Ctx& x, const std::string& s) { return make(x, s); }
std::string guestStringValue(Ctx& x, GuestPtr self) { return value(x, self); }
void guestStringDispose(Ctx& x, GuestPtr self) { dispose(x, x.mem.read<uint32_t>(self)); }
void guestStringSet(Ctx& x, GuestPtr self, const std::string& s) { set(x, self, s); }
uint32_t guestWStringData(Ctx& x, const std::u32string& s) { return wmake(x, s); }
std::u32string guestWStringValue(Ctx& x, GuestPtr self) { return wvalue(x, self); }

// __gnu_cxx::__exchange_and_add(volatile _Atomic_word*, int): one atomic fetch-add on the guest word,
// returning the previous value; unsigned arithmetic so the sum wraps like the 32-bit original.
uint32_t atomic_exchange_and_add(Ctx& x, uint32_t mem, int32_t val) {
    if (!mem || (mem & 3u)) throw CPU::GuestFault(CPU::Exit::MemFault, mem, x.cpu.r[CPU::kPC], uint32_t(x.cpu.thumb), "__exchange_and_add on a null or unaligned address");
    return __atomic_fetch_add(reinterpret_cast<uint32_t*>(x.mem.host(mem)), uint32_t(val), __ATOMIC_SEQ_CST);
}

void registerLibStdcxxContainers(Process& p) {
    p.service<Strings>().emptyRep = p.defineDataBlock("__ZNSs4_Rep20_S_empty_rep_storageE", 16);
    p.mem().write<uint32_t>(p.service<Strings>().emptyRep + 8, 0xFFFFFFFFu);
    p.mem().write<uint32_t>(p.defineDataBlock("__ZNSs4_Rep11_S_max_sizeE", 4), kMaxSize);
    p.defineDataBlock("__ZNSs4_Rep11_S_terminalE", 4);
    p.service<Strings>().emptyWRep = p.defineDataBlock("__ZNSbIwSt11char_traitsIwESaIwEE4_Rep20_S_empty_rep_storageE", 32);
    p.mem().write<uint32_t>(p.service<Strings>().emptyWRep + 8, 0xFFFFFFFFu);
    p.mem().write<uint32_t>(p.defineDataBlock("__ZNSbIwSt11char_traitsIwESaIwEE4_Rep11_S_max_sizeE", 4), kWMaxSize);
    p.defineDataBlock("__ZNSbIwSt11char_traitsIwESaIwEE4_Rep11_S_terminalE", 4);
    p.def<&c_default>("__ZNSsC1Ev");            p.def<&c_default>("__ZNSsC2Ev");
    p.def<&c_fill>("__ZNSsC1EmcRKSaIcE");       p.def<&c_fill>("__ZNSsC2EmcRKSaIcE");
    p.def<&c_cstr>("__ZNSsC1EPKcRKSaIcE");      p.def<&c_cstr>("__ZNSsC2EPKcRKSaIcE");
    p.def<&c_buf>("__ZNSsC1EPKcmRKSaIcE");      p.def<&c_buf>("__ZNSsC2EPKcmRKSaIcE");
    p.def<&c_copy>("__ZNSsC1ERKSs");            p.def<&c_copy>("__ZNSsC2ERKSs");
    p.def<&c_sub>("__ZNSsC1ERKSsmm");           p.def<&c_sub>("__ZNSsC2ERKSsmm");
    p.def<&d_str>("__ZNSsD1Ev");                p.def<&d_str>("__ZNSsD2Ev");
    p.def<&m_assignBuf>("__ZNSs6assignEPKcm");
    p.def<&m_assignStr>("__ZNSs6assignERKSs");
    p.def<&m_assignSub>("__ZNSs6assignERKSsmm");
    p.def<&m_appendBuf>("__ZNSs6appendEPKcm");
    p.def<&m_appendStr>("__ZNSs6appendERKSs");
    p.def<&m_appendChars>("__ZNSs6appendEmc");
    p.def<&m_pushBack>("__ZNSs9push_backEc");
    p.def<&m_insertBuf>("__ZNSs6insertEmPKcm");
    p.def<&m_insertSub>("__ZNSs6insertEmRKSsmm");
    p.def<&m_erase>("__ZNSs5eraseEmm");
    p.def<&m_insertCStr>("__ZNSs6insertEmPKc");
    p.def<&m_eraseRange>("__ZNSs5eraseEN9__gnu_cxx17__normal_iteratorIPcSsEES2_");
    p.def<&m_replace>("__ZNSs7replaceEmmPKcm");
    // _M_ibegin()/_M_iend() const: iterators are char*; the length is at data - 12.
    p.def<+[](Ctx& x, GuestPtr self) -> uint32_t { return x.mem.read<uint32_t>(self); }>("__ZNKSs9_M_ibeginEv");
    p.def<+[](Ctx& x, GuestPtr self) -> uint32_t {
        const uint32_t d = x.mem.read<uint32_t>(self);
        return d + x.mem.read<uint32_t>(d - 12);
    }>("__ZNKSs7_M_iendEv");
    // replace(iterator i1, iterator i2, const char* k1, const char* k2)
    p.def<+[](Ctx& x, GuestPtr self, uint32_t i1, uint32_t i2, GuestPtr k1, GuestPtr k2) -> uint32_t {
        const uint32_t d = x.mem.read<uint32_t>(self);
        if (i1 < d || i2 < i1 || k2 < k1) return self;
        return m_replace(x, self, i1 - d, i2 - i1, k1, k2 - k1);
    }>("__ZNSs7replaceEN9__gnu_cxx17__normal_iteratorIPcSsEES2_PKcS4_");
    p.def<&m_replaceAux>("__ZNSs14_M_replace_auxEmmmc");
    p.def<&m_replace>("__ZNSs15_M_replace_safeEmmPKcm");
    p.def<&m_mutate>("__ZNSs9_M_mutateEmmm");
    p.def<&m_resize>("__ZNSs6resizeEmc");
    p.def<&m_resizeN>("__ZNSs6resizeEm");
    p.def<&m_reserve>("__ZNSs7reserveEm");
    p.def<&m_assignC>("__ZNSsaSEPKc");
    p.def<&m_assignStr>("__ZNSsaSERKSs");
    p.def<&m_assignChar>("__ZNSsaSEc");
    p.def<&m_appendC>("__ZNSs6appendEPKc");
    p.def<&m_plusC>("__ZNSspLEPKc");
    p.def<&m_plusStr>("__ZNSspLERKSs");
    p.def<&m_plusChar>("__ZNSspLEc");
    p.def<&m_replaceStr>("__ZNSs7replaceEmmRKSs");
    p.def<&q_size>("__ZNKSs4sizeEv");
    p.def<&q_size>("__ZNKSs6lengthEv");
    p.def<&q_empty>("__ZNKSs5emptyEv");
    p.def<&q_cstr>("__ZNKSs5c_strEv");
    p.def<&q_cstr>("__ZNKSs4dataEv");
    p.def<&q_beginConst>("__ZNKSs5beginEv");
    p.def<&q_endConst>("__ZNKSs3endEv");
    p.def<&q_begin>("__ZNSs5beginEv");
    p.def<&q_end>("__ZNSs3endEv");
    // Out-of-line copies of members libstdc++ normally inlines (Army of Darkness Defense).
    p.def<+[](Ctx& x, GuestPtr sret, GuestPtr self) {
        m_leakHard(x, self);
        const uint32_t d = x.mem.read<uint32_t>(self);
        x.mem.write<uint32_t>(sret, d + len(x, d));
        return sret;
    }>("__ZNSs6rbeginEv");
    p.def<+[](Ctx& x, GuestPtr self) { set(x, self, std::string()); }>("__ZNSs5clearEv");
    p.def<+[](Ctx& x, GuestPtr self, uint32_t pos, uint32_t n, GuestPtr s) {
        return m_replace(x, self, pos, n, s, s ? uint32_t(x.proc.readCString(s).size()) : 0);
    }>("__ZNSs7replaceEmmPKc");
    for (const char* n : {"__ZNSs12_Alloc_hiderC1EPcRKSaIcE", "__ZNSs12_Alloc_hiderC2EPcRKSaIcE"})
        p.def<+[](Ctx& x, GuestPtr self, GuestPtr data, GuestPtr) { x.mem.write<uint32_t>(self, data); return self; }>(n);
    p.def<&q_findCStr>("__ZNKSs4findEPKcm");
    p.def<&q_findStr>("__ZNKSs4findERKSsm");
    p.def<&q_findStrDefault>("__ZNKSs4findERKSs");
    p.def<&q_rfindCStr>("__ZNKSs5rfindEPKcm");
    p.def<&m_swap>("__ZNSs4swapERSs");
    p.def<&m_leakHard>("__ZNSs12_M_leak_hardEv");
    p.def<&q_findBuf>("__ZNKSs4findEPKcmm");
    p.def<&q_findChar>("__ZNKSs4findEcm");
    p.def<&q_rfindBuf>("__ZNKSs5rfindEPKcmm");
    p.def<&q_rfindChar>("__ZNKSs5rfindEcm");
    p.def<&q_findFirstOfBuf>("__ZNKSs13find_first_ofEPKcmm");
    p.def<&q_findLastOfBuf>("__ZNKSs12find_last_ofEPKcmm");
    p.def<&q_findFirstNotOfBuf>("__ZNKSs17find_first_not_ofEPKcmm");
    p.def<&q_findFirstNotOfChar>("__ZNKSs17find_first_not_ofEcm");
    p.def<&q_findLastNotOfBuf>("__ZNKSs16find_last_not_ofEPKcmm");
    p.def<&q_findSetC<FindOp::FirstOf>>("__ZNKSs13find_first_ofEPKcm");
    p.def<&q_findSetStr<FindOp::FirstOf>>("__ZNKSs13find_first_ofERKSsm");
    p.def<&q_findSetChar<FindOp::FirstOf>>("__ZNKSs13find_first_ofEcm");
    p.def<&q_findSetC<FindOp::LastOf>>("__ZNKSs12find_last_ofEPKcm");
    p.def<&q_findSetStr<FindOp::LastOf>>("__ZNKSs12find_last_ofERKSsm");
    p.def<&q_findSetChar<FindOp::LastOf>>("__ZNKSs12find_last_ofEcm");
    p.def<&q_findSetC<FindOp::FirstNotOf>>("__ZNKSs17find_first_not_ofEPKcm");
    p.def<&q_findSetStr<FindOp::FirstNotOf>>("__ZNKSs17find_first_not_ofERKSsm");
    p.def<&q_findSetC<FindOp::LastNotOf>>("__ZNKSs16find_last_not_ofEPKcm");
    p.def<&q_findSetStr<FindOp::LastNotOf>>("__ZNKSs16find_last_not_ofERKSsm");
    p.def<&q_findSetChar<FindOp::LastNotOf>>("__ZNKSs16find_last_not_ofEcm");
    p.def<&q_compareC>("__ZNKSs7compareEPKc");
    p.def<&q_compareStr>("__ZNKSs7compareERKSs");
    p.def<&q_compareSubStr>("__ZNKSs7compareEmmRKSs");
    p.def<&q_compareSubC>("__ZNKSs7compareEmmPKc");
    p.def<&q_copy>("__ZNKSs4copyEPcmm");
    p.defineFunction("__ZNKSs6substrEmm", [](Ctx& x) { q_substr(x); });
    p.def<&r_create>("__ZNSs4_Rep9_S_createEmmRKSaIcE");
    p.def<&r_dispose>("__ZNSs4_Rep10_M_disposeERKSaIcE");
    p.def<&r_destroy>("__ZNSs4_Rep10_M_destroyERKSaIcE");
    p.def<&r_refcopy>("__ZNSs4_Rep10_M_refcopyEv");
    p.def<&r_refdata>("__ZNSs4_Rep10_M_refdataEv");
    p.def<&r_setLengthAndSharable<1>>("__ZNSs4_Rep26_M_set_length_and_sharableEm");
    p.def<&r_setSharable<1>>("__ZNSs4_Rep13_M_set_sharableEv");
    p.def<&r_setLeaked<1>>("__ZNSs4_Rep13_M_set_leakedEv");
    p.def<&r_emptyRep>("__ZNSs4_Rep12_S_empty_repEv");
    p.def<&q_cstr>("__ZNKSs7_M_dataEv");
    p.def<&m_checkLength>("__ZNKSs15_M_check_lengthEmmPKc");
    p.def<&r_emptyRep>("__ZNSs12_S_empty_repEv");
    p.def<&s_copyChars>("__ZNSs13_S_copy_charsEPcPKcS1_");
    p.def<&s_copyChars>("__ZNSs13_S_copy_charsEPcN9__gnu_cxx17__normal_iteratorIS_SsEES2_");
    p.def<&m_insertStr>("__ZNSs6insertEmRKSs");
    p.def<&m_replaceIterators>("__ZNSs7replaceEN9__gnu_cxx17__normal_iteratorIPcSsEES2_NS0_IPKcSsEES5_");

    // std::wstring
    p.def<&wc_default>("__ZNSbIwSt11char_traitsIwESaIwEEC1Ev");
    p.def<&wc_default>("__ZNSbIwSt11char_traitsIwESaIwEEC2Ev");
    p.def<&wc_fill>("__ZNSbIwSt11char_traitsIwESaIwEEC1EmwRKS1_");
    p.def<&wc_fill>("__ZNSbIwSt11char_traitsIwESaIwEEC2EmwRKS1_");
    p.def<&wc_cstr>("__ZNSbIwSt11char_traitsIwESaIwEEC1EPKwRKS1_");
    p.def<&wc_cstr>("__ZNSbIwSt11char_traitsIwESaIwEEC2EPKwRKS1_");
    p.def<&wc_buf>("__ZNSbIwSt11char_traitsIwESaIwEEC1EPKwmRKS1_");
    p.def<&wc_buf>("__ZNSbIwSt11char_traitsIwESaIwEEC2EPKwmRKS1_");
    p.def<&wc_copy>("__ZNSbIwSt11char_traitsIwESaIwEEC1ERKS2_");
    p.def<&wc_copy>("__ZNSbIwSt11char_traitsIwESaIwEEC2ERKS2_");
    p.def<&wc_sub>("__ZNSbIwSt11char_traitsIwESaIwEEC1ERKS2_mm");
    p.def<&wc_sub>("__ZNSbIwSt11char_traitsIwESaIwEEC2ERKS2_mm");
    p.def<&wd_str>("__ZNSbIwSt11char_traitsIwESaIwEED1Ev");
    p.def<&wd_str>("__ZNSbIwSt11char_traitsIwESaIwEED2Ev");
    p.def<&wm_assignBuf>("__ZNSbIwSt11char_traitsIwESaIwEE6assignEPKwm");
    p.def<&wm_assignC>("__ZNSbIwSt11char_traitsIwESaIwEE6assignEPKw");
    p.def<&wm_assignStr>("__ZNSbIwSt11char_traitsIwESaIwEE6assignERKS2_");
    p.def<&wm_assignC>("__ZNSbIwSt11char_traitsIwESaIwEEaSEPKw");
    p.def<&wm_assignStr>("__ZNSbIwSt11char_traitsIwESaIwEEaSERKS2_");
    p.def<&wm_appendBuf>("__ZNSbIwSt11char_traitsIwESaIwEE6appendEPKwm");
    p.def<&wm_appendC>("__ZNSbIwSt11char_traitsIwESaIwEE6appendEPKw");
    p.def<&wm_appendStr>("__ZNSbIwSt11char_traitsIwESaIwEE6appendERKS2_");
    p.def<&wm_appendChars>("__ZNSbIwSt11char_traitsIwESaIwEE6appendEmw");
    p.def<&wm_pushBack>("__ZNSbIwSt11char_traitsIwESaIwEE9push_backEw");
    p.def<&wm_insertBuf>("__ZNSbIwSt11char_traitsIwESaIwEE6insertEmPKwm");
    p.def<&wm_insertSub>("__ZNSbIwSt11char_traitsIwESaIwEE6insertEmRKS2_mm");
    p.def<&wm_erase>("__ZNSbIwSt11char_traitsIwESaIwEE5eraseEmm");
    p.def<&wm_replaceAux>("__ZNSbIwSt11char_traitsIwESaIwEE14_M_replace_auxEmmmw");
    p.def<&wm_eraseRange>("__ZNSbIwSt11char_traitsIwESaIwEE5eraseEN9__gnu_cxx17__normal_iteratorIPwS2_EES6_");
    p.def<&wm_replace>("__ZNSbIwSt11char_traitsIwESaIwEE7replaceEmmPKwm");
    p.def<&wm_replace>("__ZNSbIwSt11char_traitsIwESaIwEE15_M_replace_safeEmmPKwm");
    p.def<&wm_mutate>("__ZNSbIwSt11char_traitsIwESaIwEE9_M_mutateEmmm");
    p.def<&wm_resize>("__ZNSbIwSt11char_traitsIwESaIwEE6resizeEmw");
    p.def<&wm_resizeN>("__ZNSbIwSt11char_traitsIwESaIwEE6resizeEm");
    p.def<&wm_reserve>("__ZNSbIwSt11char_traitsIwESaIwEE7reserveEm");
    p.def<&wm_leakHard>("__ZNSbIwSt11char_traitsIwESaIwEE12_M_leak_hardEv");
    p.def<&q_size>("__ZNKSbIwSt11char_traitsIwESaIwEE4sizeEv");
    p.def<&q_size>("__ZNKSbIwSt11char_traitsIwESaIwEE6lengthEv");
    p.def<&q_empty>("__ZNKSbIwSt11char_traitsIwESaIwEE5emptyEv");
    p.def<&q_cstr>("__ZNKSbIwSt11char_traitsIwESaIwEE5c_strEv");
    p.def<&q_cstr>("__ZNKSbIwSt11char_traitsIwESaIwEE4dataEv");
    p.def<&wq_beginConst>("__ZNKSbIwSt11char_traitsIwESaIwEE5beginEv");
    p.def<&wq_endConst>("__ZNKSbIwSt11char_traitsIwESaIwEE3endEv");
    p.def<&wq_begin>("__ZNSbIwSt11char_traitsIwESaIwEE5beginEv");
    p.def<&wq_end>("__ZNSbIwSt11char_traitsIwESaIwEE3endEv");
    p.def<&wq_findBuf>("__ZNKSbIwSt11char_traitsIwESaIwEE4findEPKwmm");
    p.def<&wq_rfindBuf>("__ZNKSbIwSt11char_traitsIwESaIwEE5rfindEPKwmm");
    p.def<&wq_findChar>("__ZNKSbIwSt11char_traitsIwESaIwEE4findEwm");
    p.def<&wq_rfindChar>("__ZNKSbIwSt11char_traitsIwESaIwEE5rfindEwm");
    p.def<&wq_findFirstOfBuf>("__ZNKSbIwSt11char_traitsIwESaIwEE13find_first_ofEPKwmm");
    p.def<&wq_findLastOfBuf>("__ZNKSbIwSt11char_traitsIwESaIwEE12find_last_ofEPKwmm");
    p.def<&wq_findFirstNotOfBuf>("__ZNKSbIwSt11char_traitsIwESaIwEE17find_first_not_ofEPKwmm");
    p.def<&wq_findLastNotOfBuf>("__ZNKSbIwSt11char_traitsIwESaIwEE16find_last_not_ofEPKwmm");
    p.def<&wq_compareC>("__ZNKSbIwSt11char_traitsIwESaIwEE7compareEPKw");
    p.def<&wq_compareStr>("__ZNKSbIwSt11char_traitsIwESaIwEE7compareERKS2_");
    p.defineFunction("__ZNKSbIwSt11char_traitsIwESaIwEE6substrEmm", [](Ctx& x) { wq_substr(x); });
    p.def<&wr_create>("__ZNSbIwSt11char_traitsIwESaIwEE4_Rep9_S_createEmmRKS1_");
    p.def<&wr_dispose>("__ZNSbIwSt11char_traitsIwESaIwEE4_Rep10_M_disposeERKS1_");
    p.def<&wr_destroy>("__ZNSbIwSt11char_traitsIwESaIwEE4_Rep10_M_destroyERKS1_");
    p.def<&r_refcopy>("__ZNSbIwSt11char_traitsIwESaIwEE4_Rep10_M_refcopyEv");
    p.def<&r_refdata>("__ZNSbIwSt11char_traitsIwESaIwEE4_Rep10_M_refdataEv");
    p.def<&r_setLengthAndSharable<4>>("__ZNSbIwSt11char_traitsIwESaIwEE4_Rep26_M_set_length_and_sharableEm");
    p.def<&r_setSharable<4>>("__ZNSbIwSt11char_traitsIwESaIwEE4_Rep13_M_set_sharableEv");
    p.def<&r_setLeaked<4>>("__ZNSbIwSt11char_traitsIwESaIwEE4_Rep13_M_set_leakedEv");
    p.def<&wr_emptyRep>("__ZNSbIwSt11char_traitsIwESaIwEE4_Rep12_S_empty_repEv");

    registerRestOfString(p);

    p.def<&l_hook>("__ZNSt15_List_node_base4hookEPS_");
    p.def<&l_unhook>("__ZNSt15_List_node_base6unhookEv");
    p.def<&l_transfer>("__ZNSt15_List_node_base8transferEPS_S0_");
    p.def<&l_swap>("__ZNSt15_List_node_base4swapERS_S0_");

    p.def<&atomic_exchange_and_add>("__ZN9__gnu_cxx18__exchange_and_addEPVii");
    p.def<&atomic_exchange_and_add>("__ZN9__gnu_cxx27__exchange_and_add_dispatchEPii");

    p.def<&t_increment>("__ZSt18_Rb_tree_incrementPSt18_Rb_tree_node_base");
    p.def<&t_increment>("__ZSt18_Rb_tree_incrementPKSt18_Rb_tree_node_base");
    p.def<&t_decrement>("__ZSt18_Rb_tree_decrementPSt18_Rb_tree_node_base");
    p.def<&t_decrement>("__ZSt18_Rb_tree_decrementPKSt18_Rb_tree_node_base");
    p.def<&t_insertRebalance>("__ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_");
    p.def<&t_rebalanceForErase>("__ZSt28_Rb_tree_rebalance_for_erasePSt18_Rb_tree_node_baseRS_");

    // std::exception, std::runtime_error, std::logic_error
    const uint32_t vtExc = p.defineDataBlock("__ZTVSt9exception", 32);
    const uint32_t vtRt  = p.defineDataBlock("__ZTVSt13runtime_error", 32);
    const uint32_t vtLg  = p.defineDataBlock("__ZTVSt11logic_error", 32);
    const uint32_t vtBadAlloc = p.defineDataBlock("__ZTVSt9bad_alloc", 32);
    const uint32_t fnExcD1 = p.def<+[](Ctx&, uint32_t self) -> uint32_t { return self; }>("__ZNSt9exceptionD1Ev");
    p.def<+[](Ctx&, uint32_t self) -> uint32_t { return self; }>("__ZNSt9exceptionD2Ev");
    const uint32_t fnExcD0 = p.def<+[](Ctx& x, uint32_t self) -> uint32_t { x.proc.heap().free(self); return self; }>("__ZNSt9exceptionD0Ev");
    const uint32_t fnExcWhat = p.def<+[](Ctx& x, uint32_t) -> uint32_t { return x.proc.internCString("std::exception"); }>("__ZNKSt9exception4whatEv");

    auto strExcCtor = [](uint32_t vptr) {
        return [vptr](Ctx& x, uint32_t self, uint32_t str) -> uint32_t {
            x.mem.write<uint32_t>(self, vptr);
            x.mem.write<uint32_t>(self + 4, str ? grab(x, x.mem.read<uint32_t>(str)) : make(x, ""));
            return self;
        };
    };
    const uint32_t fnRtD1 = p.def<+[](Ctx& x, uint32_t self) -> uint32_t { dispose(x, x.mem.read<uint32_t>(self + 4)); return self; }>("__ZNSt13runtime_errorD1Ev");
    p.def<+[](Ctx& x, uint32_t self) -> uint32_t { dispose(x, x.mem.read<uint32_t>(self + 4)); return self; }>("__ZNSt13runtime_errorD2Ev");
    const uint32_t fnRtD0 = p.def<+[](Ctx& x, uint32_t self) -> uint32_t { dispose(x, x.mem.read<uint32_t>(self + 4)); x.proc.heap().free(self); return self; }>("__ZNSt13runtime_errorD0Ev");
    const uint32_t fnRtWhat = p.def<+[](Ctx& x, uint32_t self) -> uint32_t {
        const uint32_t s = x.mem.read<uint32_t>(self + 4);
        return s ? s : x.proc.internCString("std::runtime_error");
    }>("__ZNKSt13runtime_error4whatEv");

    const uint32_t fnLgD1 = p.def<+[](Ctx& x, uint32_t self) -> uint32_t { dispose(x, x.mem.read<uint32_t>(self + 4)); return self; }>("__ZNSt11logic_errorD1Ev");
    p.def<+[](Ctx& x, uint32_t self) -> uint32_t { dispose(x, x.mem.read<uint32_t>(self + 4)); return self; }>("__ZNSt11logic_errorD2Ev");
    const uint32_t fnLgD0 = p.def<+[](Ctx& x, uint32_t self) -> uint32_t { dispose(x, x.mem.read<uint32_t>(self + 4)); x.proc.heap().free(self); return self; }>("__ZNSt11logic_errorD0Ev");
    const uint32_t fnLgWhat = p.def<+[](Ctx& x, uint32_t self) -> uint32_t {
        const uint32_t s = x.mem.read<uint32_t>(self + 4);
        return s ? s : x.proc.internCString("std::logic_error");
    }>("__ZNKSt11logic_error4whatEv");

    for (const char* s : {"__ZNSt13runtime_errorC1ERKSs", "__ZNSt13runtime_errorC2ERKSs",
                          "__ZNSt11range_errorC1ERKSs", "__ZNSt11range_errorC2ERKSs",
                          "__ZNSt14overflow_errorC1ERKSs", "__ZNSt14overflow_errorC2ERKSs",
                          "__ZNSt15underflow_errorC1ERKSs", "__ZNSt15underflow_errorC2ERKSs"}) {
        const uint32_t vp = vtRt + 8;
        p.defineFunction(s, [strExcCtor, vp](Ctx& x) { x.cpu.r[0] = strExcCtor(vp)(x, x.cpu.r[0], x.cpu.r[1]); });
    }
    for (const char* s : {"__ZNSt11logic_errorC1ERKSs", "__ZNSt11logic_errorC2ERKSs",
                          // length_error etc. share logic_error's layout; their own type info isn't modelled.
                          "__ZNSt12length_errorC1ERKSs", "__ZNSt12length_errorC2ERKSs",
                          "__ZNSt12out_of_rangeC1ERKSs", "__ZNSt12out_of_rangeC2ERKSs",
                          "__ZNSt16invalid_argumentC1ERKSs", "__ZNSt16invalid_argumentC2ERKSs",
                          "__ZNSt12domain_errorC1ERKSs", "__ZNSt12domain_errorC2ERKSs"}) {
        const uint32_t vp = vtLg + 8;
        p.defineFunction(s, [strExcCtor, vp](Ctx& x) { x.cpu.r[0] = strExcCtor(vp)(x, x.cpu.r[0], x.cpu.r[1]); });
    }
    // The derived classes add no members, so their destructors are the base's.
    for (const char* cls : {"12domain_error", "16invalid_argument", "12length_error", "12out_of_range",
                            "11range_error", "14overflow_error", "15underflow_error"})
        for (const char* v : {"D0Ev", "D1Ev", "D2Ev"})
            if (const std::string name = std::string("__ZNSt") + cls + v; !p.lookupSymbol(name)) p.defineData(name, v[1] == '0' ? fnLgD0 : fnLgD1);
    p.mem().write<uint32_t>(vtExc + 8, fnExcD1);
    p.mem().write<uint32_t>(vtExc + 12, fnExcD0);
    p.mem().write<uint32_t>(vtExc + 16, fnExcWhat);
    p.mem().write<uint32_t>(vtRt + 8, fnRtD1);
    p.mem().write<uint32_t>(vtRt + 12, fnRtD0);
    p.mem().write<uint32_t>(vtRt + 16, fnRtWhat);
    p.mem().write<uint32_t>(vtLg + 8, fnLgD1);
    p.mem().write<uint32_t>(vtLg + 12, fnLgD0);
    p.mem().write<uint32_t>(vtLg + 16, fnLgWhat);

    // std::bad_alloc::bad_alloc(): an exception object is its vtable pointer (Kindle #539).
    p.def<+[](Ctx& x, uint32_t self) -> uint32_t { x.mem.write<uint32_t>(self, x.proc.lookupSymbol("__ZTVSt9bad_alloc").value_or(0) + 8); return self; }>("__ZNSt9bad_allocC1Ev");
    p.def<+[](Ctx& x, uint32_t self) -> uint32_t { x.mem.write<uint32_t>(self, x.proc.lookupSymbol("__ZTVSt9bad_alloc").value_or(0) + 8); return self; }>("__ZNSt9bad_allocC2Ev");
    const uint32_t fnBadAllocD1 = p.def<+[](Ctx&, uint32_t self) -> uint32_t { return self; }>("__ZNSt9bad_allocD1Ev");
    p.def<+[](Ctx&, uint32_t self) -> uint32_t { return self; }>("__ZNSt9bad_allocD2Ev");
    const uint32_t fnBadAllocD0 = p.def<+[](Ctx& x, uint32_t self) -> uint32_t { x.proc.heap().free(self); return self; }>("__ZNSt9bad_allocD0Ev");
    const uint32_t fnBadAllocWhat = p.def<+[](Ctx& x, uint32_t) -> uint32_t { return x.proc.internCString("std::bad_alloc"); }>("__ZNKSt9bad_alloc4whatEv");
    p.mem().write<uint32_t>(vtBadAlloc + 8, fnBadAllocD1);
    p.mem().write<uint32_t>(vtBadAlloc + 12, fnBadAllocD0);
    p.mem().write<uint32_t>(vtBadAlloc + 16, fnBadAllocWhat);

    // std::bad_exception and std::bad_cast: { 0, typeinfo, D1, D0, what }, like bad_alloc.
    const uint32_t vtBadExc = p.defineDataBlock("__ZTVSt13bad_exception", 32);
    const uint32_t fnBadExcD1 = p.def<+[](Ctx&, uint32_t self) -> uint32_t { return self; }>("__ZNSt13bad_exceptionD1Ev");
    p.def<+[](Ctx&, uint32_t self) -> uint32_t { return self; }>("__ZNSt13bad_exceptionD2Ev");
    const uint32_t fnBadExcD0 = p.def<+[](Ctx& x, uint32_t self) -> uint32_t { x.proc.heap().free(self); return self; }>("__ZNSt13bad_exceptionD0Ev");
    const uint32_t fnBadExcWhat = p.def<+[](Ctx& x, uint32_t) -> uint32_t { return x.proc.internCString("std::bad_exception"); }>("__ZNKSt13bad_exception4whatEv");
    p.mem().write<uint32_t>(vtBadExc + 8, fnBadExcD1);
    p.mem().write<uint32_t>(vtBadExc + 12, fnBadExcD0);
    p.mem().write<uint32_t>(vtBadExc + 16, fnBadExcWhat);
    const uint32_t vtBadCast = p.defineDataBlock("__ZTVSt8bad_cast", 32);
    const uint32_t fnBadCastD1 = p.def<+[](Ctx&, uint32_t self) -> uint32_t { return self; }>("__ZNSt8bad_castD1Ev");
    p.def<+[](Ctx&, uint32_t self) -> uint32_t { return self; }>("__ZNSt8bad_castD2Ev");
    const uint32_t fnBadCastD0 = p.def<+[](Ctx& x, uint32_t self) -> uint32_t { x.proc.heap().free(self); return self; }>("__ZNSt8bad_castD0Ev");
    const uint32_t fnBadCastWhat = p.def<+[](Ctx& x, uint32_t) -> uint32_t { return x.proc.internCString("std::bad_cast"); }>("__ZNKSt8bad_cast4whatEv");
    p.mem().write<uint32_t>(vtBadCast + 8, fnBadCastD1);
    p.mem().write<uint32_t>(vtBadCast + 12, fnBadCastD0);
    p.mem().write<uint32_t>(vtBadCast + 16, fnBadCastWhat);
}

} // namespace Hydrogen::Runtime
