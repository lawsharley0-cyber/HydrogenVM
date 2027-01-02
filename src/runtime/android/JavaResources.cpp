// HydrogenVM — android.content.res: Resources, themes, TypedArray and XML over a game's own files (Resources.hpp).
#include "runtime/android/JavaExtras.hpp"
#include "runtime/android/JavaResources.hpp"
#include "runtime/android/JavaViews.hpp"
#include "runtime/android/Surface.hpp"
#include "runtime/android/dex/Heap.hpp"
#include "runtime/android/dex/JniBridge.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>

namespace fs = std::filesystem;

namespace Hydrogen::Runtime::Android {
namespace {

const std::string kRes = "android/content/res/Resources", kTheme = kRes + "$Theme", kTyped = "android/content/res/TypedArray",
                  kParser = "android/content/res/XmlBlock$Parser", kValue = "android/util/TypedValue", kContext = "android/content/Context";

GameResources& res(Ctx& x) { return x.proc.service<GameResources>(); }
bool androids(uint32_t id) { return id >> 24 == 1; }   // one of android.R, which isn't here

[[noreturn]] void notFound(uint32_t id) {
    char text[40];
    std::snprintf(text, sizeof(text), "Resource ID #0x%x", id);
    const std::string s = text;
    throw Dex::JavaException{u"Landroid/content/res/Resources$NotFoundException;", 0, {s.begin(), s.end()}};
}

// Texts of android.R.string that games use for their buttons.
const char* androidsText(uint32_t id) {
    switch (id) {
        case 0x01040000: return "Cancel";
        case 0x0104000a: case 0x01040013: return "OK";   // ok, yes
        case 0x01040009: return "Cancel";                // no
        case 0x01040001: return "Copy";
        case 0x0104000b: return "Paste";
        case 0x01040003: return "Cut";
        default: return nullptr;
    }
}

// android.R.color
std::optional<uint32_t> androidsColor(uint32_t id) {
    static constexpr uint32_t kFirst[] = {0xffaaaaaa, 0xffffffff, 0xffffffff, 0xff000000, 0xff000000, 0xffbebebe, 0xffbebebe, 0xff323232, 0xff323232, 0xff808080,
                                          0xff000000, 0xffffffff, 0xff000000, 0x00000000, 0xff000000, 0xffffffff, 0xff808080, 0xff808080, 0xff33b5e5, 0xff0099cc,
                                          0xff99cc00, 0xff669900, 0xffff4444, 0xffcc0000, 0xffffbb33, 0xffff8800, 0xffaa66cc, 0xff00ddff};
    return id >> 16 == 0x0106 && (id & 0xFFFF) < std::size(kFirst) ? std::optional(kFirst[id & 0xFFFF]) : std::nullopt;
}

ResValue valueOf(Ctx& x, uint32_t id) {
    if (const auto found = res(x).table().value(id)) return *found;
    if (const auto color = androidsColor(id)) return {ResValue::FirstColor, *color, {}, id};
    if (const char* text = androidsText(id)) return {ResValue::String, 0, std::make_shared<const std::string>(text), id};
    if (androids(id)) {
        x.proc.reportMissing("Android's own resource #" + std::to_string(id));
        return {ResValue::Null, 0, {}, id};
    }
    notFound(id);
}

uint32_t pixels(const ResValue& v, float density) {   // Resources.getDimensionPixelSize: never 0 for something
    const float size = dimensionPixels(v.data, density, density);
    const int whole = int(size + (size >= 0 ? 0.5f : -0.5f));
    return uint32_t(whole ? whole : size == 0 ? 0 : size > 0 ? 1 : -1);
}
bool truth(const ResValue& v) { return v.data != 0; }

void fill(Jni& j, jobject to, const ResValue& v) {
    const jobject text = v.text ? j.newString(*v.text) : 0;
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    JObject* o = j.get(to);
    if (!o) return;
    o->fields["type"] = v.type, o->fields["data"] = v.data, o->fields["string"] = text;
    o->fields["resourceId"] = v.type == ResValue::Reference ? v.data : v.id;
    o->fields["assetCookie"] = v.type == ResValue::String ? 1 : 0;
    o->fields["density"] = v.density, o->fields["changingConfigurations"] = 0;
}

// A selector's colours: the first that fits counts. A state below zero must not hold.
struct ColorStates { std::vector<std::pair<std::vector<int32_t>, uint32_t>> all; };

} // namespace
jobject colorList(Jni& j, Ctx& x, const ResValue& v, const ThemeValues* theme) {
    ResValue color = v;
    auto states = std::make_shared<ColorStates>();
    if (v.type == ResValue::String && v.text && v.text->ends_with(".xml")) {   // for no special state: the last one
        color = {};
        if (const auto events = res(x).xml(*v.text))
            for (const auto& event : *events) {
                const auto* item = event.kind == XmlEvent::StartTag ? event.attribute(0x010101a5) : nullptr;
                if (!item) continue;
                color = res(x).resolve(theme, item->value);
                if (const auto* faded = event.attribute(0x0101031f); faded && color.isInt()) {   // android:alpha, from Android 6 on
                    const auto by = res(x).resolve(theme, faded->value);
                    if (by.type == ResValue::Float) color.data = (color.data & 0xffffff) | uint32_t(std::lround(float(color.data >> 24) * std::clamp(std::bit_cast<float>(by.data), 0.0f, 1.0f))) << 24;
                }
                std::vector<int32_t> wanted;
                for (const auto& one : event.attributes)
                    if (one.value.type == ResValue::IntBoolean) wanted.push_back(one.value.data ? int32_t(one.id) : -int32_t(one.id));
                if (color.isInt()) states->all.emplace_back(std::move(wanted), color.data);
            }
    }
    if (!color.isInt()) return 0;
    const jobject list = j.newObject("android/content/res/ColorStateList");
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    j.get(list)->fields["hvm.color"] = color.data;
    if (!states->all.empty()) j.get(list)->host = std::move(states);
    return list;
}
namespace {

jobject streamOf(Jni& j, Ctx& x, const std::string& path) {   // 0: no such file
    const auto bytes = res(x).file(path);
    if (!bytes) return 0;
    const jobject array = j.newArray('B', uint32_t(bytes->size()));
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        std::copy(bytes->begin(), bytes->end(), j.get(array)->data.begin());
    }
    const jobject in = j.newObject(kBytesStream);
    j.invoke(x, j.methodId(kBytesStream, "<init>", "([B)V", false), in, {array});
    return in;
}

struct Typed {
    std::vector<ResValue> values;
};
std::shared_ptr<Typed> typed(Jni& j, jobject self) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    JObject* o = j.get(self);
    const auto* kept = o ? std::any_cast<std::shared_ptr<Typed>>(&o->host) : nullptr;
    return kept ? *kept : std::make_shared<Typed>();
}
ResValue typedAt(Jni& j, jobject self, JValue index) {
    const auto all = typed(j, self);
    return uint32_t(index) < all->values.size() ? all->values[uint32_t(index)] : ResValue{};
}
jobject newTyped(Jni& j, std::vector<ResValue> values) {
    const jobject made = j.newObject(kTyped);
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    j.get(made)->host = std::make_shared<Typed>(Typed{std::move(values)});
    return made;
}

std::vector<uint32_t> ints(Jni& j, jobject array) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    std::vector<uint32_t> out;
    if (const JObject* o = j.get(array)) {
        out.resize(o->data.size() / 4);
        std::memcpy(out.data(), o->data.data(), out.size() * 4);
    }
    return out;
}

// Resources.Theme.obtainStyledAttributes: the tag, its style, the theme's style for such a view, a given style, the theme.
jobject styled(Jni& j, Ctx& x, jobject theme, jobject set, jobject wanted, uint32_t themeStyle, uint32_t style) {
    auto& game = res(x);
    const auto values = themeValues(j, theme);
    const auto named = [&](ResValue v) -> uint32_t {
        if (v.type == ResValue::Attribute) v = game.resolve(values.get(), v);
        return v.type == ResValue::Reference ? v.data : 0;
    };
    const auto bagOf = [&](uint32_t id) { return id ? game.table().bag(id) : nullptr; };
    const XmlEvent* tag = set ? attributesAt(j, set) : nullptr;
    const XmlAttribute* own = tag ? tag->attribute("style") : nullptr;
    const ResourceTable::Bag* bags[] = {bagOf(own ? named(own->value) : 0), nullptr, nullptr};
    if (themeStyle)
        if (const auto at = values->find(themeStyle); at != values->end()) bags[1] = bagOf(named(at->second));
    if (!bags[1]) bags[2] = bagOf(style);
    std::vector<ResValue> out;
    for (const uint32_t attribute : ints(j, wanted)) {
        ResValue found;
        if (const auto* given = tag ? tag->attribute(attribute) : nullptr; given && attribute) found = given->value;
        for (const auto* bag : bags) {
            if (found.type || !bag) continue;
            const auto at = std::lower_bound(bag->begin(), bag->end(), attribute, [](const auto& one, uint32_t id) { return one.first < id; });
            if (at != bag->end() && at->first == attribute) found = at->second;
        }
        if (!found.type)
            if (const auto at = values->find(attribute); at != values->end()) found = at->second;
        out.push_back(game.resolve(values.get(), found));
    }
    return newTyped(j, std::move(out));
}

struct Parser {
    std::shared_ptr<const std::vector<XmlEvent>> events;
    size_t at = 0;        // the event after the one where it stands; 0 is the start of the document
    const XmlEvent* now() const { return events && at && at <= events->size() ? &(*events)[at - 1] : nullptr; }
    uint32_t kind() const { return !at ? 0 : now() ? now()->kind : 1; }   // START_DOCUMENT, END_DOCUMENT
    uint32_t depth() const {
        uint32_t deep = 0;
        for (size_t i = 0; events && i < std::min(at, events->size()); ++i) {
            if ((*events)[i].kind == XmlEvent::StartTag) ++deep;
            else if ((*events)[i].kind == XmlEvent::EndTag && i + 1 < at) --deep;
        }
        return deep;
    }
};
std::shared_ptr<Parser> parser(Jni& j, jobject self) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    JObject* o = j.get(self);
    const auto* kept = o ? std::any_cast<std::shared_ptr<Parser>>(&o->host) : nullptr;
    return kept ? *kept : nullptr;
}
const XmlAttribute* attributeAt(Jni& j, jobject self, JValue index) {
    const auto* tag = attributesAt(j, self);
    return tag && uint32_t(index) < tag->attributes.size() ? &tag->attributes[uint32_t(index)] : nullptr;
}
const XmlAttribute* attributeNamed(Jni& j, jobject self, JValue space, JValue name) {
    const auto* tag = attributesAt(j, self);
    if (!tag) return nullptr;
    const std::string wantedSpace = j.string(jobject(space)), wanted = j.string(jobject(name));
    for (const auto& one : tag->attributes) if (one.name == wanted && one.space == wantedSpace) return &one;
    return nullptr;
}
std::string textOf(const XmlAttribute& attribute) {
    return !attribute.raw.empty() ? attribute.raw : Android::textOf(attribute.value, 2);
}

void registerXml(Jni& j) {
    j.superclasses[kParser] = "java/lang/Object";
    j.superclasses["android/content/res/XmlResourceParser"] = "java/lang/Object";
    const auto add = [&j](const char* name, const char* sig, auto fn) {
        j.method(kParser, name, sig, [fn](Jni& j, Ctx& x, jobject self, const auto& a) { return JValue(fn(j, x, self, a)); });
    };
    using Args = const std::vector<JValue>&;
    add("next", "()I", [](Jni& j, Ctx&, jobject self, Args) { const auto p = parser(j, self); if (p->kind() != 1) ++p->at; return p->kind(); });
    j.impls[kParser + ".nextToken()I"] = j.impls[kParser + ".next()I"];
    add("nextTag", "()I", [](Jni& j, Ctx&, jobject self, Args) {
        const auto p = parser(j, self);
        do if (p->kind() != 1) ++p->at; while (p->kind() == XmlEvent::Text && p->now()->name.find_first_not_of(" \t\r\n") == std::string::npos);
        if (p->kind() != XmlEvent::StartTag && p->kind() != XmlEvent::EndTag) throw Dex::JavaException{u"Lorg/xmlpull/v1/XmlPullParserException;", 0, u"expected start or end tag"};
        return p->kind();
    });
    add("nextText", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, Args) {
        const auto p = parser(j, self);
        std::string text;
        for (++p->at; p->kind() == XmlEvent::Text; ++p->at) text += p->now()->name;
        return j.newString(text);
    });
    add("getEventType", "()I", [](Jni& j, Ctx&, jobject self, Args) { return parser(j, self)->kind(); });
    add("getDepth", "()I", [](Jni& j, Ctx&, jobject self, Args) { return parser(j, self)->depth(); });
    add("getLineNumber", "()I", [](Jni& j, Ctx&, jobject self, Args) { const auto* e = parser(j, self)->now(); return e ? e->line : uint32_t(-1); });
    add("getPositionDescription", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, Args) {
        const auto* e = parser(j, self)->now();
        return j.newString("Binary XML file line #" + std::to_string(e ? e->line : 0));
    });
    add("getName", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, Args) {
        const auto* e = parser(j, self)->now();
        return e && e->kind != XmlEvent::Text ? j.newString(e->name) : 0;
    });
    add("getNamespace", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, Args) { const auto* e = parser(j, self)->now(); return j.newString(e ? e->space : ""); });
    add("getText", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, Args) {
        const auto* e = parser(j, self)->now();
        return e && e->kind == XmlEvent::Text ? j.newString(e->name) : 0;
    });
    add("isEmptyElementTag", "()Z", [](Jni& j, Ctx&, jobject self, Args) {
        const auto p = parser(j, self);
        return p->kind() == XmlEvent::StartTag && p->at < p->events->size() && (*p->events)[p->at].kind == XmlEvent::EndTag;
    });
    add("close", "()V", [](Jni&, Ctx&, jobject, Args) { return 0; });
    add("require", "(ILjava/lang/String;Ljava/lang/String;)V", [](Jni& j, Ctx&, jobject self, Args a) {
        const auto p = parser(j, self);
        const auto* e = p->now();
        if (p->kind() != uint32_t(a[0]) || (a[1] && j.string(jobject(a[1])) != (e ? e->space : "")) || (a[2] && j.string(jobject(a[2])) != (e ? e->name : "")))
            throw Dex::JavaException{u"Lorg/xmlpull/v1/XmlPullParserException;", 0, u"expected something else here"};
        return 0;
    });
    add("getAttributeCount", "()I", [](Jni& j, Ctx&, jobject self, Args) { const auto* tag = attributesAt(j, self); return tag ? uint32_t(tag->attributes.size()) : uint32_t(-1); });
    add("getAttributeName", "(I)Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, Args a) { const auto* one = attributeAt(j, self, a[0]); return one ? j.newString(one->name) : 0; });
    add("getAttributeNamespace", "(I)Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, Args a) { const auto* one = attributeAt(j, self, a[0]); return one ? j.newString(one->space) : 0; });
    add("getAttributeValue", "(I)Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, Args a) { const auto* one = attributeAt(j, self, a[0]); return one ? j.newString(textOf(*one)) : 0; });
    add("getAttributeValue", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, Args a) {
        const auto* one = attributeNamed(j, self, a[0], a[1]);
        return one ? j.newString(textOf(*one)) : 0;
    });
    add("getAttributeNameResource", "(I)I", [](Jni& j, Ctx&, jobject self, Args a) { const auto* one = attributeAt(j, self, a[0]); return one ? one->id : 0; });
    // By place, or by namespace and name, each with what to answer if it isn't there.
    const auto read = [&j](const char* name, const char* type, auto fn) {
        j.method(kParser, name, std::string("(I") + type + ")" + type, [fn](Jni& j, Ctx&, jobject self, const auto& a) {
            const auto* one = attributeAt(j, self, a[0]);
            return one ? fn(one->value, a[1]) : a[1];
        });
        j.method(kParser, name, std::string("(Ljava/lang/String;Ljava/lang/String;") + type + ")" + type, [fn](Jni& j, Ctx&, jobject self, const auto& a) {
            const auto* one = attributeNamed(j, self, a[0], a[1]);
            return one ? fn(one->value, a[2]) : a[2];
        });
    };
    read("getAttributeResourceValue", "I", [](const ResValue& v, JValue or_) { return v.type == ResValue::Reference ? JValue(v.data) : or_; });
    read("getAttributeIntValue", "I", [](const ResValue& v, JValue or_) { return v.isInt() ? JValue(v.data) : or_; });
    read("getAttributeUnsignedIntValue", "I", [](const ResValue& v, JValue or_) { return v.isInt() ? JValue(v.data) : or_; });
    read("getAttributeBooleanValue", "Z", [](const ResValue& v, JValue or_) { return v.isInt() ? JValue(truth(v)) : or_; });
    read("getAttributeFloatValue", "F", [](const ResValue& v, JValue or_) { return v.type == ResValue::Float ? JValue(v.data) : or_; });
    const auto by = [&add](const char* name, uint32_t id, const char* plain) {
        add(name, "()Ljava/lang/String;", [id, plain](Jni& j, Ctx&, jobject self, Args) {
            const auto* tag = attributesAt(j, self);
            const auto* one = !tag ? nullptr : id ? tag->attribute(id) : tag->attribute(std::string_view(plain));
            return one ? j.newString(textOf(*one)) : 0;
        });
    };
    by("getClassAttribute", 0, "class");
    by("getIdAttribute", 0x010100d0, "");
    add("getIdAttributeResourceValue", "(I)I", [](Jni& j, Ctx&, jobject self, Args a) {
        const auto* tag = attributesAt(j, self);
        const auto* one = tag ? tag->attribute(0x010100d0) : nullptr;
        return one && one->value.type == ResValue::Reference ? JValue(one->value.data) : a[0];
    });
    add("getStyleAttribute", "()I", [](Jni& j, Ctx&, jobject self, Args) {
        const auto* tag = attributesAt(j, self);
        const auto* one = tag ? tag->attribute("style") : nullptr;
        return one && one->value.type == ResValue::Reference ? one->value.data : 0;
    });
    j.method("android/util/Xml", "asAttributeSet", "(Lorg/xmlpull/v1/XmlPullParser;)Landroid/util/AttributeSet;", [](Jni&, Ctx&, jobject, const auto& a) { return a[0]; });
}

void registerTyped(Jni& j) {
    j.superclasses[kTyped] = "java/lang/Object";
    const auto add = [&j](const char* name, const char* sig, auto fn) {
        j.method(kTyped, name, sig, [fn](Jni& j, Ctx& x, jobject self, const auto& a) { return JValue(fn(j, x, typedAt(j, self, a[0]), a)); });
    };
    using Args = const std::vector<JValue>&;
    add("hasValue", "(I)Z", [](Jni&, Ctx&, const ResValue& v, Args) { return v.type != ResValue::Null; });
    add("getType", "(I)I", [](Jni&, Ctx&, const ResValue& v, Args) { return v.type; });
    add("getBoolean", "(IZ)Z", [](Jni&, Ctx&, const ResValue& v, Args a) { return v.isInt() ? JValue(truth(v)) : a[1]; });
    for (const char* name : {"getInt", "getInteger"})
        add(name, "(II)I", [](Jni&, Ctx&, const ResValue& v, Args a) { return v.isInt() ? JValue(v.data) : a[1]; });
    add("getColor", "(II)I", [](Jni& j, Ctx& x, const ResValue& v, Args a) {
        if (v.isInt()) return JValue(v.data);
        const jobject list = colorList(j, x, v);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        return list ? j.get(list)->fields["hvm.color"] : a[1];
    });
    add("getFloat", "(IF)F", [](Jni&, Ctx&, const ResValue& v, Args a) { return v.type == ResValue::Float ? JValue(v.data) : v.isInt() ? jfloat(float(int32_t(v.data))) : a[1]; });
    add("getDimension", "(IF)F", [](Jni&, Ctx& x, const ResValue& v, Args a) {
        return v.type == ResValue::Dimension ? jfloat(dimensionPixels(v.data, res(x).density(), res(x).density())) : a[1];
    });
    add("getDimensionPixelSize", "(II)I", [](Jni&, Ctx& x, const ResValue& v, Args a) { return v.type == ResValue::Dimension ? JValue(pixels(v, res(x).density())) : a[1]; });
    add("getDimensionPixelOffset", "(II)I", [](Jni&, Ctx& x, const ResValue& v, Args a) {
        return v.type == ResValue::Dimension ? JValue(uint32_t(int32_t(dimensionPixels(v.data, res(x).density(), res(x).density())))) : a[1];
    });
    const auto size = [](Ctx& x, const ResValue& v, JValue or_) { return v.type == ResValue::Dimension ? JValue(pixels(v, res(x).density())) : v.isInt() ? JValue(v.data) : or_; };
    add("getLayoutDimension", "(II)I", [size](Jni&, Ctx& x, const ResValue& v, Args a) { return size(x, v, a[1]); });
    add("getLayoutDimension", "(ILjava/lang/String;)I", [size](Jni&, Ctx& x, const ResValue& v, Args) { return size(x, v, 0); });
    add("getFraction", "(IIIF)F", [](Jni&, Ctx&, const ResValue& v, Args a) {
        return v.type == ResValue::Fraction ? jfloat(fractionOf(v.data, float(int32_t(a[1])), float(int32_t(a[2])))) : a[3];
    });
    add("getResourceId", "(II)I", [](Jni&, Ctx&, const ResValue& v, Args a) { const uint32_t id = v.type == ResValue::Reference ? v.data : v.id; return id ? JValue(id) : a[1]; });
    const auto text = [](Jni& j, Ctx& x, const ResValue& v, Args) -> JValue { return v.type ? j.newString(Android::textOf(v, res(x).density())) : 0; };
    add("getString", "(I)Ljava/lang/String;", text);
    add("getText", "(I)Ljava/lang/CharSequence;", text);
    add("getNonResourceString", "(I)Ljava/lang/String;", [](Jni& j, Ctx&, const ResValue& v, Args) { return v.text && !v.id ? j.newString(*v.text) : 0; });
    add("getDrawable", "(I)Landroid/graphics/drawable/Drawable;", [](Jni& j, Ctx& x, const ResValue& v, Args) { return drawableFrom(j, x, v); });
    add("getColorStateList", "(I)Landroid/content/res/ColorStateList;", [](Jni& j, Ctx& x, const ResValue& v, Args) { return colorList(j, x, v); });
    add("getTextArray", "(I)[Ljava/lang/CharSequence;", [](Jni& j, Ctx& x, const ResValue& v, Args) -> JValue {
        const uint32_t id = v.type == ResValue::Reference ? v.data : v.id;
        return id ? j.invoke(x, j.methodId(kRes, "getTextArray", "(I)[Ljava/lang/CharSequence;", false), singleton(j, kRes), {JValue(id)}) : 0;
    });
    add("getValue", "(ILandroid/util/TypedValue;)Z", [](Jni& j, Ctx&, const ResValue& v, Args a) { fill(j, jobject(a[1]), v); return v.type != ResValue::Null; });
    add("peekValue", "(I)Landroid/util/TypedValue;", [](Jni& j, Ctx&, const ResValue& v, Args) {
        if (!v.type) return jobject(0);
        const jobject made = j.newObject(kValue);
        fill(j, made, v);
        return made;
    });
    j.method(kTyped, "recycle", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });   // nothing to give back
    j.method(kTyped, "length", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(typed(j, self)->values.size()); });
    j.method(kTyped, "getIndexCount", "()I", [](Jni& j, Ctx&, jobject self, const auto&) {
        const auto all = typed(j, self);
        return JValue(std::count_if(all->values.begin(), all->values.end(), [](const ResValue& v) { return v.type != ResValue::Null; }));
    });
    j.method(kTyped, "getIndex", "(I)I", [](Jni& j, Ctx&, jobject self, const auto& a) {
        const auto all = typed(j, self);
        uint32_t left = uint32_t(a[0]);
        for (size_t i = 0; i < all->values.size(); ++i) if (all->values[i].type && !left--) return JValue(i);
        throw Dex::JavaException{u"Ljava/lang/ArrayIndexOutOfBoundsException;"};
    });
    j.method(kTyped, "getResources", "()Landroid/content/res/Resources;", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(singleton(j, kRes)); });
    j.method(kTyped, "getPositionDescription", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newString("<internal>")); });
}

jobject newTheme(Jni& j, ThemeValues values = {}) {
    const jobject made = j.newObject(kTheme);
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    j.get(made)->host = std::make_shared<ThemeValues>(std::move(values));
    j.get(made)->permanent = true;
    return made;
}

void registerThemes(Jni& j) {
    j.superclasses[kTheme] = "java/lang/Object";
    j.method(kRes, "getAssets", "()Landroid/content/res/AssetManager;", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.staticFields["hvm.assets"]); });
    j.method(kRes, "newTheme", "()Landroid/content/res/Resources$Theme;", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(newTheme(j)); });
    j.method(kTheme, "applyStyle", "(IZ)V", [](Jni& j, Ctx& x, jobject self, const auto& a) { res(x).apply(*themeValues(j, self), uint32_t(a[0]), a[1]); return JValue(0); });
    j.method(kTheme, "setTo", "(Landroid/content/res/Resources$Theme;)V", [](Jni& j, Ctx&, jobject self, const auto& a) { *themeValues(j, self) = *themeValues(j, jobject(a[0])); return JValue(0); });
    j.method(kTheme, "getResources", "()Landroid/content/res/Resources;", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(singleton(j, kRes)); });
    j.method(kTheme, "resolveAttribute", "(ILandroid/util/TypedValue;Z)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        const auto values = themeValues(j, self);
        auto at = values->find(uint32_t(a[0]));
        for (int hops = 0; at != values->end() && at->second.type == ResValue::Attribute && hops < 20; ++hops) at = values->find(at->second.data);
        if (at == values->end() || at->second.type == ResValue::Attribute) return JValue(0);
        fill(j, jobject(a[1]), a[2] ? res(x).resolve(values.get(), at->second) : at->second);
        return JValue(1);
    });
    j.method(kTheme, "getDrawable", "(I)Landroid/graphics/drawable/Drawable;", [](Jni& j, Ctx& x, jobject, const auto& a) { return JValue(drawableFrom(j, x, valueOf(x, uint32_t(a[0])))); });
    const auto styles = [&j](const std::string& cls, auto themeFor) {
        j.method(cls, "obtainStyledAttributes", "([I)Landroid/content/res/TypedArray;", [themeFor](Jni& j, Ctx& x, jobject self, const auto& a) {
            return JValue(styled(j, x, themeFor(j, x, self), 0, jobject(a[0]), 0, 0));
        });
        j.method(cls, "obtainStyledAttributes", "(I[I)Landroid/content/res/TypedArray;", [themeFor](Jni& j, Ctx& x, jobject self, const auto& a) {
            return JValue(styled(j, x, themeFor(j, x, self), 0, jobject(a[1]), 0, uint32_t(a[0])));
        });
        j.method(cls, "obtainStyledAttributes", "(Landroid/util/AttributeSet;[I)Landroid/content/res/TypedArray;", [themeFor](Jni& j, Ctx& x, jobject self, const auto& a) {
            return JValue(styled(j, x, themeFor(j, x, self), jobject(a[0]), jobject(a[1]), 0, 0));
        });
        j.method(cls, "obtainStyledAttributes", "(Landroid/util/AttributeSet;[III)Landroid/content/res/TypedArray;", [themeFor](Jni& j, Ctx& x, jobject self, const auto& a) {
            return JValue(styled(j, x, themeFor(j, x, self), jobject(a[0]), jobject(a[1]), uint32_t(a[2]), uint32_t(a[3])));
        });
    };
    styles(kTheme, [](Jni&, Ctx&, jobject self) { return self; });
    styles(kContext, [](Jni& j, Ctx& x, jobject self) {   // a game's own context may have its own getTheme
        return jobject(j.invoke(x, j.methodId(kContext, "getTheme", "()Landroid/content/res/Resources$Theme;", false), self, {}));
    });
    j.method(kRes, "obtainAttributes", "(Landroid/util/AttributeSet;[I)Landroid/content/res/TypedArray;", [](Jni& j, Ctx& x, jobject, const auto& a) {
        return JValue(styled(j, x, 0, jobject(a[0]), jobject(a[1]), 0, 0));
    });
    for (const char* cls : {"android/content/Context", "android/app/Activity"}) {
        j.method(cls, "getTheme", "()Landroid/content/res/Resources$Theme;", [](Jni& j, Ctx& x, jobject self, const auto&) { return JValue(themeOf(j, x, self)); });
        j.method(cls, "setTheme", "(I)V", [](Jni& j, Ctx& x, jobject self, const auto& a) { res(x).apply(*themeValues(j, themeOf(j, x, self)), uint32_t(a[0]), true); return JValue(0); });
    }
    // How the phone is now. Resources made for another configuration (createConfigurationContext) keep what is asked for
    // on top of it; texts and pictures come in the phone's language and size all the same.
    const std::string kConfig = "android/content/res/Configuration", ofConfig = "(L" + kConfig + ";)";
    j.superclasses.try_emplace(kConfig, "java/lang/Object");
    j.method(kRes, "getConfiguration", ("()L" + kConfig + ";").c_str(), [kConfig, ofConfig](Jni& j, Ctx& x, jobject self, const auto&) {
        jobject made = 0;
        const bool java = Dex::instantiateFromJni(j, x, kConfig, "()V", {}, made);
        if (!java) made = j.newObject(kConfig);
        const Surface screen = surfaceFor(x.proc);
        const int32_t width = int32_t(float(screen.width) / screen.scale), height = int32_t(float(screen.height) / screen.scale), least = std::min(width, height);
        const int32_t size = least >= 720 ? 4 : least >= 480 ? 3 : 2;   // SCREENLAYOUT_SIZE_*
        for (const auto& [name, value] : std::initializer_list<std::pair<const char*, int32_t>>{
                 {"orientation", screen.portrait ? 1 : 2}, {"keyboard", 1}, {"keyboardHidden", 2}, {"hardKeyboardHidden", 2}, {"navigation", 1}, {"navigationHidden", 2},
                 {"touchscreen", 3}, {"screenLayout", size | (width * 3 > height * 5 || height * 3 > width * 5 ? 0x20 : 0x10) | 0x40}, {"uiMode", 0x11},
                 {"densityDpi", int32_t(screen.scale * 160)}, {"screenWidthDp", width}, {"screenHeightDp", height}, {"smallestScreenWidthDp", least}})
            Tree::putNumber(j, x, made, kConfig, name, value);
        if (!Dex::writeFieldFromJni(j, x, kConfig, "fontScale", made, jfloat(1))) Tree::put(j, made, "fontScale", jfloat(1));
        if (java) j.invoke(x, j.methodId(kConfig, "usePhonesLocale", "()V", false), made, {});
        else Tree::put(j, made, "locale", singleton(j, "java/util/Locale"), true);
        if (const jobject asked = jobject(Tree::get(j, self, "hvm.config")); asked && java) j.invoke(x, j.methodId(kConfig, "updateFrom", (ofConfig + "I").c_str(), false), made, {asked});
        return JValue(made);
    });
    j.method(kRes, "updateConfiguration", ("(L" + kConfig + ";Landroid/util/DisplayMetrics;)V").c_str(), [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    for (const char* cls : {"android/content/Context", "android/app/Activity"}) {
        j.method(cls, "getResources", "()Landroid/content/res/Resources;", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            for (int depth = 0; depth < 32; ++depth) {
                const JObject* o = j.get(self);
                if (!o) break;
                if (const auto own = o->fields.find("hvm.resources"); own != o->fields.end()) return own->second;
                const auto base = o->fields.find("hvm.base");
                if (base == o->fields.end()) break;
                self = jobject(base->second);
            }
            return JValue(singleton(j, kRes));
        });
        j.method(cls, "createConfigurationContext", (ofConfig + "Landroid/content/Context;").c_str(), [](Jni& j, Ctx&, jobject self, const auto& a) {
            if (!a[0]) return JValue(0);
            const jobject made = j.newObject("android/content/ContextWrapper"), own = j.newObject(kRes);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            j.get(own)->fields["hvm.config"] = a[0], j.get(made)->fields["hvm.base"] = self, j.get(made)->fields["hvm.resources"] = own;
            for (const jobject o : {made, own, self, jobject(a[0])}) if (JObject* kept = j.get(o)) kept->permanent = true;
            return JValue(made);
        });
    }
    // A context around another one: what it isn't told, the other one knows.
    for (const char* cls : {"android/content/ContextWrapper", "android/view/ContextThemeWrapper"}) {
        const auto wrap = [](Jni& j, Ctx& x, jobject self, const auto& a) {
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(self)) o->fields["hvm.base"] = a[0], o->permanent = true;
                if (JObject* o = j.get(jobject(a[0]))) o->permanent = true;
            }
            if (a.size() > 1 && a[1]) {
                const jobject own = newTheme(j, *themeValues(j, themeOf(j, x, jobject(a[0]))));
                res(x).apply(*themeValues(j, own), uint32_t(a[1]), true);
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(self)) o->fields["hvm.theme"] = own;
            }
            return JValue(0);
        };
        j.method(cls, "<init>", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(cls, "<init>", "(Landroid/content/Context;)V", wrap);
        j.method(cls, "<init>", "(Landroid/content/Context;I)V", wrap);
        j.method(cls, "attachBaseContext", "(Landroid/content/Context;)V", wrap);
        j.method(cls, "getBaseContext", "()Landroid/content/Context;", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            return JValue(o && o->fields["hvm.base"] ? o->fields["hvm.base"] : singleton(j, kContext));   // the end of the chain: no wrapper
        });
    }
}

} // namespace

GameResources::GameResources(Process& process) : process_(process), bundle_(process.config().bundlePath) {
    table_ = std::make_unique<ResourceTable>(file("resources.arsc").value_or(std::vector<uint8_t>{}));
    std::string package;
    for (const auto& event : readBinaryXml(file("AndroidManifest.xml").value_or(std::vector<uint8_t>{}))) {
        if (event.kind != XmlEvent::StartTag) continue;
        if (event.name == "manifest")
            if (const auto* name = event.attribute("package")) package = name->raw;
        const auto* theme = event.attribute(0x01010000);
        const uint32_t style = theme && theme->value.type == ResValue::Reference ? theme->value.data : 0;
        if (event.name == "application") applicationTheme_ = style;
        if (event.name != "activity" || !style) continue;
        const auto* name = event.attribute(0x01010003);
        std::string cls = name ? name->raw : "";
        if (cls.starts_with('.')) cls = package + cls;
        else if (cls.find('.') == std::string::npos) cls = package + "." + cls;
        std::replace(cls.begin(), cls.end(), '.', '/');
        activityThemes_[cls] = style;
    }
}

const ResourceTable& GameResources::table() {
    const Surface screen = surfaceFor(process_);
    ResDevice device;
    device.language = process_.phoneLanguage().androidLanguage();
    device.region = process_.phoneLanguage().region;
    device.portrait = screen.portrait;
    device.widthDp = uint16_t(float(screen.width) / density()), device.heightDp = uint16_t(float(screen.height) / density());
    auto& j = jni(process_);
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        device.sdk = uint16_t(j.staticFields["android/os/Build$VERSION.SDK_INT"]);
    }
    table_->setDevice(device);
    return *table_;
}

std::optional<std::vector<uint8_t>> GameResources::file(const std::string& path) const {
    const fs::path rel = fs::path(path).lexically_normal();
    if (rel.empty() || rel.is_absolute() || *rel.begin() == "..") return {};
    const std::string full = process_.fenced(bundle_ + "/" + rel.string());
    std::error_code error;
    if (full.empty() || !fs::is_regular_file(full, error)) return {};   // a stream opens a folder, and fails as it reads
    std::ifstream in(full, std::ios::binary);
    if (!in) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), {});
}

std::shared_ptr<const std::vector<XmlEvent>> GameResources::xml(const std::string& path) {
    std::lock_guard lock(mutex_);
    auto& kept = files_[path];
    if (!kept) {
        auto events = readBinaryXml(file(path).value_or(std::vector<uint8_t>{}));
        if (events.empty()) return nullptr;
        kept = std::make_shared<const std::vector<XmlEvent>>(std::move(events));
    }
    return kept;
}

uint32_t GameResources::themeOf(const std::string& activity) const {
    const auto own = activityThemes_.find(activity);
    return own != activityThemes_.end() ? own->second : applicationTheme_;
}

void GameResources::apply(ThemeValues& theme, uint32_t style, bool force) {
    if (androids(style)) theme[0] = {ResValue::Reference, style, {}, 0};
    if (const auto* bag = table().bag(style))
        for (const auto& [attribute, value] : *bag) {
            if (force) theme[attribute] = value;
            else theme.try_emplace(attribute, value);
        }
}

ResValue GameResources::resolve(const ThemeValues* theme, ResValue value) {
    for (int hops = 0; hops < 20; ++hops) {
        if (value.type == ResValue::Attribute) {
            const auto at = theme ? theme->find(value.data) : ThemeValues::const_iterator{};
            if (!theme || at == theme->end()) return {};
            value = at->second;
        } else if (value.type == ResValue::Reference) {
            if (!value.data) return {};   // @null
            const auto found = table().value(value.data);
            if (const auto color = found ? std::nullopt : androidsColor(value.data)) return {ResValue::FirstColor, *color, {}, value.data};
            if (!found) return value;     // a style, or one of Android's own
            value = *found;
            if (value.type == ResValue::Reference) {   // on to one of Android's own
                if (const auto color = androidsColor(value.data)) return {ResValue::FirstColor, *color, {}, value.data};
                return value;
            }
        } else {
            return value;
        }
    }
    return {};
}

jobject newXmlParser(Jni& j, std::shared_ptr<const std::vector<XmlEvent>> events, size_t at) {
    const jobject made = j.newObject(kParser);
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    j.get(made)->host = std::make_shared<Parser>(Parser{std::move(events), at});
    return made;
}

const XmlEvent* attributesAt(Jni& j, jobject set) {
    const auto at = parser(j, set);
    const auto* now = at ? at->now() : nullptr;
    return now && now->kind == XmlEvent::StartTag ? now : nullptr;
}

std::shared_ptr<ThemeValues> themeValues(Jni& j, jobject theme) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    JObject* o = j.get(theme);
    if (!o) return std::make_shared<ThemeValues>();
    if (const auto* kept = std::any_cast<std::shared_ptr<ThemeValues>>(&o->host)) return *kept;
    auto made = std::make_shared<ThemeValues>();
    o->host = made;
    return made;
}

jobject themeOf(Jni& j, Ctx& x, jobject context) {
    jobject base = 0;
    std::string cls;
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(context);
        if (!o) return newTheme(j);
        if (o->fields["hvm.theme"]) return jobject(o->fields["hvm.theme"]);
        base = jobject(o->fields["hvm.base"]), cls = o->cls;
    }
    const jobject made = newTheme(j, base && base != context ? *themeValues(j, themeOf(j, x, base)) : ThemeValues{});
    if (!base || base == context || Tree::isA(j, cls, "android/app/Activity")) res(x).apply(*themeValues(j, made), res(x).themeOf(cls), true);
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (JObject* o = j.get(context)) o->fields["hvm.theme"] = made;
    return made;
}

std::string textOf(const ResValue& v, float) {
    char out[40] = "";
    switch (v.type) {
        case ResValue::String: return v.text ? *v.text : "";
        case ResValue::Reference: std::snprintf(out, sizeof(out), "@%u", v.data); break;
        case ResValue::Attribute: std::snprintf(out, sizeof(out), "?%u", v.data); break;
        case ResValue::Float: { float f; std::memcpy(&f, &v.data, 4); std::snprintf(out, sizeof(out), f == std::floor(f) ? "%.1f" : "%g", double(f)); break; }
        case ResValue::Dimension: {
            static const char* kUnits[] = {"px", "dip", "sp", "pt", "in", "mm"};
            std::snprintf(out, sizeof(out), "%.1f%s", double(dimensionPixels(v.data & ~15u, 1, 1)), (v.data & 15) < 6 ? kUnits[v.data & 15] : "");
            break;
        }
        case ResValue::Fraction: std::snprintf(out, sizeof(out), "%.1f%%%s", double(fractionOf(v.data, 100, 100)), (v.data & 15) == 1 ? "p" : ""); break;
        case ResValue::IntHex: std::snprintf(out, sizeof(out), "0x%x", v.data); break;
        case ResValue::IntBoolean: return v.data ? "true" : "false";
        default:
            if (v.type >= ResValue::FirstColor && v.type <= ResValue::LastInt) std::snprintf(out, sizeof(out), "#%08x", v.data);
            else if (v.isInt()) std::snprintf(out, sizeof(out), "%d", int32_t(v.data));
    }
    return out;
}

// Made by Android's own Drawable classes (boot/drawing). Each file is read once; what is made of it shares its pictures.
struct Drawables {
    explicit Drawables(Process&) {}
    std::mutex mutex;
    std::unordered_map<std::string, jobject> states;   // Drawable.ConstantState by file
};
jobject drawableFrom(Jni& j, Ctx& x, const ResValue& v) {
    const std::string package = "android/graphics/drawable/", kDrawable = package + "Drawable", kState = kDrawable + "$ConstantState", res_ = "(Landroid/content/res/Resources;";
    if (v.type >= ResValue::FirstColor && v.type <= ResValue::LastInt) {
        jobject made = 0;
        return Dex::instantiateFromJni(j, x, package + "ColorDrawable", "(I)V", {v.data}, made) ? made : 0;
    }
    if (v.type != ResValue::String || !v.text || !v.text->starts_with("res/")) return 0;
    std::string above;
    uint32_t flags = 0;
    if (!Dex::classInfoFromJni(x.proc, kDrawable, above, flags)) return 0;   // no Java code that could ask
    const jobject resources = singleton(j, kRes);
    auto& known = x.proc.service<Drawables>();
    {
        std::unique_lock lock(known.mutex);
        if (const auto at = known.states.find(*v.text); at != known.states.end()) {
            const jobject state = at->second;
            lock.unlock();
            return jobject(j.invoke(x, j.methodId(kState, "newDrawable", res_ + ")Landroid/graphics/drawable/Drawable;", false), state, {resources}));
        }
    }
    jobject made = 0;
    if (v.text->ends_with(".xml")) {
        auto events = res(x).xml(*v.text);
        if (!events) return 0;
        const auto tag = std::find_if(events->begin(), events->end(), [](const auto& e) { return e.kind == XmlEvent::StartTag; });
        static const std::set<std::string> kinds{"selector", "level-list", "layer-list", "transition", "color", "shape", "scale", "clip", "rotate", "animated-rotate", "animation-list", "inset", "bitmap", "nine-patch",
                                                  "ripple", "vector", "animated-vector", "animated-selector"};
        if (tag != events->end() && !kinds.contains(tag->name)) {   // <adaptive-icon>: of later Androids
            x.proc.reportMissing("a <" + tag->name + "> drawable");
            return Dex::instantiateFromJni(j, x, package + "ColorDrawable", "(I)V", {0}, made) ? made : 0;
        }
        if (tag != events->end() && tag->name.starts_with("animated-") && tag->name != "animated-rotate") x.proc.reportMissing("the movement of a <" + tag->name + "> drawable");
        made = jobject(j.invoke(x, j.methodId(kDrawable, "createFromXml", res_ + "Lorg/xmlpull/v1/XmlPullParser;)Landroid/graphics/drawable/Drawable;", true), 0, {resources, newXmlParser(j, std::move(events))}));
    } else {
        const jobject value = j.newObject(kValue);
        fill(j, value, v);
        const jobject in = streamOf(j, x, *v.text);
        if (!in) return 0;
        made = jobject(j.invoke(x, j.methodId(kDrawable, "createFromResourceStream", res_ + "Landroid/util/TypedValue;Ljava/io/InputStream;Ljava/lang/String;)Landroid/graphics/drawable/Drawable;", true), 0,
                                {resources, value, in, j.newString(*v.text)}));
    }
    if (const auto thrown = Dex::pendingException(x.proc)) {
        x.proc.log(LogLevel::Warning, "Android: the picture " + *v.text + " could not be read: " + Dex::describeException(j, x.proc, thrown));
        return 0;
    }
    if (!made) return 0;
    const auto state = jobject(j.invoke(x, j.methodId(kDrawable, "getConstantState", "()Landroid/graphics/drawable/Drawable$ConstantState;", false), made, {}));
    if (!state || Dex::pendingException(x.proc)) return made;
    Tree::keep(j, state);
    std::lock_guard lock(known.mutex);
    known.states.emplace(*v.text, state);
    return made;
}

void registerJavaResources(Jni& j) {
    registerXml(j);
    registerTyped(j);
    registerThemes(j);
    j.superclasses["android/content/res/AssetManager$AssetInputStream"] = "java/io/InputStream";   // BitmapFactory asks for it

    using Args = const std::vector<JValue>&;
    const auto add = [&j](const char* name, const char* sig, auto fn) {
        j.method(kRes, name, sig, [fn](Jni& j, Ctx& x, jobject, const auto& a) { return JValue(fn(j, x, a)); });
    };
    const auto text = [](Jni& j, Ctx& x, Args a) { return j.newString(Android::textOf(valueOf(x, uint32_t(a[0])), res(x).density())); };
    const auto format = [](Jni& j, Ctx& x, Args a) {
        return j.invoke(x, j.methodId("java/lang/String", "format", "(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;", true), 0,
                        {j.newString(Android::textOf(valueOf(x, uint32_t(a[0])), 2)), a[1]});
    };
    add("getString", "(I)Ljava/lang/String;", text);
    add("getText", "(I)Ljava/lang/CharSequence;", text);
    add("getText", "(ILjava/lang/CharSequence;)Ljava/lang/CharSequence;", [](Jni& j, Ctx& x, Args a) -> JValue {
        const auto found = res(x).table().value(uint32_t(a[0]));
        return found ? j.newString(Android::textOf(*found, 2)) : a[1];
    });
    add("getString", "(I[Ljava/lang/Object;)Ljava/lang/String;", format);
    for (const char* cls : {"android/content/Context", "android/app/Activity", "android/app/Fragment"}) {
        j.method(cls, "getString", "(I)Ljava/lang/String;", [text](Jni& j, Ctx& x, jobject, const auto& a) { return JValue(text(j, x, a)); });
        j.method(cls, "getText", "(I)Ljava/lang/CharSequence;", [text](Jni& j, Ctx& x, jobject, const auto& a) { return JValue(text(j, x, a)); });
        j.method(cls, "getString", "(I[Ljava/lang/Object;)Ljava/lang/String;", [format](Jni& j, Ctx& x, jobject, const auto& a) { return JValue(format(j, x, a)); });
    }
    add("getInteger", "(I)I", [](Jni&, Ctx& x, Args a) { const auto v = valueOf(x, uint32_t(a[0])); if (!v.isInt()) notFound(uint32_t(a[0])); return v.data; });
    add("getBoolean", "(I)Z", [](Jni&, Ctx& x, Args a) { const auto v = valueOf(x, uint32_t(a[0])); if (!v.isInt()) notFound(uint32_t(a[0])); return truth(v); });
    const auto color = [](Jni& j, Ctx& x, Args a) {
        const auto v = valueOf(x, uint32_t(a[0]));
        if (v.isInt()) return JValue(v.data);
        const jobject list = colorList(j, x, v, a.size() > 1 && a[1] ? themeValues(j, jobject(a[1])).get() : nullptr);
        if (!list) notFound(uint32_t(a[0]));
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        return JValue(j.get(list)->fields["hvm.color"]);
    };
    add("getColor", "(I)I", color);
    add("getColor", "(ILandroid/content/res/Resources$Theme;)I", color);
    j.method(kContext, "getColor", "(I)I", [color](Jni& j, Ctx& x, jobject, const auto& a) { return color(j, x, a); });
    const auto list = [](Jni& j, Ctx& x, Args a) { return colorList(j, x, valueOf(x, uint32_t(a[0])), a.size() > 1 && a[1] ? themeValues(j, jobject(a[1])).get() : nullptr); };
    add("getColorStateList", "(I)Landroid/content/res/ColorStateList;", list);
    add("getColorStateList", "(ILandroid/content/res/Resources$Theme;)Landroid/content/res/ColorStateList;", list);
    const std::string listClass = "android/content/res/ColorStateList";
    j.method(listClass, "getDefaultColor", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { std::lock_guard<std::recursive_mutex> lk(j.mu); return JValue(j.get(self)->fields["hvm.color"]); });
    const auto statesOf = [](Jni& j, jobject self) { const auto* all = std::any_cast<std::shared_ptr<ColorStates>>(&j.get(self)->host); return all ? *all : nullptr; };
    j.method(listClass, "getColorForState", "([II)I", [statesOf](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        const auto states = statesOf(j, self);
        if (!states) return JValue(j.get(self)->fields["hvm.color"]);
        std::vector<int32_t> now;
        if (const JObject* given = j.get(jobject(a[0]))) now.resize(given->data.size() / 4), std::memcpy(now.data(), given->data.data(), now.size() * 4);
        for (const auto& [wanted, color] : states->all)
            if (std::all_of(wanted.begin(), wanted.end(), [&](int32_t one) { return (std::find(now.begin(), now.end(), std::abs(one)) != now.end()) == (one > 0); })) return JValue(color);
        return JValue(uint32_t(a[1]));
    });
    j.method(listClass, "<init>", "([[I[I)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        const auto numbers = [&](jobject array) { std::vector<int32_t> out; if (const JObject* o = j.get(array)) out.resize(o->data.size() / 4), std::memcpy(out.data(), o->data.data(), out.size() * 4); return out; };
        const auto colors = numbers(jobject(a[1]));
        auto states = std::make_shared<ColorStates>();
        if (const JObject* all = j.get(jobject(a[0]))) for (size_t i = 0; i < std::min(all->refs.size(), colors.size()); ++i) states->all.emplace_back(numbers(all->refs[i]), uint32_t(colors[i]));
        uint32_t plain = states->all.empty() ? 0xFFFF0000 : states->all.front().second;   // the one for no state in particular
        for (const auto& [wanted, color] : states->all) if (wanted.empty()) plain = color;
        j.get(self)->fields["hvm.color"] = plain, j.get(self)->host = std::move(states);
        return JValue(0);
    });
    j.method(listClass, "isStateful", "()Z", [statesOf](Jni& j, Ctx&, jobject self, const auto&) { std::lock_guard<std::recursive_mutex> lk(j.mu); return JValue(statesOf(j, self) != nullptr); });
    j.method(listClass, "valueOf", "(I)Landroid/content/res/ColorStateList;", [](Jni& j, Ctx& x, jobject, const auto& a) { return JValue(colorList(j, x, {ResValue::FirstColor, uint32_t(a[0])})); });
    add("getDimension", "(I)F", [](Jni&, Ctx& x, Args a) { return jfloat(dimensionPixels(valueOf(x, uint32_t(a[0])).data, res(x).density(), res(x).density())); });
    add("getDimensionPixelSize", "(I)I", [](Jni&, Ctx& x, Args a) { return pixels(valueOf(x, uint32_t(a[0])), res(x).density()); });
    add("getDimensionPixelOffset", "(I)I", [](Jni&, Ctx& x, Args a) { return uint32_t(int32_t(dimensionPixels(valueOf(x, uint32_t(a[0])).data, res(x).density(), res(x).density()))); });
    add("getFraction", "(III)F", [](Jni&, Ctx& x, Args a) { return jfloat(fractionOf(valueOf(x, uint32_t(a[0])).data, float(int32_t(a[1])), float(int32_t(a[2])))); });
    add("getValue", "(ILandroid/util/TypedValue;Z)V", [](Jni& j, Ctx& x, Args a) {
        if (a[2] || androids(uint32_t(a[0]))) fill(j, jobject(a[1]), valueOf(x, uint32_t(a[0])));
        else if (const auto v = res(x).table().value(uint32_t(a[0]), false)) fill(j, jobject(a[1]), *v);
        else notFound(uint32_t(a[0]));
        return 0;
    });
    const auto items = [](Ctx& x, uint32_t id) {
        const auto* bag = res(x).table().bag(id);
        if (!bag && !androids(id)) notFound(id);
        std::vector<ResValue> out;
        if (bag) for (const auto& [key, value] : *bag) out.push_back(res(x).resolve(nullptr, value));
        return out;
    };
    for (const auto& [name, sig, cls] : {std::array{"getStringArray", "(I)[Ljava/lang/String;", "[Ljava/lang/String;"}, {"getTextArray", "(I)[Ljava/lang/CharSequence;", "[Ljava/lang/CharSequence;"}})
        add(name, sig, [items, cls](Jni& j, Ctx& x, Args a) {
            std::vector<jobject> texts;
            for (const auto& one : items(x, uint32_t(a[0]))) texts.push_back(one.type ? j.newString(Android::textOf(one, 2)) : 0);
            const jobject made = j.newArray('L', uint32_t(texts.size()));
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            j.get(made)->cls = cls, j.get(made)->refs = std::move(texts);
            return made;
        });
    add("getIntArray", "(I)[I", [items](Jni& j, Ctx& x, Args a) {
        const auto all = items(x, uint32_t(a[0]));
        const jobject made = j.newArray('I', uint32_t(all.size()));
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        for (size_t i = 0; i < all.size(); ++i) std::memcpy(j.get(made)->data.data() + i * 4, &all[i].data, 4);
        return made;
    });
    add("obtainTypedArray", "(I)Landroid/content/res/TypedArray;", [items](Jni& j, Ctx& x, Args a) { return newTyped(j, items(x, uint32_t(a[0]))); });
    const auto quantity = [](Jni& j, Ctx& x, Args a) {
        constexpr uint32_t kForms[] = {0x01000005, 0x01000006, 0x01000007, 0x01000008, 0x01000009, 0x01000004};   // as Plural has them
        const auto* bag = res(x).table().bag(uint32_t(a[0]));
        if (!bag) notFound(uint32_t(a[0]));
        const std::string& language = x.proc.config().language;
        const uint32_t wanted = kForms[int(pluralOf(language.empty() ? "en" : language, int32_t(a[1])))];
        ResValue found;
        for (const uint32_t form : {wanted, kForms[int(Plural::Other)]}) for (const auto& [key, value] : *bag) if (key == form && !found.type) found = value;
        return j.newString(Android::textOf(res(x).resolve(nullptr, found), 2));
    };
    add("getQuantityString", "(II)Ljava/lang/String;", quantity);
    add("getQuantityText", "(II)Ljava/lang/CharSequence;", quantity);
    add("getQuantityString", "(II[Ljava/lang/Object;)Ljava/lang/String;", [quantity](Jni& j, Ctx& x, Args a) {
        return j.invoke(x, j.methodId("java/lang/String", "format", "(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;", true), 0, {JValue(quantity(j, x, a)), a[2]});
    });
    add("getIdentifier", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)I", [](Jni& j, Ctx& x, Args a) {
        std::string name = j.string(jobject(a[0])), type = j.string(jobject(a[1])), package = j.string(jobject(a[2]));
        if (const size_t colon = name.find(':'); colon != std::string::npos) package = name.substr(0, colon), name.erase(0, colon + 1);
        if (const size_t slash = name.find('/'); slash != std::string::npos) type = name.substr(0, slash), name.erase(0, slash + 1);
        if (package == "android") { x.proc.reportMissing("Android's own resource " + type + "/" + name); return 0u; }
        return res(x).table().identifier(package, type, name);
    });
    for (const char* part : {"Name", "EntryName", "TypeName", "PackageName"})
        add((std::string("getResource") + part).c_str(), "(I)Ljava/lang/String;", [part = std::string(part)](Jni& j, Ctx& x, Args a) {
            const std::string name = res(x).table().name(uint32_t(a[0]));
            if (name.empty()) notFound(uint32_t(a[0]));
            const size_t colon = name.find(':'), slash = name.find('/');
            return j.newString(part == "Name" ? name : part == "EntryName" ? name.substr(slash + 1) : part == "TypeName" ? name.substr(colon + 1, slash - colon - 1) : name.substr(0, colon));
        });
    const auto raw = [](Jni& j, Ctx& x, Args a) {
        const auto v = valueOf(x, uint32_t(a[0]));
        const jobject in = v.text ? streamOf(j, x, *v.text) : 0;
        if (!in) notFound(uint32_t(a[0]));
        if (a.size() > 1 && a[1]) fill(j, jobject(a[1]), v);
        return in;
    };
    add("openRawResource", "(I)Ljava/io/InputStream;", raw);
    add("openRawResource", "(ILandroid/util/TypedValue;)Ljava/io/InputStream;", raw);
    for (const char* name : {"getXml", "getLayout", "getAnimation"})
        add(name, "(I)Landroid/content/res/XmlResourceParser;", [](Jni& j, Ctx& x, Args a) {
            const auto v = valueOf(x, uint32_t(a[0]));
            auto events = v.text ? res(x).xml(*v.text) : nullptr;
            if (!events) notFound(uint32_t(a[0]));
            return newXmlParser(j, std::move(events));
        });
    const auto drawable = [](Jni& j, Ctx& x, Args a) {
        const auto v = valueOf(x, uint32_t(a[0]));
        const jobject made = drawableFrom(j, x, v);
        if (!made && !androids(uint32_t(a[0]))) notFound(uint32_t(a[0]));
        return made;
    };
    add("getDrawable", "(I)Landroid/graphics/drawable/Drawable;", drawable);
    add("getDrawable", "(ILandroid/content/res/Resources$Theme;)Landroid/graphics/drawable/Drawable;", drawable);
    add("getDrawableForDensity", "(II)Landroid/graphics/drawable/Drawable;", drawable);
    j.method(kContext, "getDrawable", "(I)Landroid/graphics/drawable/Drawable;", [drawable](Jni& j, Ctx& x, jobject, const auto& a) { return JValue(drawable(j, x, a)); });

    j.superclasses[kValue] = "java/lang/Object";
    const auto now = [](Jni& j, jobject self) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        ResValue v{uint8_t(o->fields["type"]), uint32_t(o->fields["data"])};
        if (const jobject string = jobject(o->fields["string"])) v.text = std::make_shared<const std::string>(j.string(string));
        return v;
    };
    j.method(kValue, "<init>", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kValue, "coerceToString", "()Ljava/lang/CharSequence;", [now](Jni& j, Ctx&, jobject self, const auto&) { const auto v = now(j, self); return JValue(v.type ? j.newString(Android::textOf(v, 2)) : 0); });
    j.method(kValue, "getDimension", "(Landroid/util/DisplayMetrics;)F", [now](Jni& j, Ctx&, jobject self, const auto&) { return jfloat(dimensionPixels(now(j, self).data, 2, 2)); });
    j.method(kValue, "getFloat", "()F", [now](Jni& j, Ctx&, jobject self, const auto&) { return JValue(now(j, self).data); });
    j.method(kValue, "complexToDimension", "(ILandroid/util/DisplayMetrics;)F", [](Jni&, Ctx&, jobject, const auto& a) { return jfloat(dimensionPixels(uint32_t(a[0]), 2, 2)); });
    j.method(kValue, "complexToDimensionPixelSize", "(ILandroid/util/DisplayMetrics;)I", [](Jni&, Ctx&, jobject, const auto& a) { return JValue(pixels({ResValue::Dimension, uint32_t(a[0])}, 2)); });
    j.method(kValue, "complexToDimensionPixelOffset", "(ILandroid/util/DisplayMetrics;)I", [](Jni&, Ctx&, jobject, const auto& a) { return JValue(uint32_t(int32_t(dimensionPixels(uint32_t(a[0]), 2, 2)))); });
    j.method(kValue, "complexToFloat", "(I)F", [](Jni&, Ctx&, jobject, const auto& a) { return jfloat(dimensionPixels(uint32_t(a[0]) & ~15u, 1, 1)); });
    j.method(kValue, "applyDimension", "(IFLandroid/util/DisplayMetrics;)F", [](Jni&, Ctx&, jobject, const auto& a) {
        static constexpr float kFactor[] = {1, 2, 2, 320 / 72.f, 320, 320 / 25.4f};
        return jfloat(asFloat(a[1]) * (uint32_t(a[0]) < 6 ? kFactor[a[0]] : 0));
    });
}

} // namespace Hydrogen::Runtime::Android
