#include "runtime/android/dex/Heap.hpp"
#include "runtime/android/dex/DexFile.hpp"
#include "runtime/GuestClock.hpp"
#include "runtime/Rest.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <list>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <unordered_map>

namespace Hydrogen::Runtime::Android::Dex {
namespace {

using Clock = GuestClock;

struct MonitorWaiter {
    std::condition_variable condition;
    bool notified = false;
};

// What few objects have: somebody locks or waits for it, or its elements are in the game's own memory.
struct Extra {
    std::mutex mutex;
    std::condition_variable available;
    std::list<MonitorWaiter> waiters;
    std::thread::id owner;
    unsigned depth = 0;
    std::shared_ptr<ArrayBacking> backing;
};

struct Object {
    explicit Object(const Arena::Type& t) : type(&t) {}
    ~Object() {
        delete extra.load(std::memory_order_relaxed);
        if (text) delete static_cast<std::u16string*>(data.load(std::memory_order_relaxed));
        else std::free(data.load(std::memory_order_relaxed));
    }
    const Arena::Type* type;
    std::atomic<void*> data{nullptr};      // the elements, the fields (8 bytes each) or a std::u16string
    std::atomic<Extra*> extra{nullptr};
    std::atomic<uint32_t> size{0};         // how many elements or fields
    enum : uint8_t { Own, Moving, Shared };
    std::atomic<uint8_t> place{Own};       // where the elements are
    bool text = false;
    Extra& more() {
        if (Extra* there = extra.load(std::memory_order_acquire)) return *there;
        auto made = std::make_unique<Extra>();
        Extra* there = nullptr;
        return extra.compare_exchange_strong(there, made.get(), std::memory_order_acq_rel) ? *made.release() : *there;
    }
    template <class T> std::atomic<T>& at(uint32_t index) const { return static_cast<std::atomic<T>*>(data.load(std::memory_order_acquire))[index]; }
};
static_assert(sizeof(std::atomic<uint8_t>) == 1 && sizeof(std::atomic<uint16_t>) == 2 && sizeof(std::atomic<uint32_t>) == 4 && sizeof(std::atomic<uint64_t>) == 8);
constexpr size_t kAllocation = 16;   // what the allocator adds to each

template<class Predicate>
void waitForMonitor(std::condition_variable& condition, std::unique_lock<std::mutex>& lock,
                    Clock::time_point deadline, const std::function<void()>& checkStop,
                    Predicate ready) {
    while (!ready()) {
        if (checkStop) checkStop();
        if (Clock::now() >= deadline) return;
        restFor(condition, lock, Clock::until(deadline, std::chrono::milliseconds(50)));
    }
}

const Object& expectArray(const Object& object) {
    if (!object.type->item) throw FormatError("array instruction on non-array");
    return object;
}

std::u16string number(int64_t value) {
    const std::string text = std::to_string(value);
    return {text.begin(), text.end()};
}

void bounds(const Object& object, int32_t index) {
    expectArray(object);
    if (index < 0 || uint32_t(index) >= object.size.load(std::memory_order_relaxed))
        throw JavaException{u"Ljava/lang/ArrayIndexOutOfBoundsException;", 0,
                            u"length=" + number(object.size.load(std::memory_order_relaxed)) + u"; index=" + number(index)};
}

uint8_t widthOf(char16_t element) {
    switch (element) {
        case u'Z': case u'B': return 1;
        case u'C': case u'S': return 2;
        case u'I': case u'F': case u'L': case u'[': return 4;
        case u'J': case u'D': return 8;
        default: throw FormatError("invalid array element type");
    }
}

uint64_t load(const Object& array, uint32_t index) {
    switch (array.type->item) {
        case u'Z': return array.at<uint8_t>(index).load();
        case u'B': return uint32_t(int32_t(std::bit_cast<int8_t>(array.at<uint8_t>(index).load())));
        case u'C': return array.at<uint16_t>(index).load();
        case u'S': return uint32_t(int32_t(std::bit_cast<int16_t>(array.at<uint16_t>(index).load())));
        case u'J': case u'D': return array.at<uint64_t>(index).load();
        default: return array.at<uint32_t>(index).load();
    }
}
void store(const Object& array, uint32_t index, uint64_t bits) {
    switch (array.type->width) {
        case 1: array.at<uint8_t>(index).store(uint8_t(array.type->item == u'Z' ? bits & 1 : bits)); break;
        case 2: array.at<uint16_t>(index).store(uint16_t(bits)); break;
        case 4: array.at<uint32_t>(index).store(uint32_t(bits)); break;
        default: array.at<uint64_t>(index).store(bits); break;
    }
}
// The bits as an element of that type has them, for the game's own memory.
uint64_t narrowed(char16_t element, uint64_t bits) {
    switch (element) {
        case u'Z': return bits & 1;
        case u'B': return uint32_t(int32_t(std::bit_cast<int8_t>(uint8_t(bits))));
        case u'C': return uint16_t(bits);
        case u'S': return uint32_t(int32_t(std::bit_cast<int16_t>(uint16_t(bits))));
        default: return bits;
    }
}

} // namespace

struct Arena::Storage {
    explicit Storage(size_t budget) : available(int64_t(std::min<size_t>(budget, size_t(INT64_MAX)))) {
        static std::atomic<uint32_t> serials{0};
        serial = ++serials;
        string = &type(u"Ljava/lang/String;");
    }
    ~Storage() {
        const uint32_t n = count.load();
        for (uint32_t i = 0; i < n && i / kChunk < kChunks; ++i)
            if (const Chunk* chunk = chunks[i / kChunk].load()) delete (*chunk)[i % kChunk].load();
        for (auto& chunk : chunks) delete chunk.load();
    }
    // Objects are found without a lock: their places never move.
    static constexpr uint32_t kChunk = 4096, kChunks = 16384;
    using Chunk = std::array<std::atomic<Object*>, kChunk>;
    std::array<std::atomic<Chunk*>, kChunks> chunks{};
    std::atomic<uint32_t> count{0};
    std::atomic<int64_t> available;
    uint32_t serial;
    const Type* string;
    std::shared_mutex typeMutex;
    std::unordered_map<std::u16string_view, std::unique_ptr<Type>> types;
    std::mutex mutex;   // for what follows
    std::unordered_map<std::u16string_view, uint32_t> interned;
    std::vector<std::unique_ptr<std::u16string>> replaced;   // a string's text from before: somebody may still be reading it

    const Type& type(std::u16string_view name) {
        {
            std::shared_lock lock(typeMutex);
            if (const auto it = types.find(name); it != types.end()) return *it->second;
        }
        auto made = std::make_unique<Type>();
        made->name = name;
        if (name.starts_with(u'[') && name.size() > 1) {
            made->item = name[1];
            made->width = widthOf(name[1]);
            made->kind = kindOf(name[1]);
        }
        std::unique_lock lock(typeMutex);
        const std::u16string_view key = made->name;
        return *types.try_emplace(key, std::move(made)).first->second;
    }
    void charge(uint64_t bytes) {
        if (bytes > uint64_t(INT64_MAX) || available.fetch_sub(int64_t(bytes)) < int64_t(bytes)) {
            if (bytes <= uint64_t(INT64_MAX)) available.fetch_add(int64_t(bytes));
            throw JavaException{u"Ljava/lang/OutOfMemoryError;"};
        }
    }
    uint32_t add(std::unique_ptr<Object> object) {
        const uint32_t at = count.fetch_add(1);
        if (at / kChunk >= kChunks) { count.fetch_sub(1); throw JavaException{u"Ljava/lang/OutOfMemoryError;"}; }
        auto& slot = chunks[at / kChunk];
        Chunk* chunk = slot.load(std::memory_order_acquire);
        if (!chunk) {
            auto made = std::make_unique<Chunk>();
            if (slot.compare_exchange_strong(chunk, made.get(), std::memory_order_acq_rel)) chunk = made.release();
        }
        (*chunk)[at % kChunk].store(object.release(), std::memory_order_release);
        return at + 1;
    }
    uint32_t addString(std::u16string text, size_t copies) {
        charge(sizeof(Object) + sizeof(std::u16string) + 2 * kAllocation + text.size() * sizeof(char16_t) * copies);
        auto object = std::make_unique<Object>(*string);
        object->data = new std::u16string(std::move(text));
        object->text = true;
        return add(std::move(object));
    }
    Object* find(uint32_t ref) const {
        if (!ref || (ref - 1) / kChunk >= kChunks) return nullptr;
        const Chunk* chunk = chunks[(ref - 1) / kChunk].load(std::memory_order_acquire);
        return chunk ? (*chunk)[(ref - 1) % kChunk].load(std::memory_order_acquire) : nullptr;
    }
    Object& get(uint32_t ref) const {
        if (Object* object = find(ref)) return *object;
        if (!ref) throw JavaException{u"Ljava/lang/NullPointerException;"};
        throw FormatError("invalid Dalvik heap reference");
    }
    const std::shared_ptr<ArrayBacking>& backing(Object& array) const {
        while (array.place.load() == Object::Moving) std::this_thread::yield();
        return array.more().backing;
    }
    std::atomic<uint64_t>& field(uint32_t ref, uint32_t place, uint32_t fields) {
        Object& object = get(ref);
        if (object.type->item || object.text) throw FormatError("field of an array or a string");
        if (!object.data.load(std::memory_order_acquire)) {
            charge(uint64_t(fields) * 8 + kAllocation);
            void* made = std::calloc(fields, 8);
            if (!made) throw JavaException{u"Ljava/lang/OutOfMemoryError;"};
            object.size.store(fields);   // the same from every thread: it goes by the type
            void* there = nullptr;
            if (!object.data.compare_exchange_strong(there, made, std::memory_order_acq_rel)) std::free(made);
        }
        if (place >= object.size.load()) throw FormatError("field outside its object");
        return object.at<uint64_t>(place);
    }
};

Arena::Arena(size_t byteLimit, ClassAssignable classAssignable, std::function<void()> checkMonitorStop,
             std::function<bool()> waitPump)
    : storage_(std::make_unique<Storage>(byteLimit)), classAssignable_(std::move(classAssignable)),
      checkMonitorStop_(std::move(checkMonitorStop)), waitPump_(std::move(waitPump)) {}
Arena::~Arena() = default;

void Arena::eachNumber(const NumberVisit& visit) {
    const uint32_t n = storage_->count.load();
    for (uint32_t reference = 1; reference <= n; ++reference) {
        const Object* array = storage_->find(reference);
        if (!array || array->type->name.size() != 2 || !array->type->item) continue;
        for (uint32_t at = 0; at < array->size.load(); ++at) number(reference, at, visit);
    }
}
void Arena::number(uint32_t reference, uint32_t index, const NumberVisit& visit) {
    const Object* array = storage_->find(reference);
    if (!array || array->type->name.size() != 2 || !array->type->item || index >= array->size.load()) return;
    if (array->place.load() != Object::Own) return;   // it's in the game's memory
    Value value{array->type->kind, load(*array, index)};
    const uint64_t before = value.bits;
    visit(reference, array->type->item, index, value);
    if (value.bits != before) store(*array, index, value.bits);
}

const Arena::Type& Arena::type(std::u16string_view name) { return storage_->type(name); }
const Arena::Type& Arena::typeInfo(uint32_t reference) const { return *storage_->get(reference).type; }

uint32_t Arena::object(std::u16string type) { return object(storage_->type(type)); }
uint32_t Arena::object(const Type& type) {
    if (type.name != u"Ljava/lang/OutOfMemoryError;")   // when memory is full, there must be room to say so
        storage_->charge(sizeof(Object) + kAllocation);
    return storage_->add(std::make_unique<Object>(type));
}

uint32_t Arena::newString(std::u16string text) { return storage_->addString(std::move(text), 1); }

uint32_t Arena::intern(std::u16string text) {
    std::lock_guard lock(storage_->mutex);
    if (const auto it = storage_->interned.find(text); it != storage_->interned.end()) return it->second;
    const auto ref = storage_->addString(text, 2);
    auto key = std::make_unique<std::u16string>(std::move(text));
    storage_->interned.emplace(*key, ref);
    storage_->replaced.push_back(std::move(key));
    return ref;
}

uint32_t Arena::array(std::u16string type, int32_t length) {
    if (!type.starts_with(u'[') || type.size() < 2) throw FormatError("invalid array descriptor");
    return array(storage_->type(type), length);
}
uint32_t Arena::array(const Type& type, int32_t length) {
    if (!type.item) throw FormatError("invalid array descriptor");
    if (length < 0) throw JavaException{u"Ljava/lang/NegativeArraySizeException;"};
    storage_->charge(sizeof(Object) + 2 * kAllocation + uint64_t(length) * type.width);
    auto made = std::make_unique<Object>(type);
    made->size = uint32_t(length);
    made->data = std::calloc(std::max<size_t>(size_t(length), 1), type.width);
    if (!made->data.load()) throw JavaException{u"Ljava/lang/OutOfMemoryError;"};
    return storage_->add(std::move(made));
}

const std::u16string& Arena::typeOf(uint32_t reference) const { return storage_->get(reference).type->name; }

const std::u16string& Arena::string(uint32_t reference) const {
    const auto& object = storage_->get(reference);
    if (!object.text) throw JavaException{u"Ljava/lang/ClassCastException;"};   // "a".compareTo(5) in a mixed list
    return *static_cast<const std::u16string*>(object.data.load(std::memory_order_acquire));
}

void Arena::setString(uint32_t reference, std::u16string text) {
    auto& object = storage_->get(reference);
    if (object.type != storage_->string) throw FormatError("reference is not a string");
    auto made = std::make_unique<std::u16string>(std::move(text));
    std::lock_guard lock(storage_->mutex);
    object.text = true;
    if (auto* before = static_cast<std::u16string*>(object.data.exchange(made.release(), std::memory_order_acq_rel)))
        storage_->replaced.emplace_back(before);
}

uint32_t Arena::length(uint32_t reference) const {
    return expectArray(storage_->get(reference)).size.load(std::memory_order_relaxed);
}

Value Arena::element(uint32_t reference, int32_t index) const {
    auto& array = storage_->get(reference);
    bounds(array, index);
    if (array.place.load() == Object::Own) return {array.type->kind, load(array, uint32_t(index))};
    return storage_->backing(array)->read(uint32_t(index));
}

void Arena::setElement(uint32_t reference, int32_t index, Value value) {
    auto& array = storage_->get(reference);
    bounds(array, index);
    const auto element = array.type->item;
    if (value.kind != array.type->kind) throw FormatError("array value kind disagrees with descriptor");
    if (value.kind == ValueKind::Reference && value.bits) {
        const auto& from = storage_->get(uint32_t(value.bits)).type->name;
        if (!assignable(from, std::u16string_view(array.type->name).substr(1))) throw JavaException{u"Ljava/lang/ArrayStoreException;"};
    }
    if (array.place.load() == Object::Own) {
        store(array, uint32_t(index), value.bits);
        // bindArray says that it moves them before it copies them: either it took this one along, or it is seen here.
        if (array.place.load() == Object::Own) return;
    }
    value.bits = narrowed(element, value.bits);
    storage_->backing(array)->write(uint32_t(index), value);
}

bool Arena::swapElement(uint32_t reference, int32_t index, Value expected, Value next) {
    auto& array = storage_->get(reference);
    bounds(array, index);
    if (next.kind != array.type->kind) throw FormatError("array value kind disagrees with descriptor");
    if (array.place.load() != Object::Own) {
        // Two threads that swap hold the lock; plain writes to such an array go to the native side's memory.
        const auto& backing = storage_->backing(array);
        std::lock_guard lock(array.more().mutex);
        if (backing->read(uint32_t(index)).bits != expected.bits) return false;
        backing->write(uint32_t(index), next);
        return true;
    }
    if (array.type->width == 8) {
        uint64_t was = expected.bits;
        return array.at<uint64_t>(uint32_t(index)).compare_exchange_strong(was, next.bits);
    }
    if (array.type->width != 4) throw FormatError("swap of a small element");
    uint32_t was = uint32_t(expected.bits);
    return array.at<uint32_t>(uint32_t(index)).compare_exchange_strong(was, uint32_t(next.bits));
}

void Arena::bindArray(uint32_t reference, std::shared_ptr<ArrayBacking> backing, bool copyElements) {
    auto& array = storage_->get(reference);
    expectArray(array);
    uint8_t own = Object::Own;
    if (!array.place.compare_exchange_strong(own, Object::Moving)) throw FormatError("array already has shared backing");
    array.more().backing = backing;
    if (copyElements)
        for (uint32_t i = 0; i < array.size.load(); ++i) backing->write(i, {array.type->kind, load(array, i)});
    array.place.store(Object::Shared);
}

uint64_t Arena::field(uint32_t reference, uint32_t place) const {
    const Object& object = storage_->get(reference);
    if (object.type->item || object.text || !object.data.load(std::memory_order_acquire) || place >= object.size.load(std::memory_order_relaxed)) return 0;
    return object.at<uint64_t>(place).load();
}
void Arena::setField(uint32_t reference, uint32_t place, uint32_t count, uint64_t bits) { storage_->field(reference, place, count).store(bits); }
bool Arena::swapField(uint32_t reference, uint32_t place, uint32_t count, uint64_t expected, uint64_t next) {
    return storage_->field(reference, place, count).compare_exchange_strong(expected, next);
}
void Arena::eachWithFields(const std::function<void(uint32_t, const Type&, uint32_t)>& visit) const {
    const uint32_t n = storage_->count.load();
    for (uint32_t reference = 1; reference <= n; ++reference) {
        const Object* object = storage_->find(reference);
        if (object && !object->type->item && !object->text && object->data.load()) visit(reference, *object->type, object->size.load());
    }
}

bool Arena::instance(uint32_t reference, const std::u16string& name) const { return instance(*storage_->get(reference).type, name); }
bool Arena::instance(const Type& type, const std::u16string& name) const {
    if (&type.name == &name) return true;
    struct Known { uint32_t heap = 0; bool yes = false; const Type* type = nullptr; const std::u16string* name = nullptr; };
    thread_local std::array<Known, 512> known;
    auto& entry = known[((reinterpret_cast<uintptr_t>(&type) >> 4) * 31 ^ (reinterpret_cast<uintptr_t>(&name) >> 4)) % known.size()];
    if (entry.heap != storage_->serial || entry.type != &type || entry.name != &name) {
        const bool yes = assignable(type.name, name);   // may come back here
        entry = {storage_->serial, yes, &type, &name};
    }
    return entry.yes;
}

void Arena::enter(uint32_t reference) {
    auto& object = storage_->get(reference).more();
    std::unique_lock lock(object.mutex);
    const auto self = std::this_thread::get_id();
    waitForMonitor(object.available, lock, Clock::time_point::max(), checkMonitorStop_,
                   [&] { return object.depth == 0 || object.owner == self; });
    object.owner = self;
    ++object.depth;
}

void Arena::leave(uint32_t reference, bool requireOwner) {
    auto& object = storage_->get(reference).more();
    std::lock_guard lock(object.mutex);
    if (!object.depth || object.owner != std::this_thread::get_id()) {
        if (requireOwner) throw JavaException{u"Ljava/lang/IllegalMonitorStateException;"};
        return;
    }
    if (--object.depth == 0) {
        object.owner = {};
        object.available.notify_one();
    }
}

bool Arena::holds(uint32_t reference) const {
    auto& object = storage_->get(reference).more();
    std::lock_guard lock(object.mutex);
    return object.depth && object.owner == std::this_thread::get_id();
}

void Arena::wait(uint32_t reference, int64_t millis, int32_t nanos) {
    using namespace std::chrono;
    if (millis < 0 || nanos < 0 || nanos > 999999)
        throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
    auto& object = storage_->get(reference).more();
    const auto flag = interrupts_ ? interrupts_() : nullptr;   // before the lock: it has locks of its own
    std::unique_lock lock(object.mutex);
    const auto self = std::this_thread::get_id();
    if (!object.depth || object.owner != self)
        throw JavaException{u"Ljava/lang/IllegalMonitorStateException;"};

    const auto now = Clock::now();
    auto deadline = Clock::time_point::max();
    if ((millis || nanos) && millis < duration_cast<milliseconds>(deadline - now).count())
        deadline = now + ceil<Clock::duration>(milliseconds(millis) + nanoseconds(nanos));

    auto waiter = object.waiters.emplace(object.waiters.end());
    const unsigned depth = object.depth;
    object.depth = 0;
    object.owner = {};
    object.available.notify_one();
    bool pumped = false, interrupted = false;
    if (waitPump_) {
        // The monitor is free: the pump's work may enter it (and notify this very waiter).
        lock.unlock();
        try {
            pumped = waitPump_();
        } catch (...) {
            lock.lock();
            object.waiters.erase(waiter);
            throw;
        }
        lock.lock();
    }
    try {
        if (!pumped)
            waitForMonitor(waiter->condition, lock, deadline, checkMonitorStop_, [&] { return waiter->notified || (interrupted = flag && flag->exchange(false)); });
    } catch (...) {
        object.waiters.erase(waiter);
        throw;
    }
    object.waiters.erase(waiter);

    waitForMonitor(object.available, lock, Clock::time_point::max(), checkMonitorStop_,
                   [&] { return object.depth == 0; });
    object.owner = self;
    object.depth = depth;
    if (interrupted) throw JavaException{u"Ljava/lang/InterruptedException;"};
}

void Arena::notify(uint32_t reference, bool all) {
    auto& object = storage_->get(reference).more();
    std::lock_guard lock(object.mutex);
    if (!object.depth || object.owner != std::this_thread::get_id())
        throw JavaException{u"Ljava/lang/IllegalMonitorStateException;"};
    for (auto& waiter : object.waiters) {
        if (waiter.notified) continue;
        waiter.notified = true;
        waiter.condition.notify_one();
        if (!all) break;
    }
}

bool Arena::assignable(std::u16string_view from, std::u16string_view to) const {
    if (from == to || to == u"Ljava/lang/Object;") return true;
    if ((from == u"Ljava/util/TreeMap;" || from == u"Ljava/util/concurrent/ConcurrentSkipListMap;") && (to == u"Ljava/util/NavigableMap;" || to == u"Ljava/util/SortedMap;")) return true;
    if ((from == u"Ljava/util/TreeSet;" || from == u"Ljava/util/concurrent/ConcurrentSkipListSet;") && (to == u"Ljava/util/NavigableSet;" || to == u"Ljava/util/SortedSet;")) return true;
    if (from == u"Ljava/util/LinkedList;" && (to == u"Ljava/util/Deque;" || to == u"Ljava/util/Queue;")) return true;
    if (from.starts_with(u'[')) {
        if (to == u"Ljava/lang/Cloneable;" || to == u"Ljava/io/Serializable;") return true;
        if (to.starts_with(u'[') && from.size() > 1 && to.size() > 1 &&
            (from[1] == u'L' || from[1] == u'[') && (to[1] == u'L' || to[1] == u'['))
            return assignable(from.substr(1), to.substr(1));
        return false;
    }
    if (to == u"Ljava/lang/Appendable;" && (from == u"Ljava/lang/StringBuilder;" || from == u"Ljava/lang/StringBuffer;" || from == u"Ljava/io/PrintStream;" || from.ends_with(u"Writer;")) &&
        from.starts_with(u"Ljava/"))
        return true;
    if (to == u"Ljava/lang/CharSequence;" &&
        (from == u"Ljava/lang/String;" || from == u"Ljava/lang/StringBuilder;" || from == u"Ljava/lang/StringBuffer;"))
        return true;
    // Bootstrap exceptions and java.lang core classes supplied by the VM, without class_def entries.
    static const std::map<std::u16string_view, std::u16string_view> parents{
        {u"Ljava/lang/AbstractMethodError;", u"Ljava/lang/IncompatibleClassChangeError;"},
        {u"Ljava/lang/ArithmeticException;", u"Ljava/lang/RuntimeException;"},
        {u"Ljava/lang/ArrayIndexOutOfBoundsException;", u"Ljava/lang/IndexOutOfBoundsException;"},
        {u"Ljava/lang/ArrayStoreException;", u"Ljava/lang/RuntimeException;"},
        {u"Ljava/lang/Byte;", u"Ljava/lang/Number;"},
        {u"Ljava/lang/ClassCastException;", u"Ljava/lang/RuntimeException;"},
        {u"Ljava/lang/Double;", u"Ljava/lang/Number;"},
        {u"Ljava/lang/Error;", u"Ljava/lang/Throwable;"},
        {u"Ljava/lang/Exception;", u"Ljava/lang/Throwable;"},
        {u"Ljava/lang/ExceptionInInitializerError;", u"Ljava/lang/LinkageError;"},
        {u"Ljava/lang/Float;", u"Ljava/lang/Number;"},
        {u"Ljava/lang/IllegalArgumentException;", u"Ljava/lang/RuntimeException;"},
        {u"Ljava/lang/IllegalMonitorStateException;", u"Ljava/lang/RuntimeException;"},
        {u"Ljava/lang/IllegalStateException;", u"Ljava/lang/RuntimeException;"},
        {u"Ljava/lang/IllegalThreadStateException;", u"Ljava/lang/IllegalArgumentException;"},
        {u"Ljava/lang/IncompatibleClassChangeError;", u"Ljava/lang/LinkageError;"},
        {u"Ljava/lang/IndexOutOfBoundsException;", u"Ljava/lang/RuntimeException;"},
        {u"Ljava/lang/InstantiationError;", u"Ljava/lang/IncompatibleClassChangeError;"},
        {u"Ljava/lang/Integer;", u"Ljava/lang/Number;"},
        {u"Ljava/lang/LinkageError;", u"Ljava/lang/Error;"},
        {u"Ljava/lang/Long;", u"Ljava/lang/Number;"},
        {u"Ljava/lang/NegativeArraySizeException;", u"Ljava/lang/RuntimeException;"},
        {u"Ljava/lang/NoClassDefFoundError;", u"Ljava/lang/LinkageError;"},
        {u"Ljava/lang/NoSuchFieldError;", u"Ljava/lang/IncompatibleClassChangeError;"},
        {u"Ljava/lang/NoSuchMethodError;", u"Ljava/lang/IncompatibleClassChangeError;"},
        {u"Ljava/lang/NullPointerException;", u"Ljava/lang/RuntimeException;"},
        {u"Ljava/lang/NumberFormatException;", u"Ljava/lang/IllegalArgumentException;"},
        {u"Ljava/lang/OutOfMemoryError;", u"Ljava/lang/VirtualMachineError;"},
        {u"Ljava/lang/RuntimeException;", u"Ljava/lang/Exception;"},
        {u"Ljava/lang/Short;", u"Ljava/lang/Number;"},
        {u"Ljava/lang/StackOverflowError;", u"Ljava/lang/VirtualMachineError;"},
        {u"Ljava/lang/StringIndexOutOfBoundsException;", u"Ljava/lang/IndexOutOfBoundsException;"},
        {u"Ljava/lang/UnsatisfiedLinkError;", u"Ljava/lang/LinkageError;"},
        {u"Ljava/lang/UnsupportedOperationException;", u"Ljava/lang/RuntimeException;"},
        {u"Ljava/lang/VirtualMachineError;", u"Ljava/lang/Error;"},
        {u"Ljava/util/regex/PatternSyntaxException;", u"Ljava/lang/IllegalArgumentException;"},
        {u"Ljava/nio/DirectByteBuffer;", u"Ljava/nio/ByteBuffer;"},
        {u"Ljava/nio/MappedByteBuffer;", u"Ljava/nio/ByteBuffer;"},
        {u"Ljava/nio/ByteBuffer;", u"Ljava/nio/Buffer;"},
        {u"Ljava/nio/FloatBuffer;", u"Ljava/nio/Buffer;"},
        {u"Ljava/nio/IntBuffer;", u"Ljava/nio/Buffer;"},
        {u"Ljava/nio/ShortBuffer;", u"Ljava/nio/Buffer;"},
        {u"Ljava/nio/CharBuffer;", u"Ljava/nio/Buffer;"},
        {u"Ljava/nio/DoubleBuffer;", u"Ljava/nio/Buffer;"},
        {u"Ljava/nio/LongBuffer;", u"Ljava/nio/Buffer;"},
        {u"Landroid/opengl/GLSurfaceView;", u"Landroid/view/SurfaceView;"},
        {u"Landroid/view/SurfaceView;", u"Landroid/view/View;"},
        {u"Landroid/widget/FrameLayout;", u"Landroid/view/ViewGroup;"},
        {u"Landroid/widget/LinearLayout;", u"Landroid/view/ViewGroup;"},
        {u"Landroid/view/ViewGroup;", u"Landroid/view/View;"},
        {u"Landroid/widget/TextView;", u"Landroid/view/View;"},
        {u"Landroid/widget/FrameLayout$LayoutParams;", u"Landroid/view/ViewGroup$MarginLayoutParams;"},
        {u"Landroid/widget/LinearLayout$LayoutParams;", u"Landroid/view/ViewGroup$MarginLayoutParams;"},
        {u"Landroid/view/ViewGroup$MarginLayoutParams;", u"Landroid/view/ViewGroup$LayoutParams;"},
        {u"Landroid/view/WindowManager$LayoutParams;", u"Landroid/view/ViewGroup$LayoutParams;"},
        {u"Landroid/app/Activity;", u"Landroid/view/ContextThemeWrapper;"},
        {u"Landroid/app/Application;", u"Landroid/content/ContextWrapper;"},
        {u"Landroid/view/ContextThemeWrapper;", u"Landroid/content/ContextWrapper;"},
        {u"Landroid/content/ContextWrapper;", u"Landroid/content/Context;"},
        {u"Landroid/os/Bundle;", u"Landroid/os/BaseBundle;"},
        {u"Landroid/graphics/drawable/ColorDrawable;", u"Landroid/graphics/drawable/Drawable;"},
        {u"Ljava/io/FileInputStream;", u"Ljava/io/InputStream;"},
        {u"Ljava/io/FileOutputStream;", u"Ljava/io/OutputStream;"},
        {u"Ljava/io/ByteArrayInputStream;", u"Ljava/io/InputStream;"},
        {u"Ljava/io/BufferedInputStream;", u"Ljava/io/InputStream;"},
        {u"Ljava/io/DataInputStream;", u"Ljava/io/FilterInputStream;"},
        {u"Ljava/io/FilterInputStream;", u"Ljava/io/InputStream;"},
        {u"Ljava/io/ByteArrayOutputStream;", u"Ljava/io/OutputStream;"},
        {u"Ljava/io/DataOutputStream;", u"Ljava/io/FilterOutputStream;"},
        {u"Ljava/io/FilterOutputStream;", u"Ljava/io/OutputStream;"},
        {u"Ljava/io/PrintStream;", u"Ljava/io/OutputStream;"},
        {u"Ljava/io/BufferedReader;", u"Ljava/io/Reader;"},
        {u"Ljava/io/FilterReader;", u"Ljava/io/Reader;"},
        {u"Ljava/io/PushbackReader;", u"Ljava/io/FilterReader;"},
        {u"Ljava/io/LineNumberReader;", u"Ljava/io/BufferedReader;"},
        {u"Ljava/io/FilterWriter;", u"Ljava/io/Writer;"},
        {u"Ljava/io/InputStreamReader;", u"Ljava/io/Reader;"},
        {u"Ljava/io/StringReader;", u"Ljava/io/Reader;"},
        {u"Ljava/io/BufferedWriter;", u"Ljava/io/Writer;"},
        {u"Ljava/io/OutputStreamWriter;", u"Ljava/io/Writer;"},
        {u"Ljava/io/StringWriter;", u"Ljava/io/Writer;"},
        {u"Ljava/io/PrintWriter;", u"Ljava/io/Writer;"},
        {u"Ljava/util/zip/InflaterInputStream;", u"Ljava/io/InputStream;"},
        {u"Ljava/util/zip/GZIPInputStream;", u"Ljava/util/zip/InflaterInputStream;"},
        {u"Ljava/util/zip/DeflaterOutputStream;", u"Ljava/io/OutputStream;"},
        {u"Ljava/util/zip/GZIPOutputStream;", u"Ljava/util/zip/DeflaterOutputStream;"},
        {u"Ljava/util/concurrent/ThreadPoolExecutor;", u"Ljava/util/concurrent/AbstractExecutorService;"},
        {u"Ljava/util/concurrent/AbstractExecutorService;", u"Ljava/util/concurrent/ExecutorService;"},
        {u"Ljava/util/concurrent/ExecutorService;", u"Ljava/util/concurrent/Executor;"},
        {u"Ljava/util/concurrent/FutureTask;", u"Ljava/util/concurrent/Future;"},
        {u"Ljava/util/concurrent/LinkedBlockingQueue;", u"Ljava/util/concurrent/BlockingQueue;"},
        {u"Ljava/util/concurrent/SynchronousQueue;", u"Ljava/util/concurrent/BlockingQueue;"},
        {u"Ljava/security/SecureRandom;", u"Ljava/util/Random;"},
        {u"Ljava/util/concurrent/ThreadLocalRandom;", u"Ljava/util/Random;"},
        {u"Landroid/os/Parcelable$ClassLoaderCreator;", u"Landroid/os/Parcelable$Creator;"},
        {u"Landroid/os/HandlerThread;", u"Ljava/lang/Thread;"},
        {u"Ljava/text/DecimalFormat;", u"Ljava/text/NumberFormat;"},
        {u"Ljava/text/NumberFormat;", u"Ljava/text/Format;"},
        {u"Ljava/text/SimpleDateFormat;", u"Ljava/text/DateFormat;"},
        {u"Ljava/text/DateFormat;", u"Ljava/text/Format;"},
        {u"Ljava/text/MessageFormat;", u"Ljava/text/Format;"},
        {u"Ljava/text/StringCharacterIterator;", u"Ljava/text/CharacterIterator;"},
        {u"Ljava/util/ListIterator;", u"Ljava/util/Iterator;"},
        {u"Ljava/util/AbstractMap$SimpleImmutableEntry;", u"Ljava/util/Map$Entry;"},
        {u"Ljava/util/AbstractMap$SimpleEntry;", u"Ljava/util/Map$Entry;"},
        {u"Ljava/lang/Class;", u"Ljava/lang/reflect/Type;"},
        {u"Ljava/lang/reflect/ParameterizedType;", u"Ljava/lang/reflect/Type;"},
        {u"Ljava/lang/reflect/WildcardType;", u"Ljava/lang/reflect/Type;"},
        {u"Ljava/lang/reflect/TypeVariable;", u"Ljava/lang/reflect/Type;"},
        {u"Ljava/lang/reflect/GenericArrayType;", u"Ljava/lang/reflect/Type;"},
        {u"Ljava/net/HttpURLConnection;", u"Ljava/net/URLConnection;"},
        {u"Ljava/lang/InterruptedException;", u"Ljava/lang/Exception;"},
        {u"Ljava/security/acl/AclNotFoundException;", u"Ljava/lang/Exception;"},
        {u"Ljava/security/acl/LastOwnerException;", u"Ljava/lang/Exception;"},
        {u"Ljava/security/acl/NotOwnerException;", u"Ljava/lang/Exception;"},
        {u"Ljava/util/concurrent/CancellationException;", u"Ljava/lang/IllegalStateException;"},
        {u"Ljava/util/concurrent/ExecutionException;", u"Ljava/lang/Exception;"},
        {u"Ljava/util/concurrent/TimeoutException;", u"Ljava/lang/Exception;"},
        {u"Ljava/lang/NoSuchFieldException;", u"Ljava/lang/ReflectiveOperationException;"},
        {u"Ljava/lang/NoSuchMethodException;", u"Ljava/lang/ReflectiveOperationException;"},
        {u"Ljava/lang/ClassNotFoundException;", u"Ljava/lang/ReflectiveOperationException;"},
        {u"Ljava/lang/IllegalAccessException;", u"Ljava/lang/ReflectiveOperationException;"},
        {u"Ljava/lang/InstantiationException;", u"Ljava/lang/ReflectiveOperationException;"},
        {u"Ljava/lang/reflect/InvocationTargetException;", u"Ljava/lang/ReflectiveOperationException;"},
        {u"Ljava/lang/Class;", u"Ljava/lang/reflect/Type;"},
        {u"Ljava/lang/reflect/ParameterizedType;", u"Ljava/lang/reflect/Type;"},
        {u"Ljava/lang/reflect/WildcardType;", u"Ljava/lang/reflect/Type;"},
        {u"Ljava/lang/reflect/TypeVariable;", u"Ljava/lang/reflect/Type;"},
        {u"Ljava/lang/reflect/GenericArrayType;", u"Ljava/lang/reflect/Type;"},
        {u"Ljava/lang/String$CaseInsensitiveComparator;", u"Ljava/util/Comparator;"},
        {u"Ljava/util/ServiceLoader;", u"Ljava/lang/Iterable;"},
        {u"Ljava/util/concurrent/locks/ReentrantLock;", u"Ljava/util/concurrent/locks/Lock;"},
        {u"Ljava/lang/ReflectiveOperationException;", u"Ljava/lang/Exception;"},
        {u"Ljava/io/IOException;", u"Ljava/lang/Exception;"},
        {u"Ljava/io/FileNotFoundException;", u"Ljava/io/IOException;"},
        {u"Ljava/io/EOFException;", u"Ljava/io/IOException;"},
        {u"Ljava/io/UTFDataFormatException;", u"Ljava/io/IOException;"},
        {u"Ljava/io/InterruptedIOException;", u"Ljava/io/IOException;"},
        {u"Ljava/io/CharConversionException;", u"Ljava/io/IOException;"},
        {u"Ljava/io/UnsupportedEncodingException;", u"Ljava/io/IOException;"},
        {u"Ljava/net/MalformedURLException;", u"Ljava/io/IOException;"},
        {u"Ljava/nio/file/NoSuchFileException;", u"Ljava/io/IOException;"},
        {u"Lorg/xmlpull/v1/XmlPullParserException;", u"Ljava/lang/Exception;"},
        {u"Ljava/net/URISyntaxException;", u"Ljava/lang/Exception;"},
        {u"Ljava/util/NoSuchElementException;", u"Ljava/lang/RuntimeException;"},
        {u"Ljava/util/ConcurrentModificationException;", u"Ljava/lang/RuntimeException;"},
        {u"Ljava/util/MissingResourceException;", u"Ljava/lang/RuntimeException;"},
        {u"Ljava/lang/AssertionError;", u"Ljava/lang/Error;"},
        {u"Ljava/lang/OutOfMemoryError;", u"Ljava/lang/Error;"},
        {u"Ljava/lang/StackOverflowError;", u"Ljava/lang/Error;"},
        {u"Ljava/lang/UnsatisfiedLinkError;", u"Ljava/lang/LinkageError;"},
        {u"Ljava/lang/ExceptionInInitializerError;", u"Ljava/lang/LinkageError;"},
        {u"Ljava/lang/LinkageError;", u"Ljava/lang/Error;"},
        {u"Ljava/util/LinkedHashMap;", u"Ljava/util/HashMap;"},
        {u"Ljava/util/HashMap;", u"Ljava/util/AbstractMap;"},
        {u"Ljava/util/TreeMap;", u"Ljava/util/AbstractMap;"},
        {u"Ljava/util/WeakHashMap;", u"Ljava/util/AbstractMap;"},
        {u"Ljava/util/IdentityHashMap;", u"Ljava/util/AbstractMap;"},
        {u"Ljava/util/EnumMap;", u"Ljava/util/AbstractMap;"},
        {u"Ljava/util/concurrent/ConcurrentHashMap;", u"Ljava/util/concurrent/ConcurrentMap;"},
        {u"Ljava/util/concurrent/ConcurrentMap;", u"Ljava/util/Map;"},
        {u"Ljava/util/Hashtable;", u"Ljava/util/Map;"},
        {u"Ljava/util/AbstractMap;", u"Ljava/util/Map;"},
        {u"Ljava/util/LinkedHashSet;", u"Ljava/util/HashSet;"},
        {u"Ljava/util/HashSet;", u"Ljava/util/AbstractSet;"},
        {u"Ljava/util/TreeSet;", u"Ljava/util/AbstractSet;"},
        {u"Ljava/util/EnumSet;", u"Ljava/util/AbstractSet;"},
        {u"Ljava/util/concurrent/CopyOnWriteArraySet;", u"Ljava/util/AbstractSet;"},
        {u"Ljava/util/AbstractSet;", u"Ljava/util/Set;"},
        {u"Ljava/util/Set;", u"Ljava/util/Collection;"},
        {u"Ljava/util/ArrayList;", u"Ljava/util/AbstractList;"},
        {u"Ljava/util/LinkedList;", u"Ljava/util/AbstractList;"},
        {u"Ljava/util/Vector;", u"Ljava/util/AbstractList;"},
        {u"Ljava/util/Stack;", u"Ljava/util/Vector;"},
        {u"Ljava/util/SortedMap;", u"Ljava/util/Map;"}, {u"Ljava/util/NavigableMap;", u"Ljava/util/SortedMap;"},
        {u"Ljava/util/SortedSet;", u"Ljava/util/Set;"}, {u"Ljava/util/NavigableSet;", u"Ljava/util/SortedSet;"},
        {u"Ljava/util/concurrent/ConcurrentSkipListMap;", u"Ljava/util/AbstractMap;"},
        {u"Ljava/util/concurrent/ConcurrentSkipListSet;", u"Ljava/util/AbstractSet;"},
        {u"Ljava/util/concurrent/ConcurrentLinkedDeque;", u"Ljava/util/Deque;"},
        {u"Ljava/util/concurrent/BlockingDeque;", u"Ljava/util/concurrent/BlockingQueue;"},
        {u"Ljava/util/concurrent/LinkedBlockingDeque;", u"Ljava/util/concurrent/BlockingDeque;"},
        {u"Ljava/util/Collections$ReverseComparator;", u"Ljava/util/Comparator;"},
        {u"Ljava/util/concurrent/CopyOnWriteArrayList;", u"Ljava/util/AbstractList;"},
        {u"Ljava/util/AbstractList;", u"Ljava/util/List;"},
        {u"Ljava/util/List;", u"Ljava/util/Collection;"},
        {u"Ljava/util/AbstractQueue;", u"Ljava/util/Queue;"},
        {u"Ljava/util/PriorityQueue;", u"Ljava/util/AbstractQueue;"},
        {u"Ljava/util/concurrent/ConcurrentLinkedQueue;", u"Ljava/util/AbstractQueue;"},
        {u"Ljava/util/concurrent/BlockingQueue;", u"Ljava/util/Queue;"},
        {u"Ljava/util/ArrayDeque;", u"Ljava/util/Deque;"},
        {u"Ljava/util/Deque;", u"Ljava/util/Queue;"},
        {u"Ljava/util/Queue;", u"Ljava/util/Collection;"},
        {u"Ljava/util/AbstractCollection;", u"Ljava/util/Collection;"},
        {u"Ljava/util/Collection;", u"Ljava/lang/Iterable;"},
        {u"Ljava/util/concurrent/atomic/AtomicInteger;", u"Ljava/lang/Number;"},
        {u"Ljava/util/concurrent/atomic/AtomicLong;", u"Ljava/lang/Number;"},
        {u"Ljava/math/BigInteger;", u"Ljava/lang/Number;"},
        {u"Ljava/lang/ref/WeakReference;", u"Ljava/lang/ref/Reference;"},
        {u"Ljava/lang/ref/SoftReference;", u"Ljava/lang/ref/Reference;"},
        {u"Landroid/webkit/WebView;", u"Landroid/view/View;"},
        {u"Landroid/view/ViewGroup;", u"Landroid/view/View;"},
        {u"Landroid/view/SurfaceView;", u"Landroid/view/View;"},
        {u"Landroid/view/TextureView;", u"Landroid/view/View;"},
        {u"Landroid/view/ViewStub;", u"Landroid/view/View;"},
        {u"Landroid/opengl/GLSurfaceView;", u"Landroid/view/SurfaceView;"},
        {u"Landroid/widget/TextView;", u"Landroid/view/View;"},
        {u"Landroid/widget/Button;", u"Landroid/widget/TextView;"},
        {u"Landroid/widget/EditText;", u"Landroid/widget/TextView;"},
        {u"Landroid/widget/CompoundButton;", u"Landroid/widget/Button;"},
        {u"Landroid/widget/CheckBox;", u"Landroid/widget/CompoundButton;"},
        {u"Landroid/widget/ToggleButton;", u"Landroid/widget/CompoundButton;"},
        {u"Landroid/widget/Switch;", u"Landroid/widget/CompoundButton;"},
        {u"Landroid/widget/RadioButton;", u"Landroid/widget/CompoundButton;"},
        {u"Landroid/widget/ImageView;", u"Landroid/view/View;"},
        {u"Landroid/widget/ImageButton;", u"Landroid/widget/ImageView;"},
        {u"Landroid/widget/ProgressBar;", u"Landroid/view/View;"},
        {u"Landroid/widget/AbsSeekBar;", u"Landroid/widget/ProgressBar;"},
        {u"Landroid/widget/SeekBar;", u"Landroid/widget/AbsSeekBar;"},
        {u"Landroid/widget/LinearLayout;", u"Landroid/view/ViewGroup;"},
        {u"Landroid/widget/FrameLayout;", u"Landroid/view/ViewGroup;"},
        {u"Landroid/widget/RelativeLayout;", u"Landroid/view/ViewGroup;"},
        {u"Landroid/widget/TableLayout;", u"Landroid/widget/LinearLayout;"},
        {u"Landroid/widget/TableRow;", u"Landroid/widget/LinearLayout;"},
        {u"Landroid/widget/RadioGroup;", u"Landroid/widget/LinearLayout;"},
        {u"Landroid/widget/ScrollView;", u"Landroid/widget/FrameLayout;"},
        {u"Landroid/widget/HorizontalScrollView;", u"Landroid/widget/FrameLayout;"},
        {u"Landroid/widget/GridLayout;", u"Landroid/view/ViewGroup;"},
        {u"Landroid/widget/AdapterView;", u"Landroid/view/ViewGroup;"},
        {u"Landroid/widget/AbsListView;", u"Landroid/widget/AdapterView;"},
        {u"Landroid/widget/ListView;", u"Landroid/widget/AbsListView;"},
        {u"Landroid/widget/GridView;", u"Landroid/widget/AbsListView;"},
        {u"Landroid/widget/AbsSpinner;", u"Landroid/widget/AdapterView;"},
        {u"Landroid/widget/Spinner;", u"Landroid/widget/AbsSpinner;"},
        {u"Landroid/widget/RelativeLayout$LayoutParams;", u"Landroid/view/ViewGroup$MarginLayoutParams;"},
        {u"Landroid/graphics/drawable/BitmapDrawable;", u"Landroid/graphics/drawable/Drawable;"},
        {u"Landroid/graphics/drawable/StateListDrawable;", u"Landroid/graphics/drawable/Drawable;"},
        {u"Landroid/graphics/drawable/GradientDrawable;", u"Landroid/graphics/drawable/Drawable;"},
        {u"Landroid/graphics/drawable/NinePatchDrawable;", u"Landroid/graphics/drawable/Drawable;"},
        {u"Landroid/content/res/Resources$NotFoundException;", u"Ljava/lang/RuntimeException;"},
        {u"Landroid/view/InflateException;", u"Ljava/lang/RuntimeException;"},
        {u"Landroid/view/animation/DecelerateInterpolator;", u"Landroid/view/animation/Interpolator;"},
        {u"Landroid/view/animation/AccelerateInterpolator;", u"Landroid/view/animation/Interpolator;"},
        {u"Landroid/view/animation/AccelerateDecelerateInterpolator;", u"Landroid/view/animation/Interpolator;"},
        {u"Landroid/view/animation/LinearInterpolator;", u"Landroid/view/animation/Interpolator;"},
        {u"Landroid/view/animation/Interpolator;", u"Landroid/animation/TimeInterpolator;"},
    };
    if (to == u"Ljava/lang/Comparable;") {
        if (from == u"Ljava/lang/String;" || from == u"Ljava/lang/Integer;" || from == u"Ljava/lang/Long;" ||
            from == u"Ljava/lang/Float;" || from == u"Ljava/lang/Double;" || from == u"Ljava/lang/Short;" ||
            from == u"Ljava/lang/Byte;" || from == u"Ljava/lang/Character;" || from == u"Ljava/lang/Boolean;" ||
            from == u"Ljava/lang/Enum;" || from == u"Ljava/math/BigInteger;" || from == u"Ljava/math/BigDecimal;" ||
            from == u"Ljava/util/Date;" || from == u"Ljava/io/File;" || from == u"Ljava/util/UUID;" ||
            assignable(from, u"Ljava/lang/Enum;"))
            return true;
    }
    if (to == u"Ljava/io/Serializable;") {
        static const std::set<std::u16string_view> kSaved{u"Ljava/lang/String;", u"Ljava/lang/StringBuilder;", u"Ljava/lang/StringBuffer;", u"Ljava/lang/Boolean;",
            u"Ljava/lang/Character;", u"Ljava/lang/Byte;", u"Ljava/lang/Short;", u"Ljava/lang/Integer;", u"Ljava/lang/Long;", u"Ljava/lang/Float;",
            u"Ljava/lang/Double;", u"Ljava/lang/Number;", u"Ljava/lang/Enum;", u"Ljava/lang/Class;", u"Ljava/lang/Throwable;", u"Ljava/util/UUID;", u"Ljava/io/File;", u"Ljava/util/Locale;"};
        if (kSaved.contains(from) || assignable(from, u"Ljava/lang/Throwable;") || assignable(from, u"Ljava/lang/Enum;")) return true;
    }
    if (to == u"Ljava/lang/Cloneable;" || to == u"Ljava/io/Serializable;") {
        if (from == u"Ljava/util/ArrayList;" || from == u"Ljava/util/LinkedList;" ||
            from == u"Ljava/util/Vector;" || from == u"Ljava/util/Stack;" ||
            from == u"Ljava/util/concurrent/CopyOnWriteArrayList;" ||
            from == u"Ljava/util/HashMap;" || from == u"Ljava/util/LinkedHashMap;" ||
            from == u"Ljava/util/TreeMap;" || from == u"Ljava/util/HashSet;" ||
            from == u"Ljava/util/LinkedHashSet;" || from == u"Ljava/util/ArrayDeque;" ||
            from == u"Ljava/util/Hashtable;" || from == u"Ljava/util/Properties;")
            return true;
    }
    if (from == u"Ljava/util/regex/Matcher;") return to == u"Ljava/util/regex/MatchResult;";
    if (from == u"Ljava/util/Properties;" && (to == u"Ljava/util/Hashtable;" || to == u"Ljava/util/Map;")) return true;
    if (from == u"Landroid/content/res/XmlBlock$Parser;" || from == u"Landroid/content/res/XmlResourceParser;")
        return to == u"Landroid/content/res/XmlResourceParser;" || to == u"Lorg/xmlpull/v1/XmlPullParser;" || to == u"Landroid/util/AttributeSet;" || to == u"Ljava/lang/AutoCloseable;";
    if (to == u"Landroid/graphics/drawable/Drawable$Callback;" && (from == u"Landroid/view/View;" || assignable(from, u"Landroid/view/View;"))) return true;
    if ((to == u"Landroid/view/ViewParent;" || to == u"Landroid/view/ViewManager;") &&
        (from == u"Landroid/view/ViewGroup;" || assignable(from, u"Landroid/view/ViewGroup;")))
        return true;   // a class of the DEX can be one too (classAssignable_)
    if (to == u"Landroid/view/Window$Callback;" && (from == u"Landroid/app/Activity;" || assignable(from, u"Landroid/app/Activity;"))) return true;
    if (to == u"Ljava/io/DataInput;" && (from == u"Ljava/io/DataInputStream;" || from == u"Ljava/io/RandomAccessFile;" || from == u"Ljava/io/ObjectInputStream;")) return true;
    if (to == u"Ljava/io/DataOutput;" && (from == u"Ljava/io/DataOutputStream;" || from == u"Ljava/io/RandomAccessFile;" || from == u"Ljava/io/ObjectOutputStream;")) return true;
    if (to == u"Ljava/io/Closeable;" || to == u"Ljava/lang/AutoCloseable;") {
        if (from == u"Ljava/io/InputStream;" || from == u"Ljava/io/OutputStream;" ||
            from == u"Ljava/io/Reader;" || from == u"Ljava/io/Writer;" ||
            from == u"Ljava/io/DataInputStream;" || from == u"Ljava/io/DataOutputStream;" ||
            from == u"Ljava/io/BufferedInputStream;" || from == u"Ljava/io/BufferedOutputStream;" ||
            from == u"Ljava/io/FileInputStream;" || from == u"Ljava/io/FileOutputStream;" ||
            from == u"Ljava/io/ByteArrayInputStream;" || from == u"Ljava/io/ByteArrayOutputStream;" ||
            from == u"Ljava/io/RandomAccessFile;")
            return true;
    }
    std::u16string type(from);
    for (int depth = 0; depth < 64; ++depth) {
        if (const auto parent = parents.find(type); parent != parents.end()) type = parent->second;
        else if (std::u16string above = hostParents_ ? hostParents_(type) : std::u16string(); !above.empty()) type = std::move(above);
        else break;
        if (type == to) return true;
    }
    return classAssignable_ && classAssignable_(from, to);
}

} // namespace Hydrogen::Runtime::Android::Dex
