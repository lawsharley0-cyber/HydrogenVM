// Core java.lang.* classes for Dalvik execution (wrappers, String, StringBuilder, System, Runtime, Enum, Throwable).
#pragma once
#include "runtime/android/dex/Heap.hpp"
#include "runtime/android/dex/Interpreter.hpp"
#include "runtime/android/dex/JavaText.hpp"

#include <array>
#include <atomic>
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
    void setMillisOf(std::function<std::optional<int64_t>(uint32_t)> millisOf) { millisOf_ = std::move(millisOf); }   // of a Date or a Calendar
    static std::span<const std::pair<std::u16string_view, std::u16string_view>> systemProperties();
    // The whole signature of one of these classes' methods, for reflection: "(I" gives "(I)Ljava/lang/String;". Empty if not known.
    static std::u16string signatureOf(std::u16string_view owner, std::u16string_view name, std::u16string_view params);
    void madeHere(uint32_t throwable, uint32_t message);   // remembers the methods that run now
    std::vector<Place> placesOf(uint32_t throwable);
    void setHashOf(std::function<int32_t(uint32_t)> hashOf) { hashOf_ = std::move(hashOf); }
    void setCharsetOf(std::function<std::string(uint32_t, bool)> charsetOf) { charsetOf_ = std::move(charsetOf); }   // a Charset's name, or the one that a String (true) means
    void setLanguageOf(std::function<std::string(uint32_t)> languageOf) { languageOf_ = std::move(languageOf); }   // of a Locale
    // An Integer, a Boolean and so on, as valueOf() gives it.
    uint32_t box(Heap& heap, std::u16string_view type, uint64_t bits);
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
        std::vector<Place> places;   // where it was made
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
    static std::optional<uint64_t> boxedValue(const Heap& heap, uint32_t reference);
    JavaText::Argument argument(Heap& heap, uint32_t object);

    std::u16string plainTextLocked(Heap& heap, uint32_t reference);
    std::function<std::u16string(uint32_t)> textOf_;
    std::mutex mutex_;
    std::function<int32_t(uint32_t)> hashOf_;
    std::function<std::string(uint32_t, bool)> charsetOf_;
    std::string charsetIn(std::u16string_view signature, Value last) const;
    std::function<std::optional<int64_t>(uint32_t)> millisOf_;
    std::function<std::string(uint32_t)> languageOf_;
    std::array<std::atomic<uint32_t>, 6 * 256> small_{};   // the boxes of -128 to 127, by kind
    std::unordered_map<uint32_t, std::u16string> builders_;
    std::unordered_map<uint32_t, EnumData> enums_;
    std::unordered_map<uint32_t, ThrowableData> throwables_;
    int64_t (*nowNs_)() = nullptr;
    uint32_t runtimeSingleton_ = 0;
};

} // namespace Hydrogen::Runtime::Android::Dex
