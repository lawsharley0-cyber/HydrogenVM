#include "runtime/android/dex/JniBridge.hpp"
#include "runtime/NumberFinder.hpp"
#include "runtime/android/dex/CoreCollections.hpp"
#include "runtime/android/dex/CoreLang.hpp"
#include "runtime/android/dex/CoreMath.hpp"
#include "runtime/android/dex/CoreRandom.hpp"
#include "runtime/android/dex/CoreRegex.hpp"
#include "runtime/android/dex/GuestScheduler.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <unordered_map>
#include <utility>

namespace Hydrogen::Runtime::Android::Dex {
namespace {

std::u16string fromUtf8(std::string_view text) {
    std::u16string out;
    for (size_t pos = 0; pos < text.size();) {
        const auto first = uint8_t(text[pos++]);
        uint32_t ch = first;
        unsigned count = 0;
        if ((first & 0xe0) == 0xc0) { ch &= 31; count = 1; }
        else if ((first & 0xf0) == 0xe0) { ch &= 15; count = 2; }
        else if ((first & 0xf8) == 0xf0) { ch &= 7; count = 3; }
        else if (first > 127) { out.push_back(0xfffd); continue; }
        for (unsigned n = 0; n < count; ++n) {
            if (pos == text.size() || (uint8_t(text[pos]) & 0xc0) != 0x80) { ch = 0xfffd; break; }
            ch = ch << 6 | (uint8_t(text[pos++]) & 63);
        }
        if (ch > 0x10ffff) ch = 0xfffd;
        if (ch > 0xffff) {
            ch -= 0x10000;
            out.push_back(char16_t(0xd800 + (ch >> 10)));
            ch = 0xdc00 + (ch & 1023);
        }
        out.push_back(char16_t(ch));
    }
    return out;
}

std::string toMutf8(std::u16string_view text) {
    std::string out;
    for (const uint32_t c : text) {
        if (c > 0 && c < 128) out += char(c);
        else if (c < 2048) {
            out += char(0xc0 | (c >> 6));
            out += char(0x80 | (c & 63));
        } else {
            out += char(0xe0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 63));
            out += char(0x80 | (c & 63));
        }
    }
    return out;
}

// float.class and what a field of type float says are one class: "F" to the machine, "float" to JNI and to the game.
constexpr std::pair<char16_t, std::string_view> kPrimitives[] = {
    {u'Z', "boolean"}, {u'B', "byte"}, {u'C', "char"}, {u'S', "short"}, {u'I', "int"},
    {u'J', "long"}, {u'F', "float"}, {u'D', "double"}, {u'V', "void"}};

std::u16string descriptor(std::string_view cls) {
    for (const auto& [letter, word] : kPrimitives) if (cls == word) return {letter};
    const auto name = fromUtf8(cls);
    if (name == u"[L") return u"[Ljava/lang/Object;";
    return cls.starts_with('[') ? name : u"L" + name + u";";
}

std::string className(std::u16string_view type) {
    if (type.size() == 1)
        for (const auto& [letter, word] : kPrimitives) if (type[0] == letter) return std::string(word);
    if (type.size() > 2 && type.front() == u'L' && type.back() == u';')
        type = type.substr(1, type.size() - 2);
    return toMutf8(type);
}

ValueKind kind(char type) {
    if (type == 'L' || type == '[') return ValueKind::Reference;
    if (type == 'J' || type == 'D') return ValueKind::Wide;
    if (type == 'V') return ValueKind::Void;
    return ValueKind::Word;
}

size_t elementBytes(char type) {
    switch (type) {
        case 'B': case 'Z': return 1;
        case 'S': case 'C': return 2;
        case 'J': case 'D': return 8;
        default: return 4;
    }
}

// What a field or an element of a Java array says, and what to put there for another number.
double numberFrom(char16_t type, uint64_t bits) {
    switch (type) {
        case u'J': return double(int64_t(bits));
        case u'D': return std::bit_cast<double>(bits);
        case u'F': return std::bit_cast<float>(uint32_t(bits));
        case u'C': return double(uint16_t(bits));
        default: return double(int32_t(uint32_t(bits)));
    }
}
uint64_t bitsFrom(char16_t type, double v) {
    const auto whole = [&](double least, double most) { return uint32_t(int32_t(std::clamp(v, least, most))); };
    switch (type) {
        case u'J': return uint64_t(int64_t(v));
        case u'D': return std::bit_cast<uint64_t>(v);
        case u'F': return std::bit_cast<uint32_t>(float(v));
        case u'C': return whole(0, UINT16_MAX);
        case u'S': return whole(INT16_MIN, INT16_MAX);
        case u'B': return whole(INT8_MIN, INT8_MAX);
        default: return whole(INT32_MIN, INT32_MAX);
    }
}

namespace {
#include "runtime/android/boot/boot.inc"

// Classes of Android's own Java library (boot/NOTICE.txt), one copy for every game of this run.
std::shared_ptr<const File> bootLibrary() {
    static const auto file = std::make_shared<const File>([] {
        std::vector<uint8_t> bytes(kBootSize);
        std::memcpy(bytes.data(), kBootWords, kBootSize);
        return bytes;
    }());
    return file;
}
}

class Bridge {
public:
    explicit Bridge(Process& p) : process(p) {
        const std::filesystem::path root(p.bundlePath());
        std::vector<std::string> names;
        std::error_code ec;
        for (std::filesystem::directory_iterator i(root, ec), end; !ec && i != end; i.increment(ec)) {
            const auto name = i->path().filename().string();
            if (name.starts_with("classes") && name.ends_with(".dex") && i->is_regular_file(ec))
                names.push_back(name);
        }
        collections.setLang(&lang);
        lang.setClock(&guestWallNowNs);   // the player's date, or a replay's
        regex.setDefaultLocale(fromUtf8(p.phoneLanguage().androidLanguage()), fromUtf8(p.phoneLanguage().region));
        if (names.empty()) return;
        auto path = std::make_shared<ClassPath>(std::move(names), [root](const std::string& name) {
            std::ifstream in(root / name, std::ios::binary | std::ios::ate);
            const auto count = in.tellg();
            if (count < 112 || uint64_t(count) > (256u << 20)) throw FormatError("invalid imported DEX length");
            in.seekg(0);
            std::vector<uint8_t> bytes(static_cast<size_t>(count));
            if (!in.read(reinterpret_cast<char*>(bytes.data()), count)) throw FormatError("cannot read imported DEX");
            return bytes;
        });
        path->setPlatform(bootLibrary());
        machine = std::make_unique<Machine>(std::move(path),
            [&p](std::function<void()> work) { return guestScheduler(p)(std::move(work)); },
            Machine::Host{
                [this](auto type, auto name, auto sig, bool stat, bool native, auto args) {
                    return external(type, name, sig, stat, native, args);
                },
                [this](auto type) { return hasClass(type); },
                [this](auto type, auto name, auto sig, auto receiver, auto write) {
                    return externalField(type, name, sig, receiver, write);
                },
                [this](auto type, auto name, auto sig, bool stat, auto args) { return answerMissing(type, name, sig, stat, args); },
                [&p] {
                    if (p.stopping()) throw ProcessExit(0, "stopping");
                },
                [&p] { return runWaitPump(p); },
            });
        offerNumbers();
        lang.setTextOf([this](uint32_t reference) { return textOf(reference); });
        collections.setComparator([this](uint32_t cmp, uint32_t a, uint32_t b) -> int32_t {
            const Value callArgs[3] = {
                {ValueKind::Reference, cmp},
                {ValueKind::Reference, a},
                {ValueKind::Reference, b},
            };
            const auto exec = machine->callInstance(
                u"Ljava/util/Comparator;", u"compare",
                u"(Ljava/lang/Object;Ljava/lang/Object;)I", callArgs, false);
            if (const auto* ex = std::get_if<JavaException>(&exec)) throw *ex;
            return int32_t(uint32_t(std::get<Value>(exec).bits));
        });
        collections.setNatural([this](uint32_t, uint32_t a, uint32_t b) -> int32_t {
            if (!a || !b) throw JavaException{u"Ljava/lang/NullPointerException;"};
            const Value both[2] = {{ValueKind::Reference, a}, {ValueKind::Reference, b}};
            const auto type = machine->heap().typeOf(a);
            if (!machine->classInfo(type).defined || machine->isAssignable(type, u"Ljava/lang/Enum;"))
                if (const auto by = lang.invoke(machine->heap(), u"Ljava/lang/Comparable;", u"compareTo", u"(Ljava/lang/Object;)I", false, both))
                    return int32_t(uint32_t(by->bits));
            const auto exec = machine->callInstance(type, u"compareTo", u"(Ljava/lang/Object;)I", both, false);
            if (const auto* ex = std::get_if<JavaException>(&exec)) {
                if (!ex->reference && ex->type == u"Ljava/lang/NoSuchMethodError;") throw JavaException{u"Ljava/lang/ClassCastException;"};
                throw *ex;
            }
            return int32_t(uint32_t(std::get<Value>(exec).bits));
        });
        collections.setCall([this](uint32_t object, std::u16string_view name, std::u16string_view signature, std::vector<uint32_t> args) -> Value {
            if (!object) throw JavaException{u"Ljava/lang/NullPointerException;"};
            std::vector<Value> all{{ValueKind::Reference, object}};
            for (const uint32_t a : args) all.push_back({ValueKind::Reference, a});
            const auto exec = machine->callInstance(machine->heap().typeOf(object), name, signature, all, false);
            if (const auto* ex = std::get_if<JavaException>(&exec)) throw *ex;
            return std::get<Value>(exec);
        });
        collections.setElements([this](uint32_t collection) -> std::optional<std::vector<uint32_t>> {
            // A collection that is one of the game's own classes: through its toArray(), as java.util does.
            const auto type = machine->heap().typeOf(collection);
            if (!machine->classInfo(type).defined) return std::nullopt;
            const Value self{ValueKind::Reference, collection};
            const auto exec = machine->callInstance(type, u"toArray", u"()[Ljava/lang/Object;", {&self, 1}, false);
            std::vector<uint32_t> items;
            if (const auto* array = std::get_if<Value>(&exec); array && array->bits) {
                const int32_t n = int32_t(machine->heap().length(uint32_t(array->bits)));
                for (int32_t i = 0; i < n; ++i) items.push_back(uint32_t(machine->heap().element(uint32_t(array->bits), i).bits));
                return items;
            }
            const auto made = machine->callInstance(type, u"iterator", u"()Ljava/util/Iterator;", {&self, 1}, false);
            const auto* iterator = std::get_if<Value>(&made);
            if (!iterator || !iterator->bits) return std::nullopt;
            const auto ask = [&](std::u16string_view name, std::u16string_view signature) -> uint64_t {
                const auto it = machine->heap().typeOf(uint32_t(iterator->bits));
                if (!machine->classInfo(it).defined) {
                    const auto value = external(it, name, signature, false, false, {iterator, 1});
                    return value ? value->bits : 0;
                }
                const auto exec = machine->callInstance(it, name, signature, {iterator, 1}, false);
                if (const auto* ex = std::get_if<JavaException>(&exec)) throw *ex;
                return std::get<Value>(exec).bits;
            };
            while (ask(u"hasNext", u"()Z") & 1) items.push_back(uint32_t(ask(u"next", u"()Ljava/lang/Object;")));
            return items;
        });
        collections.setFunctionApply([this](uint32_t fn, uint32_t arg) -> uint32_t {
            const Value callArgs[2] = {
                {ValueKind::Reference, fn},
                {ValueKind::Reference, arg},
            };
            const auto exec = machine->callInstance(
                u"Ljava/util/function/Function;", u"apply",
                u"(Ljava/lang/Object;)Ljava/lang/Object;", callArgs, false);
            if (const auto* ex = std::get_if<JavaException>(&exec)) throw *ex;
            return uint32_t(std::get<Value>(exec).bits);
        });
        collections.setClassType([this](uint32_t clsRef) -> std::optional<std::u16string> {
            return machine->classMirrorType(clsRef);
        });
        collections.setHash([this](uint32_t object) -> std::optional<uint32_t> {
            const auto type = machine->heap().typeOf(object);
            if (!machine->hasMethod(type, u"equals", u"(Ljava/lang/Object;)Z", false)) return object;   // it equals only itself
            if (!machine->hasMethod(type, u"hashCode", u"()I", false)) return std::nullopt;
            const Value self{ValueKind::Reference, object};
            const auto exec = machine->callInstance(type, u"hashCode", u"()I", {&self, 1}, false);
            if (const auto* ex = std::get_if<JavaException>(&exec)) throw *ex;
            return uint32_t(std::get<Value>(exec).bits);
        });
        collections.setEquals([this](uint32_t lhs, uint32_t rhs) -> bool {
            const auto t = machine->heap().typeOf(lhs);
            if (!machine->hasMethod(t, u"equals", u"(Ljava/lang/Object;)Z", false)) return false;
            const Value callArgs[2] = {
                {ValueKind::Reference, lhs},
                {ValueKind::Reference, rhs},
            };
            const auto exec = machine->callInstance(t, u"equals", u"(Ljava/lang/Object;)Z", callArgs, false);
            if (std::holds_alternative<JavaException>(exec)) return false;
            return (std::get<Value>(exec).bits & 1) != 0;
        });
    }

    std::shared_ptr<ArrayBacking> arrayBacking(Jni& j, jobject handle, char elem) {
        const auto width = elementBytes(elem);
        auto read = [this, &j, handle, elem, width](uint32_t i) -> Value {
            uint64_t bits = 0;
            {
                std::lock_guard lock(j.mu);
                const auto* obj = j.get(handle);
                if (!obj) throw FormatError("lost JNI array reference");
                if (elem == 'L') bits = obj->refs.at(i);
                else std::memcpy(&bits, obj->data.data() + size_t(i) * width, width);
            }
            if (elem == 'L') bits = importReference(j, jobject(bits));
            if (elem == 'B') bits = uint32_t(int32_t(int8_t(bits)));
            if (elem == 'S') bits = uint32_t(int32_t(int16_t(bits)));
            if (elem == 'Z') bits &= 1;
            return {kind(elem), bits};
        };
        auto write = [this, &j, handle, elem, width](uint32_t i, Value value) {
            const auto alias = elem == 'L' ? exportReference(j, uint32_t(value.bits)) : 0;
            std::lock_guard lock(j.mu);
            auto* obj = j.get(handle);
            if (!obj) throw FormatError("lost JNI array reference");
            if (elem == 'L') obj->refs.at(i) = alias;
            else std::memcpy(obj->data.data() + size_t(i) * width, &value.bits, width);
        };
        return std::make_shared<ArrayBacking>(ArrayBacking{std::move(read), std::move(write)});
    }

    uint32_t importReference(Jni& j, jobject handle) {
        if (!handle) return 0;
        std::lock_guard lock(references);
        if (auto it = fromJni.find(handle); it != fromJni.end()) return it->second;
        std::string cls, text;
        bool isClassObj = false;
        size_t length = 0;
        char elem;
        {
            std::lock_guard jniLock(j.mu);
            const auto* object = j.get(handle);
            if (!object) throw FormatError("invalid JNI object reference");
            isClassObj = object->isClass;
            cls = object->cls;
            text = object->str;
            elem = object->elem;
            if (elem) length = elem == 'L' ? object->refs.size() : object->data.size() / elementBytes(elem);
        }
        auto& heap = machine->heap();
        uint32_t ref;
        if (isClassObj) {
            ref = machine->classMirror(descriptor(cls));
        } else if (elem) {
            if (length > INT32_MAX) throw JavaException{u"Ljava/lang/OutOfMemoryError;"};
            ref = heap.array(descriptor(cls), int32_t(length));
        } else {
            ref = cls == "java/lang/String" ? heap.newString(fromUtf8(text)) : heap.object(descriptor(cls));
        }
        fromJni.emplace(handle, ref);
        toJni.try_emplace(ref, handle);
        if (elem) heap.bindArray(ref, arrayBacking(j, handle, elem), false);
        else if (cls == "java/lang/StringBuffer" || cls == "java/lang/StringBuilder")
            lang.setBuilderText(ref, fromUtf8(text));
        return ref;
    }

    jobject exportReference(Jni& j, uint32_t reference) {
        if (!reference) return 0;
        std::lock_guard lock(references);
        if (auto it = toJni.find(reference); it != toJni.end()) {
            std::lock_guard jniLock(j.mu);
            if (j.get(it->second)) return it->second;
        }
        auto& heap = machine->heap();
        const auto type = heap.typeOf(reference);
        const auto cls = className(type);
        const bool array = type.starts_with(u'[');
        const char elem = array ? char(type[1] == u'[' ? u'L' : type[1]) : 0;
        jobject out;
        if (array) {
            out = j.newArray(elem, heap.length(reference));
            std::lock_guard jniLock(j.mu);
            if (auto* object = j.get(out)) object->cls = cls;
        } else if (cls == "java/lang/Class") {
            if (auto target = machine->classMirrorType(reference)) {
                out = j.classFor(className(*target));
            } else {
                out = j.newObject(cls);
            }
        } else {
            out = cls == "java/lang/String" ? j.newString(toMutf8(heap.string(reference))) : j.newObject(cls);
        }
        toJni[reference] = out;
        fromJni[out] = reference;
        if (array) heap.bindArray(reference, arrayBacking(j, out, elem), true);
        return out;
    }

    Value toDex(Jni& j, char type, JValue value) {
        const auto valueKind = kind(type);
        return {valueKind, valueKind == ValueKind::Reference ? importReference(j, jobject(value)) : value};
    }

    JValue toNative(Jni& j, Value value) {
        return value.kind == ValueKind::Reference ? exportReference(j, uint32_t(value.bits)) : value.bits;
    }

    // object.toString(), as `"" + object` and String.valueOf ask for it.
    std::u16string textOf(uint32_t reference) {
        static thread_local int depth = 0;
        struct Deeper {
            Deeper() { ++depth; }
            ~Deeper() { --depth; }
        } deeper;
        if (depth > 60) throw JavaException{u"Ljava/lang/StackOverflowError;"};   // a list that is in itself
        auto& heap = machine->heap();
        const Value self{ValueKind::Reference, reference};
        const std::u16string signature = u"()Ljava/lang/String;";
        std::u16string type = heap.typeOf(reference);
        std::optional<Value> answer;
        for (;;) {
            const auto info = machine->classInfo(type);
            if (!info.defined) break;
            if (machine->hasMethod(type, u"toString", signature, false)) {   // also one that it inherits from the game's classes
                const auto result = machine->callInstance(type, u"toString", signature, {&self, 1}, false);
                if (const auto* raised = std::get_if<JavaException>(&result)) throw *raised;
                answer = std::get<Value>(result);
                break;
            }
            type = info.superName;
        }
        if (!answer && (type == u"Ljava/lang/Object;" || type == u"Ljava/lang/Enum;" || type.starts_with(u'['))) return lang.plainText(heap, reference);
        if (!answer) answer = external(type, u"toString", signature, false, false, {&self, 1});
        if (!answer) return lang.plainText(heap, reference);
        return answer->bits ? heap.string(uint32_t(answer->bits)) : u"null";
    }

    // Classes that the engine itself has.
    bool knownOutsideDex(std::u16string_view descriptor) {
        if (CoreCollections::hasClass(descriptor) || CoreLang::hasClass(descriptor) ||
            CoreMath::hasClass(descriptor) || CoreRandom::hasClass(descriptor) ||
            CoreRegex::hasClass(descriptor)) return true;
        const std::string cls = className(descriptor);
        auto& j = jni(process);
        std::lock_guard lock(j.mu);
        if (j.superclasses.contains(cls)) return true;
        const std::string prefix = cls + ".";
        const auto method = j.impls.lower_bound(prefix);
        const auto field = j.staticFields.lower_bound(prefix);
        return (method != j.impls.end() && method->first.starts_with(prefix)) ||
               (field != j.staticFields.end() && field->first.starts_with(prefix));
    }

    bool hasClass(std::u16string_view descriptor) {
        if (knownOutsideDex(descriptor)) return true;
        const std::string cls = className(descriptor);
        process.reportMissing("DEX class " + cls);
        return isAndroid(cls);   // an object that does nothing; its methods go to answerMissing
    }

    static bool isAndroid(std::string_view cls) { return cls.starts_with("android/"); }

    // A method of Android's that HydrogenVM doesn't have (external() reported it). A library that asks through JNI gets
    // 0, "" or null and goes on (Jni::invoke); Java code does too, instead of ending the game over a keyboard label or a
    // clipboard listener. An object is one of the declared type, so that what is then asked of it is answered here as
    // well, but what looks something up finds nothing. Of the Java library only methods that answer nothing go on: a
    // number or an object made up there would send the game on with a wrong value.
    std::optional<Value> answerMissing(std::u16string_view owner, std::u16string_view name,
                                       std::u16string_view signature, bool stat, std::span<const Value> args) {
        const auto cls = className(owner), sig = toMutf8(signature);
        const char type = returnType(sig);
        const bool android = isAndroid(cls);
        if (!android && !(type == 'V' && (cls.starts_with("java/") || cls.starts_with("javax/")))) return std::nullopt;
        if (type != 'L' && type != '[') return Value{kind(type), 0};
        const std::u16string answer(signature.substr(signature.find(u')') + 1));
        auto& heap = machine->heap();
        if (type == '[') return Value{ValueKind::Reference, heap.array(answer, 0)};
        if (answer == u"Ljava/lang/String;") return Value{ValueKind::Reference, heap.newString(u"")};
        // setTitle() of a dialog's builder and the like answer the object itself.
        if (!stat && !args.empty() && answer == owner && !name.starts_with(u"get")) return args.front();
        for (const auto lookup : {u"find", u"peek", u"poll", u"next", u"query", u"getParent", u"getNext", u"getPrevious", u"getRoot"})
            if (name.starts_with(lookup)) return Value{ValueKind::Reference, 0};
        if (!isAndroid(className(answer))) return Value{ValueKind::Reference, 0};
        return Value{ValueKind::Reference, heap.object(answer)};
    }

    std::optional<Value> externalField(std::u16string_view owner, std::u16string_view name,
                                       std::u16string_view signature, std::optional<uint32_t> receiver,
                                       std::optional<Value> write) {
        if (signature.empty()) return std::nullopt;
        if (!receiver && !write) {
            if (name == u"TYPE" && signature == u"Ljava/lang/Class;") {
                std::u16string_view prim;
                if (owner == u"Ljava/lang/Boolean;") prim = u"Z";
                else if (owner == u"Ljava/lang/Byte;") prim = u"B";
                else if (owner == u"Ljava/lang/Character;") prim = u"C";
                else if (owner == u"Ljava/lang/Short;") prim = u"S";
                else if (owner == u"Ljava/lang/Integer;") prim = u"I";
                else if (owner == u"Ljava/lang/Long;") prim = u"J";
                else if (owner == u"Ljava/lang/Float;") prim = u"F";
                else if (owner == u"Ljava/lang/Double;") prim = u"D";
                else if (owner == u"Ljava/lang/Void;") prim = u"V";
                if (!prim.empty()) return Value{ValueKind::Reference, machine->classMirror(prim)};
            }
            if (auto v = lang.staticField(machine->heap(), owner, name, signature)) return v;
            if (owner == u"Ljava/util/Locale;")
                if (const auto v = regex.namedLocale(machine->heap(), name)) return Value{ValueKind::Reference, *v};
        }
        auto& j = jni(process);
        const std::string cls = className(owner), member = toMutf8(name);
        JValue result = 0;
        const auto written = write ? toNative(j, *write) : 0;
        const auto object = receiver ? exportReference(j, *receiver) : 0;
        {
            std::lock_guard lock(j.mu);
            if (receiver) {
                if (!object) throw JavaException{u"Ljava/lang/NullPointerException;"};
                auto* slot = j.get(object);
                if (!slot) return std::nullopt;
                const auto it = slot->fields.find(member);
                if (it == slot->fields.end() && isAndroid(cls)) {   // one of Android's that nobody has set yet
                    if (write) slot->fields[member] = written;
                    else if (member == "metaData") return Value{ValueKind::Reference, machine->heap().object(std::u16string(signature))};
                    return Value{kind(char(signature.front())), write ? write->bits : 0};
                }
                if (it == slot->fields.end()) {
                    process.logf(LogLevel::Warning, "Missing: DEX field %s.%s:%s", cls.c_str(), member.c_str(), toMutf8(signature).c_str());
                    return std::nullopt;
                }
                if (write) it->second = written;
                result = it->second;
            } else {
                const auto it = j.staticFields.find(cls + "." + member);
                if (it == j.staticFields.end()) {
                    process.logf(LogLevel::Warning, "Missing: DEX static field %s.%s:%s", cls.c_str(), member.c_str(), toMutf8(signature).c_str());
                    if (isAndroid(cls)) return Value{kind(char(signature.front())), write ? write->bits : 0};
                    return std::nullopt;
                }
                if (write) it->second = written;
                result = it->second;
            }
        }
        return toDex(j, char(signature.front()), result);
    }

    // Fields and arrays of the DEX side; the rest (native memory) is JavaStdlib's.
    std::optional<Value> unsafe(std::u16string_view name, std::span<const Value> args) {
        auto& j = jni(process);
        if (args.size() < 2 || !args[1].bits) return std::nullopt;
        const uint32_t object = uint32_t(args[1].bits);
        if (name == u"arrayBaseOffset") return Value{ValueKind::Word, 16};
        if (name == u"arrayIndexScale") {
            const auto type = machine->classMirrorType(object);
            const int32_t size = type ? Machine::elementSize(*type) : 0;
            return Value{ValueKind::Word, uint32_t(size ? size : 4)};
        }
        if (name == u"objectFieldOffset") {
            const jobject field = exportReference(j, object);
            std::string cls, member;
            {
                std::lock_guard lock(j.mu);
                auto* f = j.get(field);
                if (!f) return std::nullopt;
                member = j.string(jobject(f->fields["name"]));
                if (auto* c = j.get(jobject(f->fields["hvm.declaring"]))) cls = c->cls;
            }
            const auto number = machine->fieldNumber(fromUtf8("L" + cls + ";"), fromUtf8(member));
            if (!number) return std::nullopt;
            return Value{ValueKind::Wide, uint64_t(*number)};
        }
        if (args.size() < 3 || args[2].kind != ValueKind::Wide) return std::nullopt;
        const int64_t at = int64_t(args[2].bits);
        if (name.starts_with(u"get") && args.size() == 3) return machine->valueAt(object, at);
        if (name.starts_with(u"put") && args.size() == 4) {
            if (!machine->setValueAt(object, at, args[3])) return std::nullopt;
            return Value{ValueKind::Void};
        }
        if (name.starts_with(u"compareAndSwap") && args.size() == 5)
            if (const auto done = machine->swapValueAt(object, at, args[3], args[4])) return Value{ValueKind::Word, *done};
        return std::nullopt;
    }

    std::optional<Value> external(std::u16string_view owner, std::u16string_view name,
                                  std::u16string_view signature, bool stat, bool native,
                                  std::span<const Value> args) {
        if (!native) {
            if (stat && owner == u"Ljava/lang/Enum;" && name == u"valueOf" &&
                signature == u"(Ljava/lang/Class;Ljava/lang/String;)Ljava/lang/Enum;" && args.size() == 2) {
                const uint32_t clsRef = uint32_t(args[0].bits);
                const uint32_t nameRef = uint32_t(args[1].bits);
                if (!clsRef || !nameRef) throw JavaException{u"Ljava/lang/NullPointerException;"};
                auto target = machine->classMirrorType(clsRef);
                if (!target) throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
                auto& heap = machine->heap();
                const auto want = heap.string(nameRef);
                auto ex = machine->callStatic(*target, u"values", u"()[" + *target, {});
                if (auto* exc = std::get_if<JavaException>(&ex)) throw *exc;
                const uint32_t arrRef = uint32_t(std::get<Value>(ex).bits);
                if (arrRef) {
                    const int32_t len = heap.length(arrRef);
                    for (int32_t i = 0; i < len; ++i) {
                        const uint32_t elemRef = uint32_t(heap.element(arrRef, i).bits);
                        if (elemRef && lang.plainText(heap, elemRef) == want)
                            return Value{ValueKind::Reference, elemRef};
                    }
                }
                throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
            }
            // A game looks for an optional class this way and has another plan if it isn't there. (Code that asks through
            // JNI is told that every class exists: see Class.forName in JavaServices.cpp.)
            if (stat && owner == u"Ljava/lang/Class;" && name == u"forName" && !args.empty() && args[0].bits) {
                std::u16string type = machine->heap().string(uint32_t(args[0].bits));
                std::replace(type.begin(), type.end(), u'.', u'/');
                if (!type.starts_with(u'[')) type = u"L" + type + u";";
                if (type.starts_with(u'L') && !machine->classInfo(type).defined && !knownOutsideDex(type))
                    throw JavaException{u"Ljava/lang/ClassNotFoundException;"};
                return Value{ValueKind::Reference, machine->classMirror(type)};
            }
            if (stat && owner == u"Ljava/util/EnumSet;" && name == u"allOf" &&
                signature == u"(Ljava/lang/Class;)Ljava/util/EnumSet;" && args.size() == 1) {
                const uint32_t clsRef = uint32_t(args[0].bits);
                if (!clsRef) throw JavaException{u"Ljava/lang/NullPointerException;"};
                std::vector<uint32_t> items;
                if (auto target = machine->classMirrorType(clsRef)) {
                    auto ex = machine->callStatic(*target, u"values", u"()[" + *target, {});
                    if (auto* val = std::get_if<Value>(&ex); val && val->bits) {
                        auto& heap = machine->heap();
                        const int32_t len = heap.length(uint32_t(val->bits));
                        items.reserve(size_t(len));
                        for (int32_t i = 0; i < len; ++i)
                            items.push_back(uint32_t(heap.element(uint32_t(val->bits), i).bits));
                    }
                }
                const uint32_t setId = collections.makeSet(machine->heap(), std::move(items), u"Ljava/util/EnumSet;");
                return Value{ValueKind::Reference, setId};
            }
            if (owner == u"Lsun/misc/Unsafe;" && !stat)
                if (auto value = unsafe(name, args)) return value;
            if (auto value = collections.invoke(machine->heap(), owner, name, signature, stat, args)) return value;
            if (auto value = lang.invoke(machine->heap(), owner, name, signature, stat, args)) return value;
            if (auto value = CoreMath::invoke(owner, name, signature, stat, args)) return value;
            if (auto value = random.invoke(machine->heap(), owner, name, signature, stat, args)) return value;
            if (auto value = regex.invoke(machine->heap(), lang, owner, name, signature, stat, args)) return value;
        }
        auto& j = jni(process);
        Ctx x{process, process.currentThread().cpu, process.mem()};
        const auto cls = className(owner), method = toMutf8(name), sig = toMutf8(signature);
        const auto self = stat ? j.classFor(cls) : exportReference(j, uint32_t(args.front().bits));
        std::vector<JValue> values;
        for (const auto& value : args.subspan(stat ? 0 : 1)) values.push_back(toNative(j, value));
        JValue result = 0;
        if (native) {
            if (!j.dexNative(x, cls, method, sig, self, values, result)) return std::nullopt;
        } else {
            JMethod target;
            std::string startType = cls;
            if (!stat) {
                std::lock_guard lock(j.mu);
                if (const auto* obj = j.get(self); obj && !obj->isClass && !obj->cls.empty())
                    startType = obj->cls;
            }
            // Walk DEX-defined superclasses first (without holding j.mu) so a DEX subclass
            // of a host class (e.g. OptimizedByteArrayOutputStream -> ByteArrayOutputStream)
            // dispatches to its concrete host superclass rather than an abstract ancestor.
            std::vector<std::string> dexChain;
            if (!stat) {
                std::string cur = startType;
                for (unsigned depth = 0; depth < 64 && !cur.empty(); ++depth) {
                    dexChain.push_back(cur);
                    const auto ci = machine->classInfo(descriptor(cur));
                    if (!ci.defined || ci.superName.empty()) break;
                    cur = className(ci.superName);
                }
            }
            {
                std::lock_guard lock(j.mu);
                auto lookup = [&](std::string type) -> JMethod {
                    for (unsigned depth = 0; depth < 64 && !type.empty(); ++depth, type = j.superOf(type)) {
                        if (auto it = j.impls.find(type + "." + method + sig); it != j.impls.end())
                            return it->second;
                    }
                    return {};
                };
                for (const auto& t : dexChain) {
                    target = lookup(t);
                    if (target) break;
                }
                if (!target) target = lookup(cls);
            }
            if (!target) {
                process.reportMissing("DEX " + cls + "." + method + sig);
                return std::nullopt;
            }
            result = target(j, x, self, values);
        }
        auto& exception = pendingException(process);
        if (const auto thrown = std::exchange(exception, 0u)) {
            const auto ref = importReference(j, thrown);
            throw JavaException{machine->heap().typeOf(ref), ref};
        }
        return toDex(j, returnType(sig), result);
    }

    // "Change a number": what the game's Java classes keep.
    void offerNumbers() {
        const auto fraction = [](char16_t type) { return type == u'F' || type == u'D'; };
        const auto most = [](char16_t type) -> double { return type == u'B' ? INT8_MAX : type == u'S' ? INT16_MAX : type == u'C' ? UINT16_MAX : 0; };
        const auto least = [](char16_t type) -> double { return type == u'B' ? INT8_MIN : type == u'S' ? INT16_MIN : 0; };
        process.numbers().add({"Java", false,
            [this, fraction, most, least](Ctx&, const NumberStore::Wanted& wanted, std::vector<NumberStore::Spot>& out) {
                machine->numbers([&](uint32_t object, const std::u16string& name, char16_t type, Value& value) {
                    const double v = numberFrom(type, value.bits);
                    if (wanted(v, !fraction(type))) out.push_back({object, toMutf8(name), v, !fraction(type), most(type), least(type), {}});
                });
            },
            [this, fraction](Ctx&, const NumberStore::Spot& spot, NumberStore::Do what, double to) {
                std::optional<double> now;
                machine->number(spot.holder, fromUtf8(spot.key), [&](uint32_t, const std::u16string&, char16_t type, Value& value) {
                    if (what != NumberStore::Do::Read) {
                        const uint64_t bits = bitsFrom(type, to);
                        if (!fraction(type) && numberFrom(type, bits) != to) return;   // no room for that one
                        value.bits = bits;
                    }
                    now = numberFrom(type, value.bits);
                });
                return now;
            }});
    }

    Process& process;
    std::recursive_mutex references;
    std::unordered_map<jobject, uint32_t> fromJni;
    std::unordered_map<uint32_t, jobject> toJni;
    CoreCollections collections;
    CoreLang lang;
    CoreRandom random;
    CoreRegex regex;
    std::unique_ptr<Machine> machine;
};

} // namespace

bool runWaitPump(Process& process) {
    auto& pump = process.service<WaitPump>();
    std::function<void()> work;
    {
        std::lock_guard lock(pump.mu);
        if (!pump.work || pump.running || pump.thread != std::this_thread::get_id()) return false;
        work = pump.work;
        pump.running = true;
    }
    struct Done {
        WaitPump& pump;
        ~Done() { std::lock_guard lock(pump.mu); pump.running = false; }
    } done{pump};
    work();
    return true;
}

uint32_t& pendingException(Process& process) {
    static const char key = 0;
    return process.threadSlot(&key);
}

bool invokeFromJni(Jni& j, Ctx& context, const Jni::MethodInfo& method, jobject receiver,
                   const std::vector<JValue>& args, const std::string& receiverClass,
                   bool nonvirtual, JValue& result) {
    auto& bridge = context.proc.service<Bridge>();
    if (!bridge.machine) return false;
    auto& machine = *bridge.machine;
    const auto cls = descriptor(method.cls), name = fromUtf8(method.name), sig = fromUtf8(method.sig);
    const auto actual = method.isStatic || nonvirtual || receiverClass.empty() ? cls : descriptor(receiverClass);
    if (!machine.hasMethod(actual, name, sig, method.isStatic) &&
        !machine.hasMethod(cls, name, sig, method.isStatic)) return false;
    const auto parameterTypes = argTypes(method.sig);
    if (parameterTypes.size() != args.size()) throw FormatError("JNI DEX argument count mismatch");
    std::vector<Value> converted;
    if (!method.isStatic) converted.push_back({ValueKind::Reference, bridge.importReference(j, receiver)});
    for (size_t i = 0; i < args.size(); ++i) converted.push_back(bridge.toDex(j, parameterTypes[i], args[i]));
    const auto execution = method.isStatic ? machine.callStatic(cls, name, sig, converted) :
        machine.callInstance(cls, name, sig, converted, nonvirtual || method.name == "<init>");
    if (const auto* exception = std::get_if<JavaException>(&execution)) {
        const uint32_t ref = exception->reference ? exception->reference : machine.heap().object(exception->type);
        pendingException(context.proc) = bridge.exportReference(j, ref);
        result = 0;
    } else {
        result = bridge.toNative(j, std::get<Value>(execution));
    }
    return true;
}

std::string describeException(Jni& j, Process& process, jobject exception) {
    auto& bridge = process.service<Bridge>();
    std::string description;
    jobject cur = exception;
    for (int depth = 0; cur && depth < 4; ++depth) {
        std::string cls = "unknown Java exception";
        {
            std::lock_guard lock(j.mu);
            if (const auto* value = j.get(cur)) cls = value->cls;
        }
        if (depth > 0) description += " caused by ";
        description += cls;
        if (bridge.machine) {
            const uint32_t dexRef = bridge.importReference(j, cur);
            if (auto msg = bridge.lang.invoke(bridge.machine->heap(), u"Ljava/lang/Throwable;", u"getMessage",
                                              u"()Ljava/lang/String;", false, std::array<Value, 1>{{{ValueKind::Reference, dexRef}}})) {
                if (msg->bits) {
                    const std::string text = toMutf8(bridge.machine->heap().string(uint32_t(msg->bits)));
                    if (!text.empty()) description += ": " + text;
                }
            }
            cur = 0;
            if (auto cause = bridge.lang.invoke(bridge.machine->heap(), u"Ljava/lang/Throwable;", u"getCause",
                                                u"()Ljava/lang/Throwable;", false, std::array<Value, 1>{{{ValueKind::Reference, dexRef}}})) {
                if (cause->bits && uint32_t(cause->bits) != dexRef) cur = bridge.exportReference(j, uint32_t(cause->bits));
            }
        } else {
            cur = 0;
        }
    }
    return description;
}

bool invokeActivity(Jni& j, Ctx& context, const std::string& type, jobject receiver,
                    const std::string& name, const std::string& signature, const std::vector<JValue>& args) {
    auto& pending = pendingException(context.proc);
    JValue result = 0;
    if (!invokeFromJni(j, context, {type, name, signature, false}, receiver, args, type,
                       name == "<init>", result)) return false;
    const auto exception = std::exchange(pending, 0u);
    if (exception) {
        throw std::runtime_error("DEX activity " + type + "." + name + signature + " raised " +
                                 describeException(j, context.proc, exception));
    }
    return true;
}

bool instantiateFromJni(Jni& j, Ctx& context, const std::string& cls, const std::string& ctorSig,
                        const std::vector<JValue>& args, jobject& out) {
    auto& bridge = context.proc.service<Bridge>();
    if (!bridge.machine) return false;
    auto& machine = *bridge.machine;
    const auto type = descriptor(cls);
    const auto info = machine.classInfo(type);
    if (!info.defined) return false;
    const auto paramTypes = argTypes(ctorSig);
    if (paramTypes.size() != args.size()) return false;
    std::vector<Value> converted;
    converted.reserve(args.size());
    for (size_t i = 0; i < args.size(); ++i) converted.push_back(bridge.toDex(j, paramTypes[i], args[i]));
    const auto execution = machine.instantiate(type, fromUtf8(ctorSig), converted);
    if (const auto* exception = std::get_if<JavaException>(&execution)) {
        const uint32_t ref = exception->reference ? exception->reference : machine.heap().object(exception->type);
        pendingException(context.proc) = bridge.exportReference(j, ref);
        out = 0;
    } else {
        out = jobject(bridge.toNative(j, std::get<Value>(execution)));
    }
    return true;
}

bool classInfoFromJni(Process& process, const std::string& cls, std::string& superCls, uint32_t& flags) {
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine) return false;
    const auto info = bridge.machine->classInfo(descriptor(cls));
    if (!info.defined) return false;
    superCls = info.superName.empty() ? std::string{} : className(info.superName);
    flags = info.flags;
    return true;
}

std::string classGenericSignatureFromJni(Process& process, const std::string& cls) {
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine) return {};
    const auto info = bridge.machine->classInfo(descriptor(cls));
    if (!info.defined || info.genericSignature.empty()) return {};
    return toMutf8(info.genericSignature);
}

std::vector<std::string> classInterfacesFromJni(Process& process, const std::string& cls) {
    std::vector<std::string> out;
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine) return out;
    const auto info = bridge.machine->classInfo(descriptor(cls));
    if (!info.defined) return out;
    out.reserve(info.interfaces.size());
    for (const auto& i : info.interfaces) out.push_back(className(i));
    return out;
}

bool isAssignableFromJni(Process& process, const std::string& fromCls, const std::string& toCls) {
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine) return fromCls == toCls;
    return bridge.machine->isAssignable(descriptor(fromCls), descriptor(toCls));
}

bool readFieldFromJni(Jni& j, Ctx& context, const std::string& cls, const std::string& fieldName,
                      jobject receiver, JValue& out) {
    auto& bridge = context.proc.service<Bridge>();
    if (!bridge.machine) return false;
    auto& machine = *bridge.machine;
    const auto type = descriptor(cls);
    const auto info = machine.classInfo(type);
    if (!info.defined) return false;
    const uint32_t recvDex = receiver ? bridge.importReference(j, receiver) : 0;
    const auto execution = machine.readField(type, fromUtf8(fieldName), recvDex);
    if (const auto* exception = std::get_if<JavaException>(&execution)) {
        const uint32_t ref = exception->reference ? exception->reference : machine.heap().object(exception->type);
        pendingException(context.proc) = bridge.exportReference(j, ref);
        out = 0;
    } else {
        out = bridge.toNative(j, std::get<Value>(execution));
    }
    return true;
}

bool writeFieldFromJni(Jni& j, Ctx& context, const std::string& cls, const std::string& fieldName,
                       jobject receiver, JValue value) {
    auto& bridge = context.proc.service<Bridge>();
    if (!bridge.machine) return false;
    auto& machine = *bridge.machine;
    const auto type = descriptor(cls);
    if (!machine.classInfo(type).defined) return false;
    const uint32_t recvDex = receiver ? bridge.importReference(j, receiver) : 0;
    const auto fields = machine.declaredFields(type);
    char kindChar = 'L';
    for (const auto& f : fields) {
        if (toMutf8(f.name) == fieldName && !f.type.empty()) { kindChar = char(f.type[0]); break; }
    }
    const auto execution = machine.writeField(type, fromUtf8(fieldName), recvDex, bridge.toDex(j, kindChar, value));
    if (const auto* exception = std::get_if<JavaException>(&execution)) {
        const uint32_t ref = exception->reference ? exception->reference : machine.heap().object(exception->type);
        pendingException(context.proc) = bridge.exportReference(j, ref);
    }
    return true;
}

bool declaredFieldsFromJni(Process& process, const std::string& cls, std::vector<ReflectedField>& out) {
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine) return false;
    const auto type = descriptor(cls);
    if (!bridge.machine->classInfo(type).defined) return false;
    const auto fields = bridge.machine->declaredFields(type);
    out.clear();
    out.reserve(fields.size());
    for (const auto& f : fields) out.push_back({toMutf8(f.name), toMutf8(f.type), f.flags});
    return true;
}

std::vector<jobject> collectionElementsFromJni(Process& process, Jni& j, jobject ref) {
    std::vector<jobject> out;
    if (!ref) return out;
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine) return out;
    const uint32_t dexId = bridge.importReference(j, ref);
    const auto items = bridge.collections.copyElements(dexId);
    out.reserve(items.size());
    for (uint32_t item : items) out.push_back(bridge.exportReference(j, item));
    return out;
}

std::vector<std::pair<jobject, jobject>> mapEntriesFromJni(Process& process, Jni& j, jobject ref) {
    std::vector<std::pair<jobject, jobject>> out;
    if (!ref) return out;
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine) return out;
    const uint32_t dexId = bridge.importReference(j, ref);
    const auto entries = bridge.collections.copyMapEntries(dexId);
    out.reserve(entries.size());
    for (const auto& [k, v] : entries)
        out.emplace_back(bridge.exportReference(j, k), bridge.exportReference(j, v));
    return out;
}

jobject makeCollectionFromJni(Process& process, Jni& j, bool isSet, const std::vector<jobject>& items) {
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine) return j.newObject(isSet ? "java/util/HashSet" : "java/util/ArrayList");
    std::vector<uint32_t> dexItems;
    dexItems.reserve(items.size());
    for (jobject it : items) dexItems.push_back(it ? bridge.importReference(j, it) : 0u);
    const uint32_t id = isSet ? bridge.collections.makeSet(bridge.machine->heap(), std::move(dexItems))
                              : bridge.collections.makeList(bridge.machine->heap(), std::move(dexItems));
    return bridge.exportReference(j, id);
}

jobject makeMapFromJni(Process& process, Jni& j, const std::vector<std::pair<jobject, jobject>>& entries) {
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine) return j.newObject("java/util/HashMap");
    std::vector<std::pair<uint32_t, uint32_t>> dexEntries;
    dexEntries.reserve(entries.size());
    for (const auto& [k, v] : entries)
        dexEntries.emplace_back(k ? bridge.importReference(j, k) : 0u, v ? bridge.importReference(j, v) : 0u);
    const uint32_t id = bridge.collections.makeMap(bridge.machine->heap(), std::move(dexEntries));
    return bridge.exportReference(j, id);
}

} // namespace Hydrogen::Runtime::Android::Dex
