// Core java.lang.* classes for Dalvik execution (wrappers, String, StringBuilder, System, Runtime, Enum, Throwable).
#pragma once
#include "runtime/android/dex/Heap.hpp"

#include <functional>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Hydrogen::Runtime::Android::Dex {

class CoreLang {
public:
    static bool hasClass(std::u16string_view descriptor);

    std::optional<Value> invoke(Heap& heap, std::u16string_view owner, std::u16string_view name,
                                std::u16string_view signature, bool isStatic,
                                std::span<const Value> args);

    // Optional formatting helper for Object.toString / StringBuilder.append(Object).
    // What String.valueOf(object) answers: the object's own toString(), through setTextOf's function.
    std::u16string formatObject(Heap& heap, uint32_t reference);
    // The same without asking the object: Object's and Enum's own toString().
    std::u16string plainText(Heap& heap, uint32_t reference);
    void setTextOf(std::function<std::u16string(uint32_t)> textOf) { textOf_ = std::move(textOf); }
    bool sameBoxed(Heap& heap, uint32_t lhs, uint32_t rhs);
    std::optional<uint64_t> boxedBits(uint32_t object);   // what an Integer, a Boolean ... holds
    std::optional<Value> staticField(Heap& heap, std::u16string_view owner,
                                     std::u16string_view name, std::u16string_view sig);
    void setBuilderText(uint32_t reference, std::u16string text);
    // Where System.currentTimeMillis() finds the date, ns since 1970. Left alone: the phone's own.
    void setClock(int64_t (*nowNs)()) { nowNs_ = nowNs; }

private:
    struct EnumData {
        uint32_t nameRef = 0;
        int32_t ordinal = 0;
    };
    struct ThrowableData {
        uint32_t messageRef = 0;
        uint32_t causeRef = 0;
        bool causeSet = false;
    };

    std::optional<Value> boxedMethod(Heap& heap, std::u16string_view owner, std::u16string_view name,
                                     std::u16string_view signature, bool isStatic,
                                     std::span<const Value> args);
    std::optional<Value> stringMethod(Heap& heap, std::u16string_view name,
                                      std::u16string_view signature, bool isStatic,
                                      std::span<const Value> args);
    std::optional<Value> builderMethod(Heap& heap, std::u16string_view name,
                                       std::u16string_view signature, std::span<const Value> args);
    std::optional<Value> systemMethod(Heap& heap, std::u16string_view name,
                                      std::u16string_view signature, bool isStatic,
                                      std::span<const Value> args);
    std::optional<Value> enumMethod(Heap& heap, std::u16string_view name,
                                    std::u16string_view signature, std::span<const Value> args);
    std::optional<Value> throwableMethod(Heap& heap, std::u16string_view name,
                                         std::u16string_view signature, std::span<const Value> args);

    std::u16string charSequenceText(Heap& heap, uint32_t reference);
    std::optional<uint64_t> boxedValueLocked(uint32_t reference) const;

    std::u16string plainTextLocked(Heap& heap, uint32_t reference);
    std::function<std::u16string(uint32_t)> textOf_;
    std::mutex mutex_;
    std::unordered_map<uint32_t, uint64_t> boxed_;
    std::unordered_map<uint32_t, std::u16string> builders_;
    std::unordered_map<uint32_t, EnumData> enums_;
    std::unordered_map<uint32_t, ThrowableData> throwables_;
    int64_t (*nowNs_)() = nullptr;
    uint32_t runtimeSingleton_ = 0;
    uint32_t boolTrue_ = 0;
    uint32_t boolFalse_ = 0;
};

} // namespace Hydrogen::Runtime::Android::Dex
