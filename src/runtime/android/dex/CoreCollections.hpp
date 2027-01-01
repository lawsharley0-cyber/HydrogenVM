// Core Java collections backed by DEX heap identities.
#pragma once
#include "runtime/android/dex/Heap.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace Hydrogen::Runtime::Android::Dex {

class CoreLang;

// What is in a HashMap or HashSet, in the order it came in, with a table beside it that finds a key by its hash. The table
// grows by itself when something is looked up; whatever changes the order or several keys at once makes it start anew.
template <class T> class Hashed : public std::vector<T> {
    using List = std::vector<T>;
public:
    using List::List;
    Hashed() = default;
    Hashed(List list) : List(std::move(list)) {}
    Hashed& operator=(List list) { List::operator=(std::move(list)); forget(); return *this; }
    void clear() { List::clear(); forget(); }
    auto insert(typename List::const_iterator at, T item) {
        if (size_t(at - List::cbegin()) < hashes_.size()) forget();
        return List::insert(at, std::move(item));
    }
    auto erase(typename List::const_iterator from, typename List::const_iterator to) { forget(); return List::erase(from, to); }
    auto erase(typename List::const_iterator it) {
        if (const auto at = int32_t(it - List::cbegin()); size_t(at) < hashes_.size()) {
            hashes_.erase(hashes_.begin() + at);
            for (int32_t& place : table_) place = place == at ? kGone : place - int32_t(place > at);
            if (++gone_ * 4 > table_.size()) table_.clear();
        }
        return List::erase(it);
    }
    // Where the first one is that has this hash and is the same. `hashOf` gives the hash of an element.
    template <class HashOf, class Same> std::optional<size_t> find(uint32_t hash, HashOf&& hashOf, Same&& same) const {
        while (hashes_.size() < List::size()) {
            const uint32_t h = hashOf((*this)[hashes_.size()]);
            hashes_.push_back(h);
            if (!table_.empty() && (hashes_.size() + gone_) * 2 <= table_.size()) put(int32_t(hashes_.size()) - 1);
            else table_.clear();
        }
        if (table_.empty()) {
            size_t n = 32;
            while (n < hashes_.size() * 4) n *= 2;
            table_.assign(n, kFree);
            gone_ = 0;
            for (size_t i = 0; i < hashes_.size(); ++i) put(int32_t(i));
        }
        std::vector<int32_t> candidates;   // `same` may run the game's code
        for (size_t at = spread(hash);; ++at) {
            const int32_t place = table_[at & (table_.size() - 1)];
            if (place == kFree) break;
            if (place >= 0 && hashes_[size_t(place)] == hash) candidates.push_back(place);
        }
        std::sort(candidates.begin(), candidates.end());
        for (const int32_t place : candidates)
            if (size_t(place) < List::size() && same((*this)[size_t(place)])) return size_t(place);
        return std::nullopt;
    }

private:
    static constexpr int32_t kFree = -1, kGone = -2;
    static size_t spread(uint32_t hash) { return size_t((hash * 0x9E3779B97F4A7C15ull) >> 32); }
    void forget() { hashes_.clear(); table_.clear(); gone_ = 0; }
    void put(int32_t place) const {
        size_t at = spread(hashes_[size_t(place)]);
        while (table_[at & (table_.size() - 1)] != kFree) ++at;
        table_[at & (table_.size() - 1)] = place;
    }
    mutable std::vector<uint32_t> hashes_;   // of the first ones in the list
    mutable std::vector<int32_t> table_;     // places in the list
    mutable size_t gone_ = 0;
};

class CoreCollections {
public:
    using CompareFn = std::function<int32_t(uint32_t cmp, uint32_t a, uint32_t b)>;
    using FunctionFn = std::function<uint32_t(uint32_t fn, uint32_t arg)>;
    using ClassTypeFn = std::function<std::optional<std::u16string>(uint32_t clsRef)>;
    using EqualsFn = std::function<bool(uint32_t lhs, uint32_t rhs)>;
    // Comparable.compareTo of two objects, a method of one of the game's own objects, and what is in a collection that is
    // one of the game's own classes (nothing if it isn't one).
    using CallFn = std::function<Value(uint32_t object, std::u16string_view name, std::u16string_view signature, std::vector<uint32_t> args)>;
    using ElementsFn = std::function<std::optional<std::vector<uint32_t>>(uint32_t collection)>;
    static bool hasClass(std::u16string_view type);
    void setLang(CoreLang* lang) { lang_ = lang; }
    void setComparator(CompareFn fn) { compare_ = std::move(fn); }
    void setFunctionApply(FunctionFn fn) { functionApply_ = std::move(fn); }
    void setClassType(ClassTypeFn fn) { classType_ = std::move(fn); }
    void setEquals(EqualsFn fn) { equals_ = std::move(fn); }
    // The hash of an object by its own hashCode(); nothing if it says what equals it but has no hash.
    using HashFn = std::function<std::optional<uint32_t>(uint32_t object)>;
    void setHash(HashFn fn) { hash_ = std::move(fn); }
    void setNatural(CompareFn fn) { natural_ = std::move(fn); }
    void setCall(CallFn fn) { call_ = std::move(fn); }
    void setElements(ElementsFn fn) { foreign_ = std::move(fn); }
    std::vector<uint32_t> copyElements(uint32_t id);
    std::vector<std::pair<uint32_t, uint32_t>> copyMapEntries(uint32_t id);
    uint32_t makeList(Heap& heap, std::vector<uint32_t> items);
    uint32_t makeSet(Heap& heap, std::vector<uint32_t> items, std::u16string_view type = u"Ljava/util/HashSet;");
    uint32_t makeMap(Heap& heap, std::vector<std::pair<uint32_t, uint32_t>> entries);
    std::optional<Value> invoke(Heap& heap, std::u16string_view type,
                                std::u16string_view name, std::u16string_view signature,
                                bool isStatic, std::span<const Value> args);

private:
    bool equal(Heap& heap, uint32_t lhs, uint32_t rhs) const;
    uint32_t hashOf(Heap& heap, uint32_t key) const;   // the same for all that are equal
    using Entries = Hashed<std::pair<uint32_t, uint32_t>>;
    struct IteratorState {
        std::vector<uint32_t> snapshot;
        size_t pos = 0;
        uint32_t ownerId = 0;
        enum class Kind { List, Set, MapKeys, MapValues, MapEntries } kind = Kind::List;
        bool canRemove = false;
    };
    struct EntryState {
        uint32_t mapId = 0;
        uint32_t key = 0;
        uint32_t value = 0;
    };

    std::vector<uint32_t> elementsOf(uint32_t id) const;
    // The order of a sorted collection or of a sort: the comparator's (0: the elements' own).
    int32_t order(uint32_t comparator, uint32_t a, uint32_t b) const;
    void sortItems(std::vector<uint32_t>& items, uint32_t comparator) const;
    // Where a key is, or where it belongs: at the end, or in its place if the collection is a sorted one.
    template <class List, class Key> std::pair<size_t, bool> place(Heap& heap, uint32_t id, const List& list, uint32_t key, Key&& keyOf) const;
    std::pair<size_t, bool> placeInSet(Heap& heap, uint32_t id, uint32_t key) const;
    std::pair<size_t, bool> placeInMap(Heap& heap, uint32_t id, uint32_t key) const;
    void noteSorted(Heap& heap, uint32_t id, uint32_t comparator);
    // What HashMap, ArrayList and the others have beyond their first methods (CoreCollectionsMore.cpp).
    std::optional<Value> moreMap(Heap& heap, std::u16string_view name, std::u16string_view signature, std::span<const Value> args);
    std::optional<Value> moreSet(Heap& heap, std::u16string_view name, std::u16string_view signature, std::span<const Value> args);
    std::optional<Value> moreList(Heap& heap, std::u16string_view name, std::u16string_view signature, std::span<const Value> args);
    std::optional<Value> moreArrays(Heap& heap, std::u16string_view name, std::u16string_view signature, std::span<const Value> args);
    std::optional<Value> moreAlgorithm(Heap& heap, std::u16string_view name, std::u16string_view signature, std::span<const Value> args);
    std::optional<std::u16string> text(Heap& heap, uint32_t id);   // toString(): [a, b], {k=v, k=v} or k=v
    uint32_t makeEntry(Heap& heap, uint32_t map, std::pair<uint32_t, uint32_t> entry);
    // keySet(), values() and entrySet() are the map itself seen another way: what is taken out of one is out of the map.
    void syncView(uint32_t id);
    uint32_t makeIterator(Heap& heap, std::vector<uint32_t> items, uint32_t ownerId, IteratorState::Kind kind);
    std::optional<Value> mapMethod(Heap& heap, std::u16string_view name,
                                   std::u16string_view signature, std::span<const Value> args);
    std::optional<Value> setMethod(Heap& heap, std::u16string_view name,
                                   std::u16string_view signature, std::span<const Value> args);
    std::optional<Value> listMethod(Heap& heap, std::u16string_view receiverType,
                                    std::u16string_view name, std::u16string_view signature,
                                    std::span<const Value> args);
    std::optional<Value> iteratorMethod(Heap& heap, std::u16string_view name,
                                        std::u16string_view signature, std::span<const Value> args);
    std::optional<Value> entryMethod(std::u16string_view name, std::u16string_view signature,
                                     std::span<const Value> args);
    std::optional<Value> listAlgorithm(Heap& heap, std::u16string_view name,
                                       std::u16string_view signature, std::span<const Value> args);
    std::optional<Value> arraysMethod(Heap& heap, std::u16string_view name,
                                      std::u16string_view signature, std::span<const Value> args);

    std::recursive_mutex mutex_;
    std::map<uint32_t, Entries> maps_;
    std::map<uint32_t, std::vector<uint32_t>> lists_;
    std::map<uint32_t, Hashed<uint32_t>> sets_;
    std::map<uint32_t, IteratorState> iterators_;
    std::map<uint32_t, EntryState> entries_;
    std::map<uint32_t, uint32_t> sorted_;        // a TreeMap, TreeSet or PriorityQueue -> its comparator, or 0
    std::map<uint32_t, uint32_t> reversed_;      // a comparator that turns another round -> that one (0: the natural order)
    enum class View { Keys, Values, Entries };
    struct ViewState { uint32_t map; View kind; std::vector<uint32_t> was; };   // was: its elements when it was last the map's
    std::map<uint32_t, ViewState> views_;
    CompareFn natural_;
    CallFn call_;
    ElementsFn foreign_;
    CoreLang* lang_ = nullptr;
    CompareFn compare_;
    FunctionFn functionApply_;
    ClassTypeFn classType_;
    EqualsFn equals_;
    HashFn hash_;
};

} // namespace Hydrogen::Runtime::Android::Dex
