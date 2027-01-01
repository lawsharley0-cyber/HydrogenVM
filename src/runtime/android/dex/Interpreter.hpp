// Register interpreter for Dalvik code items.
#pragma once

#include "runtime/android/dex/DexFile.hpp"
#include "runtime/android/dex/Heap.hpp"

#include <atomic>
#include <span>
#include <variant>

namespace Hydrogen::Runtime::Android::Dex {

using Execution = std::variant<Value, JavaException>;

enum class InvokeKind { Virtual, Super, Direct, Static, Interface };
// A game's code may run for as long as it likes: `endless` begins a new round, after a look at whether the game is to stop.
struct Budget {
    static constexpr uint64_t kRound = 1'000'000;
    uint64_t remaining = kRound;
    unsigned depth = 0;
    bool endless = false;
};

// A file's types and strings in one heap, looked up once.
class Unit {
public:
    Unit(Arena& heap, const File& dex)
        : file(dex), heap_(heap), types_(dex.typeCount()), strings_(dex.stringCount()) {}
    virtual ~Unit() = default;
    const File& file;
    const Arena::Type& type(uint32_t index) {
        const auto& name = file.type(index);
        if (const auto* known = types_[index].load(std::memory_order_acquire)) return *known;
        const auto& type = heap_.type(name);
        types_[index].store(&type, std::memory_order_release);
        return type;
    }
    uint32_t string(uint32_t index) {
        const auto& text = file.string(index);
        if (const uint32_t known = strings_[index].load(std::memory_order_acquire)) return known;
        const uint32_t reference = heap_.intern(text);
        strings_[index].store(reference, std::memory_order_release);
        return reference;
    }

private:
    Arena& heap_;
    std::vector<std::atomic<const Arena::Type*>> types_;
    std::vector<std::atomic<uint32_t>> strings_;
};

// The methods that run in this thread now, the innermost first.
struct Place { const File* file; uint32_t method; };
std::vector<Place> callers(size_t most);

// Services shared by linked interpreter frames.
class Linkage {
public:
    virtual ~Linkage() = default;
    virtual void newRound() {}   // throws if the game is to stop
    virtual void raised(uint32_t exception, const std::u16string& message) { (void)exception; (void)message; }   // an object made here for what an instruction threw
    virtual uint32_t newInstance(const Arena::Type& type, Budget& budget) = 0;
    virtual uint32_t classObject(const std::u16string& type) = 0;
    virtual Value field(Unit& unit, uint32_t index, std::optional<uint32_t> receiver,
                        std::optional<Value> write, Budget& budget) = 0;
    virtual Value invoke(Unit& unit, const EncodedMethod& caller, uint32_t methodIndex,
                         InvokeKind kind, std::span<const Value> args, Budget& budget) = 0;
};

Execution executeLinked(Arena& heap, Linkage* linkage, Unit& unit, const EncodedMethod& method,
                        std::span<const Value> args, Budget& budget);

// Arguments are Java values in declaration order; a nonstatic receiver is first.
// This execution slice covers scalar operations, control flow, arrays, strings, and monitors. Unimplemented
// opcodes raise FormatError; Java exceptions use the separate JavaException result.
Execution execute(Arena& heap, const File& file, const EncodedMethod& method,
                  std::span<const Value> args = {}, uint64_t instructionLimit = 1'000'000);

} // namespace Hydrogen::Runtime::Android::Dex
