#include "runtime/android/BionicInternal.hpp"
#include "runtime/android/dex/JniBridge.hpp"
#include "runtime/android/Android.hpp"
#include "runtime/android/JavaExtras.hpp"
#include "runtime/NumberFinder.hpp"
#include "runtime/android/dex/CoreLang.hpp"
#include "runtime/android/dex/CoreMath.hpp"
#include "runtime/android/dex/CoreRandom.hpp"
#include "runtime/android/dex/CoreReflect.hpp"
#include "runtime/android/dex/Database.hpp"
#include "runtime/android/dex/System.hpp"
#include "runtime/android/dex/JavaText.hpp"
#include "runtime/android/Resources.hpp"
#include "runtime/android/Surface.hpp"
#include "runtime/android/JavaViews.hpp"
#include "runtime/android/dex/Drawing.hpp"
#include "runtime/android/dex/CoreRegex.hpp"
#include "runtime/android/dex/GuestScheduler.hpp"
#include "runtime/android/dex/TextCodec.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <shared_mutex>
#include <unordered_map>
#include <utility>

namespace Hydrogen::Runtime::Android::Dex {
namespace {

using JavaText::fromUtf8;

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
        if (const auto& system = p.config().androidSystem; !system.empty()) bootSystem(*path, system);
        path->setPlatform(bootLibrary(), [this](std::u16string_view type) {
            return !android && type.starts_with(u"Landroid/") && !type.starts_with(u"Landroid/support/") && !type.starts_with(u"Landroid/graphics/") &&
                   type != u"Landroid/view/Gravity;" && knownOutsideDex(type);   // pictures are drawn by Android's own classes
        });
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
                [&p](auto type, auto name, auto sig) { p.reportMissing("DEX " + className(type) + "." + toMutf8(name) + toMutf8(sig)); },
                [this](uint32_t exception, const std::u16string& message) { lang.madeHere(exception, message.empty() ? 0 : machine->heap().newString(message)); },
                [&p] {
                    if (p.stopping()) throw ProcessExit(0, "stopping");
                },
                [&p] { return runWaitPump(p); },
            });
        offerNumbers();
        machine->heap().setHostParents([this](std::u16string_view type) -> std::u16string {
            const std::string cls = className(type);
            std::lock_guard lock(jni(process).mu);
            const auto& above = jni(process).superclasses;
            const auto at = above.find(cls);
            return at == above.end() || at->second == "java/lang/Object" ? std::u16string() : descriptor(at->second);
        });
        machine->heap().setInterrupts([&p] { return javaInterruptFlag(p); });
        lang.setTextOf([this](uint32_t reference) { return textOf(reference); });
        lang.setHashOf([this](uint32_t reference) {
            const auto hash = machine->callInstance(u"Ljava/lang/Object;", u"hashCode", u"()I", std::array{Value{ValueKind::Reference, reference}}, true);
            if (const auto* raised = std::get_if<JavaException>(&hash)) throw *raised;
            return int32_t(uint32_t(std::get<Value>(hash).bits));
        });
        // A Method, Field or Constructor: its name and signature are on the object outside, where JNI looks for them too.
        reflect.setOutside({
            .make = [this](std::u16string_view type, const CoreReflect::Member& member) {
                auto& j = jni(process);
                const jobject owner = j.classFor(className(member.owner)), made = j.newObject(className(type));
                {
                    std::lock_guard lock(j.mu);
                    auto* object = j.get(made);
                    object->str = toMutf8(member.name);
                    object->host = toMutf8(member.signature);
                    object->fields["hvm.declaring"] = owner;
                    object->fields["hvm.static"] = member.isStatic() ? 1 : 0;
                    object->fields["hvm.flags"] = member.flags;
                }
                return importReference(j, made);
            },
            .read = [this](uint32_t object) -> std::optional<CoreReflect::Member> {
                auto& j = jni(process);
                const jobject handle = exportReference(j, object);
                std::lock_guard lock(j.mu);
                auto* member = j.get(handle);
                const auto* signature = member ? std::any_cast<std::string>(&member->host) : nullptr;
                if (!signature) return std::nullopt;
                const auto* owner = j.get(jobject(member->fields["hvm.declaring"]));
                const uint32_t flags = member->fields.contains("hvm.flags") ? uint32_t(member->fields["hvm.flags"]) : member->fields["hvm.static"] ? 9 : 1;
                return CoreReflect::Member{descriptor(owner ? owner->cls : "java/lang/Object"), fromUtf8(member->str), fromUtf8(*signature), flags};
            },
            .method = [this](std::u16string_view owner, std::u16string_view name, std::u16string_view params) -> std::u16string {
                auto& j = jni(process);
                std::lock_guard lock(j.mu);
                std::string type = className(owner);
                for (unsigned depth = 0; depth < 64 && !type.empty(); ++depth, type = j.superOf(type)) {
                    const std::string key = type + "." + toMutf8(name) + toMutf8(params);
                    if (const auto it = j.impls.lower_bound(key); it != j.impls.end() && it->first.starts_with(key)) return fromUtf8(it->first.substr(it->first.rfind('(')));
                }
                return CoreLang::signatureOf(owner, name, params);
            },
            .call = [this](const CoreReflect::Member& m, std::span<const Value> args) { return external(m.owner, m.name, m.signature, m.isStatic(), false, args); },
            .generic = [this](const CoreReflect::Member& m, std::u16string_view asked) -> std::optional<Value> {
                const auto signature = machine->genericSignature(m.owner, m.name, m.signature);
                if (signature.empty()) return std::nullopt;
                auto& j = jni(process);
                const auto part = asked == u"getGenericType" ? GenericPart::Field : asked == u"getGenericReturnType" ? GenericPart::Returns : GenericPart::Parameters;
                return Value{ValueKind::Reference, importReference(j, genericMember(j, process, toMutf8(signature), part))};
            },
            .staticField = [this](std::u16string_view owner, std::u16string_view name) -> std::optional<Value> {
                if (owner == u"Lsun/misc/Unsafe;" && name == u"theUnsafe") return Value{ValueKind::Reference, machine->heap().object(std::u16string(owner))};
                auto& j = jni(process);
                JValue value = 0;
                {
                    std::lock_guard lock(j.mu);
                    const auto it = j.staticFields.find(className(owner) + "." + toMutf8(name));
                    if (it == j.staticFields.end()) return std::nullopt;
                    value = it->second;
                    if (value > UINT32_MAX || !j.get(jobject(value))) return Value{ValueKind::Word, value};
                }
                return Value{ValueKind::Reference, importReference(j, jobject(value))};
            },
        });
        lang.setMillisOf([this](uint32_t object) -> std::optional<int64_t> {
            const auto& type = machine->heap().typeOf(object);
            const bool date = type == u"Ljava/util/Date;" || machine->isAssignable(type, u"Ljava/util/Date;");
            if (!date && !machine->isAssignable(type, u"Ljava/util/Calendar;")) return std::nullopt;
            return int64_t(call(object, date ? u"getTime" : u"getTimeInMillis", u"()J").bits);
        });
        random.setNextOf([this](uint32_t object) -> CoreRandom::Next {
            if (!machine->hasMethod(machine->heap().typeOf(object), u"next", u"(I)I", false)) return {};
            return [this, object](int32_t bits) {
                const auto made = machine->callInstance(machine->heap().typeOf(object), u"next", u"(I)I", std::array{Value{ValueKind::Reference, object}, Value{ValueKind::Word, uint32_t(bits)}}, false);
                if (const auto* raised = std::get_if<JavaException>(&made)) throw *raised;
                return int32_t(uint32_t(std::get<Value>(made).bits));
            };
        });
        lang.setCharsetOf([this](uint32_t object, bool byName) {
            if (byName) return TextCodec::nameOf(toMutf8(machine->heap().string(object)));
            return toMutf8(machine->heap().string(uint32_t(call(object, u"name", u"()Ljava/lang/String;").bits)));
        });
        lang.setLanguageOf([this](uint32_t locale) {
            const auto language = external(u"Ljava/util/Locale;", u"getLanguage", u"()Ljava/lang/String;", false, false, std::array{Value{ValueKind::Reference, locale}});
            return language && language->bits ? toMutf8(machine->heap().string(uint32_t(language->bits))) : std::string();
        });
    }

    // A method of an object of the game's or of Android's own Java library.
    Value call(uint32_t object, std::u16string_view name, std::u16string_view signature, std::initializer_list<uint32_t> args = {}) {
        std::vector<Value> all{{ValueKind::Reference, object}};
        for (const uint32_t a : args) all.push_back({ValueKind::Reference, a});
        const auto exec = machine->callInstance(machine->heap().typeOf(object), name, signature, all, false);
        if (const auto* ex = std::get_if<JavaException>(&exec)) throw *ex;
        return std::get<Value>(exec);
    }
    // What is in a java.util.Collection, and a java.util.Map, for the code outside.
    std::vector<uint32_t> elements(uint32_t collection) {
        std::vector<uint32_t> items;
        if (!collection || !machine->classInfo(machine->heap().typeOf(collection)).defined) return items;
        const auto array = uint32_t(call(collection, u"toArray", u"()[Ljava/lang/Object;").bits);
        const auto count = array ? machine->heap().length(array) : 0;
        for (uint32_t i = 0; i < count; ++i) items.push_back(uint32_t(machine->heap().element(array, int32_t(i)).bits));
        return items;
    }
    std::vector<std::pair<uint32_t, uint32_t>> mappings(uint32_t map) {
        std::vector<std::pair<uint32_t, uint32_t>> out;
        if (!map || !machine->classInfo(machine->heap().typeOf(map)).defined) return out;
        for (const uint32_t entry : elements(uint32_t(call(map, u"entrySet", u"()Ljava/util/Set;").bits)))
            out.emplace_back(uint32_t(call(entry, u"getKey", u"()Ljava/lang/Object;").bits),
                             uint32_t(call(entry, u"getValue", u"()Ljava/lang/Object;").bits));
        return out;
    }
    // System's settings are a Properties object, as on a phone.
    uint32_t properties() {
        std::call_once(propertiesOnce, [this] {
            const uint32_t all = make(u"Ljava/util/Properties;");
            auto& heap = machine->heap();
            for (const auto& [key, value] : CoreLang::systemProperties())
                call(all, u"setProperty", u"(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/Object;", {heap.newString(std::u16string(key)), heap.newString(std::u16string(value))});
            systemProperties = all;
        });
        return systemProperties;
    }
    Value systemProperty(std::u16string_view name, std::span<const Value> args) {
        if (name == u"getProperties") return {ValueKind::Reference, properties()};
        if (name == u"setProperties") {
            const uint32_t all = properties();
            systemProperties = args[0].bits ? uint32_t(args[0].bits) : all;
            return {ValueKind::Void};
        }
        const uint32_t key = args.empty() ? 0 : uint32_t(args[0].bits);
        if (!key) throw JavaException{u"Ljava/lang/NullPointerException;"};
        if (machine->heap().string(key).empty()) throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
        if (name == u"clearProperty") return call(properties(), u"remove", u"(Ljava/lang/Object;)Ljava/lang/Object;", {key});
        if (name == u"setProperty") return call(properties(), u"setProperty", u"(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/Object;", {key, uint32_t(args[1].bits)});
        const Value found = call(properties(), u"getProperty", u"(Ljava/lang/String;)Ljava/lang/String;", {key});
        return found.bits || args.size() < 2 ? found : args[1];
    }
    // String.format with a number or a date in another language's way ("1.234,50"), or of an object that Java code writes
    // (BigDecimal, Formattable): Android's own Formatter does these. Nullopt for all others, which CoreLang writes itself.
    std::optional<Value> formatted(std::span<const Value> args) {
        auto& heap = machine->heap();
        const uint32_t pattern = uint32_t(args[args.size() - 2].bits), values = uint32_t(args.back().bits);
        if (!pattern || !values) return std::nullopt;
        bool native = true;
        for (int32_t i = 0; i < int32_t(heap.length(values)) && native; ++i)
            if (const auto one = uint32_t(heap.element(values, i).bits)) {
                const auto& type = heap.typeOf(one);
                native = !type.starts_with(u"Ljava/math/Big") && !machine->isAssignable(type, u"Ljava/util/Formattable;");
            }
        const auto locale = args.size() == 3 ? args[0] : *ofLocale(u"getDefault", u"()Ljava/util/Locale;", {});
        if (native) {
            bool written = false;   // is anything in it that languages write differently?
            const std::u16string text = heap.string(pattern);
            for (size_t at = text.find(u'%'); at != std::u16string::npos && !written; at = text.find(u'%', at + 1)) {
                for (++at; at < text.size() && std::u16string_view(u"0123456789$-+ #,(.<").find(text[at]) != std::u16string_view::npos; ++at) written |= text[at] == u',';
                if (at >= text.size()) break;
                written |= std::u16string_view(u"feEgGtT").find(text[at]) != std::u16string_view::npos;
            }
            if (!written || !locale.bits) return std::nullopt;
            const auto said = ofLocale(u"getLanguage", u"()Ljava/lang/String;", {&locale, 1});
            const std::u16string language = said && said->bits ? heap.string(uint32_t(said->bits)) : std::u16string();
            if (language.empty() || language == u"en") return std::nullopt;
        }
        const uint32_t formatter = make(u"Ljava/util/Formatter;");
        call(formatter, u"format", u"(Ljava/util/Locale;Ljava/lang/String;[Ljava/lang/Object;)Ljava/util/Formatter;", {uint32_t(locale.bits), pattern, values});
        return call(formatter, u"toString", u"()Ljava/lang/String;");
    }
    std::optional<Value> ofLocale(std::u16string_view name, std::u16string_view signature, std::span<const Value> args) {
        return external(u"Ljava/util/Locale;", name, signature, args.empty(), false, args);
    }
    // Integer.getInteger("key", 5) and Long.getLong: a setting read as a number.
    Value numberProperty(std::u16string_view owner, std::u16string_view signature, std::span<const Value> args) {
        auto& heap = machine->heap();
        if (args[0].bits && !heap.string(uint32_t(args[0].bits)).empty())
            if (const Value text = systemProperty(u"getProperty", args.first(1)); text.bits) {
                const std::u16string made = owner == u"Ljava/lang/Integer;" ? u"(Ljava/lang/String;)Ljava/lang/Integer;" : u"(Ljava/lang/String;)Ljava/lang/Long;";
                try {
                    if (const auto value = lang.invoke(heap, owner, u"decode", made, true, {&text, 1})) return *value;
                } catch (const JavaException& no) {
                    if (no.type != u"Ljava/lang/NumberFormatException;") throw;
                }
            }
        if (args.size() < 2) return {ValueKind::Reference, 0};
        return signature.starts_with(u"(Ljava/lang/String;L") ? args[1] : Value{ValueKind::Reference, lang.box(heap, owner, args[1].bits)};
    }
    // The native half of libcore.io.EngineObjects (boot/java), for java.io's object streams.
    std::optional<Value> savedObjects(std::u16string_view name, std::span<const Value> args) {
        if (args.empty() || !args[0].bits) throw JavaException{u"Ljava/lang/NullPointerException;"};
        if (name == u"signature") {
            const auto member = reflect.read(uint32_t(args[0].bits));
            return member ? std::optional(Value{ValueKind::Reference, machine->heap().newString(member->signature)}) : std::nullopt;
        }
        const auto type = machine->classMirrorType(uint32_t(args[0].bits));
        if (!type) return std::nullopt;
        if (name == u"isJava") return Value{ValueKind::Word, machine->classInfo(*type).defined};
        if (name == u"hasClinit") return Value{ValueKind::Word, machine->hasMethod(*type, u"<clinit>", u"()V", true)};
        if (name != u"make" || args.size() < 2 || !args[1].bits) return std::nullopt;
        const auto from = machine->classMirrorType(uint32_t(args[1].bits));
        if (!from) return std::nullopt;
        const auto made = machine->make(*type, *from);
        if (const auto* raised = std::get_if<JavaException>(&made)) throw *raised;
        const Value object = std::get<Value>(made);
        if (*from != u"Ljava/lang/Object;" && !machine->classInfo(*from).defined) external(*from, u"<init>", u"()V", false, false, {&object, 1});
        return object;
    }
    // java.lang.reflect.Array: an array whose type is known only while the game runs.
    std::optional<Value> reflectArray(std::u16string_view name, std::span<const Value> args) {
        auto& heap = machine->heap();
        const auto need = [](const Value& value) {
            if (!value.bits) throw JavaException{u"Ljava/lang/NullPointerException;"};
            return uint32_t(value.bits);
        };
        if (args.empty()) return std::nullopt;
        if (name == u"newInstance" && args.size() == 2) {
            const auto item = machine->classMirrorType(need(args[0]));
            if (!item) return std::nullopt;
            if (*item == u"V") throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
            if (args[1].kind != ValueKind::Reference) return Value{ValueKind::Reference, heap.array(u"[" + *item, int32_t(args[1].bits))};
            const uint32_t sizes = need(args[1]), depth = heap.length(sizes);
            if (!depth || depth > 255) throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
            const std::function<uint32_t(uint32_t)> build = [&](uint32_t level) {
                const auto length = int32_t(heap.element(sizes, int32_t(level)).bits);
                const uint32_t made = heap.array(std::u16string(depth - level, u'[') + *item, length);
                if (level + 1 < depth) for (int32_t i = 0; i < length; ++i) heap.setElement(made, i, {ValueKind::Reference, build(level + 1)});
                return made;
            };
            return Value{ValueKind::Reference, build(0)};
        }
        const uint32_t array = need(args[0]);
        const std::u16string type = heap.typeOf(array);
        if (!type.starts_with(u'[')) throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
        if (name == u"getLength") return Value{ValueKind::Word, heap.length(array)};
        if (args.size() < 2) return std::nullopt;
        const auto index = int32_t(args[1].bits);
        const char16_t item = type[1];
        static const std::map<char16_t, std::u16string> kBoxes{{u'Z', u"Ljava/lang/Boolean;"}, {u'B', u"Ljava/lang/Byte;"}, {u'C', u"Ljava/lang/Character;"},
            {u'S', u"Ljava/lang/Short;"}, {u'I', u"Ljava/lang/Integer;"}, {u'J', u"Ljava/lang/Long;"}, {u'F', u"Ljava/lang/Float;"}, {u'D', u"Ljava/lang/Double;"}};
        const auto box = kBoxes.find(item);
        if (name == u"get") {
            const Value value = heap.element(array, index);
            return box == kBoxes.end() ? value : Value{ValueKind::Reference, lang.box(heap, box->second, value.bits)};
        }
        if (name == u"set" && args.size() == 3) {
            if (box == kBoxes.end()) heap.setElement(array, index, args[2]);
            else {
                const uint32_t value = need(args[2]);
                if (heap.typeOf(value) != box->second) throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
                heap.setElement(array, index, {item == u'J' || item == u'D' ? ValueKind::Wide : ValueKind::Word, heap.held(value)});
            }
            return Value{ValueKind::Void};
        }
        static const std::map<std::u16string_view, char16_t> kExact{{u"Boolean", u'Z'}, {u"Byte", u'B'}, {u"Char", u'C'}, {u"Short", u'S'}, {u"Int", u'I'}, {u"Long", u'J'}, {u"Float", u'F'}, {u"Double", u'D'}};
        const auto exact = kExact.find(name.substr(std::min<size_t>(3, name.size())));
        if (exact == kExact.end()) return std::nullopt;
        if (exact->second != item) throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
        if (name.starts_with(u"get")) return heap.element(array, index);
        heap.setElement(array, index, args[2]);
        return Value{ValueKind::Void};
    }
    // Where an exception was made, or where this thread is now (0): class and method, the innermost first.
    std::vector<std::pair<std::string, std::string>> stackOf(uint32_t throwable, size_t most = 40) {
        std::vector<std::pair<std::string, std::string>> out;
        for (const auto& place : throwable ? lang.placesOf(throwable) : callers(most)) {
            const auto id = place.file->method(place.method);
            const auto& owner = place.file->type(id.owner);
            const std::string name = toMutf8(place.file->string(id.name));
            if (throwable && out.empty() && name == "<init>" && machine->isAssignable(machine->heap().typeOf(throwable), owner)) continue;   // its own constructors
            std::string cls = className(owner);
            std::replace(cls.begin(), cls.end(), '/', '.');
            out.emplace_back(std::move(cls), name);
            if (out.size() == most) break;
        }
        return out;
    }
    uint32_t make(std::u16string_view type) {
        const auto made = machine->instantiate(type, u"()V", {});
        if (const auto* ex = std::get_if<JavaException>(&made)) throw *ex;
        return uint32_t(std::get<Value>(made).bits);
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

    // A number as an object: it crosses with its value.
    static bool isBox(const std::string& cls) {
        static const std::set<std::string> kBoxes{"java/lang/Boolean", "java/lang/Byte", "java/lang/Character", "java/lang/Short",
                                                  "java/lang/Integer", "java/lang/Long", "java/lang/Float", "java/lang/Double"};
        return kBoxes.contains(cls);
    }

    // Both of these take the lock of the objects outside first and `references` second. Code outside may already hold the
    // first when it asks for an object, so the other order leaves two threads waiting for each other.
    uint32_t importReference(Jni& j, jobject handle) {
        if (!handle) return 0;
        std::unique_lock jniLock(j.mu);
        std::unique_lock lock(references);
        if (auto it = fromJni.find(handle); it != fromJni.end()) return it->second;
        const auto* object = j.get(handle);
        if (!object) throw FormatError("invalid JNI object reference");
        const bool isClassObj = object->isClass;
        const std::string cls = object->cls, text = object->str;
        const char elem = object->elem;
        const auto boxed = isBox(cls) ? object->fields.find("value") : object->fields.end();
        const std::optional<uint64_t> value = boxed == object->fields.end() ? std::nullopt : std::optional<uint64_t>(boxed->second);
        const size_t length = !elem ? 0 : elem == 'L' ? object->refs.size() : object->data.size() / elementBytes(elem);
        uint32_t made = 0;
        if (!isClassObj && !elem && (cls.starts_with("java/util/") || cls == "java/io/PrintStream") && machine->hasConstructor(descriptor(cls))) {
            // One of Android's own classes that the code outside made without its constructor. That is Java code: no locks.
            lock.unlock();
            jniLock.unlock();
            made = make(descriptor(cls));
            jniLock.lock();
            lock.lock();
            if (auto it = fromJni.find(handle); it != fromJni.end()) return it->second;
        }
        auto& heap = machine->heap();
        uint32_t ref;
        if (isClassObj) {
            ref = machine->classMirror(descriptor(cls));
        } else if (elem) {
            if (length > INT32_MAX) throw JavaException{u"Ljava/lang/OutOfMemoryError;"};
            ref = heap.array(descriptor(cls), int32_t(length));
        } else {
            ref = made ? made : cls == "java/lang/String" ? heap.newString(fromUtf8(text)) : value ? lang.box(heap, descriptor(cls), *value) : heap.object(descriptor(cls));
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
        std::lock_guard jniLock(j.mu);
        std::lock_guard lock(references);
        if (auto it = toJni.find(reference); it != toJni.end()) {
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
            if (auto* object = j.get(out)) object->cls = cls;
        } else if (cls == "java/lang/Class") {
            if (auto target = machine->classMirrorType(reference)) {
                out = j.classFor(className(*target));
            } else {
                out = j.newObject(cls);
            }
        } else {
            out = cls == "java/lang/String" ? j.newString(toMutf8(heap.string(reference))) : j.newObject(cls);
            if (isBox(cls)) if (auto* object = j.get(out)) object->fields["value"] = heap.held(reference);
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

    // "Boot into Android": Android's own framework runs, and only the native methods under it are HydrogenVM's.
    int systemSdk() {   // Android 4.0.4, or what the app is for at the least: it asks about what came later than that
        auto& j = jni(process);
        std::lock_guard lock(j.mu);
        return std::max(15, int(j.staticFields["hvm.leastSdk"]));
    }
    void bootSystem(ClassPath& path, const std::string& folder) {
        std::ifstream in(std::filesystem::path(folder) / "classes.dex", std::ios::binary);
        if (!in) throw std::runtime_error("Android's own framework isn't in " + folder);
        const auto read = [](std::ifstream& from) { return std::make_shared<const File>(std::vector<uint8_t>((std::istreambuf_iterator<char>(from)), {})); };
        path.setSystem(read(in), hostsClass);
        android = std::make_unique<SystemNatives>(SystemNatives::Host{
            folder,
            [this] {
                const Surface screen = surfaceFor(process);
                ResDevice device;
                device.language = process.phoneLanguage().androidLanguage(), device.region = process.phoneLanguage().region;
                device.portrait = screen.portrait, device.sdk = uint16_t(systemSdk()), device.densityDpi = uint16_t(screen.scale * 160);
                device.widthDp = uint16_t(float(screen.width) / screen.scale), device.heightDp = uint16_t(float(screen.height) / screen.scale);
                return device;
            },
            [this](int level, const std::string& tag, const std::string& text) {
                process.logf(level >= 6 ? LogLevel::Error : level == 5 ? LogLevel::Warning : LogLevel::Info, "AndroidLog/%c [%s]: %s",
                             level >= 2 && level <= 7 ? "vdiwea"[level - 2] : '?', tag.c_str(), text.c_str());
            },
            [this](uint32_t bitmap) {
                if (const auto picture = drawing.pictureOf(*machine, bitmap)) showWindow(process, std::make_shared<const Graphics::Image>(*picture->image));
            },
            [this] { return overGl(process); },
            [this] { return systemSdk(); },
            [this](bool portrait) { turnScreen(process, portrait); },
            [this] {
                auto& j = jni(process);
                std::lock_guard lock(j.mu);
                j.staticFields["hvm.activityFinished"] = 1;
            },
            [this](const std::string& folder, const std::string& intent) {
                openNext(process, {process.hostPath(folder), intent});
                auto& j = jni(process);
                std::lock_guard lock(j.mu);
                j.staticFields["hvm.activityFinished"] = 1;
            },
            [this](const std::string& path) { return process.hostPath(path); },
            [this](const std::string& what) { process.reportMissing("Android " + what); },
            [] { return hostBattery(); },
            &process.mixer(),
            [this, &path, read](const std::string& folder) {
                const auto real = std::filesystem::path(process.hostPath(folder));
                std::error_code none;
                if (std::filesystem::equivalent(real, process.bundlePath(), none)) return;
                path.add(folder, [&] {
                    std::ifstream from(real / "classes.dex", std::ios::binary);
                    if (!from) throw std::runtime_error("No classes in " + folder);
                    return read(from);
                });
            },
            [this](int32_t width, int32_t height) { fixScreenWindow(process, width, height); },
            [this] { return bool(process.config().vibrate); },
            [this](std::vector<uint32_t> pattern, int from) { process.vibrate({.pattern = std::move(pattern), .repeatFrom = from}); },
            [this] { return process.config().internetAccess; },
        });
        drawing.setAssets([this](int32_t number) { return android->asset(number); });
    }

    // Classes that the engine itself has.
    bool knownOutsideDex(std::u16string_view descriptor) {
        if (CoreLang::hasClass(descriptor) ||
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
        if (android && isAndroid(className(descriptor)) && !hostsClass(descriptor)) return false;   // Android's own framework has it, or nobody
        if (knownOutsideDex(descriptor)) return true;
        const std::string cls = className(descriptor);
        process.reportMissing("DEX class " + cls);
        return isAndroid(cls);   // an object that does nothing; its methods go to answerMissing
    }

    // Of Android's own classes, those that the engine's stand for there too: they play on the emulator's mixer, or give a picture to its graphics.
    static bool hostsClass(std::u16string_view type) {
        return type.starts_with(u"Landroid/media/AudioTrack") || type.starts_with(u"Landroid/media/SoundPool") || type == u"Landroid/opengl/GLUtils;";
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
        if (args.size() < 2 || !args[1].bits) return std::nullopt;
        const uint32_t object = uint32_t(args[1].bits);
        if (name == u"arrayBaseOffset") return Value{ValueKind::Word, 16};
        if (name == u"arrayIndexScale") {
            const auto type = machine->classMirrorType(object);
            const int32_t size = type ? Machine::elementSize(*type) : 0;
            return Value{ValueKind::Word, uint32_t(size ? size : 4)};
        }
        if (name == u"objectFieldOffset") {
            const auto field = reflect.read(object);
            if (!field) return std::nullopt;
            const auto number = machine->fieldNumber(field->owner, field->name);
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

    // Does the host have its own toString, hashCode or equals for this object's class or one above it?
    // Then: that class's name, kept here.
    const std::u16string* hostsOwn(uint32_t object, std::u16string_view name) {
        static constexpr std::array<std::pair<std::u16string_view, std::string_view>, 3> kMethods{{
            {u"toString", ".toString()Ljava/lang/String;"}, {u"hashCode", ".hashCode()I"}, {u"equals", ".equals(Ljava/lang/Object;)Z"}}};
        const auto at = std::find_if(kMethods.begin(), kMethods.end(), [&](const auto& m) { return m.first == name; });
        if (at == kMethods.end()) return nullptr;
        const auto type = machine->heap().typeOf(object);
        const unsigned bit = 1u << (at - kMethods.begin());
        {
            std::shared_lock lock(hostsOwnMutex);
            if (const auto known = hostsOwnOf.find(type); known != hostsOwnOf.end()) return known->second & bit ? &known->first : nullptr;
        }
        std::u16string above = type;
        for (auto info = machine->classInfo(above); info.defined; info = machine->classInfo(above)) above = info.superName;
        unsigned found = 0;
        if (above.starts_with(u'L')) {
            auto& j = jni(process);
            std::lock_guard lock(j.mu);
            std::string cls = className(above);
            for (unsigned depth = 0; depth < 64 && !cls.empty() && cls != "java/lang/Object"; ++depth, cls = j.superOf(cls))
                for (size_t i = 0; i < kMethods.size(); ++i)
                    if (j.impls.contains(cls + std::string(kMethods[i].second))) found |= 1u << i;
        }
        std::unique_lock lock(hostsOwnMutex);
        const auto kept = hostsOwnOf.emplace(type, found).first;
        return found & bit ? &kept->first : nullptr;
    }
    std::shared_mutex hostsOwnMutex;
    std::unordered_map<std::u16string, unsigned> hostsOwnOf;   // by class, a bit for each method

    std::optional<Value> external(std::u16string_view owner, std::u16string_view name,
                                  std::u16string_view signature, bool stat, bool native,
                                  std::span<const Value> args) {
        if (native && owner == u"Llibcore/io/EngineObjects;")
            if (const auto value = savedObjects(name, args)) return *value;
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
            const bool loads = android && !stat && name == u"loadClass" && args.size() == 2 && args[1].bits && owner.ends_with(u"ClassLoader;");
            if (loads || (stat && owner == u"Ljava/lang/Class;" && name == u"forName" && !args.empty() && args[0].bits)) {
                std::u16string type = machine->heap().string(uint32_t(args[loads].bits));
                std::replace(type.begin(), type.end(), u'.', u'/');
                if (!type.starts_with(u'[')) type = u"L" + type + u";";
                if (type.starts_with(u'L') && !machine->classInfo(type).defined && !knownOutsideDex(type))
                    throw JavaException{u"Ljava/lang/ClassNotFoundException;"};
                return Value{ValueKind::Reference, machine->classMirror(type)};
            }
            if (!stat && owner == u"Ljava/lang/Object;" && name == u"clone" && !args.empty() && args[0].bits && machine->classInfo(machine->heap().typeOf(uint32_t(args[0].bits))).defined)
                return Value{ValueKind::Reference, machine->clone(uint32_t(args[0].bits))};
            if (owner == u"Ljava/lang/Class;" && (name == u"getEnumConstants" || name == u"isEnum") && !args.empty() && args[0].bits) {
                const auto target = machine->classMirrorType(uint32_t(args[0].bits));
                const bool enumeration = target && machine->classInfo(*target).superName == u"Ljava/lang/Enum;";   // and not one constant's own class
                if (name == u"isEnum") return Value{ValueKind::Word, enumeration};
                if (!enumeration) return Value{ValueKind::Reference, 0};
                const auto all = machine->callStatic(*target, u"values", u"()[" + *target, {});
                if (const auto* raised = std::get_if<JavaException>(&all)) throw *raised;
                return std::get<Value>(all);
            }
            if (!stat && owner == u"Ljava/lang/Class;" && name == u"getComponentType" && args.size() == 1 && args[0].bits)   // int.class for int[]
                if (const auto target = machine->classMirrorType(uint32_t(args[0].bits)))
                    return Value{ValueKind::Reference, target->starts_with(u'[') ? machine->classMirror(target->substr(1)) : 0u};
            if (!stat && owner == u"Ljava/lang/Class;" && name == u"getModifiers" && args.size() == 1 && args[0].bits)   // an array is as visible as what it holds
                if (const auto target = machine->classMirrorType(uint32_t(args[0].bits)); target && target->starts_with(u'[')) {
                    const auto item = target->substr(target->find_first_not_of(u'['));
                    const auto info = item.starts_with(u'L') ? machine->classInfo(item) : Machine::ClassInfo{};
                    return Value{ValueKind::Word, 0x410u | (info.defined ? info.flags & 7u : 1u)};
                }
            if (!stat && name == u"getDeclaringClass" && !args.empty() && args[0].bits && machine->isAssignable(machine->heap().typeOf(uint32_t(args[0].bits)), u"Ljava/lang/Enum;")) {
                std::u16string type = machine->heap().typeOf(uint32_t(args[0].bits));
                for (auto info = machine->classInfo(type); info.defined && info.superName != u"Ljava/lang/Enum;"; info = machine->classInfo(type)) type = info.superName;
                return Value{ValueKind::Reference, machine->classMirror(type)};
            }
            if (stat && owner == u"Ljava/lang/Thread;" && name == u"holdsLock" && args.size() == 1) {
                if (!args[0].bits) throw JavaException{u"Ljava/lang/NullPointerException;"};
                return Value{ValueKind::Word, machine->heap().holds(uint32_t(args[0].bits))};
            }
            if (stat && owner == u"Ljava/lang/reflect/Array;")
                if (const auto value = reflectArray(name, args)) return *value;
            if (stat && owner == u"Ljava/lang/System;" && (name == u"getProperty" || name == u"setProperty" || name == u"clearProperty" || name == u"getProperties" || name == u"setProperties"))
                return systemProperty(name, args);
            if (stat && owner == u"Ljava/lang/System;" && name == u"getenv" && args.empty()) return Value{ValueKind::Reference, make(u"Ljava/util/HashMap;")};
            if (stat && (owner == u"Ljava/lang/Integer;" || owner == u"Ljava/lang/Long;") && (name == u"getInteger" || name == u"getLong") && !args.empty())
                return numberProperty(owner, signature, args);
            if (stat && owner == u"Ljava/lang/String;" && name == u"format" && args.size() >= 2)
                if (auto value = formatted(args)) return value;
            if (owner == u"Lsun/misc/Unsafe;" && !stat)
                if (auto value = unsafe(name, args)) return value;
            if (!stat && owner == u"Ljava/lang/Object;" && !args.empty() && args[0].bits)
                if (const auto* own = hostsOwn(uint32_t(args[0].bits), name)) owner = *own;
            if (!stat && (name == u"printStackTrace" || name == u"getStackTrace") && owner != u"Ljava/lang/Thread;")
                owner = u"Ljava/lang/Throwable;";   // the host has them, for every exception
            else
                if (auto value = lang.invoke(machine->heap(), owner, name, signature, stat, args)) return value;
            if (auto value = CoreMath::invoke(owner, name, signature, stat, args)) return value;
            if (auto value = random.invoke(machine->heap(), owner, name, signature, stat, args)) {
                // Random's constructors set the seed with setSeed, which the game's class may have its own of.
                if (name == u"<init>" && owner == u"Ljava/util/Random;")
                    if (const auto& type = machine->heap().typeOf(uint32_t(args[0].bits)); type != owner && !type.starts_with(u"Ljava/security/") && machine->hasMethod(type, u"setSeed", u"(J)V", false)) {
                        const std::array all{args[0], args.size() > 1 ? args[1] : Value{ValueKind::Wide, uint64_t(std::chrono::steady_clock::now().time_since_epoch().count())}};
                        const auto made = machine->callInstance(type, u"setSeed", u"(J)V", all, false);
                        if (const auto* raised = std::get_if<JavaException>(&made)) throw *raised;
                    }
                return value;
            }
            if (auto value = reflect.invoke(*machine, lang, owner, name, stat, args)) return value;
            if (auto value = regex.invoke(machine->heap(), lang, owner, name, signature, stat, args)) return value;
        }
        if (native && android)
            if (auto value = android->invoke(*machine, owner, name, signature, stat, args)) return value;
        if (native)
            if (auto value = databases.invoke(*machine, owner, name, signature, stat, args)) return value;
        if (native)
            if (auto value = drawing.invoke(*machine, owner, name, signature, stat, args)) return value;
        if (native && name == u"VMSupportsCS8" && owner == u"Ljava/util/concurrent/atomic/AtomicLong;")
            return Value{ValueKind::Word, 1};   // Unsafe swaps a long in one step
        auto& j = jni(process);
        Ctx x{process, process.currentThread().cpu, process.mem()};
        const auto cls = className(owner), method = toMutf8(name), sig = toMutf8(signature);
        const auto self = stat ? j.classFor(cls) : exportReference(j, uint32_t(args.front().bits));
        std::vector<JValue> values;
        for (const auto& value : args.subspan(stat ? 0 : 1)) values.push_back(toNative(j, value));
        JValue result = 0;
        if (native) {
            if (!j.dexNative(x, cls, method, sig, self, values, result)) {
                JMethod own;   // the host's half of one of Android's classes
                if (owner.starts_with(u"Landroid/graphics/") || owner.starts_with(u"Landroid/opengl/") || owner.starts_with(u"Llibcore/") || owner == u"Ljava/math/BigInt;" || android) {
                    std::lock_guard lock(j.mu);
                    if (const auto it = j.impls.find(cls + "." + method + sig); it != j.impls.end()) own = it->second;
                }
                if (!own && android)   // OpenGL for Java
                    if (const auto value = javaGl(j, x, cls, method, sig, values)) own = [value](Jni&, Ctx&, jobject, const auto&) { return *value; };
                if (!own) {
                    if (isAndroid(cls)) process.reportMissing("DEX " + cls + "." + method + sig);
                    return std::nullopt;
                }
                result = own(j, x, self, values);
            }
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
            if (!target && !stat && owner != u"Ljava/lang/Object;")   // hashCode, equals, toString: every class has them
                if (auto value = lang.invoke(machine->heap(), u"Ljava/lang/Object;", name, signature, false, args)) return value;
            if (!target && !stat && owner != u"Ljava/lang/Throwable;" && machine->isAssignable(owner, u"Ljava/lang/Throwable;"))   // getMessage of any
                if (auto value = lang.invoke(machine->heap(), u"Ljava/lang/Throwable;", name, signature, false, args)) return value;
            if (!target && !stat) {   // the engine's own FileInputStream, and what Android's InputStream above it does
                // A class of the game over the engine's own counts as the engine's.
                std::string from = startType;
                for (const auto& t : dexChain)
                    if (!machine->classInfo(descriptor(t)).defined) { from = t; break; }
                std::string at = from;
                for (unsigned depth = 0; depth < 64 && !at.empty() && !machine->classInfo(descriptor(at)).defined; ++depth) {
                    std::lock_guard lock(j.mu);
                    at = j.superOf(at);
                }
                if (at != from)
                    for (auto info = machine->classInfo(descriptor(at)); info.defined; info = machine->classInfo(info.superName)) {
                        if (!machine->hasMethod(info.name, name, signature, false)) continue;
                        const auto made = machine->callInstance(info.name, name, signature, args, true);
                        if (const auto* raised = std::get_if<JavaException>(&made)) throw *raised;
                        return std::get<Value>(made);
                    }
            }
            if (!target && stat && cls.starts_with("android/opengl/GLES3")) {   // GLES30 extends GLES20, GLES31 extends GLES30
                static constexpr std::u16string_view kTwo = u"Landroid/opengl/GLES20;";
                if (machine->hasMethod(kTwo, name, signature, true)) {
                    const auto made = machine->callStatic(kTwo, name, signature, args);
                    if (const auto* raised = std::get_if<JavaException>(&made)) throw *raised;
                    return std::get<Value>(made);
                }
                {
                    std::lock_guard lock(j.mu);
                    if (const auto it = j.impls.find("android/opengl/GLES20." + method + sig); it != j.impls.end()) target = it->second;
                }
                if (!target)
                    if (const auto value = javaGl(j, x, cls, method, sig, values)) target = [value](Jni&, Ctx&, jobject, const auto&) { return *value; };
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
        try {
            return toDex(j, returnType(sig), result);
        } catch (const FormatError& e) {
            throw FormatError(std::string(e.what()) + " from " + cls + "." + method + sig);
        }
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
    CoreLang lang;
    std::once_flag propertiesOnce;
    std::atomic<uint32_t> systemProperties = 0;
    CoreRandom random;
    CoreRegex regex;
    CoreReflect reflect;
    Drawing drawing;
    Databases databases{[this] { return sqliteFiles(process); }};
    std::unique_ptr<SystemNatives> android;   // not with a game on its own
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
    // An object of the engine's own class (FileInputStream), or of the game's class over it, under a class from a DEX
    // file (InputStream): what the engine has itself goes first, then what the class above has.
    std::string from;
    if (!method.isStatic && !nonvirtual && !receiverClass.empty() && method.name != "<init>" && !machine.hasMethod(actual, name, sig, false)) {
        std::string at = receiverClass;
        for (unsigned depth = 0; from.empty() && depth < 64 && !at.empty() && at != "java/lang/Object"; ++depth) {
            {
                std::lock_guard lock(j.mu);
                if (j.impls.contains(at + "." + method.name + method.sig)) return false;
            }
            const auto info = machine.classInfo(descriptor(at));
            if (info.defined && machine.hasMethod(descriptor(at), name, sig, false)) from = at;
            else at = info.defined ? (info.superName.empty() ? std::string{} : className(info.superName)) : j.superOf(at);
        }
    }
    const auto parameterTypes = argTypes(method.sig);
    if (parameterTypes.size() != args.size()) throw FormatError("JNI DEX argument count mismatch");
    std::vector<Value> converted;
    if (!method.isStatic) converted.push_back({ValueKind::Reference, bridge.importReference(j, receiver)});
    for (size_t i = 0; i < args.size(); ++i) converted.push_back(bridge.toDex(j, parameterTypes[i], args[i]));
    const auto execution = method.isStatic ? machine.callStatic(cls, name, sig, converted) :
        machine.callInstance(from.empty() ? cls : descriptor(from), name, sig, converted, nonvirtual || !from.empty() || method.name == "<init>");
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
    for (int depth = 0; cur && depth < 6; ++depth) {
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
            for (const auto& [owner, name] : bridge.stackOf(dexRef, 8)) description += " at " + owner + "." + name;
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

jobject causeOf(Process& process, Jni& j, jobject exception) {
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine || !exception) return 0;
    const uint32_t from = bridge.importReference(j, exception);
    const auto cause = bridge.lang.invoke(bridge.machine->heap(), u"Ljava/lang/Throwable;", u"getCause", u"()Ljava/lang/Throwable;", false, std::array{Value{ValueKind::Reference, from}});
    return cause && cause->bits && uint32_t(cause->bits) != from ? bridge.exportReference(j, uint32_t(cause->bits)) : 0;
}

std::vector<std::pair<std::string, std::string>> stackTrace(Process& process, Jni& j, jobject throwable) {
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine) return {};
    return bridge.stackOf(throwable ? bridge.importReference(j, throwable) : 0);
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

std::shared_ptr<Picture> pictureFromJni(Process& process, Jni& j, jobject bitmap) {
    auto& bridge = process.service<Bridge>();
    return bridge.machine && bitmap ? bridge.drawing.pictureOf(*bridge.machine, bridge.importReference(j, bitmap)) : nullptr;
}
std::shared_ptr<Picture> pictureFromJni(Process& process, uint32_t handle) { return process.service<Bridge>().drawing.pictureOf(int32_t(handle)); }
uint32_t typefaceFromJni(Process& process, std::vector<uint8_t> file) { return uint32_t(process.service<Bridge>().drawing.typeface(std::move(file))); }
jobject bitmapFromJni(Process& process, Jni& j, std::shared_ptr<Picture> picture) {
    auto& bridge = process.service<Bridge>();
    return bridge.machine ? bridge.exportReference(j, bridge.drawing.newBitmap(*bridge.machine, std::move(picture), true, -1)) : 0;
}

jobject plainTextFromJni(Process& process, Jni& j, jobject object) {
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine || !object) return 0;
    auto& heap = bridge.machine->heap();
    return bridge.exportReference(j, heap.newString(bridge.lang.plainText(heap, bridge.importReference(j, object))));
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

jobject classFromDescriptor(Process& process, Jni& j, const std::string& type) {
    auto& bridge = process.service<Bridge>();
    if (bridge.machine) return bridge.exportReference(j, bridge.machine->classMirror(fromUtf8(type)));
    return j.classFor(type.size() > 2 && type[0] == 'L' ? type.substr(1, type.size() - 2) : type);
}

bool classAnnotatedFromJni(Process& process, const std::string& cls, const std::string& with) {
    auto& bridge = process.service<Bridge>();
    return bridge.machine && bridge.machine->annotated(descriptor(cls), descriptor(with));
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

// Native code may ask for these through JNI as well.
void registerReflection(Jni& j) {
    const std::string cls = "java/lang/Class", method = "java/lang/reflect/Method", field = "java/lang/reflect/Field", constructor = "java/lang/reflect/Constructor";
    const auto add = [&](const std::string& owner, const std::string& name, const std::string& signature) {
        j.method(owner, name, signature, [owner, name, signature](Jni& j, Ctx& x, jobject self, const auto& given) {
            auto& bridge = x.proc.template service<Bridge>();
            if (!bridge.machine) return JValue(0);
            std::vector<Value> args{{ValueKind::Reference, bridge.importReference(j, self)}};
            const auto types = argTypes(signature);
            for (size_t i = 0; i < types.size(); ++i) args.push_back(bridge.toDex(j, types[i], given[i]));
            try {
                const auto value = bridge.reflect.invoke(*bridge.machine, bridge.lang, descriptor(owner), fromUtf8(name), false, args);
                return value ? bridge.toNative(j, *value) : JValue(0);
            } catch (const JavaException& raised) {
                pendingException(x.proc) = bridge.exportReference(j, raised.reference ? raised.reference : bridge.machine->heap().object(raised.type));
                return JValue(0);
            }
        });
    };
    const std::string m = "Ljava/lang/reflect/Method;", f = "Ljava/lang/reflect/Field;", c = "Ljava/lang/reflect/Constructor;";
    for (const std::string& which : {"get", "getDeclared"}) {
        add(cls, which + "Method", "(Ljava/lang/String;[Ljava/lang/Class;)" + m);
        add(cls, which + "Methods", "()[" + m);
        add(cls, which + "Field", "(Ljava/lang/String;)" + f);
        add(cls, which + "Fields", "()[" + f);
        add(cls, which + "Constructor", "([Ljava/lang/Class;)" + c);
        add(cls, which + "Constructors", "()[" + c);
    }
    for (const auto& member : {method, field, constructor}) {
        j.superclasses[member] = "java/lang/reflect/AccessibleObject";
        for (const char* name : {"getName", "toString", "toGenericString"}) add(member, name, "()Ljava/lang/String;");
        add(member, "getDeclaringClass", "()Ljava/lang/Class;");
        for (const char* name : {"getModifiers", "hashCode"}) add(member, name, "()I");
        add(member, "isSynthetic", "()Z");
        add(member, "equals", "(Ljava/lang/Object;)Z");
        if (member == field) continue;
        for (const char* name : {"getParameterTypes", "getExceptionTypes"}) add(member, name, "()[Ljava/lang/Class;");
        add(member, "getGenericParameterTypes", "()[Ljava/lang/reflect/Type;");
        add(member, "isVarArgs", "()Z");
    }
    add(method, "getReturnType", "()Ljava/lang/Class;");
    add(method, "getGenericReturnType", "()Ljava/lang/reflect/Type;");
    add(method, "isBridge", "()Z");
    add(method, "invoke", "(Ljava/lang/Object;[Ljava/lang/Object;)Ljava/lang/Object;");
    add(constructor, "newInstance", "([Ljava/lang/Object;)Ljava/lang/Object;");
    add(field, "getType", "()Ljava/lang/Class;");
    add(field, "getGenericType", "()Ljava/lang/reflect/Type;");
    add(field, "isEnumConstant", "()Z");
    add(field, "get", "(Ljava/lang/Object;)Ljava/lang/Object;");
    add(field, "set", "(Ljava/lang/Object;Ljava/lang/Object;)V");
    for (const auto& [name, type] : {std::pair{"Boolean", "Z"}, {"Byte", "B"}, {"Char", "C"}, {"Short", "S"}, {"Int", "I"}, {"Long", "J"}, {"Float", "F"}, {"Double", "D"}}) {
        add(field, std::string("get") + name, std::string("(Ljava/lang/Object;)") + type);
        add(field, std::string("set") + name, std::string("(Ljava/lang/Object;") + type + ")V");
    }
}

std::vector<jobject> collectionElementsFromJni(Process& process, Jni& j, jobject ref) {
    std::vector<jobject> out;
    if (!ref) return out;
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine) return out;
    const uint32_t dexId = bridge.importReference(j, ref);
    const auto items = bridge.elements(dexId);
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
    const auto entries = bridge.mappings(dexId);
    out.reserve(entries.size());
    for (const auto& [k, v] : entries)
        out.emplace_back(bridge.exportReference(j, k), bridge.exportReference(j, v));
    return out;
}

jobject makeCollectionFromJni(Process& process, Jni& j, bool isSet, const std::vector<jobject>& items) {
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine) return j.newObject(isSet ? "java/util/HashSet" : "java/util/ArrayList");
    const uint32_t id = bridge.make(isSet ? u"Ljava/util/HashSet;" : u"Ljava/util/ArrayList;");
    for (const jobject item : items) bridge.call(id, u"add", u"(Ljava/lang/Object;)Z", {bridge.importReference(j, item)});
    return bridge.exportReference(j, id);
}

jobject makeMapFromJni(Process& process, Jni& j, const std::vector<std::pair<jobject, jobject>>& entries) {
    auto& bridge = process.service<Bridge>();
    if (!bridge.machine) return j.newObject("java/util/HashMap");
    const uint32_t id = bridge.make(u"Ljava/util/HashMap;");
    for (const auto& [k, v] : entries)
        bridge.call(id, u"put", u"(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;", {bridge.importReference(j, k), bridge.importReference(j, v)});
    return bridge.exportReference(j, id);
}

void registerFormat(Jni& j) {
    for (const char* sig : {"(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;", "(Ljava/util/Locale;Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;"})
        j.method("java/lang/String", "format", sig, [sig](Jni& j, Ctx& x, jobject, const auto& a) {
            auto& bridge = x.proc.service<Bridge>();
            if (!bridge.machine) return a[a.size() - 2];   // a game without Java code
            std::vector<Value> args;
            for (const auto one : a) args.push_back({ValueKind::Reference, bridge.importReference(j, jobject(one))});
            const auto made = bridge.external(u"Ljava/lang/String;", u"format", fromUtf8(sig), true, false, args);
            return made ? JValue(bridge.exportReference(j, uint32_t(made->bits))) : JValue(0);
        });
}

} // namespace Hydrogen::Runtime::Android::Dex
