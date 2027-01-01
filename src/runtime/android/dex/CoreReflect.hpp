#pragma once
// java.lang.reflect: the fields, methods and constructors of a class, found and used by name while the game runs.
#include "runtime/android/dex/CoreLang.hpp"
#include "runtime/android/dex/Machine.hpp"
#include <functional>
#include <optional>
#include <span>
#include <string>

namespace Hydrogen::Runtime::Android::Dex {

class CoreReflect {
public:
    // What a Method, Constructor or Field object stands for.
    struct Member {
        std::u16string owner;       // Lcom/game/Level;
        std::u16string name;        // <init> for a constructor
        std::u16string signature;   // (I)V, or a field's type
        uint32_t flags = 1;
        bool isStatic() const { return flags & 8; }
    };
    // The objects themselves and the classes that aren't DEX are the bridge's.
    struct Outside {
        std::function<uint32_t(std::u16string_view type, const Member&)> make;
        std::function<std::optional<Member>(uint32_t object)> read;
        // A method of a class that isn't DEX, or of one above it: `params` is "(I". The signature is empty if there's none.
        std::function<std::u16string(std::u16string_view owner, std::u16string_view name, std::u16string_view params)> method;
        std::function<std::optional<Value>(const Member&, std::span<const Value>)> call;
        std::function<std::optional<Value>(const Member&, std::u16string_view asked)> generic;   // getGenericType and so on; empty if nothing is generic there
        std::function<std::optional<Value>(std::u16string_view owner, std::u16string_view name)> staticField;
    };
    void setOutside(Outside outside) { outside_ = std::move(outside); }
    std::optional<Member> read(uint32_t object) const { return outside_.read(object); }
    std::optional<Value> invoke(Machine& machine, CoreLang& lang, std::u16string_view owner, std::u16string_view name,
                                bool isStatic, std::span<const Value> args);

private:
    Outside outside_;
};

} // namespace Hydrogen::Runtime::Android::Dex
