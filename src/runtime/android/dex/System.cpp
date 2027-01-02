// The native half of Android's own framework. See System.hpp. The rules for resources and themes are those of Android's
// ResourceTypes.cpp and android_util_AssetManager.cpp, for events those of Input.cpp (Android 4.0.4).
#include "runtime/android/dex/System.hpp"
#include "runtime/android/Resources.hpp"
#include "runtime/android/dex/JavaText.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>

namespace Hydrogen::Runtime::Android::Dex {
namespace {
[[noreturn]] void raise(const char16_t* type, std::u16string why = {}) { throw JavaException{type, 0, std::move(why)}; }
using JavaText::fromUtf8;
constexpr const char16_t *kNull = u"Ljava/lang/NullPointerException;", *kArgument = u"Ljava/lang/IllegalArgumentException;",
                         *kNoFile = u"Ljava/io/FileNotFoundException;";
constexpr size_t kAxes = 9;   // MotionEvent.AXIS_X to AXIS_ORIENTATION

std::optional<std::vector<uint8_t>> wholeFile(const std::filesystem::path& path) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) return std::nullopt;   // a stream opens a folder, and fails as it reads
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

// A value and the table (AssetManager's cookie) that it is from: the texts of each have their own numbers.
struct Found {
    ResValue v;
    int cookie = 0;
};
struct Assets {
    struct Source {
        std::filesystem::path root;
        std::shared_ptr<ResourceTable> table;
        int block = 0;   // the number of its texts
    };
    std::vector<Source> sources;   // the cookie is the place here + 1
    std::map<uint32_t, std::map<uint32_t, Found>> bags;
};
struct Theme {
    std::shared_ptr<Assets> assets;
    std::map<uint32_t, Found> values;
};
struct Open {
    std::vector<uint8_t> bytes;
    size_t at = 0;
};
struct Xml {
    std::vector<XmlEvent> events;
    int block = 0;
    std::map<std::string, int> numbers;
    int number(const std::string& text) const { const auto at = numbers.find(text); return at == numbers.end() ? -1 : at->second; }
};
struct Reader {
    std::shared_ptr<Xml> xml;
    int at = -1;
    const XmlEvent* now() const { return at >= 0 && size_t(at) < xml->events.size() ? &xml->events[size_t(at)] : nullptr; }
    const XmlAttribute* attribute(int i) const {
        const auto* event = now();
        return event && i >= 0 && size_t(i) < event->attributes.size() ? &event->attributes[size_t(i)] : nullptr;
    }
};
struct Texts {   // an android.content.res.StringBlock
    std::shared_ptr<ResourceTable> table;
    std::vector<std::string> own;
};
struct Motion {
    int32_t device = 0, source = 0, action = 0, flags = 0, edges = 0, meta = 0, buttons = 0;
    float x = 0, y = 0, xPrecision = 0, yPrecision = 0;
    int64_t down = 0;
    std::vector<std::pair<int32_t, int32_t>> pointers;   // id and tool
    struct Sample { int64_t time; std::vector<std::array<float, kAxes>> axes; };
    std::vector<Sample> samples;
};
struct Speed {
    struct Move { int64_t time; std::map<int32_t, std::pair<float, float>> at; };
    std::deque<Move> moves;
    std::map<int32_t, std::pair<float, float>> speeds;
};
} // namespace

struct SystemNatives::State {
    Host host;
    std::recursive_mutex mutex;
    template <typename T> struct Store {
        std::map<int32_t, std::shared_ptr<T>> all;
        int32_t next = 1;
        int32_t add(std::shared_ptr<T> one) { all[next] = std::move(one); return next++; }
        std::shared_ptr<T> get(int32_t number) const {
            const auto at = all.find(number);
            if (at == all.end()) raise(kNull);
            return at->second;
        }
    };
    Store<Assets> assets;
    Store<Theme> themes;
    Store<Open> open;
    Store<Xml> xmls;
    Store<Reader> readers;
    Store<Texts> texts;
    Store<Motion> motions;
    Store<Speed> speeds;
    std::map<std::string, std::string> guests;     // what the programs inside call those folders
    std::map<std::string, Assets::Source> read;   // tables are read once, whoever asks

    struct Call {
        State& s;
        Machine& m;
        uint32_t self;
        std::span<const Value> a;
        std::u16string_view signature;
        int32_t i(size_t n) const { return int32_t(uint32_t(a[n].bits)); }
        float f(size_t n) const { return std::bit_cast<float>(uint32_t(a[n].bits)); }
        int64_t j(size_t n) const { return int64_t(a[n].bits); }
        uint32_t ref(size_t n) const { return uint32_t(a[n].bits); }
        bool z(size_t n) const { return a[n].bits & 1; }
        Heap& heap() const { return m.heap(); }
        std::string text(size_t n) const { if (!ref(n)) raise(kNull); return JavaText::toUtf8(heap().string(ref(n))); }
        uint64_t read(const char16_t* type, const char16_t* name, uint32_t object) const {
            const auto v = m.valueAt(object, place(type, name));
            return v ? v->bits : 0;
        }
        void write(const char16_t* type, const char16_t* name, uint32_t object, Value v) const { m.setValueAt(object, place(type, name), v); }
        int64_t place(const char16_t* type, const char16_t* name) const {
            auto& kept = s.places[{type, name}];
            if (!kept) kept = m.fieldNumber(type, name);
            if (!kept) raise(u"Ljava/lang/NoSuchFieldError;", name);
            return *kept;
        }
        void put(uint32_t array, size_t at, int32_t v) const { heap().setElement(array, int32_t(at), {ValueKind::Word, uint32_t(v)}); }
        int32_t at(uint32_t array, size_t n) const { return int32_t(uint32_t(heap().element(array, int32_t(n)).bits)); }
    };
    std::map<std::pair<const char16_t*, const char16_t*>, std::optional<int64_t>> places;
    using Work = std::function<Value(Call&)>;
    std::map<std::u16string, std::map<std::u16string, Work, std::less<>>, std::less<>> natives;

    static Value word(int64_t v) { return {ValueKind::Word, uint32_t(int32_t(v))}; }
    static Value real(float v) { return {ValueKind::Word, std::bit_cast<uint32_t>(v)}; }
    static Value wide(int64_t v) { return {ValueKind::Wide, uint64_t(v)}; }
    static Value object(uint32_t v) { return {ValueKind::Reference, v}; }
    static Value string(Call& c, std::string_view v) { return object(c.heap().newString(fromUtf8(v))); }

    // ------------------------------------------------------------------------------------------- resources ---

    int addSource(Assets& to, const std::string& path) {
        for (size_t i = 0; i < to.sources.size(); ++i) if (to.sources[i].root == path) return int(i) + 1;
        auto& kept = read[path];
        if (!kept.table) {
            const auto file = wholeFile(std::filesystem::path(path) / "resources.arsc");
            if (!file && !std::filesystem::is_directory(path)) { read.erase(path); return 0; }
            kept = {path, std::make_shared<ResourceTable>(file.value_or(std::vector<uint8_t>{})), 0};
            kept.table->setDevice(host.device());
            kept.block = texts.add(std::make_shared<Texts>(Texts{kept.table, {}}));
        }
        to.sources.push_back(kept);
        to.bags.clear();
        return int(to.sources.size());
    }
    static std::optional<Found> value(const Assets& from, uint32_t id) {
        for (size_t i = from.sources.size(); i-- > 0;)   // an app's own table has no 0x01
            if (auto v = from.sources[i].table->value(id, false)) return Found{*v, int(i) + 1};
        return {};
    }
    // Follows references; `last`: the last resource it came by.
    static void resolve(const Assets& from, Found& v, uint32_t* last = nullptr) {
        for (int hops = 0; hops < 20 && v.v.type == ResValue::Reference && v.v.data; ++hops) {
            if (last) *last = v.v.data;
            const auto next = value(from, v.v.data);
            if (!next) return;   // a style, or nothing
            v = *next;
        }
    }
    static const std::map<uint32_t, Found>* bag(Assets& from, uint32_t id) {
        if (const auto kept = from.bags.find(id); kept != from.bags.end()) return &kept->second;
        for (size_t i = from.sources.size(); i-- > 0;) {
            const auto* own = from.sources[i].table->bag(id);
            if (!own) continue;
            std::map<uint32_t, Found> all;
            if (!own->empty() && !own->front().first)
                if (const auto* above = bag(from, own->front().second.data)) all = *above;
            for (const auto& [key, v] : *own) if (key) all[key] = {v, int(i) + 1};
            return &(from.bags[id] = std::move(all));
        }
        return nullptr;
    }
    static std::optional<Found> attribute(const Theme& theme, uint32_t id) {
        for (int hops = 0; hops < 20; ++hops) {
            const auto at = theme.values.find(id);
            if (at == theme.values.end()) return {};
            if (at->second.v.type != ResValue::Attribute) return at->second.v.type == ResValue::Null ? std::nullopt : std::optional(at->second);
            id = at->second.v.data;
        }
        return {};
    }
    // What a style, an attribute of a layout or a theme says at last: TypedArray's six numbers.
    static void store(Call& c, uint32_t out, size_t at, Found v, uint32_t id) {
        if (v.v.type == ResValue::Reference && !v.v.data) v.v.type = ResValue::Null;
        c.put(out, at, v.v.type);
        c.put(out, at + 1, int32_t(v.v.data));
        c.put(out, at + 2, v.cookie);
        c.put(out, at + 3, int32_t(id));
        c.put(out, at + 4, 0);
        c.put(out, at + 5, v.v.density);
    }
    static constexpr const char16_t* kValue = u"Landroid/util/TypedValue;";
    static Value answer(Call& c, uint32_t out, const std::optional<Found>& v, uint32_t id) {
        if (!v) return word(-1);
        c.write(kValue, u"type", out, word(v->v.type));
        c.write(kValue, u"data", out, word(int32_t(v->v.data)));
        c.write(kValue, u"string", out, object(0));
        c.write(kValue, u"assetCookie", out, word(v->cookie));
        c.write(kValue, u"resourceId", out, word(int32_t(id)));
        c.write(kValue, u"changingConfigurations", out, word(0));
        c.write(kValue, u"density", out, word(v->v.density));
        return word(v->cookie - 1);
    }

    std::shared_ptr<Assets> assetsOf(Call& c) { return assets.get(int32_t(uint32_t(c.read(u"Landroid/content/res/AssetManager;", u"mObject", c.self)))); }
    std::shared_ptr<Xml> readXml(const std::vector<uint8_t>& bytes) {
        auto made = std::make_shared<Xml>();
        made->events = readBinaryXml(bytes);
        auto pool = std::make_shared<Texts>();
        const auto add = [&](const std::string& text) {
            const auto [at, fresh] = made->numbers.emplace(text, int(pool->own.size()));
            if (fresh) pool->own.push_back(text);
            return at->second;
        };
        for (auto& event : made->events) {
            add(event.space), add(event.name);
            for (auto& one : event.attributes) {
                add(one.space), add(one.name), add(one.raw);
                if (one.value.type == ResValue::String) one.value.data = uint32_t(add(one.value.text ? *one.value.text : std::string()));
            }
        }
        made->block = texts.add(std::move(pool));
        return made;
    }

    void resources() {
        auto& on = natives[u"Landroid/content/res/AssetManager;"];
        on[u"init"] = [this](Call& c) {
            auto made = std::make_shared<Assets>();
            addSource(*made, host.framework);
            c.write(u"Landroid/content/res/AssetManager;", u"mObject", c.self, word(assets.add(std::move(made))));
            return Value{ValueKind::Void};
        };
        on[u"destroy"] = [this](Call& c) { assets.all.erase(int32_t(uint32_t(c.read(u"Landroid/content/res/AssetManager;", u"mObject", c.self)))); return Value{ValueKind::Void}; };
        on[u"addAssetPath"] = [this](Call& c) { const auto path = host.path(c.text(0)); guests[path] = c.text(0); return word(addSource(*assetsOf(c), path)); };
        on[u"isUpToDate"] = [](Call&) { return word(1); };
        on[u"setLocale"] = [](Call&) { return Value{ValueKind::Void}; };   // the phone's language, which HydrogenVM knows
        on[u"getLocales"] = [](Call& c) { return object(c.heap().array(u"[Ljava/lang/String;", 0)); };
        on[u"setConfiguration"] = [this](Call& c) {
            const auto device = host.device();
            for (auto& [path, source] : read) source.table->setDevice(device);
            for (auto& [number, one] : assets.all) one->bags.clear();
            (void) c;
            return Value{ValueKind::Void};
        };
        on[u"getResourceIdentifier"] = [this](Call& c) {
            std::string name = c.text(0), type = c.ref(1) ? c.text(1) : "", package = c.ref(2) ? c.text(2) : "";
            // name, type, package; the name may have them all: "android:string/ok"
            if (const auto colon = name.find(':'); colon != std::string::npos) package = name.substr(0, colon), name = name.substr(colon + 1);
            if (const auto slash = name.find('/'); slash != std::string::npos) type = name.substr(0, slash), name = name.substr(slash + 1);
            for (const auto& source : assetsOf(c)->sources) if (const uint32_t id = source.table->identifier(package, type, name)) return word(int32_t(id));
            return word(0);
        };
        for (const auto* which : {u"getResourceName", u"getResourcePackageName", u"getResourceTypeName", u"getResourceEntryName"})
            on[which] = [this, kind = std::u16string(which)](Call& c) {
                std::string name;
                for (const auto& source : assetsOf(c)->sources) if (name = source.table->name(uint32_t(c.i(0))); !name.empty()) break;
                if (name.empty()) return object(0);
                const auto colon = name.find(':'), slash = name.find('/');
                return string(c, kind == u"getResourceName" ? name : kind == u"getResourcePackageName" ? name.substr(0, colon)
                    : kind == u"getResourceTypeName" ? name.substr(colon + 1, slash - colon - 1) : name.substr(slash + 1));
            };
        const auto opened = [this](const std::filesystem::path& path) -> int32_t {
            for (const auto& part : path) if (part == "..") return 0;
            auto bytes = wholeFile(path);
            return bytes ? open.add(std::make_shared<Open>(Open{std::move(*bytes)})) : 0;
        };
        const auto within = [opened](const Assets& from, int cookie, const std::string& name) -> int32_t {
            for (size_t i = from.sources.size(); i-- > 0;)
                if (!cookie || cookie == int(i) + 1) if (const int32_t one = opened(from.sources[i].root / name)) return one;
            return 0;
        };
        on[u"openAsset"] = [this, within](Call& c) { return word(within(*assetsOf(c), 0, "assets/" + c.text(0))); };
        on[u"openNonAssetNative"] = [this, within](Call& c) { return word(within(*assetsOf(c), c.i(0), c.text(1))); };
        on[u"placeOf"] = [this](Call& c) {   // where an app finds the file itself
            const auto a = assetsOf(c);
            const std::filesystem::path name = c.text(1);
            for (const auto& part : name) if (part == "..") return object(0);
            for (size_t i = a->sources.size(); i-- > 0;) {
                const auto& root = a->sources[i].root;
                std::error_code ec;
                if ((!c.i(0) || c.i(0) == int(i) + 1) && guests.count(root.string()) && std::filesystem::is_regular_file(root / name, ec))
                    return string(c, guests[root.string()] + "/" + name.string());
            }
            return object(0);
        };
        on[u"destroyAsset"] = [this](Call& c) { open.all.erase(c.i(0)); return Value{ValueKind::Void}; };
        on[u"readAssetChar"] = [this](Call& c) { auto o = open.get(c.i(0)); return word(o->at < o->bytes.size() ? o->bytes[o->at++] : -1); };
        on[u"readAsset"] = [this](Call& c) {
            auto o = open.get(c.i(0));
            const int32_t from = c.i(2), want = c.i(3);
            if (!c.ref(1)) raise(kNull);
            if (from < 0 || want < 0 || int64_t(from) + want > c.heap().length(c.ref(1))) raise(u"Ljava/lang/IndexOutOfBoundsException;");
            const auto n = int32_t(std::min<size_t>(size_t(want), o->bytes.size() - o->at));
            for (int32_t i = 0; i < n; ++i) c.put(c.ref(1), size_t(from + i), int8_t(o->bytes[o->at + size_t(i)]));
            o->at += size_t(n);
            return word(n || !want ? n : -1);
        };
        on[u"seekAsset"] = [this](Call& c) {
            auto o = open.get(c.i(0));
            const int64_t to = c.j(1) + (c.i(2) > 0 ? int64_t(o->bytes.size()) : c.i(2) < 0 ? 0 : int64_t(o->at));
            o->at = size_t(std::clamp<int64_t>(to, 0, int64_t(o->bytes.size())));
            return wide(int64_t(o->at));
        };
        on[u"getAssetLength"] = [this](Call& c) { return wide(int64_t(open.get(c.i(0))->bytes.size())); };
        on[u"getAssetRemainingLength"] = [this](Call& c) { auto o = open.get(c.i(0)); return wide(int64_t(o->bytes.size() - o->at)); };
        on[u"list"] = [this](Call& c) {
            std::vector<std::string> names;
            for (const auto& source : assetsOf(c)->sources) {
                std::error_code ec;
                for (std::filesystem::directory_iterator i(source.root / "assets" / c.text(0), ec), end; !ec && i != end; i.increment(ec)) names.push_back(i->path().filename().string());
            }
            std::sort(names.begin(), names.end());
            const uint32_t out = c.heap().array(u"[Ljava/lang/String;", int32_t(names.size()));
            for (size_t i = 0; i < names.size(); ++i) c.heap().setElement(out, int32_t(i), string(c, names[i]));
            return object(out);
        };
        on[u"getCookieName"] = [this](Call& c) { auto a = assetsOf(c); return c.i(0) > 0 && size_t(c.i(0)) <= a->sources.size() ? string(c, a->sources[size_t(c.i(0) - 1)].root.string()) : object(0); };
        on[u"getStringBlockCount"] = [this](Call& c) { return word(int64_t(assetsOf(c)->sources.size())); };
        on[u"getNativeStringBlock"] = [this](Call& c) { return word(assetsOf(c)->sources.at(size_t(c.i(0))).block); };
        on[u"openXmlAssetNative"] = [this](Call& c) {
            auto a = assetsOf(c);
            for (size_t i = a->sources.size(); i-- > 0;)
                if (!c.i(0) || size_t(c.i(0)) == i + 1)
                    if (const auto bytes = wholeFile(a->sources[i].root / c.text(1))) {
                        auto made = readXml(*bytes);
                        if (made->events.empty()) raise(kNoFile, u"Corrupt XML binary file");
                        return word(xmls.add(std::move(made)));
                    }
            raise(kNoFile, c.heap().string(c.ref(1)));
        };
        on[u"loadResourceValue"] = [this](Call& c) {
            auto a = assetsOf(c);
            auto v = value(*a, uint32_t(c.i(0)));
            uint32_t id = uint32_t(c.i(0));
            if (v && c.z(3)) resolve(*a, *v, &id);
            return answer(c, c.ref(2), v, id);
        };
        on[u"loadResourceBagValue"] = [this](Call& c) {
            auto a = assetsOf(c);
            uint32_t id = uint32_t(c.i(0));
            const auto* all = bag(*a, id);
            const auto at = all ? all->find(uint32_t(c.i(1))) : decltype(all->end()){};
            if (!all || at == all->end()) return word(-1);
            std::optional<Found> v = at->second;
            if (c.z(3)) resolve(*a, *v, &id);
            return answer(c, c.ref(2), v, id);
        };
        // Themes.
        on[u"newTheme"] = [this](Call& c) { return word(themes.add(std::make_shared<Theme>(Theme{assetsOf(c), {}}))); };
        on[u"deleteTheme"] = [this](Call& c) { themes.all.erase(c.i(0)); return Value{ValueKind::Void}; };
        on[u"applyThemeStyle"] = [this](Call& c) {
            auto theme = themes.get(c.i(0));
            if (const auto* style = bag(*theme->assets, uint32_t(c.i(1))))
                for (const auto& [key, v] : *style) if (c.z(2)) theme->values[key] = v; else theme->values.emplace(key, v);
            return Value{ValueKind::Void};
        };
        on[u"copyTheme"] = [this](Call& c) { themes.get(c.i(0))->values = themes.get(c.i(1))->values; return Value{ValueKind::Void}; };
        on[u"dumpTheme"] = [](Call&) { return Value{ValueKind::Void}; };
        on[u"loadThemeAttributeValue"] = [this](Call& c) {
            auto theme = themes.get(c.i(0));
            auto v = attribute(*theme, uint32_t(c.i(1)));
            uint32_t id = 0;
            if (v && c.z(3)) resolve(*theme->assets, *v, &id);
            return answer(c, c.ref(2), v, id);
        };
        on[u"applyStyle"] = [this](Call& c) {
            auto theme = themes.get(c.i(0));
            uint32_t fallback = uint32_t(c.i(2));
            const auto reader = c.i(3) ? readers.get(c.i(3)) : nullptr;
            const auto* event = reader ? reader->now() : nullptr;
            const uint32_t wanted = c.ref(4), out = c.ref(5), places_ = c.ref(6);
            if (!wanted || !out) raise(kNull);
            if (c.i(1))
                if (const auto v = attribute(*theme, uint32_t(c.i(1))); v && v->v.type == ResValue::Reference) fallback = v->v.data;
            uint32_t named = 0;
            if (event)
                if (const auto* style = event->attribute("style")) {
                    ResValue v = style->value;
                    if (v.type == ResValue::Attribute) { const auto of = attribute(*theme, v.data); v = of ? of->v : ResValue{}; }
                    if (v.type == ResValue::Reference) named = v.data;
                }
            const auto* own = named ? bag(*theme->assets, named) : nullptr;
            const auto* under = fallback ? bag(*theme->assets, fallback) : nullptr;
            const size_t count = c.heap().length(wanted);
            int32_t found = 0;
            for (size_t n = 0; n < count; ++n) {
                const uint32_t id = uint32_t(c.at(wanted, n));
                Found v;
                if (const auto* one = event ? event->attribute(id) : nullptr) v = {one->value, -1};
                for (const auto* style : {own, under})
                    if (v.v.type == ResValue::Null && style) if (const auto at = style->find(id); at != style->end()) v = at->second;
                uint32_t last = 0;
                if (v.v.type == ResValue::Attribute) {
                    const auto of = attribute(*theme, v.v.data);
                    v = of.value_or(Found{});
                } else if (v.v.type == ResValue::Null) {
                    if (const auto of = attribute(*theme, id)) v = *of;
                }
                resolve(*theme->assets, v, &last);
                store(c, out, n * 6, v, last);
                if (places_ && c.at(out, n * 6) != ResValue::Null) c.put(places_, size_t(++found), int32_t(n));
            }
            if (places_) c.put(places_, 0, found);
            return word(1);
        };
        on[u"retrieveAttributes"] = [this](Call& c) {
            auto a = assetsOf(c);
            const auto* event = readers.get(c.i(0))->now();
            const uint32_t wanted = c.ref(1), out = c.ref(2), places_ = c.ref(3);
            int32_t found = 0;
            for (size_t n = 0; n < c.heap().length(wanted); ++n) {
                Found v;
                if (const auto* one = event ? event->attribute(uint32_t(c.at(wanted, n))) : nullptr) v = {one->value, -1};
                uint32_t last = 0;
                resolve(*a, v, &last);
                store(c, out, n * 6, v, last);
                if (places_ && c.at(out, n * 6) != ResValue::Null) c.put(places_, size_t(++found), int32_t(n));
            }
            if (places_) c.put(places_, 0, found);
            return word(1);
        };
        // Arrays.
        on[u"getArraySize"] = [this](Call& c) { const auto* all = bag(*assetsOf(c), uint32_t(c.i(0))); return word(all ? int64_t(all->size()) : -1); };
        on[u"retrieveArray"] = [this](Call& c) {
            auto a = assetsOf(c);
            const auto* all = bag(*a, uint32_t(c.i(0)));
            if (!all) return word(0);
            size_t n = 0;
            for (auto [key, v] : *all) {
                if (n * 6 + 6 > c.heap().length(c.ref(1))) break;
                uint32_t last = 0;
                resolve(*a, v, &last);
                store(c, c.ref(1), n++ * 6, v, last);
            }
            return word(int64_t(n));
        };
        on[u"getArrayStringResource"] = [this](Call& c) {
            auto a = assetsOf(c);
            const auto* all = bag(*a, uint32_t(c.i(0)));
            if (!all) return object(0);
            const uint32_t out = c.heap().array(u"[Ljava/lang/String;", int32_t(all->size()));
            int32_t n = 0;
            for (auto [key, v] : *all) {
                resolve(*a, v);
                c.heap().setElement(out, n++, v.v.type == ResValue::String && v.v.text ? string(c, *v.v.text) : object(0));
            }
            return object(out);
        };
        on[u"getArrayStringInfo"] = [this](Call& c) {
            auto a = assetsOf(c);
            const auto* all = bag(*a, uint32_t(c.i(0)));
            if (!all) return object(0);
            const uint32_t out = c.heap().array(u"[I", int32_t(all->size() * 2));
            size_t n = 0;
            for (auto [key, v] : *all) {
                resolve(*a, v);
                const bool text = v.v.type == ResValue::String;
                c.put(out, n++, text ? v.cookie - 1 : -1);
                c.put(out, n++, text ? int32_t(v.v.data) : -1);
            }
            return object(out);
        };
        on[u"getArrayIntResource"] = [this](Call& c) {
            auto a = assetsOf(c);
            const auto* all = bag(*a, uint32_t(c.i(0)));
            if (!all) return object(0);
            const uint32_t out = c.heap().array(u"[I", int32_t(all->size()));
            size_t n = 0;
            for (auto [key, v] : *all) {
                resolve(*a, v);
                c.put(out, n++, v.v.isInt() ? int32_t(v.v.data) : 0);
            }
            return object(out);
        };
        on[u"getGlobalAssetCount"] = [this](Call&) { return word(int64_t(open.all.size())); };
        on[u"getGlobalAssetManagerCount"] = [this](Call&) { return word(int64_t(assets.all.size())); };
        on[u"getAssetAllocations"] = [](Call& c) { return string(c, ""); };

        auto& text = natives[u"Landroid/content/res/StringBlock;"];
        text[u"nativeGetSize"] = [this](Call& c) { auto t = texts.get(c.i(0)); return word(int64_t(t->table ? t->table->texts() : t->own.size())); };
        text[u"nativeGetString"] = [this](Call& c) {
            auto t = texts.get(c.i(0));
            const uint32_t n = uint32_t(c.i(1));
            if (t->table) { const auto one = t->table->text(n); return one ? string(c, *one) : object(0); }
            return n < t->own.size() ? string(c, t->own[n]) : object(0);
        };
        text[u"nativeGetStyle"] = [this](Call& c) {
            auto t = texts.get(c.i(0));
            const auto spans = t->table ? t->table->spans(uint32_t(c.i(1))) : std::vector<uint32_t>{};
            if (spans.empty()) return object(0);
            const uint32_t out = c.heap().array(u"[I", int32_t(spans.size()));
            for (size_t i = 0; i < spans.size(); ++i) c.put(out, i, int32_t(spans[i]));
            return object(out);
        };
        text[u"nativeDestroy"] = [](Call&) { return Value{ValueKind::Void}; };

        auto& xml = natives[u"Landroid/content/res/XmlBlock;"];
        xml[u"nativeCreate"] = [this](Call& c) {
            if (!c.ref(0)) raise(kNull);
            if (c.i(1) < 0 || c.i(2) < 0 || int64_t(c.i(1)) + c.i(2) > c.heap().length(c.ref(0))) raise(kArgument);
            std::vector<uint8_t> bytes(size_t(c.i(2)));
            for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(c.at(c.ref(0), size_t(c.i(1)) + i));
            return word(xmls.add(readXml(bytes)));
        };
        xml[u"nativeGetStringBlock"] = [this](Call& c) { return word(xmls.get(c.i(0))->block); };
        xml[u"nativeCreateParseState"] = [this](Call& c) { return word(readers.add(std::make_shared<Reader>(Reader{xmls.get(c.i(0))}))); };
        xml[u"nativeNext"] = [this](Call& c) {
            auto r = readers.get(c.i(0));
            if (size_t(r->at + 1) < r->xml->events.size()) return word(r->xml->events[size_t(++r->at)].kind);
            r->at = int(r->xml->events.size());
            return word(1);   // the end
        };
        const auto now = [this](Call& c, const auto& get) { auto r = readers.get(c.i(0)); const auto* e = r->now(); return word(e ? get(*r, *e) : -1); };
        xml[u"nativeGetNamespace"] = [now](Call& c) { return now(c, [](Reader& r, const XmlEvent& e) { return e.space.empty() ? -1 : r.xml->number(e.space); }); };
        xml[u"nativeGetName"] = [now](Call& c) { return now(c, [](Reader& r, const XmlEvent& e) { return e.kind == XmlEvent::Text ? -1 : r.xml->number(e.name); }); };
        xml[u"nativeGetText"] = [now](Call& c) { return now(c, [](Reader& r, const XmlEvent& e) { return e.kind == XmlEvent::Text ? r.xml->number(e.name) : -1; }); };
        xml[u"nativeGetLineNumber"] = [now](Call& c) { return now(c, [](Reader&, const XmlEvent& e) { return int(e.line); }); };
        xml[u"nativeGetAttributeCount"] = [now](Call& c) { return now(c, [](Reader&, const XmlEvent& e) { return int(e.attributes.size()); }); };
        const auto one = [this](Call& c, int none, const auto& get) { auto r = readers.get(c.i(0)); const auto* a = r->attribute(c.i(1)); return word(a ? get(*r, *a) : none); };
        xml[u"nativeGetAttributeNamespace"] = [one](Call& c) { return one(c, -1, [](Reader& r, const XmlAttribute& a) { return a.space.empty() ? -1 : r.xml->number(a.space); }); };
        xml[u"nativeGetAttributeName"] = [one](Call& c) { return one(c, -1, [](Reader& r, const XmlAttribute& a) { return r.xml->number(a.name); }); };
        xml[u"nativeGetAttributeResource"] = [one](Call& c) { return one(c, 0, [](Reader&, const XmlAttribute& a) { return int(a.id); }); };
        xml[u"nativeGetAttributeDataType"] = [one](Call& c) { return one(c, 0, [](Reader&, const XmlAttribute& a) { return int(a.value.type); }); };
        xml[u"nativeGetAttributeData"] = [one](Call& c) { return one(c, 0, [](Reader&, const XmlAttribute& a) { return int(a.value.data); }); };
        const auto raw = [](Reader& r, const XmlAttribute& a) { return a.value.type == ResValue::String ? int(a.value.data) : a.raw.empty() ? -1 : r.xml->number(a.raw); };
        xml[u"nativeGetAttributeStringValue"] = [one, raw](Call& c) { return one(c, -1, raw); };
        for (const auto& [name, attribute] : {std::pair{u"nativeGetIdAttribute", "id"}, {u"nativeGetClassAttribute", "class"}})
            xml[name] = [now, raw, attribute](Call& c) { return now(c, [&](Reader& r, const XmlEvent& e) { const auto* a = e.attribute(std::string_view(attribute)); return a ? raw(r, *a) : -1; }); };
        xml[u"nativeGetStyleAttribute"] = [this](Call& c) {
            const auto* e = readers.get(c.i(0))->now();
            const auto* a = e ? e->attribute("style") : nullptr;
            return word(a && (a->value.type == ResValue::Reference || a->value.type == ResValue::Attribute) ? int32_t(a->value.data) : 0);
        };
        xml[u"nativeGetAttributeIndex"] = [this](Call& c) {
            const auto* e = readers.get(c.i(0))->now();
            const std::string space = c.ref(1) ? c.text(1) : "", name = c.text(2);
            for (size_t i = 0; e && i < e->attributes.size(); ++i) if (e->attributes[i].name == name && e->attributes[i].space == space) return word(int64_t(i));
            return word(-1);
        };
        xml[u"nativeDestroyParseState"] = [this](Call& c) { readers.all.erase(c.i(0)); return Value{ValueKind::Void}; };
        xml[u"nativeDestroy"] = [this](Call& c) { xmls.all.erase(c.i(0)); return Value{ValueKind::Void}; };
    }

    // ---------------------------------------------------------------------------------------------- events ---

    static constexpr const char16_t *kCoords = u"Landroid/view/MotionEvent$PointerCoords;", *kWho = u"Landroid/view/MotionEvent$PointerProperties;";
    static constexpr const char16_t* kAxis[kAxes] = {u"x", u"y", u"pressure", u"size", u"touchMajor", u"touchMinor", u"toolMajor", u"toolMinor", u"orientation"};
    static Motion::Sample sample(Call& c, int64_t time, uint32_t coords, size_t count, float x, float y) {
        Motion::Sample out{time, {}};
        if (!coords || c.heap().length(coords) < count) raise(kArgument);
        for (size_t p = 0; p < count; ++p) {
            const uint32_t from = uint32_t(c.heap().element(coords, int32_t(p)).bits);
            if (!from) raise(kNull);
            auto& axes = out.axes.emplace_back();
            for (size_t i = 0; i < kAxes; ++i) axes[i] = std::bit_cast<float>(uint32_t(c.read(kCoords, kAxis[i], from)));
            axes[0] -= x, axes[1] -= y;
        }
        return out;
    }
    void events() {
        auto& on = natives[u"Landroid/view/MotionEvent;"];
        on[u"nativeInitialize"] = [this](Call& c) {
            auto made = std::make_shared<Motion>();
            made->device = c.i(1), made->source = c.i(2), made->action = c.i(3), made->flags = c.i(4), made->edges = c.i(5), made->meta = c.i(6), made->buttons = c.i(7);
            made->x = c.f(8), made->y = c.f(9), made->xPrecision = c.f(10), made->yPrecision = c.f(11), made->down = c.j(12);
            const auto count = size_t(std::clamp(c.i(14), 0, 16));
            for (size_t p = 0; p < count; ++p) {
                const uint32_t who = uint32_t(c.heap().element(c.ref(15), int32_t(p)).bits);
                if (!who) raise(kNull);
                made->pointers.emplace_back(int32_t(uint32_t(c.read(kWho, u"id", who))), int32_t(uint32_t(c.read(kWho, u"toolType", who))));
            }
            made->samples.push_back(sample(c, c.j(13), c.ref(16), count, made->x, made->y));
            if (!c.i(0)) return word(motions.add(std::move(made)));
            motions.all[c.i(0)] = std::move(made);
            return word(c.i(0));
        };
        on[u"nativeCopy"] = [this](Call& c) {
            auto made = std::make_shared<Motion>(*motions.get(c.i(1)));
            if (!c.z(2)) made->samples.erase(made->samples.begin(), made->samples.end() - 1);
            if (!c.i(0)) return word(motions.add(std::move(made)));
            motions.all[c.i(0)] = std::move(made);
            return word(c.i(0));
        };
        on[u"nativeDispose"] = [this](Call& c) { motions.all.erase(c.i(0)); return Value{ValueKind::Void}; };
        on[u"nativeAddBatch"] = [this](Call& c) {
            auto e = motions.get(c.i(0));
            e->samples.push_back(sample(c, c.j(1), c.ref(2), e->pointers.size(), e->x, e->y));
            e->meta |= c.i(3);
            return Value{ValueKind::Void};
        };
        const auto get = [&](const char16_t* name, auto member) { on[name] = [this, member](Call& c) { return word((*motions.get(c.i(0))).*member); }; };
        const auto set = [&](const char16_t* name, auto member) { on[name] = [this, member](Call& c) { (*motions.get(c.i(0))).*member = c.i(1); return Value{ValueKind::Void}; }; };
        get(u"nativeGetDeviceId", &Motion::device), get(u"nativeGetSource", &Motion::source), get(u"nativeGetAction", &Motion::action);
        get(u"nativeGetFlags", &Motion::flags), get(u"nativeGetEdgeFlags", &Motion::edges), get(u"nativeGetMetaState", &Motion::meta), get(u"nativeGetButtonState", &Motion::buttons);
        set(u"nativeSetAction", &Motion::action), set(u"nativeSetFlags", &Motion::flags), set(u"nativeSetEdgeFlags", &Motion::edges);
        on[u"nativeSetSource"] = [this](Call& c) { motions.get(c.i(0))->source = c.i(1); return word(c.i(1)); };
        on[u"nativeIsTouchEvent"] = [this](Call& c) {
            const auto e = motions.get(c.i(0));
            const int kind = e->action & 255;
            return word(e->source & 2 && (kind <= 3 || kind == 5 || kind == 6 || kind == 4));
        };
        on[u"nativeOffsetLocation"] = [this](Call& c) { auto e = motions.get(c.i(0)); e->x += c.f(1), e->y += c.f(2); return Value{ValueKind::Void}; };
        const auto number = [&](const char16_t* name, float Motion::* member) { on[name] = [this, member](Call& c) { return real((*motions.get(c.i(0))).*member); }; };
        number(u"nativeGetXOffset", &Motion::x), number(u"nativeGetYOffset", &Motion::y), number(u"nativeGetXPrecision", &Motion::xPrecision), number(u"nativeGetYPrecision", &Motion::yPrecision);
        on[u"nativeGetDownTimeNanos"] = [this](Call& c) { return wide(motions.get(c.i(0))->down); };
        on[u"nativeSetDownTimeNanos"] = [this](Call& c) { motions.get(c.i(0))->down = c.j(1); return Value{ValueKind::Void}; };
        on[u"nativeGetPointerCount"] = [this](Call& c) { return word(int64_t(motions.get(c.i(0))->pointers.size())); };
        const auto pointer = [this](Call& c, int32_t at) -> std::pair<int32_t, int32_t> {
            const auto e = motions.get(c.i(0));
            if (at < 0 || size_t(at) >= e->pointers.size()) raise(kArgument, u"pointerIndex out of range");
            return e->pointers[size_t(at)];
        };
        on[u"nativeGetPointerId"] = [pointer](Call& c) { return word(pointer(c, c.i(1)).first); };
        on[u"nativeGetToolType"] = [pointer](Call& c) { return word(pointer(c, c.i(1)).second); };
        on[u"nativeFindPointerIndex"] = [this](Call& c) {
            const auto e = motions.get(c.i(0));
            for (size_t i = 0; i < e->pointers.size(); ++i) if (e->pointers[i].first == c.i(1)) return word(int64_t(i));
            return word(-1);
        };
        on[u"nativeGetHistorySize"] = [this](Call& c) { return word(int64_t(motions.get(c.i(0))->samples.size()) - 1); };
        const auto moment = [](const Motion& e, int32_t history) -> const Motion::Sample& {
            if (history == INT32_MIN) return e.samples.back();
            if (history < 0 || size_t(history) + 1 >= e.samples.size()) raise(kArgument, u"historyPos out of range");
            return e.samples[size_t(history)];
        };
        on[u"nativeGetEventTimeNanos"] = [this, moment](Call& c) { return wide(moment(*motions.get(c.i(0)), c.i(1)).time); };
        for (const bool moved : {true, false})
            on[moved ? u"nativeGetAxisValue" : u"nativeGetRawAxisValue"] = [this, moment, pointer, moved](Call& c) {
                const auto e = motions.get(c.i(0));
                const int32_t axis = c.i(1);
                pointer(c, c.i(2));
                const auto& axes = moment(*e, c.i(3)).axes[size_t(c.i(2))];
                if (axis < 0 || size_t(axis) >= kAxes) return real(0);
                return real(axes[size_t(axis)] + (!moved ? 0 : axis == 0 ? e->x : axis == 1 ? e->y : 0));
            };
        on[u"nativeGetPointerCoords"] = [this, moment, pointer](Call& c) {
            const auto e = motions.get(c.i(0));
            pointer(c, c.i(1));
            const auto& axes = moment(*e, c.i(2)).axes[size_t(c.i(1))];
            if (!c.ref(3)) raise(kNull);
            for (size_t i = 0; i < kAxes; ++i) c.write(kCoords, kAxis[i], c.ref(3), real(axes[i] + (i == 0 ? e->x : i == 1 ? e->y : 0)));
            c.write(kCoords, u"mPackedAxisBits", c.ref(3), wide(0));
            return Value{ValueKind::Void};
        };
        on[u"nativeGetPointerProperties"] = [pointer](Call& c) {
            const auto [id, tool] = pointer(c, c.i(1));
            if (!c.ref(2)) raise(kNull);
            c.write(kWho, u"id", c.ref(2), word(id));
            c.write(kWho, u"toolType", c.ref(2), word(tool));
            return Value{ValueKind::Void};
        };
        on[u"nativeScale"] = [this](Call& c) {
            auto e = motions.get(c.i(0));
            const float by = c.f(1);
            e->x *= by, e->y *= by, e->xPrecision *= by, e->yPrecision *= by;
            for (auto& s : e->samples) for (auto& axes : s.axes) for (const size_t i : {0, 1, 4, 5, 6, 7}) axes[i] *= by;
            return Value{ValueKind::Void};
        };
        on[u"nativeTransform"] = [this](Call& c) {
            auto e = motions.get(c.i(0));
            const uint32_t values = c.heap().array(u"[F", 9);
            const auto got = c.m.callInstance(u"Landroid/graphics/Matrix;", u"getValues", u"([F)V", std::array{c.a[1], object(values)}, false);
            if (const auto* raised = std::get_if<JavaException>(&got)) throw *raised;
            std::array<float, 9> v;
            for (size_t i = 0; i < 9; ++i) v[i] = std::bit_cast<float>(uint32_t(c.at(values, i)));
            for (auto& s : e->samples)
                for (auto& axes : s.axes) {
                    const float x = axes[0] + e->x, y = axes[1] + e->y, w = v[6] * x + v[7] * y + v[8], k = w != 0 ? 1 / w : 1;
                    axes[0] = (v[0] * x + v[1] * y + v[2]) * k - e->x, axes[1] = (v[3] * x + v[4] * y + v[5]) * k - e->y;
                }
            return Value{ValueKind::Void};
        };

        // How fast a finger moves: the straight line that fits its last tenth of a second best.
        auto& speed = natives[u"Landroid/view/VelocityTracker;"];
        speed[u"nativeInitialize"] = [this](Call&) { return word(speeds.add(std::make_shared<Speed>())); };
        speed[u"nativeDispose"] = [this](Call& c) { speeds.all.erase(c.i(0)); return Value{ValueKind::Void}; };
        speed[u"nativeClear"] = [this](Call& c) { *speeds.get(c.i(0)) = {}; return Value{ValueKind::Void}; };
        speed[u"nativeAddMovement"] = [this](Call& c) {
            auto t = speeds.get(c.i(0));
            if (!c.ref(1)) raise(kNull);
            const auto e = motions.get(int32_t(uint32_t(c.read(u"Landroid/view/MotionEvent;", u"mNativePtr", c.ref(1)))));
            const int kind = e->action & 255;
            if (kind == 0) *t = {};
            if (kind != 0 && kind != 2 && kind != 5) return Value{ValueKind::Void};   // where it is lifted says nothing new
            for (const auto& s : e->samples) {
                Speed::Move move{s.time, {}};
                for (size_t p = 0; p < e->pointers.size(); ++p) move.at[e->pointers[p].first] = {s.axes[p][0] + e->x, s.axes[p][1] + e->y};
                t->moves.push_back(std::move(move));
                while (t->moves.size() > 20) t->moves.pop_front();
            }
            return Value{ValueKind::Void};
        };
        speed[u"nativeComputeCurrentVelocity"] = [this](Call& c) {
            auto t = speeds.get(c.i(0));
            t->speeds.clear();
            if (t->moves.empty()) return Value{ValueKind::Void};
            const float units = float(c.i(1)) / 1000, most = c.f(2);
            for (const auto& [id, last] : t->moves.back().at) {
                double n = 0, st = 0, sx = 0, sy = 0, stt = 0, stx = 0, sty = 0;
                for (auto move = t->moves.rbegin(); move != t->moves.rend(); ++move) {
                    const auto at = move->at.find(id);
                    const double ms = double(move->time - t->moves.back().time) / 1e6;
                    if (at == move->at.end() || ms < -100) break;
                    n += 1, st += ms, sx += at->second.first, sy += at->second.second, stt += ms * ms, stx += ms * at->second.first, sty += ms * at->second.second;
                }
                const double under = n * stt - st * st;
                const auto of = [&](double sp, double stp) { return under <= 1e-9 ? 0.f : std::clamp(float((n * stp - st * sp) / under) * units * 1000, -most, most); };
                t->speeds[id] = {of(sx, stx), of(sy, sty)};
            }
            return Value{ValueKind::Void};
        };
        for (const bool x : {true, false})
            speed[x ? u"nativeGetXVelocity" : u"nativeGetYVelocity"] = [this, x](Call& c) {
                const auto t = speeds.get(c.i(0));
                auto at = t->speeds.find(c.i(1));
                if (at == t->speeds.end() && c.i(1) == -1) at = t->speeds.begin();   // the first finger
                return real(at == t->speeds.end() ? 0 : x ? at->second.first : at->second.second);
            };
        speed[u"nativeGetEstimator"] = [](Call&) { return word(0); };
    }

    void phone() {
        natives[u"Landroid/util/Log;"][u"println_native"] = [this](Call& c) {
            const std::string tag = c.ref(2) ? c.text(2) : "", text = c.text(3);
            host.log(c.i(1), tag, text);
            return word(int64_t(tag.size() + text.size() + 3));
        };
        auto& on = natives[u"Lcom/hydrogenvm/android/Phone;"];
        on[u"show"] = [this](Call& c) { host.show(c.ref(0)); return Value{ValueKind::Void}; };
        on[u"openGl"] = [this](Call&) { return word(host.openGl()); };
        on[u"fix"] = [this](Call& c) { host.fix(c.i(0), c.i(1)); return Value{ValueKind::Void}; };
        on[u"version"] = [this](Call&) { return word(host.version()); };
        on[u"turn"] = [this](Call& c) { host.turn(c.z(0)); return Value{ValueKind::Void}; };
        on[u"open"] = [this](Call& c) { host.open(c.text(0), c.text(1)); return Value{ValueKind::Void}; };
        on[u"exit"] = [this](Call&) { host.exit(); return Value{ValueKind::Void}; };
        on[u"battery"] = [this](Call&) { return word(host.battery()); };
        on[u"hasMotor"] = [this](Call&) { return word(host.hasMotor()); };
        on[u"buzz"] = [this](Call& c) {
            std::vector<uint32_t> pattern(size_t(c.heap().length(c.ref(0))));
            for (size_t i = 0; i < pattern.size(); ++i) pattern[i] = uint32_t(c.at(c.ref(0), i));
            host.buzz(std::move(pattern), c.i(1));
            return Value{ValueKind::Void};
        };
        on[u"online"] = [this](Call&) { return word(host.online()); };
        on[u"load"] = [this](Call& c) { host.load(c.text(0)); return Value{ValueKind::Void}; };
        on[u"report"] = [this](Call& c) { host.missing(c.text(0)); return Value{ValueKind::Void}; };
    }

    // ---------------------------------------------------------------------------------------------- sounds ---

    struct Sound {
        std::shared_ptr<Audio::AudioSource> source;
        Audio::Pcm pcm;
        int rate = 44100;
        double seconds = 0;
        uint32_t voice = 0;
        Audio::VoiceParams how;
    };
    std::map<int32_t, Sound> playable;
    int32_t lastSound = 0;

    void sounds() {
        auto& on = natives[u"Landroid/media/MediaPlayer;"];
        const auto stop = [this](Sound& s) { if (s.voice) host.mixer->release(s.voice); s.voice = 0; };
        on[u"load"] = [this](Call& c) {
            std::vector<uint8_t> bytes(size_t(c.heap().length(c.ref(0))));
            for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(c.at(c.ref(0), i));
            Sound s;
            if (auto source = Audio::openStream(bytes)) {
                s.rate = source->sampleRate();
                s.seconds = double(source->frames()) / std::max(1, s.rate);
                s.source = std::move(source);
            } else {
                auto all = Audio::decode(bytes.data(), bytes.size());
                if (all.stereoPcm.empty() || all.sampleRate <= 0) return word(0);
                s.rate = all.sampleRate;
                s.seconds = double(all.stereoPcm.size() / 2) / s.rate;
                s.pcm = std::make_shared<std::vector<int16_t>>(std::move(all.stereoPcm));
            }
            playable[++lastSound] = std::move(s);
            return word(lastSound);
        };
        on[u"play"] = [this, stop](Call& c) {
            auto& s = playable.at(c.i(0));
            stop(s);
            s.voice = s.source ? host.mixer->playSource(s.source, s.how, c.i(1) / 1000.0) : host.mixer->play(s.pcm, s.rate, s.how, c.i(1) / 1000.0);
            return Value{ValueKind::Void};
        };
        on[u"hold"] = [this, stop](Call& c) { stop(playable.at(c.i(0))); return Value{ValueKind::Void}; };
        on[u"drop"] = [this, stop](Call& c) {
            if (const auto s = playable.find(c.i(0)); s != playable.end()) stop(s->second), playable.erase(s);
            return Value{ValueKind::Void};
        };
        on[u"tune"] = [this](Call& c) {
            auto& s = playable.at(c.i(0));
            const float left = std::clamp(c.f(1), 0.0f, 1.0f), right = std::clamp(c.f(2), 0.0f, 1.0f);
            s.how.gain = (left + right) / 2;
            s.how.pan = left + right > 0 ? (right - left) / (left + right) : 0;
            s.how.loop = c.z(3);
            if (s.voice) host.mixer->setParams(s.voice, s.how);
            return Value{ValueKind::Void};
        };
        on[u"position"] = [this](Call& c) { const auto& s = playable.at(c.i(0)); return word(s.voice ? int64_t(host.mixer->positionSeconds(s.voice) * 1000) : 0); };
        on[u"length"] = [this](Call& c) { return word(int64_t(playable.at(c.i(0)).seconds * 1000)); };
        on[u"sounds"] = [this](Call& c) { const auto& s = playable.at(c.i(0)); return word(s.voice && host.mixer->playing(s.voice)); };
    }

    explicit State(Host h) : host(std::move(h)) { resources(), events(), phone(), sounds(); }
};

SystemNatives::SystemNatives(Host host) : state_(std::make_unique<State>(std::move(host))) {}
SystemNatives::~SystemNatives() = default;
std::vector<uint8_t> SystemNatives::asset(int32_t number) {
    std::lock_guard lock(state_->mutex);
    return state_->open.get(number)->bytes;
}

std::optional<Value> SystemNatives::invoke(Machine& machine, std::u16string_view owner, std::u16string_view name, std::u16string_view signature,
                                           bool isStatic, std::span<const Value> args) {
    const auto type = state_->natives.find(owner);
    if (type == state_->natives.end()) return std::nullopt;
    const auto work = type->second.find(name);
    if (work == type->second.end()) return std::nullopt;
    std::lock_guard lock(state_->mutex);
    State::Call call{*state_, machine, isStatic || args.empty() ? 0 : uint32_t(args.front().bits), isStatic ? args : args.subspan(1), signature};
    return work->second(call);
}

} // namespace Hydrogen::Runtime::Android::Dex
