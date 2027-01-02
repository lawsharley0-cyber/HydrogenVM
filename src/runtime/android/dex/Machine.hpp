// A linked set of DEX classes sharing one object arena.
#pragma once

#include "runtime/android/dex/Interpreter.hpp"

namespace Hydrogen::Runtime::Android::Dex {

class Machine {
public:
    using Scheduler = std::function<bool(std::function<void()>)>;
    using Boundary = std::function<std::optional<Value>(std::u16string_view, std::u16string_view,
                                                         std::u16string_view, bool, bool, std::span<const Value>)>;
    struct Host {
        Boundary call;
        std::function<bool(std::u16string_view)> hasClass;
        std::function<std::optional<Value>(std::u16string_view, std::u16string_view, std::u16string_view,
                                          std::optional<uint32_t>, std::optional<Value>)> field;
        // A platform method that nothing answers: what to go on with, or nothing to raise NoSuchMethodError. Asked last,
        // when every class that could have it was tried.
        std::function<std::optional<Value>(std::u16string_view, std::u16string_view, std::u16string_view,
                                          bool, std::span<const Value>)> missing;
        // For the log: a class that is there has no such method.
        std::function<void(std::u16string_view, std::u16string_view, std::u16string_view)> unresolved;
        std::function<void(uint32_t, const std::u16string&)> raised;   // an exception object that no code of the game made
        std::function<void()> checkMonitorStop;
        // Object.wait on a thread that also has to drive other work (Arena's waitPump).
        std::function<bool()> waitPump;
    };
    explicit Machine(std::shared_ptr<ClassPath> classPath, Scheduler scheduler = {}, Host host = {});
    ~Machine();
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;

    Execution callStatic(std::u16string_view type, std::u16string_view name,
                         std::u16string_view signature, std::span<const Value> args = {},
                         uint64_t instructionLimit = 0);   // 0: as long as it takes, as with callInstance
    uint32_t clone(uint32_t object);   // Object.clone(): another object with the same in its fields or elements
    bool hasConstructor(std::u16string_view type);   // of Android's own library, and one without arguments
    bool hasMethod(std::u16string_view type, std::u16string_view name, std::u16string_view signature, bool isStatic);
    Execution callInstance(std::u16string_view type, std::u16string_view name,
                           std::u16string_view signature, std::span<const Value> args, bool nonvirtual);
    // As a game's code calls it: the receiver (the first argument) may also be one of the host's objects.
    Execution send(std::u16string_view owner, std::u16string_view name, std::u16string_view signature, std::span<const Value> args);
    struct ClassInfo {
        std::u16string name;
        std::u16string superName;
        uint32_t flags = 0;
        bool defined = false;
        std::u16string genericSignature;
        std::vector<std::u16string> interfaces;
    };
    struct FieldInfo {
        std::u16string name;
        std::u16string type;
        uint32_t flags = 0;
    };
    uint32_t classMirror(std::u16string_view type);
    std::optional<std::u16string> classMirrorType(uint32_t reference) const;
    ClassInfo classInfo(std::u16string_view type);
    // Whether the class has this annotation, its own or one that it inherits.
    bool annotated(std::u16string_view type, std::u16string_view with);
    bool annotated(std::u16string_view type, std::u16string_view name, std::u16string_view signature, std::u16string_view with);   // a method or a field
    // What a field or a method (`signature`: its type) says about generic types; empty if nothing.
    std::u16string genericSignature(std::u16string_view type, std::u16string_view name, std::u16string_view signature);
    std::vector<FieldInfo> declaredFields(std::u16string_view type);
    std::vector<FieldInfo> declaredMethods(std::u16string_view type);   // `type` is the signature; constructors are <init>
    bool isAssignable(std::u16string_view from, std::u16string_view to);
    // Only the constructor without arguments of `from`, a class above `type`, runs (it isn't called for one outside the DEX).
    Execution make(std::u16string_view type, std::u16string_view from);
    Execution instantiate(std::u16string_view type, std::u16string_view ctorSig,
                          std::span<const Value> ctorArgs);
    Execution readField(std::u16string_view type, std::u16string_view name, uint32_t receiver);
    Execution writeField(std::u16string_view type, std::u16string_view name, uint32_t receiver, Value value);
    Heap& heap();
    // sun.misc.Unsafe, which Android's own java.util.concurrent is built on: a field has a number instead of a name, an
    // element of an array its place in bytes. None if there's no such field, or nothing of ours is there.
    std::optional<int64_t> fieldNumber(std::u16string_view type, std::u16string_view name);
    static int32_t elementSize(std::u16string_view arrayType);
    std::optional<Value> valueAt(uint32_t object, int64_t at);
    bool setValueAt(uint32_t object, int64_t at, Value value);
    std::optional<bool> swapValueAt(uint32_t object, int64_t at, Value expected, Value next);
    // Every number that the game's own classes and arrays keep: the object (0: the class itself), its name there, its type
    // (B C S I J F D) and its value. Nothing else of the machine may be used in between.
    using NumberVisit = std::function<void(uint32_t object, const std::u16string& name, char16_t type, Value& value)>;
    void numbers(const NumberVisit& visit);
    void number(uint32_t object, const std::u16string& name, const NumberVisit& visit);   // just this one, if it's there

private:
    struct State;
    std::shared_ptr<State> state_;
};

} // namespace Hydrogen::Runtime::Android::Dex
