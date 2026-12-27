#include "runtime/NumberFinder.hpp"
#include "runtime/MemoryDiagnostics.hpp"
#include "runtime/Process.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <unordered_map>
#include <utility>

namespace Hydrogen::Runtime {
namespace {

using Memory::GuestArena;

// Tells whether a place still has what it had, in two bytes instead of eight.
template <class T> uint16_t markOf(const T& v) {
    if constexpr (sizeof(T) == 8) {
        const auto bits = std::bit_cast<uint64_t>(v);
        return uint16_t((bits * 0x9E3779B97F4A7C15ull) >> 48);
    } else if constexpr (sizeof(T) == 4) {
        return uint16_t((std::bit_cast<uint32_t>(v) * 0x9E3779B1u) >> 16);
    } else {
        return uint16_t(v);
    }
}

// Every address of `Step`-aligned Ts in `count` steps where `match(bytes)` says so. Blocks without one are most of them.
template <class T, class Match, class Hits>
void look(const uint8_t* bytes, uint32_t from, uint32_t count, uint32_t step, const Match& match, Hits& out) {
    constexpr uint32_t kBlock = 64;
    for (uint32_t i = 0; i < count; i += kBlock) {
        const uint32_t n = std::min(kBlock, count - i);
        const uint8_t* at = bytes + size_t(i) * step;
        unsigned any = 0;
        for (uint32_t j = 0; j < n; ++j) {
            T v;
            std::memcpy(&v, at + size_t(j) * step, sizeof v);
            any |= unsigned(match(v));
        }
        if (!any) continue;
        for (uint32_t j = 0; j < n; ++j) {
            T v;
            std::memcpy(&v, at + size_t(j) * step, sizeof v);
            if (match(v)) { out.at.push_back(from + (i + j) * step); out.mark.push_back(markOf(v)); }
        }
    }
}

// lo...hi of a whole number type, signed or not: the game's own type isn't known. Nothing if none of it fits.
template <class U>
std::optional<std::pair<U, U>> inside(int64_t lo, int64_t hi) {
    using S = std::make_signed_t<U>;
    lo = std::max<int64_t>(lo, std::numeric_limits<S>::min());
    if constexpr (sizeof(U) < 8) hi = std::min<int64_t>(hi, std::numeric_limits<U>::max());
    if (lo > hi) return std::nullopt;
    return std::pair{U(lo), U(uint64_t(hi) - uint64_t(lo))};   // first one, and how many more
}
template <class U> auto among(std::pair<U, U> range) {
    return [first = range.first, more = range.second](U v) { return U(v - first) <= more; };
}

constexpr double kTiny = 1e-6;   // small whole numbers look like even smaller fractions
constexpr uint32_t kKeyed = 0xFFFF;
using Pair = std::array<uint32_t, 2>;   // a key, and a number mixed with it

} // namespace

std::string NumberStore::text(double value, bool whole) {
    char text[40];
    if (whole) std::snprintf(text, sizeof text, "%.0f", value);
    else for (int digits = 15; digits <= 17; ++digits) {
        std::snprintf(text, sizeof text, "%.*g", digits, value);
        if (std::strtod(text, nullptr) == value) break;
    }
    return text;
}

const char* NumberFinder::kindName(Kind k) {
    switch (k) {
        case kInt64: return "int64";
        case kDouble: return "double";
        case kInt32: return "int32";
        case kFloat: return "float";
        case kObject: return "number object";
        case kHiddenInt: return "hidden int32";
        case kHiddenFloat: return "hidden float";
        case kInt16: return "int16";
        case kInt8: return "int8";
        default: return "";
    }
}

NumberFinder::Range NumberFinder::rangeOf(Shown shown) const {
    Range r;
    const double value = shown.value * scale_, step = shown.step * scale_;
    if (std::abs(value) + step > 9e18) {
        // No whole number of the game goes that far.
    } else if (step > 1.0001) {   // 12.5K: anything between 12.4K and 12.6K
        r.ints = true;
        r.lo = int64_t(std::floor(value - step)) + 1;
        r.hi = int64_t(std::ceil(value + step)) - 1;
    } else if (std::abs(value - std::round(value)) < 1e-4) {
        r.ints = true;
        r.lo = r.hi = std::llround(value);
    }
    // 350 may be 349.6 or 350.9. The number itself always counts: a large one has no neighbours that close.
    r.from = std::nextafter(shown.value - shown.step, INFINITY);
    r.to = std::nextafter(shown.value + shown.step, -INFINITY);
    if (shown.value > 0) r.from = std::max(r.from, kTiny);
    if (shown.value < 0) r.to = std::min(r.to, -kTiny);
    const float near = float(shown.value);
    r.fromF = std::min(near, std::nextafter(float(r.from), INFINITY));
    r.toF = std::max(near, std::nextafter(float(r.to), -INFINITY));
    return r;
}

// ------------------------------------------------------------------------- where the numbers are ---

bool NumberFinder::everywhere(Ctx& x, const Range& range) {
    const auto i64 = range.ints && (range.hi > INT32_MAX || range.lo < INT32_MIN) ? inside<uint64_t>(range.lo, range.hi) : std::nullopt;
    const auto i32 = range.ints ? inside<uint32_t>(range.lo, range.hi) : std::nullopt;
    const auto i16 = range.ints ? inside<uint16_t>(range.lo, range.hi) : std::nullopt;
    const auto i8 = range.ints ? inside<uint8_t>(range.lo, range.hi) : std::nullopt;
    const auto wantedFloat = [a = range.fromF, b = range.toF](float v) { return unsigned(v >= a) & unsigned(v <= b); };
    const auto wantedDouble = [a = range.from, b = range.to](double v) { return unsigned(v >= a) & unsigned(v <= b); };
    std::vector<uint32_t> objects;
    if (objects_.find) objects = objects_.find(x, [&](double v, bool whole) { return range.has(v, whole); });
    const uint32_t firstObject = objects.empty() ? 1 : objects.front(), moreObjects = objects.empty() ? 0 : objects.back() - firstObject;

    bool on16 = i16.has_value(), on8 = i8.has_value(), onHidden = true, onFloat = true;
    const auto tooMany = [&] {
        size_t n = 0;
        for (const auto& h : hits_) n += h.at.size();
        // What has the most hits, and the least often what the player looks for, goes first. Each corner of a shape is a few
        // floats between 0 and 2.
        for (const auto [kind, on] : {std::pair{kInt8, &on8}, std::pair{kInt16, &on16}, std::pair{kHiddenFloat, &onHidden}, std::pair{kFloat, &onFloat}}) {
            if (n <= kMostHits || !*on) continue;
            n -= hits_[kind].at.size();
            hits_[kind] = {};
            *on = false;
        }
        return n > kMostHits;
    };

    GuestArena& mem = p_.mem();
    bool overflow = false;
    for (uint64_t at = 0; at < GuestArena::kHleBase && !overflow;) {
        at = mem.nextWritable(at, 256u << 10, [&](uint32_t addr, const uint8_t* bytes, uint32_t size, GuestArena::After after) {
            // A pair of words may begin here and end in what follows.
            const uint32_t words = size / 4, wides = after == GuestArena::After::Bytes ? words : words - 1;
            if (i32) look<uint32_t>(bytes, addr, words, 4, among(*i32), hits_[kInt32]);
            if (i64) look<uint64_t>(bytes, addr, wides, 4, among(*i64), hits_[kInt64]);
            if (i64 && after == GuestArena::After::Zeros) {   // the upper half of a small one was never written. The last place, so it comes last
                uint32_t last[2] = {};
                std::memcpy(last, bytes + size - 4, 4);
                look<uint64_t>(reinterpret_cast<const uint8_t*>(last), addr + size - 4, 1, 4, among(*i64), hits_[kInt64]);
            }
            if (onFloat) look<float>(bytes, addr, words, 4, wantedFloat, hits_[kFloat]);
            look<double>(bytes, addr, wides, 4, wantedDouble, hits_[kDouble]);
            if (on16) look<uint16_t>(bytes, addr, size / 2, 2, among(*i16), hits_[kInt16]);
            if (on8) look<uint8_t>(bytes, addr, size, 1, among(*i8), hits_[kInt8]);
            if (!objects.empty()) {
                look<uint32_t>(bytes, addr, words, 4, [&](uint32_t v) { return v - firstObject <= moreObjects && std::binary_search(objects.begin(), objects.end(), v); },
                               hits_[kObject]);
            }
            // Against cheats, some games keep a number as a key and the number mixed with that key, side by side.
            if (i32) {
                look<Pair>(bytes, addr, wides, 4, [match = among(*i32)](Pair v) { return unsigned(match(v[0] ^ v[1])) & unsigned(v[0] > kKeyed) & unsigned(v[1] > kKeyed); },
                           hits_[kHiddenInt]);
            }
            if (onHidden) look<Pair>(bytes, addr, wides, 4, [&](Pair v) {
                return wantedFloat(std::bit_cast<float>(v[0] ^ v[1])) & unsigned(v[0] > kKeyed) & unsigned(v[1] > kKeyed) & unsigned(v[0] != v[1]);
            }, hits_[kHiddenFloat]);
            overflow = tooMany();
        });
    }
    leaveOutDeadStacks();
    return !overflow;
}

// `moved`: the player sees another number than before. A place that is still the same is none of those, even if it would do for
// both: 199.4 could be shown as 200 and as 199.
void NumberFinder::narrow(Ctx& x, const Range& range, bool moved) {
    GuestArena& mem = p_.mem();
    const auto keep = [&]<class T>(Kind k, T, const auto& match) {
        hits_[k].keep([&](uint32_t addr, uint16_t& mark) {
            T v;
            if (!mem.copyOut(addr, &v, sizeof v, Memory::kProtWrite) || !match(v)) return false;
            const uint16_t before = std::exchange(mark, markOf(v));
            return !moved || mark != before;
        });
    };
    const auto keepWhole = [&]<class U>(Kind k, U like) {
        const auto fits = range.ints ? inside<U>(range.lo, range.hi) : std::nullopt;
        if (fits) keep(k, like, among(*fits));
        else hits_[k] = {};
    };
    const auto wantedFloat = [&](float v) { return v >= range.fromF && v <= range.toF; };
    keepWhole(kInt64, uint64_t{});
    keepWhole(kInt32, uint32_t{});
    keepWhole(kInt16, uint16_t{});
    keepWhole(kInt8, uint8_t{});
    keep(kFloat, float{}, wantedFloat);
    keep(kDouble, double{}, [&](double v) { return range.has(v, false); });
    keep(kHiddenFloat, Pair{}, [&](Pair v) { return wantedFloat(std::bit_cast<float>(v[0] ^ v[1])); });
    const auto fits = range.ints ? inside<uint32_t>(range.lo, range.hi) : std::nullopt;
    keep(kHiddenInt, Pair{}, [&](Pair v) { return fits && among(*fits)(v[0] ^ v[1]); });
    keep(kObject, uint32_t{}, [&](uint32_t object) {
        bool whole = false;
        const auto v = objects_.value(x, object, whole);
        return v && range.has(*v, whole);
    });
    leaveOutDeadStacks();
}

// What a function left on its stack when it returned stays there until the next one writes over it. Nobody reads that.
void NumberFinder::leaveOutDeadStacks() {
    std::vector<std::pair<uint32_t, uint32_t>> dead;
    for (const uint32_t id : p_.liveThreadIds()) {
        const GuestThread* t = p_.findThreadById(id);
        if (!t || !t->stackSize) continue;
        const uint32_t sp = t->cpu.r[CPU::kSP];
        dead.emplace_back(t->stackBase, t->finished ? t->stackSize : sp - t->stackBase < t->stackSize ? sp - t->stackBase : 0);
    }
    for (auto& hits : hits_) {
        hits.keep([&](uint32_t addr, uint16_t&) {
            return std::none_of(dead.begin(), dead.end(), [&](const auto& d) { return addr - d.first < d.second; });
        });
    }
}

void NumberFinder::searchStores(Ctx& x, const Range& range, bool first, bool moved) {
    spots_.resize(stores_.size());
    for (size_t i = 0; i < stores_.size(); ++i) {
        const auto name = [byKey = stores_[i].byKey](const NumberStore::Spot& s) { return byKey ? s.key : std::to_string(s.holder) + "/" + s.key; };
        std::vector<NumberStore::Spot> now;
        if (first || !spots_[i].empty()) stores_[i].find(x, [&](double v, bool whole) { return now.size() < kMostHits / 64 && range.has(v, whole); }, now);
        if (!first) {
            std::unordered_multimap<std::string, double> before;
            for (const auto& s : spots_[i]) before.emplace(name(s), s.value);
            std::erase_if(now, [&](const auto& s) {
                const auto [from, to] = before.equal_range(name(s));
                return from == to || (moved && std::any_of(from, to, [&](const auto& b) { return b.second == s.value; }));
            });
        }
        spots_[i] = std::move(now);
    }
}

std::vector<uint32_t> NumberFinder::own(Kind k) const {
    std::vector<uint32_t> mine = hits_[k].at;
    if (k != kInt32 && k != kInt16 && k != kInt8) return mine;
    for (const Kind wider : {kInt64, kInt32, kInt16}) {
        if (wider >= k) break;
        std::vector<uint32_t> left;
        std::set_difference(mine.begin(), mine.end(), hits_[wider].at.begin(), hits_[wider].at.end(), std::back_inserter(left));
        mine = std::move(left);
    }
    return mine;
}
size_t NumberFinder::count() const {
    size_t n = 0;
    for (size_t k = 0; k < kKinds; ++k) n += own(Kind(k)).size();
    for (const auto& s : spots_) n += s.size();
    return n;
}
std::vector<NumberFinder::Place> NumberFinder::places(Ctx& x) const {
    std::vector<Place> all;
    for (size_t i = 0; i < spots_.size(); ++i) {
        for (const auto& s : spots_[i]) {
            Place at;
            at.kind = kStore;
            at.store = i;
            at.spot = s;
            at.before = seen_;
            if (settle(x, at)) all.push_back(std::move(at));
        }
    }
    for (size_t k = 0; k < kKinds; ++k) {
        for (const uint32_t addr : own(Kind(k))) {
            Place at;
            at.kind = Kind(k);
            at.addr = addr;
            at.before = seen_;
            if (settle(x, at)) all.push_back(std::move(at));
        }
    }
    // As long as the number was the same each time, much of what has it does so by chance. Of that, a small number or two that
    // only make sense together are the likeliest to be something else, and a game may not survive a change there.
    const auto doubtful = [&](const Place& at) {
        if (at.kind == kFloat || at.kind == kDouble) {   // 200 may be 199.3, but there are so many of them
            const auto v = read(x, at, scale_);
            return !v || std::abs(*v - seen_) > std::abs(seen_) * 1e-6;
        }
        return at.kind == kHiddenInt || at.kind == kHiddenFloat || at.kind == kInt16 || at.kind == kInt8;
    };
    if (!moved_ && !std::all_of(all.begin(), all.end(), doubtful)) std::erase_if(all, doubtful);
    return all;
}

// ---------------------------------------------------------------------------- one place ---

uint32_t NumberFinder::widthOf(Kind k) {
    switch (k) {
        case kInt8: return 1;
        case kInt16: return 2;
        case kInt64: case kDouble: case kHiddenInt: case kHiddenFloat: return 8;
        default: return 4;
    }
}
// Memory that a game gives back gets another use. The heap knows when that happened (Heap::track), and so does the memory of
// whole pages (GuestArena::track). A game that hands out parts of its own large pieces doesn't tell anyone. But an object
// begins with the address of its class or of its functions, and that never changes.
std::optional<uint32_t> NumberFinder::headOf(uint32_t block, uint32_t addr) const {
    uint32_t head = 0, first = 0;
    if (block / 4 == addr / 4) return 0;
    if (!p_.mem().copyOut(block, &head, 4, Memory::kProtRead)) return std::nullopt;
    if (head % 4 || p_.heap().owns(head)) return 0;
    if (!p_.mem().copyOut(head, &first, 4, Memory::kProtRead)) return p_.mem().isMapped(head) ? std::nullopt : std::optional(0u);
    return first >= GuestArena::kGuestPageSize && p_.mem().isMapped(first) ? head : 0;
}
bool NumberFinder::settle(Ctx& x, Place& place) const {
    if (place.kind == kStore) {
        if (stores_[place.store].lengths) place.lengths = stores_[place.store].lengths(x, place.spot), place.last = place.spot.value;
        return true;
    }
    place.since = p_.mem().track(place.addr, widthOf(place.kind));
    if (!p_.heap().owns(place.addr)) return true;   // one of the game's variables, or on a stack
    place.number = p_.heap().track(place.addr, widthOf(place.kind), place.block);
    if (!place.number) return false;
    place.head = headOf(place.block, place.addr).value_or(0);
    return true;
}
bool NumberFinder::isThere(Ctx& x, const Place& place) const {
    if (place.kind == kStore) {
        const NumberStore& store = stores_[place.store];
        if (!store.lengths) return true;
        if (place.isGone) return false;
        // Once a list is longer or shorter, something else may have that position. Unless it's just what stood there before.
        const auto now = store.at(x, place.spot, NumberStore::Do::Read, 0);
        auto lengths = store.lengths(x, place.spot);
        place.isGone = lengths != place.lengths && now != place.last;
        if (!now || place.isGone) return false;
        place.lengths = std::move(lengths);
        place.last = now;
        return true;
    }
    if (!p_.mem().tracks(place.addr, widthOf(place.kind), place.since)) return false;
    return !p_.heap().owns(place.addr) || (p_.heap().tracks(place.block, place.number) && (headOf(place.block, place.addr).value_or(0) == place.head || isLocked(place)));
}
bool NumberFinder::isLocked(const Place& place) const {
    if (place.kind == kStore) return false;
    const uint32_t size = widthOf(place.kind);
    uint64_t what = 0;
    if (p_.mem().isMapped(place.addr) && p_.mem().isMapped(place.addr + size - 1) && !p_.mem().copyOut(place.addr, &what, size, Memory::kProtRead)) return true;
    return place.head && !headOf(place.block, place.addr);
}

// 200 in a byte could also be -56. Where the player saw more than half of what has room, there is no sign. Below zero there is
// one, and it's the player who put it there.
bool NumberFinder::hasSign(const Place& place, double scale) {
    const double half = place.kind == kInt64 ? 9.2e18 : place.kind == kInt32 ? INT32_MAX : place.kind == kInt16 ? INT16_MAX : INT8_MAX;
    return place.minus || place.before * scale <= half;
}

std::optional<double> NumberFinder::read(Ctx& x, const Place& place, double scale) const {
    if (place.kind == kStore) {
        const auto v = stores_[place.store].at(x, place.spot, NumberStore::Do::Read, 0);
        return v ? std::optional(place.spot.whole ? *v / scale : *v) : std::nullopt;
    }
    const auto as = [&]<class T>(T) -> std::optional<T> {
        T v;
        return p_.mem().copyOut(place.addr, &v, sizeof v, Memory::kProtRead) ? std::optional(v) : std::nullopt;   // locked for a while isn't gone
    };
    const auto whole = [&]<class U>(U) {
        const auto v = as(U{});
        return v ? std::optional((hasSign(place, scale) ? double(std::make_signed_t<U>(*v)) : double(*v)) / scale) : std::nullopt;
    };
    switch (place.kind) {
        case kInt64: return whole(uint64_t{});
        case kInt32: return whole(uint32_t{});
        case kInt16: return whole(uint16_t{});
        case kInt8: return whole(uint8_t{});
        case kDouble: return as(double{});
        case kFloat: if (const auto v = as(float{})) return *v; return std::nullopt;
        case kHiddenInt: if (const auto v = as(Pair{})) return double(int32_t((*v)[0] ^ (*v)[1])) / scale; return std::nullopt;
        case kHiddenFloat: if (const auto v = as(Pair{})) return std::bit_cast<float>((*v)[0] ^ (*v)[1]); return std::nullopt;
        case kObject: {
            const auto object = as(uint32_t{});
            bool isWhole = false;
            const auto v = object && objects_.value ? objects_.value(x, *object, isWhole) : std::nullopt;
            return v ? std::optional(isWhole ? *v / scale : *v) : std::nullopt;
        }
        default: return std::nullopt;
    }
}

NumberFinder::Room NumberFinder::room(const std::vector<Place>& places, double scale) {
    Room all;   // what fits in all of the wide ones: the small ones are rarely what the player looks for
    bool wide = false;
    for (const Place& at : places) {
        const Room here = room(at, scale);
        const bool small = at.kind == kInt16 || at.kind == kInt8;
        if (small && !wide) all = {std::min(all.least, here.least), std::max(all.most, here.most)};
        if (small) continue;
        all = wide ? Room{std::max(all.least, here.least), std::min(all.most, here.most)} : here;
        wide = true;
    }
    return all;
}
NumberFinder::Room NumberFinder::room(const Place& place, double scale) {
    // More digits than a fraction keeps exactly, and room for all of them.
    const double huge = std::min(1e15, std::floor(9e18 / scale));
    const auto whole = [&](double least, double most) { return Room{std::ceil(least / scale), std::floor(most / scale)}; };
    const double before = place.before * scale;
    switch (place.kind) {
        case kStore: case kObject:
            if (place.kind == kStore && place.spot.most > 0) return place.spot.whole ? whole(place.spot.least, place.spot.most) : Room{place.spot.least, place.spot.most};
            if (place.kind == kStore && !place.spot.whole) return {-1e15, 1e15};
            if (before > INT32_MAX || before < INT32_MIN) return {-huge, huge};
            [[fallthrough]];   // most of what a 32-bit game does with a whole number has 32 bits
        case kInt32: case kHiddenInt: return whole(INT32_MIN, INT32_MAX);
        // A place that had more than half already has no sign.
        case kInt16: return whole(INT16_MIN, before > INT16_MAX ? UINT16_MAX : INT16_MAX);
        case kInt8: return whole(INT8_MIN, before > INT8_MAX ? UINT8_MAX : INT8_MAX);
        case kInt64: return {-huge, huge};
        default: return {-1e15, 1e15};
    }
}

bool NumberFinder::write(Ctx& x, const Place& place, double scale, double value, bool back) const {
    if (!back) {
        const Room fits = room(place, scale);
        value = std::clamp(value, fits.least, fits.most);
    }
    const int64_t whole = std::llround(value * scale);
    uint32_t fault = 0;
    const auto put = [&](auto v) { return p_.mem().copyInWritable(place.addr, &v, sizeof v, fault); };
    const auto hide = [&](uint32_t v) {
        Pair pair;
        if (!p_.mem().copyOut(place.addr, &pair, sizeof pair, Memory::kProtWrite)) return false;
        pair[1] = pair[0] ^ v;
        return put(pair);
    };
    switch (place.kind) {
        case kInt64: return put(whole);
        case kInt32: return put(uint32_t(whole));
        case kInt16: return put(uint16_t(whole));
        case kInt8: return put(uint8_t(whole));
        case kDouble: return put(value);
        case kFloat: return put(float(value));
        case kHiddenInt: return hide(uint32_t(whole));
        case kHiddenFloat: return hide(std::bit_cast<uint32_t>(float(value)));
        case kObject: {
            uint32_t object = 0;
            bool isWhole = false;
            if (!p_.mem().copyOut(place.addr, &object, 4, Memory::kProtWrite) || !objects_.value(x, object, isWhole)) return false;
            // Others may have the same object for a number of their own, so it stays as it is. The game lets go of the new one
            // in its place: both stay alive.
            const uint32_t other = objects_.another(x, object, isWhole ? double(whole) : value);
            return other && put(other);
        }
        case kStore: {
            const NumberStore& store = stores_[place.store];
            if (!store.at(x, place.spot, back ? NumberStore::Do::PutBack : NumberStore::Do::Write, place.spot.whole ? double(whole) : value)) return false;
            if (store.lengths) place.last = store.at(x, place.spot, NumberStore::Do::Read, 0);
            return true;
        }
        default: return false;
    }
}

// ----------------------------------------------------------------------- what the player does ---

NumberFinder::Result NumberFinder::paused(const std::function<Result(Ctx&)>& work) {
    if (p_.config().internetAccess) return {Answer::Internet};
    Result result;
    const bool done = p_.whilePaused([&] {
        Ctx x{p_, p_.currentThread().cpu, p_.mem()};
        std::lock_guard lk(mu_);
        {
            std::lock_guard add(addMu_);
            for (auto& store : added_) stores_.push_back(std::move(store));
            added_.clear();
        }
        result = work(x);
    });
    return done ? result : Result{};
}

NumberFinder::Result NumberFinder::find(Shown shown) {
    return paused([&](Ctx& x) -> Result {
        if (!std::isfinite(shown.value) || !(shown.step > 0) || std::abs(shown.value) > 1e15) return {Answer::None};
        const bool first = !searching_;
        if (first) {
            if (shown.value == 0) return {Answer::Everywhere};
            scale_ = shown.step < 0.9 ? std::round(1 / shown.step) : 1;
        }
        const Range range = rangeOf(shown);
        // A search is the most that a game ever has to share its memory with. If it ends there, the log says so.
        struct Told {
            Process& p;
            const char* what;
            ~Told() { try { p.logf(LogLevel::Info, "Numbers: %s (%s)", what, memoryNote().c_str()); } catch (...) {} }   // there may be no memory left for it
        } told{p_, first ? "looked everywhere" : "looked again"};
        if (first && !everywhere(x, range)) {
            hits_ = {};
            return {Answer::Everywhere};
        }
        const bool moved = !first && seen_ != shown.value;
        auto hits = first ? decltype(hits_){} : hits_;
        auto spots = spots_;
        const double seen = seen_;
        const bool movedBefore = moved_;
        if (!first) narrow(x, range, moved);
        searchStores(x, range, first, moved);
        moved_ = !first && (moved_ || moved);
        seen_ = shown.value;
        const size_t n = count();
        auto few = n <= kFewPlaces ? places(x) : std::vector<Place>{};
        if (n <= kFewPlaces && few.empty()) {   // a slip of the finger, more often than not: what was found before stays
            if (first) hits_ = {}, spots_.clear();
            else hits_ = std::move(hits), spots_ = std::move(spots);
            seen_ = seen;
            moved_ = movedBefore;
            return {Answer::None, count()};
        }
        searching_ = true;
        few_ = std::move(few);
        if (few_.empty()) return {Answer::Done, n};
        return {Answer::Done, few_.size(), room(few_, scale_).most};
    });
}

void NumberFinder::add(NumberStore store) {
    std::lock_guard lk(addMu_);
    added_.push_back(std::move(store));
}

void NumberFinder::startOver() {
    std::lock_guard lk(mu_);
    hits_ = {};
    spots_.clear();
    few_.clear();
    searching_ = false;
}

NumberFinder::Found* NumberFinder::byId(int id) {
    const auto at = std::find_if(found_.begin(), found_.end(), [&](const Found& f) { return f.id == id; });
    return at == found_.end() ? nullptr : &*at;
}

// What most of its places say. Where they differ, the ones that moved since the last change are the ones that the game uses.
// One that never took the player's number has no say in what became of that.
double NumberFinder::valueOf(Ctx& x, const Found& f, bool& lost, bool toPutBack) const {
    std::map<double, size_t> votes, small;   // the small kinds are rarely what the player looks for, as in room()
    lost = true;
    for (const Place& at : f.places) {
        if ((f.id && !at.isChanged) || (toPutBack && at.isSettled) || !isThere(x, at)) continue;
        if (isLocked(at)) { lost = false; continue; }
        const auto v = read(x, at, f.scale);
        if (!v || std::isnan(*v)) continue;
        ++(at.kind == kInt16 || at.kind == kInt8 ? small : votes)[*v];
        lost = false;
    }
    if (votes.empty()) votes = std::move(small);
    if (votes.empty()) return f.value;
    if (votes.size() > 1 && f.id) votes.erase(f.value);
    return std::max_element(votes.begin(), votes.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
}

NumberFinder::Spots NumberFinder::spots(int id) {
    Ctx x{p_, p_.currentThread().cpu, p_.mem()};
    std::lock_guard lk(mu_);
    Spots all;
    const Found* f = id ? byId(id) : nullptr;
    if (id && !f) return all;
    for (const Place& at : f ? f->places : few_) {
        if (!isThere(x, at)) continue;
        if (at.kind == kObject || at.kind == kStore || at.kind == kHiddenInt || at.kind == kHiddenFloat) { ++all.others; continue; }
        all.at.push_back({at.addr, uint8_t(widthOf(at.kind)), at.kind == kFloat || at.kind == kDouble, f ? f->scale : scale_});
    }
    return all;
}
void NumberFinder::settleNone(Found& f) {
    f.back = 0;
    for (Place& at : f.places) at.isSettled = false;
}
NumberFinder::Result NumberFinder::put(Ctx& x, Found& f, double to, Put how) {
    bool lost = false;
    const double now = valueOf(x, f, lost, how == Put::Back);
    if (lost && !f.back) return {Answer::None, 0, 0, f.id};
    const auto [smallest, largest] = room(f.places, f.scale);
    if (how != Put::Back && (!std::isfinite(to) || to > largest || to < smallest)) return {Answer::TooBig, f.places.size(), to < 0 ? smallest : largest, f.id};
    size_t written = 0, refused = 0;
    std::string where;
    for (Place& at : f.places) {
        if ((how == Put::Back && (!at.isChanged || at.isSettled)) || !isThere(x, at)) continue;
        if (isLocked(at)) { ++refused; continue; }
        const auto v = read(x, at, f.scale);
        // One that went its own way is something else by now. One that didn't move is a copy that the game may still use.
        const bool isOther = !v || (how != Put::First && *v != (at.isChanged ? f.value : at.before) && std::abs(*v - now) > std::max(1.0, std::abs(now) * 0.02));
        if (isOther) { at.isSettled = at.isSettled || how == Put::Back; continue; }
        const double value = how == Put::Back ? at.before : to;
        if (!write(x, at, f.scale, value, how == Put::Back)) { ++refused; continue; }
        at.minus = value < 0;
        at.isChanged = true;
        at.isSettled = how == Put::Back;
        ++written;
        if (where.size() < 200) where += (where.empty() ? "" : ", ") + (at.kind == kStore ? stores_[at.store].name : std::string(kindName(at.kind)));
    }
    // The next try does only what is left: what is back is the game's again.
    if (how == Put::Back) f.back = written += f.back;
    if (how == Put::Back && refused) return {Answer::Partly, written, largest, f.id};
    if (!written) return {Answer::None, 0, largest, f.id};
    settleNone(f);
    f.value = how == Put::Back ? f.before : to;
    used_ = true;
    // What the player typed goes into the log and a recording. What the game had belongs to the game: just that it was put back.
    p_.logf(LogLevel::Info, "Numbers: the player %s in %zu place%s (%s)", how == Put::Back ? "put one back" : ("changed one to " + NumberStore::text(to, false)).c_str(),
            written, written == 1 ? "" : "s", where.c_str());
    p_.noteInput(SessionEvent::input(SessionEvent::Kind::Number, how == Put::Back, 0, how == Put::Back ? 0 : float(f.value)));
    return {Answer::Done, written, largest, f.id};
}

NumberFinder::Result NumberFinder::change(double to) {
    return paused([&](Ctx& x) -> Result {
        Found f;
        f.scale = scale_;
        if (searching_) {
            if (few_.empty()) return {Answer::Everywhere, count()};
            for (const Place& at : few_) if (isThere(x, at)) f.places.push_back(at);   // the game may have gone on since
        }
        for (Place& at : f.places) at.before = read(x, at, f.scale).value_or(seen_);
        if (f.places.empty()) return {Answer::None};
        bool lost = false;
        f.value = f.before = valueOf(x, f, lost);
        Result result = put(x, f, to, Put::First);
        if (result.answer != Answer::Done) return result;
        result.id = f.id = ++lastId_;
        found_.push_back(std::move(f));
        return result;
    });
}

std::vector<NumberFinder::Number> NumberFinder::list() {
    std::vector<Number> all;
    paused([&](Ctx& x) -> Result {
        for (const Found& f : found_) {
            Number n{f.id, f.value, f.before, f.held, false, f.places.size()};
            n.value = valueOf(x, f, n.lost);
            all.push_back(n);
        }
        return {Answer::Done};
    });
    return all;
}

NumberFinder::Result NumberFinder::set(int id, double to) {
    return paused([&](Ctx& x) -> Result {
        Found* f = byId(id);
        return f ? put(x, *f, to, Put::Again) : Result{Answer::None};
    });
}
NumberFinder::Result NumberFinder::putBack(int id) {
    return paused([&](Ctx& x) -> Result {
        Found* f = byId(id);
        if (!f) return {Answer::None};
        const Result result = put(x, *f, f->before, Put::Back);
        f->held = false;   // also when it's only a part of them so far: keep() would undo that
        countHeld();
        return result;
    });
}
NumberFinder::Result NumberFinder::hold(int id, bool on) {
    return paused([&](Ctx& x) -> Result {
        Found* f = byId(id);
        if (!f) return {Answer::None};
        bool lost = false;
        if (on) f->value = valueOf(x, *f, lost);   // what it is now
        if (lost) return {Answer::None, 0, 0, id};
        f->held = on;
        if (on) settleNone(*f);
        countHeld();
        p_.logf(LogLevel::Info, "Numbers: one %s", on ? "stays what it is" : "goes its own way again");
        return {Answer::Done, f->places.size(), 0, id};
    });
}
void NumberFinder::forget(int id) {
    std::lock_guard lk(mu_);
    std::erase_if(found_, [&](const Found& f) { return f.id == id; });
    countHeld();
}

void NumberFinder::countHeld() {
    p_.numbersHeld = std::any_of(found_.begin(), found_.end(), [](const Found& f) { return f.held; });
}
void NumberFinder::keep() {
    std::unique_lock lk(mu_, std::try_to_lock);
    if (!lk) return;   // another of the game's threads shows a picture at the same time
    Ctx x{p_, p_.currentThread().cpu, p_.mem()};
    // The game's lists and number objects have no lock: another thread may be changing one right now. So the others stop for
    // that. Ten times a second is often enough, and when one of them doesn't come to rest at once, the next time will do.
    const auto isTheirs = [](const Place& at) { return at.kind == kStore || at.kind == kObject; };
    const bool wants = std::any_of(found_.begin(), found_.end(), [&](const Found& f) { return f.held && std::any_of(f.places.begin(), f.places.end(), isTheirs); });
    std::optional<Process::OtherThreadsPaused> others;
    bool alone = false;
    if (const auto now = std::chrono::steady_clock::now(); wants && now - looked_ >= std::chrono::milliseconds(100)) {
        looked_ = now;
        others.emplace(p_);
        alone = others->atRest(0.004);
        if (!alone) others.reset();
    }
    for (Found& f : found_) {
        if (!f.held) continue;
        size_t alive = 0;
        for (Place& at : f.places) {
            const auto look = [&] {
                if (isLocked(at)) { ++alive; return; }
                const auto v = read(x, at, f.scale);
                if (!v) return;
                ++alive;
                // A game adds to a number, or takes something off. What is a hundred times as much is no longer that number.
                // And a place may keep fewer digits than the player typed.
                const double off = std::abs(*v - f.value);
                const bool same = off < 0.5 && off <= 1e-7 * std::max(1.0, std::abs(f.value));
                if (!same && std::abs(*v) <= std::abs(f.value) * 100 + 1000 && write(x, at, f.scale, f.value, false)) at.isChanged = true;
            };
            if (isTheirs(at)) {
                if (!alone) ++alive;
                else if (isThere(x, at)) look();
                continue;
            }
            // The others go on: one of them could give the memory back between the look and the change.
            const auto lookThere = [&] { p_.mem().whileTracked(at.addr, widthOf(at.kind), at.since, look); };
            if (!p_.heap().owns(at.addr)) lookThere();
            else p_.heap().whileTracked(at.block, at.number, [&] { if (headOf(at.block, at.addr).value_or(0) == at.head || isLocked(at)) lookThere(); });
        }
        if (alive) continue;
        f.held = false;
        p_.logf(LogLevel::Info, "Numbers: one that was held is gone from the game");
    }
    countHeld();
}

} // namespace Hydrogen::Runtime
