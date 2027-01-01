// The rest of java.util's collections: sorted ones, views of a map, and what games use beyond add, get and remove.
#include "runtime/android/dex/CoreCollections.hpp"
#include "runtime/android/dex/CoreLang.hpp"
#include "runtime/android/dex/DexFile.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace Hydrogen::Runtime::Android::Dex {
namespace {

Value word(uint32_t n) { return {ValueKind::Word, n}; }
Value ref(uint32_t id) { return {ValueKind::Reference, id}; }
Value nothing() { return {ValueKind::Void}; }
uint32_t reference(Value value) {
    if (value.kind != ValueKind::Reference) throw FormatError("collection argument is not a reference");
    return uint32_t(value.bits);
}
int32_t integer(Value value) { return std::bit_cast<int32_t>(uint32_t(value.bits)); }
[[noreturn]] void raise(const char16_t* type) { throw JavaException{type}; }

// How two elements of a primitive array compare: as Float.compare and Double.compare do, NaN last and -0 before 0.
template <class T> int compareReal(T a, T b) {
    if (std::isnan(a) || std::isnan(b)) return int(std::isnan(a)) - int(std::isnan(b));
    if (a != b) return a < b ? -1 : 1;
    return int(std::signbit(b)) - int(std::signbit(a));
}
int compareNumbers(char16_t type, uint64_t a, uint64_t b) {
    switch (type) {
        case u'F': return compareReal(std::bit_cast<float>(uint32_t(a)), std::bit_cast<float>(uint32_t(b)));
        case u'D': return compareReal(std::bit_cast<double>(a), std::bit_cast<double>(b));
        case u'J': return int64_t(a) < int64_t(b) ? -1 : int64_t(a) > int64_t(b);
        case u'C': return int(uint16_t(a)) - int(uint16_t(b));
        default: return int32_t(uint32_t(a)) < int32_t(uint32_t(b)) ? -1 : int32_t(uint32_t(a)) > int32_t(uint32_t(b));
    }
}

} // namespace

int32_t CoreCollections::order(uint32_t comparator, uint32_t a, uint32_t b) const {
    int sign = 1;
    for (auto it = reversed_.find(comparator); comparator && it != reversed_.end(); it = reversed_.find(comparator)) {
        sign = -sign;
        comparator = it->second;
    }
    const int32_t by = comparator ? (compare_ ? compare_(comparator, a, b) : 0) : (natural_ ? natural_(0, a, b) : 0);
    return by == 0 ? 0 : (by < 0) == (sign > 0) ? -1 : 1;
}

void CoreCollections::sortItems(std::vector<uint32_t>& items, uint32_t comparator) const {
    // Merging by hand: a game's comparator needn't be consistent, which std::stable_sort may not be given.
    std::vector<uint32_t> other(items.size());
    for (size_t width = 1; width < items.size(); width *= 2) {
        for (size_t left = 0; left < items.size(); left += 2 * width) {
            const size_t mid = std::min(left + width, items.size()), end = std::min(left + 2 * width, items.size());
            size_t a = left, b = mid, out = left;
            while (a < mid && b < end) other[out++] = order(comparator, items[b], items[a]) < 0 ? items[b++] : items[a++];
            while (a < mid) other[out++] = items[a++];
            while (b < end) other[out++] = items[b++];
        }
        items.swap(other);
    }
}

void CoreCollections::noteSorted(Heap& heap, uint32_t id, uint32_t comparator) {
    const auto type = heap.typeOf(id);
    for (const auto kind : {u"Ljava/util/TreeMap;", u"Ljava/util/TreeSet;", u"Ljava/util/PriorityQueue;", u"Ljava/util/EnumMap;",
                            u"Ljava/util/concurrent/ConcurrentSkipListMap;", u"Ljava/util/concurrent/ConcurrentSkipListSet;"})
        if (type == kind || heap.assignable(type, kind)) { sorted_[id] = comparator; return; }
}

uint32_t CoreCollections::hashOf(Heap& heap, uint32_t key) const {
    if (!key) return 0;
    if (heap.typeOf(key) == u"Ljava/lang/String;") {
        uint32_t hash = 0;
        for (const char16_t c : heap.string(key)) hash = hash * 31 + c;
        return hash;
    }
    if (const auto bits = lang_ ? lang_->boxedBits(key) : std::nullopt) return uint32_t(*bits ^ (*bits >> 32));
    return hash_ ? hash_(key).value_or(1) : key;
}

template <class List, class Key>
std::pair<size_t, bool> CoreCollections::place(Heap& heap, uint32_t id, const List& list, uint32_t key, Key&& keyOf) const {
    if (const auto s = sorted_.find(id); s != sorted_.end()) {
        size_t low = 0;
        for (size_t high = list.size(); low < high;) {
            const size_t mid = (low + high) / 2;
            const int32_t by = order(s->second, key, keyOf(list[mid]));
            if (by == 0) return {mid, true};
            if (by < 0) high = mid; else low = mid + 1;
        }
        return {low, false};
    }
    if (list.size() <= 8) {   // not worth a table
        for (size_t i = 0; i < list.size(); ++i) if (equal(heap, key, keyOf(list[i]))) return {i, true};
        return {list.size(), false};
    }
    const auto at = list.find(hashOf(heap, key), [&](const auto& e) { return hashOf(heap, keyOf(e)); },
                              [&](const auto& e) { return equal(heap, key, keyOf(e)); });
    return {at.value_or(list.size()), at.has_value()};
}
std::pair<size_t, bool> CoreCollections::placeInSet(Heap& heap, uint32_t id, uint32_t key) const {
    return place(heap, id, sets_.at(id), key, [](uint32_t e) { return e; });
}
std::pair<size_t, bool> CoreCollections::placeInMap(Heap& heap, uint32_t id, uint32_t key) const {
    return place(heap, id, maps_.at(id), key, [](const auto& e) { return e.first; });
}

uint32_t CoreCollections::makeEntry(Heap& heap, uint32_t map, std::pair<uint32_t, uint32_t> entry) {
    const uint32_t id = heap.object(u"Ljava/util/Map$Entry;");
    entries_.insert_or_assign(id, EntryState{map, entry.first, entry.second});
    return id;
}

void CoreCollections::syncView(uint32_t id) {
    const auto view = views_.find(id);
    if (view == views_.end()) return;
    auto& [mapId, kind, was] = view->second;
    const auto map = maps_.find(mapId);
    if (map == maps_.end()) return;
    std::vector<uint32_t> left;
    if (const auto it = sets_.find(id); it != sets_.end()) left = it->second;
    else if (const auto list = lists_.find(id); list != lists_.end()) left = list->second;
    // What is left is what there was without some of it, in the same order.
    size_t next = 0;
    for (const uint32_t e : was) {
        if (next < left.size() && left[next] == e) { ++next; continue; }
        const uint32_t gone = kind == View::Entries ? entries_[e].key : e;
        auto& entries = map->second;
        const auto it = std::find_if(entries.begin(), entries.end(), [&](const auto& entry) { return (kind == View::Values ? entry.second : entry.first) == gone; });
        if (it != entries.end()) entries.erase(it);
    }
    was = std::move(left);
}

std::optional<Value> CoreCollections::moreMap(Heap& heap, std::u16string_view name, std::u16string_view sig,
                                              std::span<const Value> args) {
    const auto id = reference(args.front());
    auto& entries = maps_[id];
    if (name == u"getOrDefault" && args.size() == 3) {
        const auto [at, there] = placeInMap(heap, id, reference(args[1]));
        return there ? ref(entries[at].second) : args[2];
    }
    if (name == u"contains" && args.size() == 2)
        return word(std::any_of(entries.begin(), entries.end(), [&](const auto& e) { return equal(heap, e.second, reference(args[1])); }));
    if (name == u"keys" || name == u"elements") {
        std::vector<uint32_t> items;
        for (const auto& e : entries) items.push_back(name == u"keys" ? e.first : e.second);
        const uint32_t it = heap.object(u"Ljava/util/Enumeration;");
        iterators_.insert_or_assign(it, IteratorState{std::move(items), 0, 0, IteratorState::Kind::List, false});
        return ref(it);
    }
    if (name == u"forEach" && args.size() == 2 && call_) {
        const Entries all = entries;
        for (const auto& [k, v] : all) call_(reference(args[1]), u"accept", u"(Ljava/lang/Object;Ljava/lang/Object;)V", {k, v});
        return nothing();
    }
    if (name == u"equals" && args.size() == 2) {
        const auto other = maps_.find(reference(args[1]));
        if (other == maps_.end() || other->second.size() != entries.size()) return word(0);
        for (const auto& [k, v] : entries) {
            const auto [at, there] = placeInMap(heap, other->first, k);
            if (!there || !equal(heap, other->second[at].second, v)) return word(0);
        }
        return word(1);
    }
    if (name == u"comparator" && args.size() == 1) {
        const auto s = sorted_.find(id);
        return ref(s == sorted_.end() ? 0 : s->second);
    }
    // Sorted maps. first/last raise when there is none, the entries answer null.
    const bool keyOnly = name.ends_with(u"Key");
    const auto answer = [&](size_t at) { return keyOnly ? ref(entries[at].first) : ref(makeEntry(heap, id, entries[at])); };
    if (args.size() == 1 && (name == u"firstKey" || name == u"lastKey" || name == u"firstEntry" || name == u"lastEntry" ||
                             name == u"pollFirstEntry" || name == u"pollLastEntry")) {
        if (entries.empty()) { if (keyOnly) raise(u"Ljava/util/NoSuchElementException;"); return ref(0); }
        const size_t at = name.starts_with(u"last") || name == u"pollLastEntry" ? entries.size() - 1 : 0;
        const auto value = answer(at);
        if (name.starts_with(u"poll")) entries.erase(entries.begin() + std::ptrdiff_t(at));
        return value;
    }
    if (args.size() == 2 && (name.starts_with(u"floor") || name.starts_with(u"lower") || name.starts_with(u"ceiling") || name.starts_with(u"higher"))) {
        auto [at, there] = placeInMap(heap, id, reference(args[1]));
        const bool down = name.starts_with(u"floor") || name.starts_with(u"lower");
        if (there && !name.starts_with(u"floor") && !name.starts_with(u"ceiling")) { if (!down) ++at; there = false; }
        if (down && !there) { if (at == 0) return ref(0); --at; }
        return at < entries.size() ? answer(at) : ref(0);
    }
    const bool head = name == u"headMap", tail = name == u"tailMap", sub = name == u"subMap", turned = name == u"descendingMap";
    if (head || tail || sub || turned) {
        size_t from = 0, to = entries.size();
        const bool flags = sig.find(u'Z') != sig.npos;
        const auto edge = [&](size_t arg, bool inclusive, bool end) {
            const auto [at, there] = placeInMap(heap, id, reference(args[arg]));
            return at + (there && inclusive == end ? 1 : 0);
        };
        if (tail) from = edge(1, flags ? args[2].bits & 1 : true, false);
        if (head) to = edge(1, flags ? args[2].bits & 1 : false, true);
        if (sub) { from = edge(1, flags ? args[2].bits & 1 : true, false); to = edge(flags ? 3 : 2, flags ? args[4].bits & 1 : false, true); }
        Entries part;
        if (from < to) part.assign(entries.begin() + std::ptrdiff_t(from), entries.begin() + std::ptrdiff_t(to));
        const uint32_t out = heap.object(u"Ljava/util/TreeMap;");
        uint32_t comparator = sorted_.contains(id) ? sorted_[id] : 0;
        if (turned) {
            std::reverse(part.begin(), part.end());
            const uint32_t turn = heap.object(u"Ljava/util/Collections$ReverseComparator;");
            reversed_[turn] = comparator;
            comparator = turn;
        }
        maps_[out] = std::move(part);
        sorted_[out] = comparator;
        return ref(out);
    }
    return {};
}

std::optional<Value> CoreCollections::moreSet(Heap& heap, std::u16string_view name, std::u16string_view sig,
                                              std::span<const Value> args) {
    const auto id = reference(args.front());
    auto& entries = sets_[id];
    if (args.size() == 2 && (name == u"containsAll" || name == u"retainAll" || name == u"equals")) {
        const auto other = elementsOf(reference(args[1]));
        if (name == u"containsAll") {
            for (const uint32_t e : other) if (!placeInSet(heap, id, e).second) return word(0);
            return word(1);
        }
        const auto kept = [&](uint32_t e) { return std::any_of(other.begin(), other.end(), [&](uint32_t o) { return equal(heap, e, o); }); };
        if (name == u"equals")
            return word(sets_.contains(reference(args[1])) && other.size() == entries.size() && std::all_of(entries.begin(), entries.end(), kept));
        const size_t before = entries.size();
        entries.erase(std::remove_if(entries.begin(), entries.end(), [&](uint32_t e) { return !kept(e); }), entries.end());
        return word(before != entries.size());
    }
    if (name == u"forEach" && args.size() == 2 && call_) {
        const auto all = entries;
        for (const uint32_t e : all) call_(reference(args[1]), u"accept", u"(Ljava/lang/Object;)V", {e});
        return nothing();
    }
    if (name == u"removeIf" && args.size() == 2 && call_) {
        const auto all = entries;
        std::vector<uint32_t> left;
        for (const uint32_t e : all) if (!(call_(reference(args[1]), u"test", u"(Ljava/lang/Object;)Z", {e}).bits & 1)) left.push_back(e);
        const bool changed = left.size() != all.size();
        sets_[id] = std::move(left);
        return word(changed);
    }
    if (args.size() == 1 && (name == u"first" || name == u"last" || name == u"pollFirst" || name == u"pollLast")) {
        const bool poll = name.starts_with(u"poll");
        if (entries.empty()) { if (!poll) raise(u"Ljava/util/NoSuchElementException;"); return ref(0); }
        const size_t at = name == u"last" || name == u"pollLast" ? entries.size() - 1 : 0;
        const uint32_t e = entries[at];
        if (poll) entries.erase(entries.begin() + std::ptrdiff_t(at));
        return ref(e);
    }
    if (args.size() == 2 && (name == u"floor" || name == u"lower" || name == u"ceiling" || name == u"higher")) {
        auto [at, there] = placeInSet(heap, id, reference(args[1]));
        const bool down = name == u"floor" || name == u"lower";
        if (there && (name == u"lower" || name == u"higher")) { if (!down) ++at; there = false; }
        if (down && !there) { if (at == 0) return ref(0); --at; }
        return ref(at < entries.size() ? entries[at] : 0);
    }
    if (name == u"descendingIterator" && args.size() == 1)
        return ref(makeIterator(heap, {entries.rbegin(), entries.rend()}, id, IteratorState::Kind::Set));
    if (name == u"headSet" || name == u"tailSet" || name == u"descendingSet") {
        std::vector<uint32_t> part;
        const uint32_t out = heap.object(u"Ljava/util/TreeSet;");
        sorted_[out] = sorted_.contains(id) ? sorted_[id] : 0;
        if (name == u"descendingSet") {
            part.assign(entries.rbegin(), entries.rend());
            const uint32_t turn = heap.object(u"Ljava/util/Collections$ReverseComparator;");
            reversed_[turn] = sorted_[out];
            sorted_[out] = turn;
        } else {
            const bool head = name == u"headSet", flagged = sig.find(u'Z') != sig.npos;
            const bool inclusive = flagged ? args[2].bits & 1 : !head;
            const auto [at, there] = placeInSet(heap, id, reference(args[1]));
            const auto cut = entries.begin() + std::ptrdiff_t(at + (there && inclusive == head ? 1 : 0));
            if (head) part.assign(entries.begin(), cut); else part.assign(cut, entries.end());
        }
        sets_[out] = std::move(part);
        return ref(out);
    }
    return {};
}

std::optional<Value> CoreCollections::moreList(Heap& heap, std::u16string_view name, std::u16string_view sig,
                                               std::span<const Value> args) {
    const auto id = reference(args.front());
    auto& contents = lists_[id];
    const auto at = [&](size_t arg, bool end = false) {
        const int32_t i = integer(args[arg]);
        if (i < 0 || size_t(i) > contents.size() || (!end && size_t(i) == contents.size())) raise(u"Ljava/lang/IndexOutOfBoundsException;");
        return contents.begin() + i;
    };
    if (args.size() == 2 && (name == u"containsAll" || name == u"retainAll")) {
        const auto other = elementsOf(reference(args[1]));
        const auto in = [&](const std::vector<uint32_t>& list, uint32_t e) { return std::any_of(list.begin(), list.end(), [&](uint32_t o) { return equal(heap, e, o); }); };
        if (name == u"containsAll") return word(std::all_of(other.begin(), other.end(), [&](uint32_t e) { return in(contents, e); }));
        const size_t before = contents.size();
        contents.erase(std::remove_if(contents.begin(), contents.end(), [&](uint32_t e) { return !in(other, e); }), contents.end());
        return word(before != contents.size());
    }
    if (name == u"equals" && args.size() == 2) {
        const auto other = lists_.find(reference(args[1]));
        if (other == lists_.end() || other->second.size() != contents.size()) return word(0);
        for (size_t i = 0; i < contents.size(); ++i) if (!equal(heap, contents[i], other->second[i])) return word(0);
        return word(1);
    }
    if (name == u"subList" && args.size() == 3) {
        // A copy: what the game writes into the part doesn't reach the list. Clearing the part to shorten the list does.
        const auto from = at(1, true), to = at(2, true);
        if (from > to) raise(u"Ljava/lang/IllegalArgumentException;");
        return ref(makeList(heap, {from, to}));
    }
    if (call_ && args.size() == 2 && (name == u"forEach" || name == u"removeIf" || name == u"replaceAll")) {
        const auto all = contents;
        const uint32_t fn = reference(args[1]);
        std::vector<uint32_t> left;
        for (const uint32_t e : all) {
            if (name == u"forEach") call_(fn, u"accept", u"(Ljava/lang/Object;)V", {e});
            else if (name == u"replaceAll") left.push_back(uint32_t(call_(fn, u"apply", u"(Ljava/lang/Object;)Ljava/lang/Object;", {e}).bits));
            else if (!(call_(fn, u"test", u"(Ljava/lang/Object;)Z", {e}).bits & 1)) left.push_back(e);
        }
        if (name == u"forEach") return nothing();
        const bool changed = left.size() != all.size();
        lists_[id] = std::move(left);
        return name == u"replaceAll" ? nothing() : word(changed);
    }
    if (args.size() == 1 && (name == u"remove" || name == u"element" || name == u"firstElement" || name == u"lastElement")) {
        if (contents.empty()) raise(u"Ljava/util/NoSuchElementException;");
        const uint32_t e = name == u"lastElement" ? contents.back() : contents.front();
        if (name == u"remove") contents.erase(contents.begin());
        return ref(e);
    }
    if (name == u"descendingIterator" && args.size() == 1)
        return ref(makeIterator(heap, {contents.rbegin(), contents.rend()}, id, IteratorState::Kind::List));
    if (args.size() == 2 && (name == u"removeFirstOccurrence" || name == u"removeLastOccurrence" || name == u"removeElement")) {
        const uint32_t e = reference(args[1]);
        for (size_t n = 0; n < contents.size(); ++n) {
            const size_t i = name == u"removeLastOccurrence" ? contents.size() - 1 - n : n;
            if (equal(heap, contents[i], e)) { contents.erase(contents.begin() + std::ptrdiff_t(i)); return word(1); }
        }
        return word(0);
    }
    // Vector's own names.
    if (name == u"addElement" && args.size() == 2) { contents.push_back(reference(args[1])); return nothing(); }
    if (name == u"elementAt" && args.size() == 2) return ref(*at(1));
    if (name == u"removeElementAt" && args.size() == 2) { contents.erase(at(1)); return nothing(); }
    if (name == u"removeAllElements") { contents.clear(); return nothing(); }
    if (name == u"insertElementAt" && args.size() == 3) { contents.insert(at(2, true), reference(args[1])); return nothing(); }
    if (name == u"setElementAt" && args.size() == 3) { *at(2) = reference(args[1]); return nothing(); }
    if (name == u"setSize" && args.size() == 2) { contents.resize(size_t(std::max(0, integer(args[1])))); return nothing(); }
    if (name == u"capacity") return word(uint32_t(contents.size()));
    if (name == u"elements" && args.size() == 1) {
        const uint32_t it = heap.object(u"Ljava/util/Enumeration;");
        iterators_.insert_or_assign(it, IteratorState{contents, 0, 0, IteratorState::Kind::List, false});
        return ref(it);
    }
    (void)sig;
    return {};
}

std::optional<std::u16string> CoreCollections::text(Heap& heap, uint32_t id) {
    if (!lang_) return {};
    std::vector<uint32_t> items;
    Entries pairs;
    bool map = false, entry = false;
    {
        std::lock_guard lock(mutex_);   // not while the elements are asked: their toString() may be the game's
        syncView(id);
        if (const auto e = entries_.find(id); e != entries_.end()) {
            entry = true;
            pairs.emplace_back(e->second.key, e->second.value);
        } else if (const auto m = maps_.find(id); m != maps_.end()) {
            map = true;
            pairs = m->second;
        } else if (lists_.contains(id) || sets_.contains(id)) {
            items = elementsOf(id);
        } else {
            return {};
        }
    }
    const auto one = [&](uint32_t object) { return object == id ? std::u16string(u"(this Collection)") : lang_->formatObject(heap, object); };
    std::u16string all;
    for (const auto& [key, value] : pairs) {
        if (!all.empty()) all += u", ";
        all += one(key) + u"=" + one(value);
    }
    if (entry) return all;
    if (map) return u"{" + all + u"}";
    for (size_t i = 0; i < items.size(); ++i) all += (i ? u", " : u"") + one(items[i]);
    return u"[" + all + u"]";
}

std::optional<Value> CoreCollections::moreArrays(Heap& heap, std::u16string_view name, std::u16string_view sig,
                                                 std::span<const Value> args) {
    if (args.empty() || sig.size() < 3 || sig[1] != u'[' || args[0].kind != ValueKind::Reference) return {};
    const char16_t type = sig[2];
    const uint32_t array = reference(args[0]);
    if (name == u"toString" && args.size() == 1) {
        if (!array) return ref(heap.newString(u"null"));
        std::u16string text = u"[";
        for (uint32_t i = 0; i < heap.length(array); ++i) {
            if (i) text += u", ";
            const Value v = heap.element(array, int32_t(i));
            if (type == u'L') { text += v.bits && lang_ ? lang_->formatObject(heap, uint32_t(v.bits)) : u"null"; continue; }
            if (type == u'C') { text += char16_t(v.bits); continue; }
            std::string number;
            if (type == u'Z') number = v.bits & 1 ? "true" : "false";
            else if (type == u'J') number = std::to_string(int64_t(v.bits));
            else if (type != u'F' && type != u'D') number = std::to_string(int32_t(uint32_t(v.bits)));
            else {
                // As Float.toString: the shortest digits that are this number again.
                char buf[40];
                for (int digits = 1; digits <= 17; ++digits) {
                    const double value = type == u'F' ? double(std::bit_cast<float>(uint32_t(v.bits))) : std::bit_cast<double>(v.bits);
                    std::snprintf(buf, sizeof buf, "%.*g", digits, value);
                    if (type == u'F' ? std::strtof(buf, nullptr) == float(value) : std::strtod(buf, nullptr) == value) break;
                }
                number = buf;
                if (number.find_first_of(".en") == number.npos) number += ".0";
            }
            text.append(number.begin(), number.end());
        }
        return ref(heap.newString(text + u"]"));
    }
    if (!array) raise(u"Ljava/lang/NullPointerException;");
    const int32_t length = int32_t(heap.length(array));
    // sort and binarySearch come for a whole array and for a part of it: (array, from, to, ...).
    const bool part = sig.size() > 5 && sig.substr(type == u'L' ? sig.find(u';') + 1 : 3).starts_with(u"II");
    const int32_t from = part ? integer(args[1]) : 0, to = part ? integer(args[2]) : length;
    if (name == u"sort" || name == u"binarySearch") {
        if (from > to) raise(u"Ljava/lang/IllegalArgumentException;");
        if (from < 0 || to > length) raise(u"Ljava/lang/ArrayIndexOutOfBoundsException;");
    }
    const uint32_t comparator = sig.find(u"Ljava/util/Comparator;") != sig.npos ? reference(args.back()) : 0;
    if (name == u"sort") {
        std::vector<Value> values;
        for (int32_t i = from; i < to; ++i) values.push_back(heap.element(array, i));
        if (type == u'L') {
            std::vector<uint32_t> items;
            for (const Value v : values) items.push_back(uint32_t(v.bits));
            sortItems(items, comparator);
            for (size_t i = 0; i < items.size(); ++i) values[i] = ref(items[i]);
        } else {
            std::sort(values.begin(), values.end(), [&](const Value& a, const Value& b) { return compareNumbers(type, a.bits, b.bits) < 0; });
        }
        for (size_t i = 0; i < values.size(); ++i) heap.setElement(array, from + int32_t(i), values[i]);
        return nothing();
    }
    if (name == u"binarySearch") {
        const Value key = args[part ? 3 : 1];
        int32_t low = from, high = to - 1;
        while (low <= high) {
            const int32_t mid = low + (high - low) / 2;
            const Value v = heap.element(array, mid);
            const int by = type == u'L' ? order(comparator, uint32_t(v.bits), uint32_t(key.bits)) : compareNumbers(type, v.bits, key.bits);
            if (by == 0) return word(uint32_t(mid));
            if (by < 0) low = mid + 1; else high = mid - 1;
        }
        return word(uint32_t(-(low + 1)));
    }
    if (name == u"equals" && args.size() == 2) {
        const uint32_t other = reference(args[1]);
        if (array == other) return word(1);
        if (!other || int32_t(heap.length(other)) != length) return word(0);
        for (int32_t i = 0; i < length; ++i)
            if (type == u'L' ? !equal(heap, uint32_t(heap.element(array, i).bits), uint32_t(heap.element(other, i).bits))
                             : heap.element(array, i).bits != heap.element(other, i).bits) return word(0);
        return word(1);
    }
    return {};
}

std::optional<Value> CoreCollections::moreAlgorithm(Heap& heap, std::u16string_view name, std::u16string_view sig,
                                                    std::span<const Value> args) {
    if (name == u"reverseOrder") {
        const uint32_t turn = heap.object(u"Ljava/util/Collections$ReverseComparator;");
        std::lock_guard lock(mutex_);
        reversed_[turn] = args.empty() ? 0 : reference(args[0]);
        return ref(turn);
    }
    if (name == u"nCopies" && args.size() == 2) return ref(makeList(heap, std::vector<uint32_t>(size_t(std::max(0, integer(args[0]))), reference(args[1]))));
    if (name == u"emptyEnumeration" || (args.size() == 1 && name == u"enumeration")) {
        std::lock_guard lock(mutex_);
        auto items = args.empty() ? std::vector<uint32_t>{} : elementsOf(reference(args[0]));
        const uint32_t it = heap.object(u"Ljava/util/Enumeration;");
        iterators_.insert_or_assign(it, IteratorState{std::move(items), 0, 0, IteratorState::Kind::List, false});
        return ref(it);
    }
    if (args.empty() || args[0].kind != ValueKind::Reference) return {};
    const uint32_t id = reference(args[0]);
    if (!id) return {};
    const uint32_t comparator = sig.find(u"Ljava/util/Comparator;") != sig.npos ? reference(args.back()) : 0;
    if (name == u"newSetFromMap") return ref(makeSet(heap, {}));
    if (name == u"unmodifiableSortedMap" || name == u"unmodifiableSortedSet" || name == u"synchronizedSortedMap" || name == u"checkedList") return args[0];
    if (name == u"sort" && args.size() == 1) {
        auto items = copyElements(id);
        sortItems(items, 0);
        std::lock_guard lock(mutex_);
        if (lists_.contains(id)) lists_[id] = std::move(items);
        return nothing();
    }
    if (name == u"max" || name == u"min") {
        const auto items = copyElements(id);
        if (items.empty()) raise(u"Ljava/util/NoSuchElementException;");
        uint32_t best = items[0];
        for (const uint32_t e : items) if (const int32_t by = order(comparator, e, best); name == u"max" ? by > 0 : by < 0) best = e;
        return ref(best);
    }
    if (name == u"frequency" && args.size() == 2) {
        const auto items = copyElements(id);
        return word(uint32_t(std::count_if(items.begin(), items.end(), [&](uint32_t e) { return equal(heap, e, reference(args[1])); })));
    }
    if (name == u"binarySearch" && args.size() >= 2) {
        const auto items = copyElements(id);
        int32_t low = 0, high = int32_t(items.size()) - 1;
        while (low <= high) {
            const int32_t mid = low + (high - low) / 2, by = order(comparator, items[size_t(mid)], reference(args[1]));
            if (by == 0) return word(uint32_t(mid));
            if (by < 0) low = mid + 1; else high = mid - 1;
        }
        return word(uint32_t(-(low + 1)));
    }
    if (name == u"rotate" && args.size() == 2) {
        std::lock_guard lock(mutex_);
        if (const auto it = lists_.find(id); it != lists_.end() && !it->second.empty()) {
            const int32_t n = int32_t(it->second.size()), by = ((integer(args[1]) % n) + n) % n;
            std::rotate(it->second.begin(), it->second.end() - by, it->second.end());
        }
        return nothing();
    }
    if (name == u"fill" && args.size() == 2) {
        std::lock_guard lock(mutex_);
        if (const auto it = lists_.find(id); it != lists_.end()) std::fill(it->second.begin(), it->second.end(), reference(args[1]));
        return nothing();
    }
    if (name == u"list" && args.size() == 1) {
        std::lock_guard lock(mutex_);
        const auto it = iterators_.find(id);
        if (it == iterators_.end()) return {};
        std::vector<uint32_t> items(it->second.snapshot.begin() + std::ptrdiff_t(it->second.pos), it->second.snapshot.end());
        it->second.pos = it->second.snapshot.size();
        return ref(makeList(heap, std::move(items)));
    }
    return {};
}

} // namespace Hydrogen::Runtime::Android::Dex
