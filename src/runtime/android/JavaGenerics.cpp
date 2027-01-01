// HydrogenVM — java.lang.reflect.Type and its kinds: what a class file says about List<Level> beyond List. Games' JSON
// readers (libGDX, Gson) ask a field for it, to know what to make out of a list's entries.
#include "runtime/android/Jni.hpp"
#include "runtime/android/JavaExtras.hpp"
#include "runtime/android/dex/JniBridge.hpp"

namespace Hydrogen::Runtime::Android {
namespace {

const std::string kType = "java/lang/reflect/Type";

jobject typeArray(Jni& j, std::vector<jobject> types, const char* element = "java/lang/reflect/Type") {
    const jobject made = j.newArray('L', uint32_t(types.size()));
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    JObject* o = j.get(made);
    o->cls = std::string("[L") + element + ";";
    o->refs = std::move(types);
    return made;
}

// Reads the signatures of the class file format (JVMS 4.7.9.1).
struct Reader {
    Jni& j;
    Process& process;
    const std::string& text;
    size_t at = 0;

    bool next(char c) { return at < text.size() && text[at] == c ? ++at : false; }
    jobject named(const std::string& descriptor) { return Dex::classFromDescriptor(process, j, descriptor); }
    jobject object() { return named("Ljava/lang/Object;"); }
    jobject made(const char* kind, std::initializer_list<std::pair<const char*, jobject>> fields) {
        const jobject type = j.newObject(std::string("java/lang/reflect/") + kind);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        for (const auto& [name, value] : fields) j.get(type)->fields[name] = value;
        return type;
    }
    bool isClass(jobject type) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(type);
        return o && o->isClass;
    }

    jobject type() {
        if (at >= text.size()) return object();
        const size_t start = at;
        const char c = text[at++];
        if (c == '*') return made("WildcardType", {{"upper", typeArray(j, {object()})}, {"lower", typeArray(j, {})}});
        if (c == '+') return made("WildcardType", {{"upper", typeArray(j, {type()})}, {"lower", typeArray(j, {})}});
        if (c == '-') return made("WildcardType", {{"upper", typeArray(j, {object()})}, {"lower", typeArray(j, {type()})}});
        if (c == 'T') {
            const size_t end = std::min(text.find(';', at), text.size());
            const jobject name = j.newString(text.substr(at, end - at));
            at = end + 1;
            return made("TypeVariable", {{"name", name}});
        }
        if (c == '[') {
            const jobject element = type();
            if (isClass(element)) return named(text.substr(start, at - start));
            return made("GenericArrayType", {{"element", element}});
        }
        if (c != 'L') return named(std::string(1, c));
        std::string name = "L";
        std::vector<jobject> arguments;
        while (at < text.size() && text[at] != ';') {
            if (next('<')) {
                arguments.clear();   // Outer<A>.Inner<B>: Inner's count
                while (at < text.size() && !next('>')) arguments.push_back(type());
            } else {
                name += text[at] == '.' ? '$' : text[at];
                ++at;
            }
        }
        ++at;
        const jobject raw = named(name + ";");
        return arguments.empty() ? raw : made("ParameterizedType", {{"raw", raw}, {"args", typeArray(j, std::move(arguments))}});
    }
    // <T:Ljava/lang/Object;K::Ljava/util/List<TT;>;>: the names.
    std::vector<jobject> variables() {
        std::vector<jobject> out;
        if (!next('<')) return out;
        while (at < text.size() && !next('>')) {
            const size_t colon = std::min(text.find(':', at), text.size());
            const jobject name = j.newString(text.substr(at, colon - at));
            at = colon;
            std::vector<jobject> bounds;
            while (next(':')) if (at < text.size() && text[at] != ':') bounds.push_back(type());
            out.push_back(made("TypeVariable", {{"name", name}, {"bounds", typeArray(j, std::move(bounds))}}));
        }
        return out;
    }
};

std::string signatureOf(Jni& j, Ctx& x, jobject cls) {
    std::string name;
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(cls)) name = o->cls;
    }
    return name.empty() ? name : Dex::classGenericSignatureFromJni(x.proc, name);
}
jobject part(Jni& j, jobject self, const char* name) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    JObject* o = j.get(self);
    return o ? jobject(o->fields[name]) : 0;
}
std::string textOf(Jni& j, Ctx& x, jobject type) {
    std::string kind;
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(type);
        if (!o) return "null";
        kind = o->isClass ? "" : o->cls.substr(o->cls.rfind('/') + 1);
    }
    const auto all = [&](jobject list) {
        std::vector<jobject> types;
        { std::lock_guard<std::recursive_mutex> lk(j.mu); if (JObject* o = j.get(list)) types = o->refs; }
        std::string out;
        for (const jobject one : types) out += (out.empty() ? "" : ", ") + textOf(j, x, one);
        return out;
    };
    if (kind.empty()) return j.string(jobject(j.invoke(x, j.methodId("java/lang/Class", "getName", "()Ljava/lang/String;", false), type, {})));
    if (kind == "TypeVariable") return j.string(part(j, type, "name"));
    if (kind == "GenericArrayType") return textOf(j, x, part(j, type, "element")) + "[]";
    if (kind == "ParameterizedType") return textOf(j, x, part(j, type, "raw")) + "<" + all(part(j, type, "args")) + ">";
    const std::string lower = all(part(j, type, "lower")), upper = all(part(j, type, "upper"));
    return !lower.empty() ? "? super " + lower : upper == "java.lang.Object" ? "?" : "? extends " + upper;
}

} // namespace

jobject genericMember(Jni& j, Process& process, const std::string& signature, GenericPart which) {
    Reader in{j, process, signature};
    in.variables();
    if (which == GenericPart::Field) return in.type();
    std::vector<jobject> parameters;
    if (in.next('(')) while (in.at < signature.size() && !in.next(')')) parameters.push_back(in.type());
    return which == GenericPart::Returns ? in.type() : typeArray(j, std::move(parameters));
}

void registerJavaGenerics(Jni& j) {
    for (const char* kind : {"ParameterizedType", "WildcardType", "TypeVariable", "GenericArrayType"}) {
        const std::string cls = std::string("java/lang/reflect/") + kind;
        j.superclasses[cls] = kType;
        j.method(cls, "toString", "()Ljava/lang/String;", [](Jni& j, Ctx& x, jobject self, const auto&) { return JValue(j.newString(textOf(j, x, self))); });
        j.method(cls, "hashCode", "()I", [](Jni& j, Ctx& x, jobject self, const auto&) { return JValue(uint32_t(std::hash<std::string>{}(textOf(j, x, self)))); });
        j.method(cls, "equals", "(Ljava/lang/Object;)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) {
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                JObject *own = j.get(self), *other = j.get(jobject(a[0]));
                if (!own || !other || own->isClass != other->isClass || own->cls != other->cls) return JValue(0);
            }
            return JValue(textOf(j, x, self) == textOf(j, x, jobject(a[0])));
        });
    }
    j.superclasses[kType] = "java/lang/Object";
    const auto get = [&j](const char* kind, const char* method, const char* returns, const char* field) {
        j.method(std::string("java/lang/reflect/") + kind, method, std::string("()") + returns, [field](Jni& j, Ctx&, jobject self, const auto&) { return JValue(part(j, self, field)); });
    };
    const char* one = "Ljava/lang/reflect/Type;";
    const char* many = "[Ljava/lang/reflect/Type;";
    get("ParameterizedType", "getRawType", one, "raw");
    get("ParameterizedType", "getActualTypeArguments", many, "args");
    get("GenericArrayType", "getGenericComponentType", one, "element");
    get("WildcardType", "getUpperBounds", many, "upper");
    get("WildcardType", "getLowerBounds", many, "lower");
    get("TypeVariable", "getName", "Ljava/lang/String;", "name");
    get("TypeVariable", "getBounds", many, "bounds");
    j.method("java/lang/reflect/ParameterizedType", "getOwnerType", "()Ljava/lang/reflect/Type;", [](Jni& j, Ctx& x, jobject self, const auto&) {
        return j.invoke(x, j.methodId("java/lang/Class", "getDeclaringClass", "()Ljava/lang/Class;", false), part(j, self, "raw"), {});
    });
    const std::string cls = "java/lang/Class";
    j.method(cls, "getGenericSuperclass", "()Ljava/lang/reflect/Type;", [](Jni& j, Ctx& x, jobject self, const auto&) {
        const std::string signature = signatureOf(j, x, self);
        if (signature.empty()) return j.invoke(x, j.methodId("java/lang/Class", "getSuperclass", "()Ljava/lang/Class;", false), self, {});
        Reader in{j, x.proc, signature};
        in.variables();
        return JValue(in.type());
    });
    j.method(cls, "getGenericInterfaces", "()[Ljava/lang/reflect/Type;", [](Jni& j, Ctx& x, jobject self, const auto&) {
        const std::string signature = signatureOf(j, x, self);
        if (signature.empty()) return j.invoke(x, j.methodId("java/lang/Class", "getInterfaces", "()[Ljava/lang/Class;", false), self, {});
        Reader in{j, x.proc, signature};
        in.variables();
        in.type();   // the class above
        std::vector<jobject> types;
        while (in.at < signature.size()) types.push_back(in.type());
        return JValue(typeArray(j, std::move(types)));
    });
    j.method(cls, "getTypeParameters", "()[Ljava/lang/reflect/TypeVariable;", [](Jni& j, Ctx& x, jobject self, const auto&) {
        const std::string signature = signatureOf(j, x, self);
        return JValue(typeArray(j, Reader{j, x.proc, signature}.variables(), "java/lang/reflect/TypeVariable"));
    });
}

} // namespace Hydrogen::Runtime::Android
