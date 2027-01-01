#include "runtime/android/dex/CoreCollections.hpp"
#include "runtime/android/dex/CoreLang.hpp"
#include "runtime/android/dex/DexFile.hpp"

#include <algorithm>
#include <bit>
#include <random>

namespace Hydrogen::Runtime::Android::Dex {
namespace {

int32_t integer(Value value) {
    if (value.kind != ValueKind::Word) throw FormatError("collection argument is not an int");
    return std::bit_cast<int32_t>(uint32_t(value.bits));
}
uint32_t reference(Value value) {
    if (value.kind != ValueKind::Reference) throw FormatError("collection argument is not a reference");
    return uint32_t(value.bits);
}
Value word(uint32_t n) { return {ValueKind::Word, n}; }
Value ref(uint32_t id) { return {ValueKind::Reference, id}; }

void checkIndex(int32_t i, size_t size, bool allowEnd) {
    if (i < 0 || size_t(i) > size || (!allowEnd && size_t(i) == size))
        throw JavaException{u"Ljava/lang/IndexOutOfBoundsException;"};
}

bool isMapType(std::u16string_view t) {
    return t == u"Ljava/util/HashMap;" || t == u"Ljava/util/LinkedHashMap;" ||
           t == u"Ljava/util/TreeMap;" || t == u"Ljava/util/WeakHashMap;" ||
           t == u"Ljava/util/IdentityHashMap;" || t == u"Ljava/util/EnumMap;" ||
           t == u"Ljava/util/concurrent/ConcurrentHashMap;" || t == u"Ljava/util/concurrent/ConcurrentMap;" ||
           t == u"Ljava/util/Hashtable;" || t == u"Ljava/util/SortedMap;" || t == u"Ljava/util/NavigableMap;" ||
           t == u"Ljava/util/concurrent/ConcurrentSkipListMap;" ||
           t == u"Ljava/util/AbstractMap;" || t == u"Ljava/util/Map;";
}

bool isSetType(std::u16string_view t) {
    return t == u"Ljava/util/HashSet;" || t == u"Ljava/util/LinkedHashSet;" ||
           t == u"Ljava/util/TreeSet;" || t == u"Ljava/util/EnumSet;" ||
           t == u"Ljava/util/concurrent/CopyOnWriteArraySet;" || t == u"Ljava/util/AbstractSet;" ||
           t == u"Ljava/util/SortedSet;" || t == u"Ljava/util/NavigableSet;" ||
           t == u"Ljava/util/concurrent/ConcurrentSkipListSet;" ||
           t == u"Ljava/util/Set;";
}

bool isListType(std::u16string_view t) {
    return t == u"Ljava/util/ArrayList;" || t == u"Ljava/util/LinkedList;" ||
           t == u"Ljava/util/Vector;" || t == u"Ljava/util/Stack;" ||
           t == u"Ljava/util/PriorityQueue;" || t == u"Ljava/util/AbstractQueue;" ||
           t == u"Ljava/util/concurrent/CopyOnWriteArrayList;" ||
           t == u"Ljava/util/ArrayDeque;" || t == u"Ljava/util/List;" ||
           t == u"Ljava/util/Collection;" || t == u"Ljava/util/Deque;" ||
           t == u"Ljava/util/Queue;" || t == u"Ljava/util/AbstractList;" ||
           t == u"Ljava/util/concurrent/ConcurrentLinkedQueue;" || t == u"Ljava/util/concurrent/ConcurrentLinkedDeque;" ||
           t == u"Ljava/util/AbstractSequentialList;" || t == u"Ljava/util/AbstractCollection;";
}

uint32_t copyToArray(Heap& heap, const std::vector<uint32_t>& items, uint32_t targetArr) {
    if (!targetArr) {
        const uint32_t out = heap.array(u"[Ljava/lang/Object;", int32_t(items.size()));
        for (size_t i = 0; i < items.size(); ++i) heap.setElement(out, int32_t(i), ref(items[i]));
        return out;
    }
    const auto arrType = heap.typeOf(targetArr);
    const uint32_t curLen = heap.length(targetArr);
    uint32_t out = targetArr;
    if (curLen < items.size()) out = heap.array(arrType, int32_t(items.size()));
    for (size_t i = 0; i < items.size(); ++i) heap.setElement(out, int32_t(i), ref(items[i]));
    if (curLen > items.size()) heap.setElement(out, int32_t(items.size()), ref(0));
    return out;
}

} // namespace

bool CoreCollections::equal(Heap& heap, uint32_t lhs, uint32_t rhs) const {
    if (lhs == rhs) return true;
    if (!lhs || !rhs) return false;
    if (heap.typeOf(lhs) == u"Ljava/lang/String;" && heap.typeOf(rhs) == u"Ljava/lang/String;")
        return heap.string(lhs) == heap.string(rhs);
    if (lang_ && lang_->sameBoxed(heap, lhs, rhs)) return true;
    if (equals_) return equals_(lhs, rhs);
    return false;
}

bool CoreCollections::hasClass(std::u16string_view type) {
    return type == u"Ljava/util/Arrays;" || type == u"Ljava/util/Collections;" ||
           type == u"Ljava/util/Iterator;" || type == u"Ljava/util/ListIterator;" ||
           type == u"Ljava/util/Map$Entry;" || type == u"Ljava/util/Collections$ReverseComparator;" ||
           type == u"Ljava/util/stream/Stream;" ||
           isMapType(type) || isSetType(type) || isListType(type);
}

std::vector<uint32_t> CoreCollections::elementsOf(uint32_t id) const {
    if (auto it = lists_.find(id); it != lists_.end()) return it->second;
    if (auto it = sets_.find(id); it != sets_.end()) return it->second;
    if (id && foreign_) if (auto items = foreign_(id)) return *std::move(items);
    return {};
}

std::vector<uint32_t> CoreCollections::copyElements(uint32_t id) {
    std::lock_guard lock(mutex_);
    return elementsOf(id);
}

std::vector<std::pair<uint32_t, uint32_t>> CoreCollections::copyMapEntries(uint32_t id) {
    std::lock_guard lock(mutex_);
    if (auto it = maps_.find(id); it != maps_.end()) return it->second;
    return {};
}

uint32_t CoreCollections::makeList(Heap& heap, std::vector<uint32_t> items) {
    const uint32_t id = heap.object(u"Ljava/util/ArrayList;");
    std::lock_guard lock(mutex_);
    lists_.insert_or_assign(id, std::move(items));
    return id;
}

uint32_t CoreCollections::makeSet(Heap& heap, std::vector<uint32_t> items, std::u16string_view type) {
    const uint32_t id = heap.object(std::u16string(type));
    std::lock_guard lock(mutex_);
    auto& dst = sets_[id];
    dst.clear();
    for (uint32_t el : items) {
        if (std::none_of(dst.begin(), dst.end(), [&](uint32_t e) { return equal(heap, e, el); })) dst.push_back(el);
    }
    return id;
}

uint32_t CoreCollections::makeMap(Heap& heap, std::vector<std::pair<uint32_t, uint32_t>> entries) {
    const uint32_t id = heap.object(u"Ljava/util/HashMap;");
    std::lock_guard lock(mutex_);
    maps_.insert_or_assign(id, std::move(entries));
    return id;
}

uint32_t CoreCollections::makeIterator(Heap& heap, std::vector<uint32_t> items,
                                       uint32_t ownerId, IteratorState::Kind kind) {
    const uint32_t iter = heap.object(u"Ljava/util/Iterator;");
    iterators_.insert_or_assign(iter, IteratorState{std::move(items), 0, ownerId, kind, false});
    return iter;
}

std::optional<Value> CoreCollections::arraysMethod(Heap& heap, std::u16string_view name,
                                                   std::u16string_view sig, std::span<const Value> args) {
    if (name == u"asList" && sig == u"([Ljava/lang/Object;)Ljava/util/List;" && args.size() == 1) {
        const uint32_t arr = reference(args[0]);
        if (!arr) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const uint32_t len = heap.length(arr);
        std::vector<uint32_t> items;
        items.reserve(len);
        for (uint32_t i = 0; i < len; ++i) items.push_back(uint32_t(heap.element(arr, int32_t(i)).bits));
        const uint32_t listId = heap.object(u"Ljava/util/ArrayList;");
        std::lock_guard lock(mutex_);
        lists_.insert_or_assign(listId, std::move(items));
        return ref(listId);
    }
    if (name == u"equals" && (sig == u"([I[I)Z" || sig == u"([B[B)Z") && args.size() == 2) {
        const auto a = reference(args[0]), b = reference(args[1]);
        if (a == b) return word(1);
        if (!a || !b) return word(0);
        const auto size = heap.length(a);
        if (size != heap.length(b)) return word(0);
        for (uint32_t i = 0; i < size; ++i)
            if (heap.element(a, int32_t(i)).bits != heap.element(b, int32_t(i)).bits) return word(0);
        return word(1);
    }
    if (name == u"equals" && sig == u"([Ljava/lang/Object;[Ljava/lang/Object;)Z" && args.size() == 2) {
        const auto a = reference(args[0]), b = reference(args[1]);
        if (a == b) return word(1);
        if (!a || !b) return word(0);
        const auto size = heap.length(a);
        if (size != heap.length(b)) return word(0);
        for (uint32_t i = 0; i < size; ++i)
            if (!equal(heap, reference(heap.element(a, int32_t(i))), reference(heap.element(b, int32_t(i)))))
                return word(0);
        return word(1);
    }
    if (name == u"copyOf" &&
        ((args.size() == 2 && (sig == u"([II)[I" || sig == u"([ZI)[Z" || sig == u"([Ljava/lang/Object;I)[Ljava/lang/Object;")) ||
         (args.size() == 3 && sig == u"([Ljava/lang/Object;ILjava/lang/Class;)[Ljava/lang/Object;"))) {
        const auto a = reference(args[0]);
        const auto newLength = integer(args[1]);
        const auto length = heap.length(a);
        std::u16string arrType(heap.typeOf(a));
        if (args.size() == 3 && classType_) {
            if (auto t = classType_(reference(args[2])); t && !t->empty()) arrType = *t;
        }
        const auto b = heap.array(arrType, newLength);
        for (uint32_t i = 0; i < std::min(length, uint32_t(newLength)); ++i)
            heap.setElement(b, int32_t(i), heap.element(a, int32_t(i)));
        return ref(b);
    }
    if (name == u"copyOfRange" &&
        ((sig == u"([Ljava/lang/Object;II)[Ljava/lang/Object;" && args.size() == 3) ||
         (sig == u"([Ljava/lang/Object;IILjava/lang/Class;)[Ljava/lang/Object;" && args.size() == 4))) {
        const auto a = reference(args[0]);
        const int32_t from = integer(args[1]), to = integer(args[2]);
        if (from > to) throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
        const uint32_t length = heap.length(a);
        const int32_t newLength = to - from;
        std::u16string arrType(heap.typeOf(a));
        if (args.size() == 4 && classType_) {
            if (auto t = classType_(reference(args[3])); t && !t->empty()) arrType = *t;
        }
        const auto b = heap.array(arrType, newLength);
        for (int32_t i = 0; i < newLength && uint32_t(from + i) < length; ++i)
            heap.setElement(b, i, heap.element(a, from + i));
        return ref(b);
    }
    if (name == u"fill") {
        if ((sig == u"([II)V" || sig == u"([BB)V" || sig == u"([FF)V" || sig == u"([ZZ)V" ||
             sig == u"([Ljava/lang/Object;Ljava/lang/Object;)V") && args.size() == 2) {
            const auto a = reference(args[0]);
            const auto length = heap.length(a);
            for (uint32_t i = 0; i < length; ++i) heap.setElement(a, int32_t(i), args[1]);
            return Value{ValueKind::Void};
        }
        if ((sig == u"([IIII)V" || sig == u"([Ljava/lang/Object;IILjava/lang/Object;)V") && args.size() == 4) {
            const auto a = reference(args[0]);
            const int32_t from = integer(args[1]), to = integer(args[2]);
            const uint32_t length = heap.length(a);
            if (from < 0 || from > to || uint32_t(to) > length)
                throw JavaException{u"Ljava/lang/ArrayIndexOutOfBoundsException;"};
            for (int32_t i = from; i < to; ++i) heap.setElement(a, i, args[3]);
            return Value{ValueKind::Void};
        }
    }
    if (name == u"sort" && sig == u"([I)V" && args.size() == 1) {
        const auto a = reference(args[0]);
        const auto length = heap.length(a);
        std::vector<int32_t> items;
        items.reserve(length);
        for (uint32_t i = 0; i < length; ++i) items.push_back(integer(heap.element(a, int32_t(i))));
        std::sort(items.begin(), items.end());
        for (uint32_t i = 0; i < length; ++i) heap.setElement(a, int32_t(i), word(uint32_t(items[i])));
        return Value{ValueKind::Void};
    }
    if (name == u"sort" && (sig == u"([Ljava/lang/Object;Ljava/util/Comparator;)V" ||
                            sig == u"([Ljava/lang/Object;IILjava/util/Comparator;)V")) {
        const auto a = reference(args[0]);
        const uint32_t length = heap.length(a);
        const uint32_t from = (args.size() == 4) ? uint32_t(std::max<int32_t>(0, integer(args[1]))) : 0u;
        const uint32_t to = (args.size() == 4) ? std::min<uint32_t>(length, uint32_t(std::max<int32_t>(0, integer(args[2])))) : length;
        const uint32_t cmpId = reference(args.back());
        if (to > from + 1) {
            std::vector<uint32_t> items;
            items.reserve(to - from);
            for (uint32_t i = from; i < to; ++i) items.push_back(reference(heap.element(a, int32_t(i))));
            sortItems(items, cmpId);
            for (uint32_t i = 0; i < items.size(); ++i) heap.setElement(a, int32_t(from + i), ref(items[i]));
        }
        return Value{ValueKind::Void};
    }
    if (name == u"stream" && sig == u"([Ljava/lang/Object;)Ljava/util/stream/Stream;" && args.size() == 1) {
        const auto a = reference(args[0]);
        const uint32_t length = heap.length(a);
        std::vector<uint32_t> items;
        items.reserve(length);
        for (uint32_t i = 0; i < length; ++i) items.push_back(reference(heap.element(a, int32_t(i))));
        const uint32_t sid = heap.object(u"Ljava/util/stream/Stream;");
        std::lock_guard lock(mutex_);
        lists_.insert_or_assign(sid, std::move(items));
        return ref(sid);
    }
    if (name == u"hashCode" && args.size() == 1 &&
        (sig == u"([Ljava/lang/Object;)I" || sig == u"([I)I" || sig == u"([B)I" ||
         sig == u"([C)I" || sig == u"([S)I" || sig == u"([F)I" || sig == u"([Z)I")) {
        const auto a = reference(args[0]);
        if (!a) return word(0);
        const uint32_t len = heap.length(a);
        uint32_t h = 1;
        for (uint32_t i = 0; i < len; ++i) {
            const auto el = heap.element(a, int32_t(i));
            h = h * 31u + uint32_t(el.bits);
        }
        return word(h);
    }
    return moreArrays(heap, name, sig, args);
}

std::optional<Value> CoreCollections::mapMethod(Heap& heap, std::u16string_view name,
                                                std::u16string_view sig, std::span<const Value> args) {
    const auto id = reference(args.front());
    std::lock_guard lock(mutex_);
    if (name == u"<init>") {
        if (sig == u"()V" || sig == u"(I)V" || sig == u"(IF)V" || sig == u"(IFZ)V") {
            if (sig != u"()V" && integer(args[1]) < 0)
                throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
            maps_.try_emplace(id);
            noteSorted(heap, id, 0);
            return Value{ValueKind::Void};
        }
        if (sig == u"(Ljava/util/Comparator;)V") {
            maps_.try_emplace(id);
            noteSorted(heap, id, reference(args[1]));
            return Value{ValueKind::Void};
        }
        if (sig == u"(Ljava/lang/Class;)V") {
            maps_.try_emplace(id);
            noteSorted(heap, id, 0);   // an EnumMap: in the order the constants are declared
            return Value{ValueKind::Void};
        }
        if (sig == u"(Ljava/util/Map;)V" || sig == u"(Ljava/util/SortedMap;)V") {
            const uint32_t srcId = reference(args[1]);
            const auto from = maps_.find(srcId);
            const Entries copy = from == maps_.end() ? Entries{} : from->second;
            maps_[id].clear();
            const auto was = sorted_.find(srcId);
            noteSorted(heap, id, sig == u"(Ljava/util/SortedMap;)V" && was != sorted_.end() ? was->second : 0);
            if (!sorted_.contains(id)) maps_[id] = copy;
            else for (const auto& entry : copy)
                if (const auto [at, there] = placeInMap(heap, id, entry.first); !there) maps_[id].insert(maps_[id].begin() + std::ptrdiff_t(at), entry);
            return Value{ValueKind::Void};
        }
        return {};
    }
    const auto table = maps_.find(id);
    if (table == maps_.end()) {
        // Subclasses or uninitialized map references: lazily initialize if empty.
        maps_.try_emplace(id);
    }
    auto& entries = maps_[id];
    if (name == u"size" && sig == u"()I") return word(uint32_t(entries.size()));
    if (name == u"putIfAbsent" && sig == u"(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;" && args.size() == 3) {
        const uint32_t key = reference(args[1]), val = reference(args[2]);
        const auto [at, there] = placeInMap(heap, id, key);
        if (there) return ref(entries[at].second);
        entries.insert(entries.begin() + std::ptrdiff_t(at), {key, val});
        return ref(0);
    }
    if (name == u"computeIfAbsent" &&
        sig == u"(Ljava/lang/Object;Ljava/util/function/Function;)Ljava/lang/Object;" && args.size() == 3) {
        const uint32_t key = reference(args[1]), fn = reference(args[2]);
        if (!fn) throw JavaException{u"Ljava/lang/NullPointerException;"};
        if (const auto [at, there] = placeInMap(heap, id, key); there && entries[at].second) return ref(entries[at].second);
        if (!functionApply_) return ref(0);
        mutex_.unlock();
        uint32_t computed = 0;
        try {
            computed = functionApply_(fn, key);
        } catch (...) {
            mutex_.lock();
            throw;
        }
        mutex_.lock();
        if (computed != 0) {
            auto& cur = maps_[id];
            if (const auto [at, there] = placeInMap(heap, id, key); there) cur[at].second = computed;
            else cur.insert(cur.begin() + std::ptrdiff_t(at), {key, computed});
        }
        return ref(computed);
    }
    if (name == u"isEmpty" && sig == u"()Z") return word(entries.empty());
    if (name == u"clear" && sig == u"()V") {
        entries.clear();
        return Value{ValueKind::Void};
    }
    if (name == u"clone" && sig == u"()Ljava/lang/Object;") {
        const uint32_t copy = heap.object(heap.typeOf(id));
        const Entries dup = entries;
        maps_[copy] = dup;
        if (const auto s = sorted_.find(id); s != sorted_.end()) sorted_[copy] = s->second;
        return ref(copy);
    }
    if (name == u"putAll" && sig == u"(Ljava/util/Map;)V" && args.size() == 2) {
        const uint32_t srcId = reference(args[1]);
        if (auto sit = maps_.find(srcId); sit != maps_.end()) {
            const auto copy = sit->second;
            for (const auto& kv : copy) {
                if (const auto [at, there] = placeInMap(heap, id, kv.first); there) entries[at].second = kv.second;
                else entries.insert(entries.begin() + std::ptrdiff_t(at), kv);
            }
        }
        return Value{ValueKind::Void};
    }
    if (name == u"keySet" && sig == u"()Ljava/util/Set;") {
        const uint32_t setId = heap.object(u"Ljava/util/HashSet;");
        std::vector<uint32_t> keys;
        keys.reserve(entries.size());
        for (const auto& [k, _] : entries) keys.push_back(k);
        views_[setId] = {id, View::Keys, keys};
        sets_.insert_or_assign(setId, std::move(keys));
        return ref(setId);
    }
    if (name == u"values" && sig == u"()Ljava/util/Collection;") {
        const uint32_t listId = heap.object(u"Ljava/util/ArrayList;");
        std::vector<uint32_t> vals;
        vals.reserve(entries.size());
        for (const auto& [_, v] : entries) vals.push_back(v);
        views_[listId] = {id, View::Values, vals};
        lists_.insert_or_assign(listId, std::move(vals));
        return ref(listId);
    }
    if (name == u"entrySet" && sig == u"()Ljava/util/Set;") {
        const uint32_t setId = heap.object(u"Ljava/util/HashSet;");
        std::vector<uint32_t> es;
        es.reserve(entries.size());
        for (const auto& [k, v] : entries) {
            const uint32_t eid = heap.object(u"Ljava/util/Map$Entry;");
            entries_.insert_or_assign(eid, EntryState{id, k, v});
            es.push_back(eid);
        }
        views_[setId] = {id, View::Entries, es};
        sets_.insert_or_assign(setId, std::move(es));
        return ref(setId);
    }
    const bool put = name == u"put" && sig == u"(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;";
    const bool get = name == u"get" && sig == u"(Ljava/lang/Object;)Ljava/lang/Object;";
    const bool remove = name == u"remove" && sig == u"(Ljava/lang/Object;)Ljava/lang/Object;";
    const bool containsKey = name == u"containsKey" && sig == u"(Ljava/lang/Object;)Z";
    const bool containsValue = name == u"containsValue" && sig == u"(Ljava/lang/Object;)Z";
    if (!put && !get && !remove && !containsKey && !containsValue) return moreMap(heap, name, sig, args);
    const auto key = reference(args[1]);
    auto it = entries.end();
    size_t at = entries.size();
    if (containsValue) it = std::find_if(entries.begin(), entries.end(), [&](const auto& entry) { return equal(heap, key, entry.second); });
    else if (const auto found = placeInMap(heap, id, key); at = found.first, found.second) it = entries.begin() + std::ptrdiff_t(at);
    if (containsKey || containsValue) return word(it != entries.end());
    const uint32_t previous = it == entries.end() ? 0 : it->second;
    if (put) {
        const uint32_t value = reference(args[2]);
        if (it == entries.end()) entries.insert(entries.begin() + std::ptrdiff_t(at), {key, value});
        else it->second = value;
    } else if (remove && it != entries.end()) {
        entries.erase(it);
    }
    return ref(previous);
}

std::optional<Value> CoreCollections::setMethod(Heap& heap, std::u16string_view name,
                                                std::u16string_view sig, std::span<const Value> args) {
    const auto id = reference(args.front());
    std::lock_guard lock(mutex_);
    if (name == u"<init>") {
        if (sig == u"()V" || sig == u"(I)V" || sig == u"(IF)V") {
            if (sig != u"()V" && integer(args[1]) < 0)
                throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
            sets_.try_emplace(id);
            noteSorted(heap, id, 0);
            return Value{ValueKind::Void};
        }
        if (sig == u"(Ljava/util/Comparator;)V") {
            sets_.try_emplace(id);
            noteSorted(heap, id, reference(args[1]));
            return Value{ValueKind::Void};
        }
        if (sig == u"(Ljava/util/Collection;)V" || sig == u"(Ljava/util/SortedSet;)V") {
            const auto items = elementsOf(reference(args[1]));
            sets_[id].clear();
            const auto was = sorted_.find(reference(args[1]));
            noteSorted(heap, id, sig == u"(Ljava/util/SortedSet;)V" && was != sorted_.end() ? was->second : 0);
            for (uint32_t el : items)
                if (const auto [at, there] = placeInSet(heap, id, el); !there) sets_[id].insert(sets_[id].begin() + std::ptrdiff_t(at), el);
            return Value{ValueKind::Void};
        }
        return {};
    }
    if (sets_.find(id) == sets_.end()) sets_.try_emplace(id);
    auto& entries = sets_[id];
    if (name == u"size" && sig == u"()I") return word(uint32_t(entries.size()));
    if (name == u"isEmpty" && sig == u"()Z") return word(entries.empty());
    if (name == u"clear" && sig == u"()V") {
        entries.clear();
        return Value{ValueKind::Void};
    }
    if (name == u"clone" && sig == u"()Ljava/lang/Object;") {
        const uint32_t copy = heap.object(heap.typeOf(id));
        const std::vector<uint32_t> dup = entries;
        sets_[copy] = dup;
        if (const auto s = sorted_.find(id); s != sorted_.end()) sorted_[copy] = s->second;
        return ref(copy);
    }
    if (name == u"iterator" && sig == u"()Ljava/util/Iterator;") {
        return ref(makeIterator(heap, entries, id, IteratorState::Kind::Set));
    }
    if (name == u"stream" && sig == u"()Ljava/util/stream/Stream;") {
        const uint32_t sid = heap.object(u"Ljava/util/stream/Stream;");
        const std::vector<uint32_t> copy = entries;
        lists_.insert_or_assign(sid, copy);
        return ref(sid);
    }
    if (name == u"toArray" && sig == u"()[Ljava/lang/Object;") {
        return ref(copyToArray(heap, entries, 0));
    }
    if (name == u"toArray" && sig == u"([Ljava/lang/Object;)[Ljava/lang/Object;") {
        return ref(copyToArray(heap, entries, reference(args[1])));
    }
    if (name == u"addAll" && sig == u"(Ljava/util/Collection;)Z") {
        bool changed = false;
        for (uint32_t el : elementsOf(reference(args[1]))) {
            if (const auto [at, there] = placeInSet(heap, id, el); !there) {
                entries.insert(entries.begin() + std::ptrdiff_t(at), el);
                changed = true;
            }
        }
        return word(changed ? 1u : 0u);
    }
    if (name == u"removeAll" && sig == u"(Ljava/util/Collection;)Z") {
        const auto other = elementsOf(reference(args[1]));
        const size_t before = entries.size();
        entries.erase(std::remove_if(entries.begin(), entries.end(), [&](uint32_t e) {
            return std::any_of(other.begin(), other.end(), [&](uint32_t o) { return equal(heap, e, o); });
        }), entries.end());
        return word(entries.size() != before ? 1u : 0u);
    }
    if (sig != u"(Ljava/lang/Object;)Z" ||
        (name != u"contains" && name != u"add" && name != u"remove")) return moreSet(heap, name, sig, args);
    const auto value = reference(args[1]);
    const auto [at, present] = placeInSet(heap, id, value);
    const auto it = entries.begin() + std::ptrdiff_t(at);
    if (name == u"add") {
        if (!present) entries.insert(it, value);
        return word(!present);
    }
    if (name == u"remove" && present) entries.erase(it);
    return word(present);
}

std::optional<Value> CoreCollections::listMethod(Heap& heap, std::u16string_view receiverType,
                                                 std::u16string_view name, std::u16string_view sig,
                                                 std::span<const Value> args) {
    const auto list = reference(args.front());
    std::lock_guard lock(mutex_);
    if (name == u"<init>") {
        if (sig == u"()V" || sig == u"(I)V") {
            if (sig == u"(I)V" && (args.size() != 2 || integer(args[1]) < 0))
                throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
            lists_.try_emplace(list);
            noteSorted(heap, list, 0);
            return Value{ValueKind::Void};
        }
        if (sig == u"(Ljava/util/Collection;)V") {
            auto items = elementsOf(reference(args[1]));
            noteSorted(heap, list, 0);
            if (sorted_.contains(list)) sortItems(items, 0);
            lists_.insert_or_assign(list, std::move(items));
            return Value{ValueKind::Void};
        }
        if (sig == u"(Ljava/util/Comparator;)V" || sig == u"(ILjava/util/Comparator;)V") {
            lists_.try_emplace(list);
            noteSorted(heap, list, reference(args.back()));
            return Value{ValueKind::Void};
        }
        return {};
    }
    if (lists_.find(list) == lists_.end()) lists_.try_emplace(list);
    auto& contents = lists_[list];
    const auto sorted = sorted_.find(list);
    if (sorted != sorted_.end() && args.size() == 2 && (name == u"add" || name == u"offer" || name == u"addAll")) {
        // A PriorityQueue: the least first, and those that are equal as they came.
        const auto items = name == u"addAll" ? elementsOf(reference(args[1])) : std::vector<uint32_t>{reference(args[1])};
        for (const uint32_t item : items) {
            size_t low = 0;
            for (size_t high = contents.size(); low < high;) {
                const size_t mid = (low + high) / 2;
                if (order(sorted->second, item, contents[mid]) < 0) high = mid; else low = mid + 1;
            }
            contents.insert(contents.begin() + std::ptrdiff_t(low), item);
        }
        return word(!items.empty());
    }
    // A Stack takes from its end; a Deque's push() and pop() are at its front.
    if (name == u"push" || name == u"pop" || name == u"peek" || name == u"empty" || name == u"search")
        if (receiverType == u"Ljava/util/Stack;" || heap.assignable(receiverType, u"Ljava/util/Stack;")) {
            if (name == u"push") { contents.push_back(reference(args[1])); return args[1]; }
            if (name == u"empty") return word(contents.empty());
            if (name == u"search") {
                for (size_t i = contents.size(); i-- > 0;)
                    if (equal(heap, contents[i], reference(args[1]))) return word(uint32_t(contents.size() - i));
                return word(UINT32_MAX);
            }
            if (contents.empty()) throw JavaException{u"Ljava/util/EmptyStackException;"};
            const uint32_t top = contents.back();
            if (name == u"pop") contents.pop_back();
            return ref(top);
        }
    if (name == u"sort" && sig == u"(Ljava/util/Comparator;)V" && args.size() == 2) {
        const uint32_t cmpId = reference(args[1]);
        std::vector<uint32_t> items = contents;
        if (items.size() > 1) {
            mutex_.unlock();
            try {
                sortItems(items, cmpId);
            } catch (...) {
                mutex_.lock();
                throw;
            }
            mutex_.lock();
            lists_[list] = std::move(items);
        }
        return Value{ValueKind::Void};
    }
    if (name == u"size" && sig == u"()I") return word(uint32_t(contents.size()));
    if (name == u"isEmpty" && sig == u"()Z") return word(contents.empty());
    if (name == u"clear" && sig == u"()V") {
        contents.clear();
        return Value{ValueKind::Void};
    }
    if (name == u"clone" && sig == u"()Ljava/lang/Object;") {
        const uint32_t copy = heap.object(heap.typeOf(list));
        const std::vector<uint32_t> dup = contents;
        lists_[copy] = dup;
        return ref(copy);
    }
    if (name == u"iterator" && sig == u"()Ljava/util/Iterator;") {
        return ref(makeIterator(heap, contents, list, IteratorState::Kind::List));
    }
    if (name == u"listIterator" && (sig == u"()Ljava/util/ListIterator;" || sig == u"(I)Ljava/util/ListIterator;")) {
        const size_t start = (args.size() >= 2) ? size_t(std::clamp<int32_t>(int32_t(args[1].bits), 0, int32_t(contents.size()))) : 0u;
        const uint32_t iter = heap.object(u"Ljava/util/ListIterator;");
        iterators_.insert_or_assign(iter, IteratorState{contents, start, list, IteratorState::Kind::List, false});
        return ref(iter);
    }
    if (name == u"stream" && sig == u"()Ljava/util/stream/Stream;") {
        const uint32_t sid = heap.object(u"Ljava/util/stream/Stream;");
        const std::vector<uint32_t> copy = contents;
        lists_.insert_or_assign(sid, copy);
        return ref(sid);
    }
    if (name == u"toArray" && sig == u"()[Ljava/lang/Object;") {
        return ref(copyToArray(heap, contents, 0));
    }
    if (name == u"toArray" && sig == u"([Ljava/lang/Object;)[Ljava/lang/Object;") {
        return ref(copyToArray(heap, contents, reference(args[1])));
    }
    if (name == u"addAll" && sig == u"(Ljava/util/Collection;)Z") {
        const auto items = elementsOf(reference(args[1]));
        contents.insert(contents.end(), items.begin(), items.end());
        return word(!items.empty() ? 1u : 0u);
    }
    if (name == u"addAll" && sig == u"(ILjava/util/Collection;)Z") {
        const int32_t idx = integer(args[1]);
        checkIndex(idx, contents.size(), true);
        const auto items = elementsOf(reference(args[2]));
        contents.insert(contents.begin() + idx, items.begin(), items.end());
        return word(!items.empty() ? 1u : 0u);
    }
    if (name == u"removeAll" && sig == u"(Ljava/util/Collection;)Z") {
        const auto other = elementsOf(reference(args[1]));
        const size_t before = contents.size();
        contents.erase(std::remove_if(contents.begin(), contents.end(), [&](uint32_t e) {
            return std::any_of(other.begin(), other.end(), [&](uint32_t o) { return equal(heap, e, o); });
        }), contents.end());
        return word(contents.size() != before ? 1u : 0u);
    }
    if (name == u"ensureCapacity" && sig == u"(I)V") {
        return Value{ValueKind::Void};
    }
    if (name == u"trimToSize" && sig == u"()V") {
        return Value{ValueKind::Void};
    }
    if ((name == u"add" || name == u"offer" || name == u"offerLast") && sig == u"(Ljava/lang/Object;)Z") {
        if (args.size() != 2) throw FormatError("missing List.add argument");
        contents.push_back(reference(args[1]));
        return word(1);
    }
    if (name == u"addLast" && sig == u"(Ljava/lang/Object;)V") {
        contents.push_back(reference(args[1]));
        return Value{ValueKind::Void};
    }
    if ((name == u"addFirst" || name == u"push") && sig == u"(Ljava/lang/Object;)V") {
        contents.insert(contents.begin(), reference(args[1]));
        return Value{ValueKind::Void};
    }
    if (name == u"offerFirst" && sig == u"(Ljava/lang/Object;)Z") {
        contents.insert(contents.begin(), reference(args[1]));
        return word(1);
    }
    if ((name == u"peek" || name == u"peekFirst") && sig == u"()Ljava/lang/Object;") {
        return ref(contents.empty() ? 0u : contents.front());
    }
    if (name == u"peekLast" && sig == u"()Ljava/lang/Object;") {
        return ref(contents.empty() ? 0u : contents.back());
    }
    if ((name == u"poll" || name == u"pollFirst") && sig == u"()Ljava/lang/Object;") {
        if (contents.empty()) return ref(0);
        const uint32_t v = contents.front();
        contents.erase(contents.begin());
        return ref(v);
    }
    if (name == u"pollLast" && sig == u"()Ljava/lang/Object;") {
        if (contents.empty()) return ref(0);
        const uint32_t v = contents.back();
        contents.pop_back();
        return ref(v);
    }
    if (name == u"getFirst" && sig == u"()Ljava/lang/Object;") {
        if (contents.empty()) throw JavaException{u"Ljava/util/NoSuchElementException;"};
        return ref(contents.front());
    }
    if (name == u"getLast" && sig == u"()Ljava/lang/Object;") {
        if (contents.empty()) throw JavaException{u"Ljava/util/NoSuchElementException;"};
        return ref(contents.back());
    }
    if ((name == u"removeFirst" || name == u"pop") && sig == u"()Ljava/lang/Object;") {
        if (contents.empty()) throw JavaException{u"Ljava/util/NoSuchElementException;"};
        const uint32_t v = contents.front();
        contents.erase(contents.begin());
        return ref(v);
    }
    if (name == u"removeLast" && sig == u"()Ljava/lang/Object;") {
        if (contents.empty()) throw JavaException{u"Ljava/util/NoSuchElementException;"};
        const uint32_t v = contents.back();
        contents.pop_back();
        return ref(v);
    }
    if ((name == u"contains" && sig == u"(Ljava/lang/Object;)Z") ||
        (name == u"indexOf" && sig == u"(Ljava/lang/Object;)I") ||
        (name == u"lastIndexOf" && sig == u"(Ljava/lang/Object;)I") ||
        (name == u"remove" && sig == u"(Ljava/lang/Object;)Z")) {
        if (args.size() != 2) throw FormatError("missing List search argument");
        const auto needle = reference(args[1]);
        if (name == u"lastIndexOf") {
            for (size_t i = contents.size(); i-- > 0;)
                if (equal(heap, contents[i], needle)) return word(uint32_t(i));
            return word(UINT32_MAX);
        }
        const auto it = std::find_if(contents.begin(), contents.end(), [&](uint32_t element) { return equal(heap, element, needle); });
        const bool present = it != contents.end();
        if (name == u"indexOf") return word(present ? uint32_t(it - contents.begin()) : UINT32_MAX);
        if (present && name == u"remove") contents.erase(it);
        return word(present);
    }
    const bool insert = name == u"add" && sig == u"(ILjava/lang/Object;)V";
    const bool get = name == u"get" && sig == u"(I)Ljava/lang/Object;";
    const bool set = name == u"set" && sig == u"(ILjava/lang/Object;)Ljava/lang/Object;";
    const bool remove = name == u"remove" && sig == u"(I)Ljava/lang/Object;";
    if (!insert && !get && !set && !remove) return moreList(heap, name, sig, args);
    if (args.size() != (insert || set ? 3 : 2)) throw FormatError("invalid List indexed arguments");
    const auto index = integer(args[1]);
    checkIndex(index, contents.size(), insert);
    const auto it = contents.begin() + index;
    if (insert) {
        contents.insert(it, reference(args[2]));
        return Value{ValueKind::Void};
    }
    const auto prior = *it;
    if (set) *it = reference(args[2]);
    if (remove) contents.erase(it);
    return ref(prior);
}

std::optional<Value> CoreCollections::iteratorMethod(Heap& heap, std::u16string_view name,
                                                     std::u16string_view sig, std::span<const Value> args) {
    const uint32_t id = reference(args.front());
    std::lock_guard lock(mutex_);
    auto it = iterators_.find(id);
    if (it == iterators_.end()) return {};
    auto& st = it->second;
    if (name == u"hasNext" && sig == u"()Z") return word(st.pos < st.snapshot.size() ? 1u : 0u);
    if (name == u"next" && sig == u"()Ljava/lang/Object;") {
        if (st.pos >= st.snapshot.size()) throw JavaException{u"Ljava/util/NoSuchElementException;"};
        st.canRemove = true;
        return ref(st.snapshot[st.pos++]);
    }
    if (name == u"hasPrevious" && sig == u"()Z") return word(st.pos > 0 ? 1u : 0u);
    if (name == u"previous" && sig == u"()Ljava/lang/Object;") {
        if (st.pos == 0) throw JavaException{u"Ljava/util/NoSuchElementException;"};
        st.canRemove = true;
        return ref(st.snapshot[--st.pos]);
    }
    if (name == u"nextIndex" && sig == u"()I") return word(uint32_t(st.pos));
    if (name == u"previousIndex" && sig == u"()I") return word(uint32_t(int32_t(st.pos) - 1));
    if (name == u"set" && sig == u"(Ljava/lang/Object;)V" && args.size() == 2) {
        const uint32_t val = reference(args[1]);
        if (st.pos > 0 && st.pos <= st.snapshot.size()) {
            st.snapshot[st.pos - 1] = val;
            if (st.kind == IteratorState::Kind::List) {
                if (auto lit = lists_.find(st.ownerId); lit != lists_.end() && st.pos - 1 < lit->second.size())
                    lit->second[st.pos - 1] = val;
            }
        }
        return Value{ValueKind::Void};
    }
    if (name == u"add" && sig == u"(Ljava/lang/Object;)V" && args.size() == 2) {
        const uint32_t val = reference(args[1]);
        st.snapshot.insert(st.snapshot.begin() + std::ptrdiff_t(st.pos), val);
        if (st.kind == IteratorState::Kind::List) {
            if (auto lit = lists_.find(st.ownerId); lit != lists_.end()) {
                const size_t idx = std::min(st.pos, lit->second.size());
                lit->second.insert(lit->second.begin() + std::ptrdiff_t(idx), val);
            }
        }
        ++st.pos;
        return Value{ValueKind::Void};
    }
    if (name == u"remove" && sig == u"()V") {
        if (!st.canRemove || st.pos == 0) throw JavaException{u"Ljava/lang/IllegalStateException;"};
        const uint32_t item = st.snapshot[st.pos - 1];
        st.canRemove = false;
        if (st.kind == IteratorState::Kind::List) {
            if (auto lit = lists_.find(st.ownerId); lit != lists_.end()) {
                auto& v = lit->second;
                auto pos = std::find_if(v.begin(), v.end(), [&](uint32_t e) { return equal(heap, e, item); });
                if (pos != v.end()) v.erase(pos);
            }
        } else if (st.kind == IteratorState::Kind::Set) {
            if (auto sit = sets_.find(st.ownerId); sit != sets_.end()) {
                auto& v = sit->second;
                auto pos = std::find_if(v.begin(), v.end(), [&](uint32_t e) { return equal(heap, e, item); });
                if (pos != v.end()) v.erase(pos);
            }
        }
        syncView(st.ownerId);
        return Value{ValueKind::Void};
    }
    return {};
}

std::optional<Value> CoreCollections::entryMethod(std::u16string_view name, std::u16string_view sig,
                                                  std::span<const Value> args) {
    const uint32_t id = reference(args.front());
    std::lock_guard lock(mutex_);
    auto it = entries_.find(id);
    if (it == entries_.end()) return {};
    if (name == u"getKey" && sig == u"()Ljava/lang/Object;") return ref(it->second.key);
    if (name == u"getValue" && sig == u"()Ljava/lang/Object;") return ref(it->second.value);
    if (name == u"setValue" && sig == u"(Ljava/lang/Object;)Ljava/lang/Object;" && args.size() == 2) {
        const uint32_t prev = it->second.value;
        it->second.value = reference(args[1]);
        if (auto mit = maps_.find(it->second.mapId); mit != maps_.end()) {
            for (auto& [k, v] : mit->second)
                if (k == it->second.key) { v = it->second.value; break; }
        }
        return ref(prev);
    }
    return {};
}

std::optional<Value> CoreCollections::listAlgorithm(Heap& heap, std::u16string_view name,
                                                    std::u16string_view sig, std::span<const Value> args) {
    if (name == u"singleton" && sig == u"(Ljava/lang/Object;)Ljava/util/Set;" && args.size() == 1) {
        const uint32_t setId = heap.object(u"Ljava/util/HashSet;");
        std::lock_guard lock(mutex_);
        sets_.insert_or_assign(setId, Hashed<uint32_t>{reference(args[0])});
        return ref(setId);
    }
    if (name == u"singletonList" && sig == u"(Ljava/lang/Object;)Ljava/util/List;" && args.size() == 1) {
        const uint32_t listId = heap.object(u"Ljava/util/ArrayList;");
        std::lock_guard lock(mutex_);
        lists_[listId] = {reference(args[0])};
        return ref(listId);
    }
    if (name == u"singletonMap" && sig == u"(Ljava/lang/Object;Ljava/lang/Object;)Ljava/util/Map;" && args.size() == 2) {
        const uint32_t mapId = heap.object(u"Ljava/util/HashMap;");
        std::lock_guard lock(mutex_);
        maps_.insert_or_assign(mapId, Entries{{reference(args[0]), reference(args[1])}});
        return ref(mapId);
    }
    if ((name == u"unmodifiableList" || name == u"synchronizedList") && sig == u"(Ljava/util/List;)Ljava/util/List;" && args.size() == 1) {
        return args[0];
    }
    if ((name == u"unmodifiableSet" || name == u"synchronizedSet") && sig == u"(Ljava/util/Set;)Ljava/util/Set;" && args.size() == 1) {
        return args[0];
    }
    if ((name == u"unmodifiableMap" || name == u"synchronizedMap") && sig == u"(Ljava/util/Map;)Ljava/util/Map;" && args.size() == 1) {
        return args[0];
    }
    if ((name == u"unmodifiableCollection" || name == u"synchronizedCollection") &&
        sig == u"(Ljava/util/Collection;)Ljava/util/Collection;" && args.size() == 1) {
        return args[0];
    }
    if (name == u"emptyList" && sig == u"()Ljava/util/List;") {
        const uint32_t id = heap.object(u"Ljava/util/ArrayList;");
        std::lock_guard lock(mutex_);
        lists_.try_emplace(id);
        return ref(id);
    }
    if (name == u"emptySet" && sig == u"()Ljava/util/Set;") {
        const uint32_t id = heap.object(u"Ljava/util/HashSet;");
        std::lock_guard lock(mutex_);
        sets_.try_emplace(id);
        return ref(id);
    }
    if (name == u"emptyMap" && sig == u"()Ljava/util/Map;") {
        const uint32_t id = heap.object(u"Ljava/util/HashMap;");
        std::lock_guard lock(mutex_);
        maps_.try_emplace(id);
        return ref(id);
    }
    if (name == u"emptyIterator" && sig == u"()Ljava/util/Iterator;") {
        std::lock_guard lock(mutex_);
        return ref(makeIterator(heap, {}, 0, IteratorState::Kind::List));
    }
    if (name == u"sort" && sig == u"(Ljava/util/List;Ljava/util/Comparator;)V" && args.size() == 2) {
        const uint32_t listId = reference(args[0]);
        const uint32_t cmpId = reference(args[1]);
        if (!listId) throw JavaException{u"Ljava/lang/NullPointerException;"};
        std::vector<uint32_t> items;
        {
            std::lock_guard lock(mutex_);
            if (auto it = lists_.find(listId); it != lists_.end()) items = it->second;
        }
        if (items.size() > 1) {
            sortItems(items, cmpId);
            std::lock_guard lock(mutex_);
            lists_[listId] = std::move(items);
        }
        return Value{ValueKind::Void};
    }
    if (name == u"addAll" && sig == u"(Ljava/util/Collection;[Ljava/lang/Object;)Z" && args.size() == 2) {
        const uint32_t col = reference(args[0]);
        const uint32_t arr = reference(args[1]);
        if (!col || !arr) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const uint32_t len = heap.length(arr);
        std::lock_guard lock(mutex_);
        bool changed = false;
        if (auto lit = lists_.find(col); lit != lists_.end()) {
            for (uint32_t i = 0; i < len; ++i) {
                lit->second.push_back(uint32_t(heap.element(arr, int32_t(i)).bits));
                changed = true;
            }
        } else if (auto sit = sets_.find(col); sit != sets_.end()) {
            for (uint32_t i = 0; i < len; ++i) {
                const uint32_t el = uint32_t(heap.element(arr, int32_t(i)).bits);
                if (std::none_of(sit->second.begin(), sit->second.end(), [&](uint32_t e) { return equal(heap, e, el); })) {
                    sit->second.push_back(el);
                    changed = true;
                }
            }
        }
        return word(changed ? 1u : 0u);
    }
    if (auto value = moreAlgorithm(heap, name, sig, args)) return value;
    const bool reverse = name == u"reverse" && sig == u"(Ljava/util/List;)V";
    const bool swap = name == u"swap" && sig == u"(Ljava/util/List;II)V";
    const bool shuffle = name == u"shuffle" && (sig == u"(Ljava/util/List;)V" || sig == u"(Ljava/util/List;Ljava/util/Random;)V");
    if (!reverse && !swap && !shuffle) return {};
    const auto id = reference(args.front());
    std::lock_guard lock(mutex_);
    const auto list = lists_.find(id);
    if (list == lists_.end()) return {};
    auto& values = list->second;
    if (reverse) std::reverse(values.begin(), values.end());
    else if (shuffle) {
        std::mt19937 gen(std::random_device{}());
        std::shuffle(values.begin(), values.end(), gen);
    } else {
        const auto first = integer(args[1]), second = integer(args[2]);
        checkIndex(first, values.size(), false);
        checkIndex(second, values.size(), false);
        std::swap(values[first], values[second]);
    }
    return Value{ValueKind::Void};
}

std::optional<Value> CoreCollections::invoke(Heap& heap, std::u16string_view type,
                                             std::u16string_view name, std::u16string_view sig,
                                             bool isStatic, std::span<const Value> args) {
    if (isStatic && type == u"Ljava/util/Collections;") return listAlgorithm(heap, name, sig, args);
    if (isStatic && type == u"Ljava/util/EnumSet;") {
        if (name == u"noneOf" && sig == u"(Ljava/lang/Class;)Ljava/util/EnumSet;") {
            const uint32_t id = heap.object(u"Ljava/util/EnumSet;");
            std::lock_guard lock(mutex_);
            sets_.try_emplace(id);
            return ref(id);
        }
        if (name == u"of" && !args.empty()) {
            const uint32_t id = heap.object(u"Ljava/util/EnumSet;");
            std::vector<uint32_t> items;
            for (const auto& a : args) items.push_back(reference(a));
            std::lock_guard lock(mutex_);
            sets_.insert_or_assign(id, std::move(items));
            return ref(id);
        }
        if (name == u"copyOf" && sig == u"(Ljava/util/Collection;)Ljava/util/EnumSet;" && args.size() == 1) {
            const uint32_t id = heap.object(u"Ljava/util/EnumSet;");
            std::lock_guard lock(mutex_);
            sets_.insert_or_assign(id, elementsOf(reference(args[0])));
            return ref(id);
        }
    }
    if (isStatic)
        return type == u"Ljava/util/Arrays;" ? arraysMethod(heap, name, sig, args) : std::nullopt;
    if (args.empty()) return {};
    const auto id = reference(args.front());
    if (!id) return {};
    if (name == u"toString" && args.size() == 1)
        if (auto all = text(heap, id)) return ref(heap.newString(std::move(*all)));
    const auto receiverType = heap.typeOf(id);
    if (name == u"hasMoreElements" || name == u"nextElement")
        return iteratorMethod(heap, name == u"nextElement" ? u"next" : u"hasNext", name == u"nextElement" ? u"()Ljava/lang/Object;" : u"()Z", args);
    if (receiverType == u"Ljava/util/Iterator;" || type == u"Ljava/util/Iterator;" ||
        receiverType == u"Ljava/util/ListIterator;" || type == u"Ljava/util/ListIterator;")
        return iteratorMethod(heap, name, sig, args);
    if (receiverType == u"Ljava/util/Map$Entry;" || type == u"Ljava/util/Map$Entry;") return entryMethod(name, sig, args);
    if (receiverType == u"Ljava/util/stream/Stream;" || type == u"Ljava/util/stream/Stream;") {
        if (name == u"toArray" && sig == u"()[Ljava/lang/Object;") {
            std::lock_guard lock(mutex_);
            if (auto it = lists_.find(id); it != lists_.end()) return ref(copyToArray(heap, it->second, 0));
        }
        return {};
    }
    if (receiverType == u"Ljava/util/Collections$ReverseComparator;" && name == u"compare" && args.size() == 3)
        return word(uint32_t(order(id, reference(args[1]), reference(args[2]))));
    const bool takes = name.starts_with(u"remove") || name == u"retainAll" || name == u"clear" || name.starts_with(u"poll") || name == u"pop";
    std::optional<Value> value;
    // A set that someone else made keeps its elements in sets_, a List that is one of the game's own keeps its own:
    // Collection's methods go by what the object is, not by the type the call names.
    if (isMapType(receiverType) || isMapType(type)) return mapMethod(heap, name, sig, args);
    if (isSetType(receiverType) || isSetType(type)) value = setMethod(heap, name, sig, args);
    else if (isListType(receiverType) || isListType(type)) value = listMethod(heap, receiverType, name, sig, args);
    if (takes && value) {
        std::lock_guard lock(mutex_);
        syncView(id);
    }
    return value;
}

} // namespace Hydrogen::Runtime::Android::Dex
