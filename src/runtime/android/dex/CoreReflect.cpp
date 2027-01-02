#include "runtime/android/dex/CoreReflect.hpp"
#include <algorithm>
#include <bit>
#include <set>
#include <vector>

namespace Hydrogen::Runtime::Android::Dex {
namespace {

using Member = CoreReflect::Member;
constexpr std::u16string_view kMethod = u"Ljava/lang/reflect/Method;", kField = u"Ljava/lang/reflect/Field;", kConstructor = u"Ljava/lang/reflect/Constructor;";

struct Primitive { char16_t letter; std::u16string_view box, word; };
constexpr Primitive kPrimitives[] = {
    {u'Z', u"Ljava/lang/Boolean;", u"Boolean"}, {u'B', u"Ljava/lang/Byte;", u"Byte"}, {u'C', u"Ljava/lang/Character;", u"Char"}, {u'S', u"Ljava/lang/Short;", u"Short"},
    {u'I', u"Ljava/lang/Integer;", u"Int"}, {u'J', u"Ljava/lang/Long;", u"Long"}, {u'F', u"Ljava/lang/Float;", u"Float"}, {u'D', u"Ljava/lang/Double;", u"Double"}};

uint32_t refOf(const Value& value) { return uint32_t(value.bits); }
Value reference(uint32_t ref) { return {ValueKind::Reference, ref}; }
Value word(uint32_t bits) { return {ValueKind::Word, bits}; }
ValueKind kindOf(char16_t type) {
    return type == u'V' ? ValueKind::Void : type == u'J' || type == u'D' ? ValueKind::Wide : type == u'L' || type == u'[' ? ValueKind::Reference : ValueKind::Word;
}
[[noreturn]] void fail(const char16_t* type) { throw JavaException{type}; }
constexpr const char16_t* kNull = u"Ljava/lang/NullPointerException;";
constexpr const char16_t* kIllegal = u"Ljava/lang/IllegalArgumentException;";

// A number given where another type is wanted: an int may become a long, and not the other way.
uint64_t widened(char16_t from, uint64_t bits, char16_t to) {
    if (from == to) return bits;
    static constexpr std::u16string_view kOrder = u"BSIJFD";
    const auto target = kOrder.find(to), source = from == u'C' ? kOrder.find(u'S') : kOrder.find(from);
    if (target == kOrder.npos || source == kOrder.npos || target <= source) fail(kIllegal);
    if (from == u'F') return std::bit_cast<uint64_t>(double(std::bit_cast<float>(uint32_t(bits))));
    const int64_t number = from == u'J' ? int64_t(bits) : int64_t(int32_t(bits));
    if (to == u'D') return std::bit_cast<uint64_t>(double(number));
    if (to == u'F') return std::bit_cast<uint32_t>(float(number));
    return to == u'J' ? uint64_t(number) : uint64_t(uint32_t(number));
}

std::vector<std::u16string> parameters(std::u16string_view signature) {
    std::vector<std::u16string> types;
    for (size_t at = 1; at < signature.size() && signature[at] != u')';) {
        size_t end = at;
        while (signature[end] == u'[') ++end;
        end = signature[end] == u'L' ? signature.find(u';', end) + 1 : end + 1;
        types.emplace_back(signature.substr(at, end - at));
        at = end;
    }
    return types;
}

// The way people write a type: java.lang.String[], int.
std::u16string readable(std::u16string_view type) {
    size_t depth = 0;
    while (type.starts_with(u'[')) { type.remove_prefix(1); ++depth; }
    std::u16string out;
    if (type.starts_with(u'L')) {
        out = type.substr(1, type.size() - 2);
        std::replace(out.begin(), out.end(), u'/', u'.');
    } else if (type == u"V") out = u"void";
    else if (type == u"I") out = u"int";
    else for (const auto& p : kPrimitives) if (type[0] == p.letter) { out = p.word; out[0] += 32; }
    while (depth--) out += u"[]";
    return out;
}

struct Call {
    Machine& machine;
    CoreLang& lang;
    const CoreReflect::Outside& outside;
    Heap& heap = machine.heap();

    std::u16string typeOfClass(const Value& value) const {
        if (!refOf(value)) fail(kNull);
        const auto type = machine.classMirrorType(refOf(value));
        if (!type) fail(kIllegal);
        return *type;
    }
    Value mirror(std::u16string_view type) const { return reference(machine.classMirror(type)); }
    Value mirrors(const std::vector<std::u16string>& types) const {
        const uint32_t array = heap.array(u"[Ljava/lang/Class;", int32_t(types.size()));
        for (size_t i = 0; i < types.size(); ++i) heap.setElement(array, int32_t(i), mirror(types[i]));
        return reference(array);
    }
    Value text(std::u16string text) const { return reference(heap.newString(std::move(text))); }

    [[noreturn]] void missing(std::u16string_view type, const std::u16string& what) const {
        const Value message = text(what);
        if (machine.classInfo(type).defined) {
            const auto made = machine.instantiate(type, u"(Ljava/lang/String;)V", std::span(&message, 1));
            if (const auto* value = std::get_if<Value>(&made)) throw JavaException{std::u16string(type), refOf(*value)};
        }
        const Value made[] = {reference(heap.object(std::u16string(type))), message};
        lang.invoke(heap, type, u"<init>", u"(Ljava/lang/String;)V", false, made);
        throw JavaException{std::u16string(type), refOf(made[0])};
    }

    Value boxed(char16_t type, const Value& value) const {
        for (const auto& p : kPrimitives) if (p.letter == type) return reference(lang.box(heap, p.box, value.bits));
        return type == u'V' ? reference(0) : value;
    }
    // An object as the value that a field or a parameter of this type takes.
    Value unboxed(std::u16string_view type, const Value& value) const {
        if (kindOf(type[0]) == ValueKind::Reference) {
            if (refOf(value) && !machine.isAssignable(heap.typeOf(refOf(value)), type)) fail(kIllegal);
            return value;
        }
        if (!refOf(value)) fail(kIllegal);
        const auto& box = heap.typeOf(refOf(value));
        for (const auto& p : kPrimitives) if (p.box == box) return {kindOf(type[0]), widened(p.letter, heap.held(refOf(value)), type[0])};
        fail(kIllegal);
    }
    std::vector<Value> unboxed(std::u16string_view signature, uint32_t array) const {
        const auto types = parameters(signature);
        if ((array ? heap.length(array) : 0) != types.size()) fail(kIllegal);
        std::vector<Value> out;
        for (size_t i = 0; i < types.size(); ++i) out.push_back(unboxed(types[i], heap.element(array, int32_t(i))));
        return out;
    }
    std::u16string parameterText(const Value& array) const {
        std::u16string out = u"(";
        if (refOf(array)) for (uint32_t i = 0; i < heap.length(refOf(array)); ++i) out += typeOfClass(heap.element(refOf(array), int32_t(i)));
        return out + u")";
    }

    // The classes to look through: this one and, for public members, all above it and their interfaces.
    std::vector<std::u16string> family(const std::u16string& type, bool declared) const {
        std::vector<std::u16string> all{type};
        if (declared) return all;
        for (size_t i = 0; i < all.size(); ++i) {
            const auto info = machine.classInfo(all[i]);
            if (!info.defined) continue;
            auto next = info.interfaces;
            if (!info.superName.empty()) next.insert(next.begin(), info.superName);
            for (auto& one : next) if (std::find(all.begin(), all.end(), one) == all.end()) all.push_back(one);
        }
        return all;
    }

    std::optional<Member> findMethod(const std::u16string& type, const std::u16string& name, const std::u16string& params, bool declared) const {
        for (const auto& owner : family(type, declared)) {
            if (!machine.classInfo(owner).defined) {
                if (auto signature = outside.method(owner, name, params); !signature.empty()) return Member{owner, name, std::move(signature), 1};
                continue;
            }
            std::optional<Member> best;
            for (const auto& m : machine.declaredMethods(owner))
                if (m.name == name && m.type.starts_with(params) && (declared || m.flags & 1) && (!best || best->flags & 0x1000)) best = Member{owner, m.name, m.type, m.flags & 0xFFFF};
            if (best) return best;
        }
        return std::nullopt;
    }
    std::optional<Member> findField(const std::u16string& type, const std::u16string& name, bool declared) const {
        for (const auto& owner : family(type, declared)) {
            if (!machine.classInfo(owner).defined) {
                if (const auto value = outside.staticField(owner, name))
                    return Member{owner, name, value->kind == ValueKind::Reference ? (refOf(*value) ? heap.typeOf(refOf(*value)) : u"Ljava/lang/Object;") : u"I", 9};
                continue;
            }
            for (const auto& f : machine.declaredFields(owner)) if (f.name == name && (declared || f.flags & 1)) return Member{owner, f.name, f.type, f.flags & 0xFFFF};
        }
        return std::nullopt;
    }
    Value list(std::u16string_view kind, const std::vector<Member>& members) const {
        const uint32_t array = heap.array(u"[" + std::u16string(kind), int32_t(members.size()));
        for (size_t i = 0; i < members.size(); ++i) heap.setElement(array, int32_t(i), reference(outside.make(kind, members[i])));
        return reference(array);
    }

    std::optional<Value> ofClass(std::u16string_view name, std::span<const Value> args) const {
        const bool declared = name.starts_with(u"getDeclared");
        const auto what = name.substr(declared ? 11 : 3);
        static constexpr std::u16string_view kKnown[] = {u"Method", u"Methods", u"Field", u"Fields", u"Constructor", u"Constructors"};
        if (!name.starts_with(u"get") || std::ranges::find(kKnown, what) == std::end(kKnown) || args.empty()) return std::nullopt;
        const auto type = typeOfClass(args[0]);
        if (what == u"Method" || what == u"Field") {
            if (args.size() < 2 || !refOf(args[1])) fail(kNull);
            const std::u16string wanted = heap.string(refOf(args[1]));
            if (what == u"Field") {
                if (const auto found = findField(type, wanted, declared)) return reference(outside.make(kField, *found));
                missing(u"Ljava/lang/NoSuchFieldException;", wanted);
            }
            const auto params = parameterText(args.size() > 2 ? args[2] : reference(0));
            if (!wanted.starts_with(u'<'))
                if (const auto found = findMethod(type, wanted, params, declared)) return reference(outside.make(kMethod, *found));
            missing(u"Ljava/lang/NoSuchMethodException;", wanted + u" " + params);
        }
        if (what == u"Constructor") {
            const auto params = parameterText(args.size() > 1 ? args[1] : reference(0));
            auto found = findMethod(type, u"<init>", params, true);
            if (!found && params == u"()" && !machine.classInfo(type).defined) found = Member{type, u"<init>", u"()V", 1};
            if (found && (declared || found->flags & 1)) return reference(outside.make(kConstructor, *found));
            missing(u"Ljava/lang/NoSuchMethodException;", u"<init> " + params);
        }
        std::vector<Member> all;
        std::set<std::u16string> seen;
        for (const auto& owner : family(type, declared || what == u"Constructors"))
            for (const auto& m : what == u"Fields" ? machine.declaredFields(owner) : machine.declaredMethods(owner)) {
                if (!declared && !(m.flags & 1)) continue;
                if (what != u"Fields" && (m.name == u"<clinit>" || (m.name == u"<init>") != (what == u"Constructors"))) continue;
                if (what == u"Methods" && !seen.insert(m.name + m.type).second) continue;   // overridden further down
                all.push_back({owner, m.name, m.type, m.flags & 0xFFFF});
            }
        return list(what == u"Fields" ? kField : what == u"Methods" ? kMethod : kConstructor, all);
    }

    Value result(const Execution& execution) const {
        if (const auto* value = std::get_if<Value>(&execution)) return *value;
        // What the method itself throws comes out wrapped in another exception.
        const auto& raised = std::get<JavaException>(execution);
        const std::u16string type = u"Ljava/lang/reflect/InvocationTargetException;";
        const Value made[] = {reference(heap.object(type)), reference(raised.reference ? raised.reference : heap.object(raised.type))};
        lang.invoke(heap, type, u"<init>", u"(Ljava/lang/Throwable;)V", false, made);
        throw JavaException{type, refOf(made[0])};
    }
    Execution run(const Member& member, std::span<const Value> args) const {
        try {
            if (const auto value = outside.call(member, args)) return *value;
        } catch (const JavaException& raised) { return raised; }
        return JavaException{u"Ljava/lang/NoSuchMethodError;"};
    }

    Value read(const Member& m, const Value& receiver) const {
        const bool inside = machine.classInfo(m.owner).defined;
        if (!inside) {
            if (const auto value = outside.staticField(m.owner, m.name)) return *value;
            throw JavaException{u"Ljava/lang/NoSuchFieldError;"};
        }
        check(m, receiver);
        const auto got = machine.readField(m.owner, m.name, m.isStatic() ? 0 : refOf(receiver));
        if (const auto* raised = std::get_if<JavaException>(&got)) throw *raised;
        return std::get<Value>(got);
    }
    void write(const Member& m, const Value& receiver, const Value& value) const {
        if (!machine.classInfo(m.owner).defined) throw JavaException{u"Ljava/lang/IllegalAccessException;"};
        check(m, receiver);
        const auto done = machine.writeField(m.owner, m.name, m.isStatic() ? 0 : refOf(receiver), value);
        if (const auto* raised = std::get_if<JavaException>(&done)) throw *raised;
    }
    void check(const Member& m, const Value& receiver) const {
        if (m.isStatic()) return;
        if (!refOf(receiver)) fail(kNull);
        if (!machine.isAssignable(heap.typeOf(refOf(receiver)), m.owner)) fail(kIllegal);
    }

    std::optional<Value> ofField(const Member& m, std::u16string_view name, std::span<const Value> args) const {
        if (name.starts_with(u"getGeneric"))
            if (const auto type = outside.generic(m, name)) return type;
        if (name == u"getType" || name == u"getGenericType") return mirror(m.signature);
        if (name == u"isEnumConstant") return word(m.flags & 0x4000 ? 1 : 0);
        if (args.size() < 2) return std::nullopt;
        if (name == u"get") return boxed(m.signature[0], read(m, args[1]));
        if (name == u"set" && args.size() == 3) {
            check(m, args[1]);
            write(m, args[1], unboxed(m.signature, args[2]));
            return Value{ValueKind::Void};
        }
        for (const auto& p : kPrimitives) {
            if (name.size() < 4 || name.substr(3) != p.word) continue;
            if (name.starts_with(u"get")) return Value{kindOf(p.letter), widened(m.signature[0], read(m, args[1]).bits, p.letter)};
            if (name.starts_with(u"set") && args.size() == 3) {
                write(m, args[1], {kindOf(m.signature[0]), widened(p.letter, args[2].bits, m.signature[0])});
                return Value{ValueKind::Void};
            }
        }
        return std::nullopt;
    }

    std::optional<Value> ofMethod(const Member& m, std::u16string_view name, std::span<const Value> args) const {
        if (name.starts_with(u"getGeneric"))
            if (const auto type = outside.generic(m, name)) return type;
        if (name == u"getParameterTypes" || name == u"getGenericParameterTypes") return mirrors(parameters(m.signature));
        if (name == u"getExceptionTypes") return mirrors({});
        if (name == u"isVarArgs") return word(m.flags & 0x80 ? 1 : 0);
        const auto returns = std::u16string_view(m.signature).substr(m.signature.find(u')') + 1);
        if (m.name == u"<init>") {
            if (name != u"newInstance" || args.size() < 2) return std::nullopt;
            if (machine.classInfo(m.owner).flags & 0x400) throw JavaException{u"Ljava/lang/InstantiationException;"};
            auto given = unboxed(m.signature, refOf(args[1]));
            if (machine.classInfo(m.owner).defined) return result(machine.instantiate(m.owner, m.signature, given));
            const Value made = reference(heap.object(m.owner));
            given.insert(given.begin(), made);
            result(run(m, given));
            return made;
        }
        if (name == u"getReturnType" || name == u"getGenericReturnType") return mirror(returns);
        if (name == u"isBridge") return word(m.flags & 0x40 ? 1 : 0);
        if (name != u"invoke" || args.size() < 3) return std::nullopt;
        const bool inside = machine.classInfo(m.owner).defined;
        const bool isStatic = m.isStatic() || (!inside && !refOf(args[1]));
        if (!isStatic) check(m, args[1]);
        auto given = unboxed(m.signature, refOf(args[2]));
        if (!isStatic) given.insert(given.begin(), args[1]);
        Member called = m;
        called.flags = (m.flags & ~8u) | (isStatic ? 8 : 0);
        if (!inside) return boxed(returns[0], result(run(called, given)));
        if (isStatic) return boxed(returns[0], result(machine.callStatic(m.owner, m.name, m.signature, given)));
        // An interface's method on an object of Android's own.
        if (!machine.classInfo(heap.typeOf(refOf(args[1]))).defined) { called.owner = heap.typeOf(refOf(args[1])); return boxed(returns[0], result(run(called, given))); }
        return boxed(returns[0], result(machine.callInstance(m.owner, m.name, m.signature, given, false)));
    }

    std::optional<Value> ofMember(std::u16string_view kind, std::u16string_view name, std::span<const Value> args) const {
        if (args.empty() || !refOf(args[0])) fail(kNull);
        const auto m = outside.read(refOf(args[0]));
        if (!m || m->signature.empty()) return std::nullopt;
        const bool constructor = m->name == u"<init>";
        if (name == u"getName") return text(constructor ? readable(m->owner) : m->name);
        if (name == u"getDeclaringClass") return mirror(m->owner);
        if (name == u"getModifiers") return word(m->flags & 0xFFF);
        if (name == u"isSynthetic") return word(m->flags & 0x1000 ? 1 : 0);
        if (name == u"hashCode") return word(machine.classMirror(m->owner) * 31 + heap.intern(m->name + (constructor ? m->signature : u"")));
        if (name == u"equals" && args.size() == 2) {
            if (!refOf(args[1]) || heap.typeOf(refOf(args[1])) != kind) return word(0);
            const auto other = outside.read(refOf(args[1]));
            return word(other && other->owner == m->owner && other->name == m->name && other->signature == m->signature);
        }
        if (name == u"isAnnotationPresent" && args.size() == 2) {
            const auto with = machine.classMirrorType(refOf(args[1]));
            return word(with && machine.annotated(m->owner, m->name, m->signature, *with));
        }
        if (name == u"toString" || name == u"toGenericString") {
            static constexpr std::pair<uint32_t, std::u16string_view> kWords[] = {{1, u"public "}, {2, u"private "}, {4, u"protected "}, {0x400, u"abstract "}, {8, u"static "}, {0x10, u"final "}, {0x20, u"synchronized "}, {0x100, u"native "}};
            std::u16string out;
            for (const auto& [flag, written] : kWords) if (m->flags & flag) out += written;
            if (kind == kField) return text(out + readable(m->signature) + u" " + readable(m->owner) + u"." + m->name);
            if (!constructor) out += readable(std::u16string_view(m->signature).substr(m->signature.find(u')') + 1)) + u" ";
            out += readable(m->owner) + (constructor ? u"" : u"." + m->name) + u"(";
            bool first = true;
            for (const auto& type : parameters(m->signature)) { out += (first ? u"" : u",") + readable(type); first = false; }
            return text(out + u")");
        }
        return kind == kField ? ofField(*m, name, args) : ofMethod(*m, name, args);
    }
};

} // namespace

std::optional<Value> CoreReflect::invoke(Machine& machine, CoreLang& lang, std::u16string_view owner, std::u16string_view name,
                                         bool isStatic, std::span<const Value> args) {
    if (isStatic) return std::nullopt;
    const Call call{machine, lang, outside_};
    if (owner == u"Ljava/lang/Class;") return call.ofClass(name, args);
    if (owner == kMethod || owner == kField || owner == kConstructor) return call.ofMember(owner, name, args);
    return std::nullopt;
}

} // namespace Hydrogen::Runtime::Android::Dex
