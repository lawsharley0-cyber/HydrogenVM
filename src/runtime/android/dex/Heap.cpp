#include "runtime/android/dex/Heap.hpp"
#include "runtime/android/dex/DexFile.hpp"
#include "runtime/GuestClock.hpp"
#include "runtime/Rest.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <list>
#include <map>
#include <mutex>
#include <thread>

namespace Hydrogen::Runtime::Android::Dex {
namespace {

using Clock = GuestClock;

struct MonitorWaiter {
    std::condition_variable condition;
    bool notified = false;
};

struct Object {
    explicit Object(std::u16string descriptor) : type(std::move(descriptor)) {}
    std::u16string type;
    std::u16string text;
    std::vector<Value> elements;
    std::shared_ptr<ArrayBacking> backing;
    std::mutex mutex;
    std::condition_variable available;
    std::list<MonitorWaiter> waiters;
    std::thread::id owner;
    unsigned depth = 0;
};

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

void expectArray(const Object& object) {
    if (!object.type.starts_with(u'[')) throw FormatError("array instruction on non-array");
}

ValueKind elementKind(char16_t element) {
    if (element == u'[' || element == u'L') return ValueKind::Reference;
    if (element == u'D' || element == u'J') return ValueKind::Wide;
    if (std::u16string_view(u"ZBCSIF").find(element) == std::u16string_view::npos)
        throw FormatError("invalid array element type");
    return ValueKind::Word;
}

void bounds(const Object& object, int32_t index) {
    expectArray(object);
    if (index < 0 || uint32_t(index) >= object.elements.size())
        throw JavaException{u"Ljava/lang/ArrayIndexOutOfBoundsException;"};
}

} // namespace

struct Arena::Storage {
    explicit Storage(size_t budget) : available(budget) {}
    size_t available;
    void requireBytes(size_t bytes) const {
        if (bytes > available) throw JavaException{u"Ljava/lang/OutOfMemoryError;"};
    }
    mutable std::mutex mutex;
    std::vector<std::unique_ptr<Object>> objects;
    std::map<std::u16string, uint32_t> interned;

    uint32_t add(std::unique_ptr<Object> object, size_t charge) {
        if (objects.size() >= UINT32_MAX) throw JavaException{u"Ljava/lang/OutOfMemoryError;"};
        objects.push_back(std::move(object));
        available -= charge;
        return uint32_t(objects.size());
    }

    uint32_t addString(std::u16string text, size_t chargedCopies) {
        const auto charge = sizeof(Object) + text.size() * sizeof(char16_t) * chargedCopies;
        requireBytes(charge);
        auto object = std::make_unique<Object>(u"Ljava/lang/String;");
        object->text = std::move(text);
        return add(std::move(object), charge);
    }

    Object& get(uint32_t ref) const {
        if (!ref) throw JavaException{u"Ljava/lang/NullPointerException;"};
        std::lock_guard lock(mutex);
        if (ref > objects.size()) throw FormatError("invalid Dalvik heap reference");
        return *objects[ref - 1];
    }
};

Arena::Arena(size_t byteLimit, ClassAssignable classAssignable, std::function<void()> checkMonitorStop,
             std::function<bool()> waitPump)
    : storage_(std::make_unique<Storage>(byteLimit)), classAssignable_(std::move(classAssignable)),
      checkMonitorStop_(std::move(checkMonitorStop)), waitPump_(std::move(waitPump)) {}
Arena::~Arena() = default;

void Arena::eachNumber(const NumberVisit& visit) {
    std::vector<std::pair<uint32_t, Object*>> arrays;   // an object stays where it is for good
    {
        std::lock_guard lock(storage_->mutex);
        for (size_t i = 0; i < storage_->objects.size(); ++i)
            if (storage_->objects[i]->type.size() == 2) arrays.emplace_back(uint32_t(i + 1), storage_->objects[i].get());
    }
    for (const auto& [reference, array] : arrays) {
        std::lock_guard lock(array->mutex);
        if (array->backing) continue;   // it's in the game's memory
        for (size_t at = 0; at < array->elements.size(); ++at) visit(reference, array->type[1], uint32_t(at), array->elements[at]);
    }
}
void Arena::number(uint32_t reference, uint32_t index, const NumberVisit& visit) {
    Object* array = nullptr;
    {
        std::lock_guard lock(storage_->mutex);
        if (reference && reference <= storage_->objects.size()) array = storage_->objects[reference - 1].get();
    }
    if (!array || array->type.size() != 2) return;
    std::lock_guard lock(array->mutex);
    if (!array->backing && index < array->elements.size()) visit(reference, array->type[1], index, array->elements[index]);
}

uint32_t Arena::object(std::u16string type) {
    std::lock_guard lock(storage_->mutex);
    const auto charge = sizeof(Object) + type.size() * sizeof(char16_t);
    storage_->requireBytes(charge);
    return storage_->add(std::make_unique<Object>(std::move(type)), charge);
}

uint32_t Arena::newString(std::u16string text) {
    std::lock_guard lock(storage_->mutex);
    return storage_->addString(std::move(text), 1);
}

uint32_t Arena::intern(std::u16string text) {
    std::lock_guard lock(storage_->mutex);
    if (const auto it = storage_->interned.find(text); it != storage_->interned.end()) return it->second;
    const auto ref = storage_->addString(text, 2);
    storage_->interned.emplace(std::move(text), ref);
    return ref;
}

uint32_t Arena::array(std::u16string type, int32_t length) {
    if (!type.starts_with(u'[') || type.size() < 2) throw FormatError("invalid array descriptor");
    if (length < 0) throw JavaException{u"Ljava/lang/NegativeArraySizeException;"};
    const auto kind = elementKind(type[1]);
    const auto charge = uint64_t(sizeof(Object)) + type.size() * sizeof(char16_t) + uint64_t(length) * sizeof(Value);
    std::lock_guard lock(storage_->mutex);
    if (charge > storage_->available) throw JavaException{u"Ljava/lang/OutOfMemoryError;"};
    auto arr = std::make_unique<Object>(std::move(type));
    try { arr->elements.resize(size_t(length), {kind, 0}); }
    catch (const std::bad_alloc&) { throw JavaException{u"Ljava/lang/OutOfMemoryError;"}; }
    catch (const std::length_error&) { throw JavaException{u"Ljava/lang/OutOfMemoryError;"}; }
    return storage_->add(std::move(arr), size_t(charge));
}

std::u16string Arena::typeOf(uint32_t reference) const { return storage_->get(reference).type; }

std::u16string Arena::string(uint32_t reference) const {
    auto& object = storage_->get(reference);
    if (object.type != u"Ljava/lang/String;") throw FormatError("reference is not a string");
    std::lock_guard lock(object.mutex);
    return object.text;
}

void Arena::setString(uint32_t reference, std::u16string text) {
    auto& object = storage_->get(reference);
    if (object.type != u"Ljava/lang/String;") throw FormatError("reference is not a string");
    std::lock_guard lock(object.mutex);
    object.text = std::move(text);
}

uint32_t Arena::length(uint32_t reference) const {
    const auto& array = storage_->get(reference);
    expectArray(array);
    return uint32_t(array.elements.size());
}

Value Arena::element(uint32_t reference, int32_t index) const {
    auto& array = storage_->get(reference);
    bounds(array, index);
    std::shared_ptr<ArrayBacking> backing;
    {
        std::lock_guard lock(array.mutex);
        backing = array.backing;
        if (!backing) return array.elements[index];
    }
    return backing->read(uint32_t(index));
}

void Arena::setElement(uint32_t reference, int32_t index, Value value) {
    auto& array = storage_->get(reference);
    bounds(array, index);
    const auto element = array.type[1];
    if (value.kind != elementKind(element)) throw FormatError("array value kind disagrees with descriptor");
    switch (element) {
        case u'Z': value.bits &= 1; break;
        case u'B': value.bits = uint32_t(std::bit_cast<int8_t>(uint8_t(value.bits))); break;
        case u'C': value.bits = uint16_t(value.bits); break;
        case u'S': value.bits = uint32_t(std::bit_cast<int16_t>(uint16_t(value.bits))); break;
        case u'[': case u'L':
            if (value.bits && !assignable(typeOf(uint32_t(value.bits)), std::u16string_view(array.type).substr(1)))
                throw JavaException{u"Ljava/lang/ArrayStoreException;"};
            break;
    }
    std::shared_ptr<ArrayBacking> backing;
    {
        std::lock_guard lock(array.mutex);
        backing = array.backing;
        if (!backing) {
            array.elements[index] = value;
            return;
        }
    }
    backing->write(uint32_t(index), value);
}

bool Arena::swapElement(uint32_t reference, int32_t index, Value expected, Value next) {
    auto& array = storage_->get(reference);
    bounds(array, index);
    if (next.kind != elementKind(array.type[1])) throw FormatError("array value kind disagrees with descriptor");
    std::lock_guard lock(array.mutex);
    // Two threads that swap hold the lock here too; plain writes to such an array go to the native side's memory.
    if (array.backing) {
        if (array.backing->read(uint32_t(index)).bits != expected.bits) return false;
        array.backing->write(uint32_t(index), next);
        return true;
    }
    if (array.elements[index].bits != expected.bits) return false;
    array.elements[index] = next;
    return true;
}

void Arena::bindArray(uint32_t reference, std::shared_ptr<ArrayBacking> backing, bool copyElements) {
    auto& array = storage_->get(reference);
    expectArray(array);
    std::lock_guard lock(array.mutex);
    if (array.backing) throw FormatError("array already has shared backing");
    if (copyElements)
        for (uint32_t i = 0; i < array.elements.size(); ++i) backing->write(i, array.elements[i]);
    array.backing = std::move(backing);
}

void Arena::enter(uint32_t reference) {
    auto& object = storage_->get(reference);
    std::unique_lock lock(object.mutex);
    const auto self = std::this_thread::get_id();
    waitForMonitor(object.available, lock, Clock::time_point::max(), checkMonitorStop_,
                   [&] { return object.depth == 0 || object.owner == self; });
    object.owner = self;
    ++object.depth;
}

void Arena::leave(uint32_t reference, bool requireOwner) {
    auto& object = storage_->get(reference);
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

void Arena::wait(uint32_t reference, int64_t millis, int32_t nanos) {
    using namespace std::chrono;
    if (millis < 0 || nanos < 0 || nanos > 999999)
        throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
    auto& object = storage_->get(reference);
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
    bool pumped = false;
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
            waitForMonitor(waiter->condition, lock, deadline, checkMonitorStop_, [&] { return waiter->notified; });
    } catch (...) {
        object.waiters.erase(waiter);
        throw;
    }
    object.waiters.erase(waiter);

    waitForMonitor(object.available, lock, Clock::time_point::max(), checkMonitorStop_,
                   [&] { return object.depth == 0; });
    object.owner = self;
    object.depth = depth;
}

void Arena::notify(uint32_t reference, bool all) {
    auto& object = storage_->get(reference);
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
    if (from.starts_with(u'[')) {
        if ((from == u"Ljava/util/TreeMap;" || from == u"Ljava/util/concurrent/ConcurrentSkipListMap;") && (to == u"Ljava/util/NavigableMap;" || to == u"Ljava/util/SortedMap;")) return true;
    if ((from == u"Ljava/util/TreeSet;" || from == u"Ljava/util/concurrent/ConcurrentSkipListSet;") && (to == u"Ljava/util/NavigableSet;" || to == u"Ljava/util/SortedSet;")) return true;
    if (from == u"Ljava/util/LinkedList;" && (to == u"Ljava/util/Deque;" || to == u"Ljava/util/Queue;")) return true;
    if (to == u"Ljava/lang/Cloneable;" || to == u"Ljava/io/Serializable;") return true;
        if (to.starts_with(u'[') && from.size() > 1 && to.size() > 1 &&
            (from[1] == u'L' || from[1] == u'[') && (to[1] == u'L' || to[1] == u'['))
            return assignable(from.substr(1), to.substr(1));
        return false;
    }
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
        {u"Ljava/util/concurrent/CancellationException;", u"Ljava/lang/IllegalStateException;"},
        {u"Ljava/util/concurrent/ExecutionException;", u"Ljava/lang/Exception;"},
        {u"Ljava/util/concurrent/TimeoutException;", u"Ljava/lang/Exception;"},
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
    if (from == u"Ljava/util/Properties;" && (to == u"Ljava/util/Hashtable;" || to == u"Ljava/util/Map;")) return true;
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
    auto type = from;
    while (true) {
        const auto parent = parents.find(type);
        if (parent == parents.end()) break;
        type = parent->second;
        if (type == to) return true;
    }
    return classAssignable_ && classAssignable_(from, to);
}

} // namespace Hydrogen::Runtime::Android::Dex
