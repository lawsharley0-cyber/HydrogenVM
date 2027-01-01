// Object identities seen by Dalvik code. An object is small, as on a phone (Dalvik's oo/Object.h): its type, its fields or
// elements at their own size, and a lock only once somebody uses it as one. Nothing is freed until tracing GC is available.
#pragma once
#include "runtime/android/dex/DexFile.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <functional>
#include <string>
#include <string_view>

namespace Hydrogen::Runtime::Android::Dex {

struct Value {
    ValueKind kind;
    uint64_t bits = 0;
};
struct JavaException {
    std::u16string type;
    uint32_t reference = 0;
    std::u16string message{};   // for an exception without an object yet
};

// JNI and the interpreter use the same backing once an array crosses the boundary.
struct ArrayBacking {
    std::function<Value(uint32_t)> read;
    std::function<void(uint32_t, Value)> write;
};

class Heap {
public:
    virtual ~Heap() = default;
    virtual uint32_t object(std::u16string type) = 0;
    virtual uint32_t newString(std::u16string text) = 0;
    virtual uint32_t intern(std::u16string text) = 0;
    virtual uint32_t array(std::u16string type, int32_t length) = 0;
    // The same place for every object of a type, for as long as the heap is there. A string, too, stays where it is.
    virtual const std::u16string& typeOf(uint32_t reference) const = 0;
    virtual const std::u16string& string(uint32_t reference) const = 0;
    virtual void setString(uint32_t reference, std::u16string text) = 0;
    // The number inside an Integer, a Boolean and so on.
    virtual uint64_t held(uint32_t reference) const = 0;
    virtual void hold(uint32_t reference, uint64_t bits) = 0;
    virtual uint32_t length(uint32_t reference) const = 0;
    virtual Value element(uint32_t reference, int32_t index) const = 0;
    virtual void setElement(uint32_t reference, int32_t index, Value value) = 0;
    virtual void bindArray(uint32_t reference, std::shared_ptr<ArrayBacking> backing, bool copyElements) = 0;
    virtual void enter(uint32_t reference) = 0;
    virtual void leave(uint32_t reference, bool requireOwner = true) = 0;
    virtual void wait(uint32_t reference, int64_t millis, int32_t nanos) = 0;
    virtual void notify(uint32_t reference, bool all) = 0;
    virtual bool holds(uint32_t reference) const = 0;   // whether this thread is in its monitor
    // Gives the flag that Thread.interrupt() sets for the thread that asks: wait() ends with an exception then.
    virtual void setInterrupts(std::function<std::shared_ptr<std::atomic<bool>>()> flag) = 0;
    // The class above one that the host has, or "" (for those that the table in assignable() doesn't know).
    virtual void setHostParents(std::function<std::u16string(std::u16string_view)> above) = 0;
    virtual bool assignable(std::u16string_view from, std::u16string_view to) const = 0;
};

class Arena final : public Heap {
public:
    using ClassAssignable = std::function<bool(std::u16string_view, std::u16string_view)>;
    // waitPump: called by a thread in Object.wait after it has released the monitor and before
    // it sleeps. Returning true means it did work on this thread that may have changed what the
    // waiter is waiting for; wait then returns as a spurious wakeup, which Java allows (callers
    // re-check their condition in a loop). See Machine::Host::waitPump.
    explicit Arena(size_t byteLimit = 128 * 1024 * 1024, ClassAssignable classAssignable = {},
                   std::function<void()> checkMonitorStop = {}, std::function<bool()> waitPump = {});
    ~Arena() override;
    uint32_t object(std::u16string type) override;
    uint32_t newString(std::u16string text) override;
    uint32_t intern(std::u16string text) override;
    uint32_t array(std::u16string type, int32_t length) override;
    const std::u16string& typeOf(uint32_t reference) const override;
    const std::u16string& string(uint32_t reference) const override;
    void setString(uint32_t reference, std::u16string text) override;
    uint32_t length(uint32_t reference) const override;
    Value element(uint32_t reference, int32_t index) const override;
    void setElement(uint32_t reference, int32_t index, Value value) override;
    // Puts `next` there if `expected` is there, as one step. False if something else is.
    bool swapElement(uint32_t reference, int32_t index, Value expected, Value next);
    void bindArray(uint32_t reference, std::shared_ptr<ArrayBacking> backing, bool copyElements) override;
    void enter(uint32_t reference) override;
    void leave(uint32_t reference, bool requireOwner = true) override;
    void wait(uint32_t reference, int64_t millis, int32_t nanos) override;
    bool holds(uint32_t reference) const override;
    void setInterrupts(std::function<std::shared_ptr<std::atomic<bool>>()> flag) override { interrupts_ = std::move(flag); }
    void setHostParents(std::function<std::u16string(std::u16string_view)> above) override { hostParents_ = std::move(above); }
    void notify(uint32_t reference, bool all) override;
    bool assignable(std::u16string_view from, std::u16string_view to) const override;
    // What the machine keeps with a type: its class there, or a mark that there's none.
    struct Type {
        std::u16string name;
        char16_t item = 0;          // of an array: the first letter of what is in it
        ValueKind kind = ValueKind::Void;
        uint8_t width = 0;          // and how many bytes one takes
        mutable std::atomic<void*> linked{nullptr};
    };
    const Type& type(std::u16string_view name);
    const Type& typeInfo(uint32_t reference) const;
    uint32_t object(const Type& type);
    uint32_t array(const Type& type, int32_t length);
    // Is this an object of that type? `name` is one that stays where it is (a File's, or a type's here): the answer is kept.
    bool instance(uint32_t reference, const std::u16string& name) const;
    bool instance(const Type& type, const std::u16string& name) const;
    // The fields of an object that isn't an array: `count` of them, all 0 until one is written.
    uint64_t held(uint32_t reference) const override { return field(reference, 0); }
    void hold(uint32_t reference, uint64_t bits) override { setField(reference, 0, 1, bits); }
    uint64_t field(uint32_t reference, uint32_t place) const;
    void setField(uint32_t reference, uint32_t place, uint32_t count, uint64_t bits);
    bool swapField(uint32_t reference, uint32_t place, uint32_t count, uint64_t expected, uint64_t next);
    void eachWithFields(const std::function<void(uint32_t reference, const Type& type, uint32_t count)>& visit) const;
    // The numbers in the arrays that the game made itself, for Machine::numbers(): (array, type of what is in it, position, value).
    using NumberVisit = std::function<void(uint32_t, char16_t, uint32_t, Value&)>;
    void eachNumber(const NumberVisit& visit);
    void number(uint32_t reference, uint32_t index, const NumberVisit& visit);   // just this one, if it's there

private:
    struct Storage;
    std::unique_ptr<Storage> storage_;
    ClassAssignable classAssignable_;
    std::function<void()> checkMonitorStop_;
    std::function<bool()> waitPump_;
    std::function<std::shared_ptr<std::atomic<bool>>()> interrupts_;
    std::function<std::u16string(std::u16string_view)> hostParents_;
};

} // namespace Hydrogen::Runtime::Android::Dex
