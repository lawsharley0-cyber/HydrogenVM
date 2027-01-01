// Core Java collections backed by DEX heap identities.
#pragma once
#include "runtime/android/dex/Heap.hpp"

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace Hydrogen::Runtime::Android::Dex {

class CoreLang;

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
    using Entries = std::vector<std::pair<uint32_t, uint32_t>>;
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
    std::map<uint32_t, std::vector<uint32_t>> sets_;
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
};

} // namespace Hydrogen::Runtime::Android::Dex
