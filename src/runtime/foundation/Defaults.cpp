// HydrogenVM — NSUserDefaults and CFPreferences. Values are kept as
// property-list trees on the host and persisted as XML to
// <home>/Library/Preferences/<bundle id>.plist, like the real thing.
#include <cmath>
#include <functional>
#include <map>
#include "Foundation.hpp"
#include "runtime/NumberFinder.hpp"
#include <filesystem>

namespace fs = std::filesystem;

namespace Hydrogen::Runtime::Foundation {

namespace {

using PV = Plist::ValuePtr;

struct Domain {
    std::string path;
    std::vector<std::pair<std::string, PV>> values;
    bool dirty = false;
};

struct Defaults {
    explicit Defaults(Process& p) : proc(p) {}
    Process& proc;
    std::mutex mu;
    std::unordered_map<std::string, Domain> domains;     // by name (app id, or other persistent domains)
    std::vector<std::pair<std::string, PV>> registered;  // registration domain (not persisted)
    std::map<std::string, PV> byPlayer;                  // of the app's own: the game had only registered these, as this
    std::string appDomain;
    Class cls = 0;
    id standard = 0;
    // The object handed out for each stored value, kept alive while that value is stored. iOS
    // returns the same long-lived object from its cache, and games keep it without retaining
    // it (Tiny Wings' player name); a fresh autoreleased copy per call was freed under them.
    // Objects handed out per key (and kind), retained while the key keeps an equal value.
    std::map<std::string, std::pair<PV, id>> handedOut;

    std::string prefsDir() const { return proc.homePath() + "/Library/Preferences"; }
    Domain& domain(const std::string& name) {
        auto it = domains.find(name);
        if (it != domains.end()) return it->second;
        Domain d;
        d.path = prefsDir() + "/" + name + ".plist";
        std::error_code ec;
        if (const std::string file = proc.fenced(d.path); fs::exists(file, ec)) {   // the game picks the name of a suite
            try {
                if (auto v = Plist::parseFile(file); v && v->type == Plist::Value::Type::Dict) d.values = v->dict;
            } catch (const std::exception& e) {
                proc.logf(LogLevel::Warning, "NSUserDefaults: can't read %s: %s", d.path.c_str(), e.what());
            }
        }
        return domains.emplace(name, std::move(d)).first->second;
    }
    Domain& app() {
        if (appDomain.empty()) {
            appDomain = proc.infoPlist() ? proc.infoPlist()->getString("CFBundleIdentifier") : "";
            if (appDomain.empty()) appDomain = "com.hydrogenvm.unknown";
        }
        return domain(appDomain);
    }
    static PV find(const std::vector<std::pair<std::string, PV>>& v, const std::string& k) {
        for (auto& [kk, vv] : v) if (kk == k) return vv;
        return nullptr;
    }
    PV get(const std::string& k) {
        std::lock_guard<std::mutex> lk(mu);
        if (PV v = find(app().values, k)) return v;
        if (k == "AppleLanguages") {
            auto a = Plist::Value::makeArray();
            for (const std::string& tag : preferredLanguages(proc)) a->array.push_back(Plist::Value::makeString(tag));
            return a;
        }
        if (k == "AppleLocale") return Plist::Value::makeString(proc.phoneLanguage().identifier());
        return find(registered, k);
    }
    void set(const std::string& k, PV v) {
        std::lock_guard<std::mutex> lk(mu);
        put(k, std::move(v));
    }
    void put(const std::string& k, PV v) {   // with the lock held
        Domain& d = app();
        byPlayer.erase(k);   // it's the game's from now on, unless settingAt() says otherwise
        for (auto it = d.values.begin(); it != d.values.end(); ++it) {
            if (it->first == k) { if (v) it->second = std::move(v); else d.values.erase(it); d.dirty = true; return; }
        }
        if (v) { d.values.emplace_back(k, std::move(v)); d.dirty = true; }
    }
    void replace(const std::string& name, std::vector<std::pair<std::string, PV>> values) {
        std::lock_guard<std::mutex> lk(mu);
        Domain& d = domain(name);
        d.values = std::move(values);
        d.dirty = true;
        if (&d == &app()) byPlayer.clear();
    }
    bool save(Domain& d) {
        if (!d.dirty) return true;
        proc.makeFolder(prefsDir());
        Plist::Value root;
        root.type = Plist::Value::Type::Dict;
        root.dict = d.values;
        if (!proc.writeFile(d.path, Plist::toXml(root))) {
            proc.logf(LogLevel::Warning, "NSUserDefaults: can't write %s", d.path.c_str());
            return false;
        }
        d.dirty = false;
        return true;
    }
    bool synchronize() {
        std::lock_guard<std::mutex> lk(mu);
        bool ok = true;
        for (auto& [n, d] : domains) ok &= save(d);
        return ok;
    }
};
Defaults& D(Process& p) { return p.service<Defaults>(); }
Defaults& D(Ctx& x) { return D(x.proc); }

std::string K(Ctx& x, id key) { return key ? utf8(x, key) : std::string(); }

id ud_standard(Ctx& x, id, SEL) {
    auto& d = D(x);
    if (!d.standard) { d.standard = rt(x).createInstance(d.cls); rt(x).makeImmortal(d.standard); }
    return d.standard;
}
id ud_init(Ctx&, id self, SEL) { return self; }
id ud_initWithSuite(Ctx&, id self, SEL, id) { return self; }
void ud_reset(Ctx& x, id, SEL) { D(x).synchronize(); }

// The object handed out for a key stays alive while the key keeps an equal value, as
// NSUserDefaults' own storage keeps it: pre-ARC code keeps objectForKey:'s result in an
// ivar without retaining it (Tiny Wings' high-score names, saved again on resign). A value
// that changed is let go autoreleased, so a caller using it this turn still has it.
bool sameValue(const PV& a, const PV& b) {
    if (a == b) return true;
    if (!a || !b || a->type != b->type) return false;
    return Hydrogen::Plist::toXml(*a) == Hydrogen::Plist::toXml(*b);
}
id handOut(Ctx& x, const std::string& slot, const PV& v, const std::function<id()>& make) {
    if (!v) return 0;
    auto& d = D(x);
    id stale = 0;
    {
        std::lock_guard<std::mutex> lk(d.mu);
        auto it = d.handedOut.find(slot);
        if (it != d.handedOut.end()) {
            if (sameValue(it->second.first, v)) { it->second.first = v; return it->second.second; }
            stale = it->second.second;
            d.handedOut.erase(it);
        }
    }
    if (stale) autoreleased(x, stale);
    const id obj = make();
    if (!obj) return 0;
    rt(x).retain(x.cpu, obj);
    std::lock_guard<std::mutex> lk(d.mu);
    d.handedOut[slot] = {v, obj};
    return obj;
}
id handOut(Ctx& x, const std::string& key, const PV& v) {
    return handOut(x, key, v, [&] { return plistToObject(x, *v); });
}
id ud_object(Ctx& x, id, SEL, id key) { const std::string k = K(x, key); return handOut(x, k, D(x).get(k)); }
void ud_setObject(Ctx& x, id, SEL, id value, id key) {
    if (!value) { D(x).set(K(x, key), nullptr); return; }
    PV v = objectToPlist(x, value);
    if (!v) {
        throwGuestException(x, "NSInvalidArgumentException", "Attempt to insert non-property list object " + describe(x, value) + " for key " + K(x, key));
    }
    D(x).set(K(x, key), v);
    postNotification(x, "NSUserDefaultsDidChangeNotification", ud_standard(x, 0, 0));
}
void ud_remove(Ctx& x, id self, SEL s, id key) { ud_setObject(x, self, s, 0, key); }

using T = Plist::Value::Type;
int64_t intOf(const PV& v) {
    if (!v) return 0;
    switch (v->type) {
        case T::Integer: return v->i;
        case T::Real: return int64_t(v->r);
        case T::Bool: return v->b;
        case T::String: return std::atoll(v->s.c_str());
        default: return 0;
    }
}
double doubleOf(const PV& v) {
    if (!v) return 0;
    switch (v->type) {
        case T::Integer: return double(v->i);
        case T::Real: return v->r;
        case T::Bool: return v->b;
        case T::String: return std::atof(v->s.c_str());
        default: return 0;
    }
}
bool boolOf(const PV& v) {
    if (!v) return false;
    if (v->type == T::String) {
        const std::string s = v->s;
        if (s == "YES" || s == "yes" || s == "Y" || s == "y" || s == "true" || s == "TRUE") return true;
        return std::atoi(s.c_str()) != 0;
    }
    return intOf(v) != 0 || (v->type == T::Real && v->r != 0);
}
id ud_string(Ctx& x, id, SEL, id key) {
    const std::string k = K(x, key);
    PV v = D(x).get(k);
    if (!v) return 0;
    if (v->type == T::String) return handOut(x, k, v);
    // A number read as a string: cached the same way, under its own slot.
    const std::string slot = k + "\x01string";
    if (v->type == T::Integer) return handOut(x, slot, v, [&] { return makeString(x, std::to_string(v->i)); });
    if (v->type == T::Real) {
        return handOut(x, slot, v, [&] { char b[64]; std::snprintf(b, sizeof b, "%.17g", v->r); return makeString(x, std::string(b)); });
    }
    if (v->type == T::Bool) return handOut(x, slot, v, [&] { return makeString(x, v->b ? "1" : "0"); });
    return 0;
}
id typed(Ctx& x, id key, T t) { const std::string k = K(x, key); PV v = D(x).get(k); return v && v->type == t ? handOut(x, k, v) : 0; }
id ud_array(Ctx& x, id, SEL, id key) { return typed(x, key, T::Array); }
id ud_dict(Ctx& x, id, SEL, id key) { return typed(x, key, T::Dict); }
id ud_data(Ctx& x, id, SEL, id key) { return typed(x, key, T::Data); }
id ud_stringArray(Ctx& x, id, SEL, id key) {
    PV v = D(x).get(K(x, key));
    if (!v || v->type != T::Array) return 0;
    for (auto& e : v->array) if (e->type != T::String) return 0;
    return plistToObject(x, *v);
}
int32_t ud_integer(Ctx& x, id, SEL, id key) { return int32_t(intOf(D(x).get(K(x, key)))); }
bool ud_bool(Ctx& x, id, SEL, id key) { return boolOf(D(x).get(K(x, key))); }
float ud_float(Ctx& x, id, SEL, id key) { return float(doubleOf(D(x).get(K(x, key)))); }
double ud_double(Ctx& x, id, SEL, id key) { return doubleOf(D(x).get(K(x, key))); }
id ud_url(Ctx& x, id, SEL, id key) {
    PV v = D(x).get(K(x, key));
    if (!v) return 0;
    if (v->type == T::String) return makeFileURL(x, v->s);
    if (v->type == T::Data) {
        // archived NSURL — not supported yet
        x.proc.reportMissing("NSUserDefaults URLForKey: with archived URL");
    }
    return 0;
}
void ud_setInteger(Ctx& x, id, SEL, int32_t v, id key) { D(x).set(K(x, key), Plist::Value::makeInt(v)); }
void ud_setBool(Ctx& x, id, SEL, bool v, id key) { D(x).set(K(x, key), Plist::Value::makeBool(v)); }
void ud_setFloat(Ctx& x, id, SEL, float v, id key) { D(x).set(K(x, key), Plist::Value::makeReal(v)); }
void ud_setDouble(Ctx& x, id, SEL, double v, id key) { D(x).set(K(x, key), Plist::Value::makeReal(v)); }
void ud_setURL(Ctx& x, id, SEL, id url, id key) { D(x).set(K(x, key), url ? Plist::Value::makeString(urlFilePath(x, url)) : nullptr); }

void ud_register(Ctx& x, id, SEL, id dict) {
    auto& d = D(x);
    std::vector<std::pair<std::string, PV>> add;
    for (auto& [k, v] : dictEntries(x, dict)) if (PV pv = objectToPlist(x, v)) add.emplace_back(utf8(x, k), pv);
    std::lock_guard<std::mutex> lk(d.mu);
    for (auto& [k, v] : add) {
        bool replaced = false;
        for (auto& [kk, vv] : d.registered) if (kk == k) { vv = v; replaced = true; break; }
        if (!replaced) d.registered.emplace_back(k, v);
    }
}
bool ud_sync(Ctx& x, id, SEL) { return D(x).synchronize(); }
id ud_dictRep(Ctx& x, id, SEL) {
    auto& d = D(x);
    Plist::Value root;
    root.type = T::Dict;
    {
        std::lock_guard<std::mutex> lk(d.mu);
        root.dict = d.registered;
        for (auto& [k, v] : d.app().values) root.set(k, v);
    }
    return plistToObject(x, root);
}
id ud_persistentDomain(Ctx& x, id, SEL, id name) {
    auto& d = D(x);
    Plist::Value root;
    root.type = T::Dict;
    {
        std::lock_guard<std::mutex> lk(d.mu);
        root.dict = d.domain(K(x, name)).values;
    }
    return plistToObject(x, root);
}
void ud_setPersistentDomain(Ctx& x, id, SEL, id dict, id name) {
    std::vector<std::pair<std::string, PV>> vals;
    for (auto& [k, v] : dictEntries(x, dict)) if (PV pv = objectToPlist(x, v)) vals.emplace_back(utf8(x, k), pv);
    D(x).replace(K(x, name), std::move(vals));
}
void ud_removePersistentDomain(Ctx& x, id, SEL, id name) { D(x).replace(K(x, name), {}); }
bool ud_objectIsForced(Ctx&, id, SEL, id) { return false; }
void ud_addSuite(Ctx&, id, SEL, id) {}

// ------------------------------------------------------------ CFPreferences ---

bool isApp(Ctx& x, id appId) {
    if (!appId) return true;
    const std::string a = utf8(x, appId);
    if (a == "kCFPreferencesCurrentApplication") return true;
    auto& d = D(x);
    std::lock_guard<std::mutex> lk(d.mu);
    d.app();
    return a == d.appDomain;
}
uint32_t cfp_copyAppValue(Ctx& x, id key, id appId) {
    if (isApp(x, appId)) { PV v = D(x).get(K(x, key)); return v ? rt(x).retain(x.cpu, plistToObject(x, *v)) : 0; }
    auto& d = D(x);
    std::lock_guard<std::mutex> lk(d.mu);
    PV v = Defaults::find(d.domain(K(x, appId)).values, K(x, key));
    return v ? rt(x).retain(x.cpu, plistToObject(x, *v)) : 0;
}
void cfp_setAppValue(Ctx& x, id key, id value, id appId) {
    PV v = value ? objectToPlist(x, value) : nullptr;
    if (isApp(x, appId)) { D(x).set(K(x, key), v); return; }
    auto& d = D(x);
    std::lock_guard<std::mutex> lk(d.mu);
    Domain& dom = d.domain(K(x, appId));
    for (auto it = dom.values.begin(); it != dom.values.end(); ++it) if (it->first == K(x, key)) { dom.values.erase(it); break; }
    if (v) dom.values.emplace_back(K(x, key), v);
    dom.dirty = true;
}
bool cfp_getAppBool(Ctx& x, id key, id appId, GuestPtr valid) {
    PV v = D(x).get(K(x, key));
    (void)appId;
    if (valid) x.mem.write<uint8_t>(valid, v ? 1 : 0);
    return boolOf(v);
}
int32_t cfp_getAppInt(Ctx& x, id key, id appId, GuestPtr valid) {
    PV v = D(x).get(K(x, key));
    (void)appId;
    if (valid) x.mem.write<uint8_t>(valid, v ? 1 : 0);
    return int32_t(intOf(v));
}
bool cfp_sync(Ctx& x, id) { return D(x).synchronize(); }
uint32_t cfp_copyValue(Ctx& x, id key, id appId, id, id) { return cfp_copyAppValue(x, key, appId); }
void cfp_setValue(Ctx& x, id key, id value, id appId, id, id) { cfp_setAppValue(x, key, value, appId); }
bool cfp_syncFull(Ctx& x, id, id, id) { return D(x).synchronize(); }

} // namespace

namespace {
// "Change a number": the game's settings, and what is inside of them. A place is named like "player/coins".
std::optional<double> settingsNumber(const Plist::Value& v, bool& whole) {
    whole = v.type != T::Real;
    if (v.type == T::Integer) return double(v.i);
    if (v.type == T::Real) return v.r;
    if (v.type != T::String || v.s.empty() || v.s.size() > 24 || !(std::isdigit(uint8_t(v.s.back())))) return std::nullopt;
    char* end = nullptr;
    const double number = std::strtod(v.s.c_str(), &end);
    whole = v.s.find_first_not_of("-0123456789") == std::string::npos;
    return *end || std::isspace(uint8_t(v.s[0])) ? std::nullopt : std::optional(number);
}
// A key may have a slash of its own.
std::string placeOf(const std::string& key) {
    std::string name;
    for (const char c : key) name += c == '~' ? "~0" : c == '/' ? "~1" : std::string(1, c);
    return name;
}
void eachNumber(const PV& v, const std::string& name, const std::function<void(const std::string&, double, bool)>& visit) {
    if (!v) return;
    bool whole = false;
    if (const auto number = settingsNumber(*v, whole)) visit(name, *number, whole);
    for (size_t i = 0; i < v->array.size(); ++i) eachNumber(v->array[i], name + "/" + std::to_string(i), visit);
    for (const auto& [key, inside] : v->dict) eachNumber(inside, name + "/" + placeOf(key), visit);
}
// A copy with something else at `place`, which `change` makes of what is there. The old one stays as it is: what the game was
// given for it is compared with that.
PV withNumber(const PV& v, const std::string& name, const std::string& place, const std::function<PV(const PV&)>& change) {
    if (!v) return nullptr;
    if (name == place) return change(v);
    if (!place.starts_with(name + "/")) return nullptr;
    auto copy = std::make_shared<Plist::Value>(*v);
    for (size_t i = 0; i < copy->array.size(); ++i)
        if (PV in = withNumber(copy->array[i], name + "/" + std::to_string(i), place, change)) { copy->array[i] = in; return copy; }
    for (auto& [key, inside] : copy->dict)
        if (PV in = withNumber(inside, name + "/" + placeOf(key), place, change)) { inside = in; return copy; }
    return nullptr;
}
// How long the lists on the way to `place` are.
void listsAt(const PV& v, const std::string& name, const std::string& place, std::vector<size_t>& out) {
    const auto leads = [&](const std::string& inside) { return place == inside || place.starts_with(inside + "/"); };
    if (!v) return;
    if (!v->array.empty()) out.push_back(v->array.size());
    for (size_t i = 0; i < v->array.size(); ++i)
        if (const std::string inside = name + "/" + std::to_string(i); leads(inside)) return listsAt(v->array[i], inside, place, out);
    for (const auto& [key, in] : v->dict)
        if (const std::string inside = name + "/" + placeOf(key); leads(inside)) return listsAt(in, inside, place, out);
}
// The setting that has the place in it, with the lock held: the game's own, or else what it said is there without. Neither: no name.
struct Setting { std::string key; PV value; bool isOwn = false; };
Setting settingWith(Defaults& d, const std::string& place) {
    for (const auto* all : {&d.app().values, &d.registered})
        for (const auto& [key, value] : *all)
            if (const std::string name = placeOf(key); place == name || place.starts_with(name + "/")) return {key, value, all != &d.registered};
    return {};
}
std::optional<double> settingAt(Ctx& x, const NumberStore::Spot& spot, NumberStore::Do what, double to) {
    auto& d = D(x);
    std::lock_guard<std::mutex> lk(d.mu);   // until it is done: the game may be saving something else of the same setting
    const auto [key, value, isOwn] = settingWith(d, spot.key);
    if (!value) return std::nullopt;
    const auto made = d.byPlayer.find(key);
    const PV without = isOwn ? made == d.byPlayer.end() ? nullptr : made->second : value;   // none: the game's own
    std::optional<double> now;
    const PV changed = withNumber(value, placeOf(key), spot.key, [&](const PV& old) -> PV {
        bool whole = false;
        now = settingsNumber(*old, whole);
        if (!now || what == NumberStore::Do::Read) return nullptr;
        const bool isBack = what == NumberStore::Do::PutBack;
        const auto* first = static_cast<const Plist::Value*>(spot.first.get());
        const bool isSame = isBack && first && first->type == old->type;
        if (isBack && !isSame && old->type == T::Integer && to != std::trunc(to)) { now.reset(); return nullptr; }   // it can't be what it was
        now = to;
        if (!first) spot.first = old;
        // Just as it was, unless the game keeps it in another way by now: 1e12 in words is no good where it wants a number.
        if (isSame) return std::make_shared<Plist::Value>(*first);
        if (old->type == T::Integer) return Plist::Value::makeInt(std::llround(to));
        if (old->type == T::Real) return Plist::Value::makeReal(to);
        return Plist::Value::makeString(NumberStore::text(to, whole));
    });
    if (!changed) return now;
    // Without the player's changes there would be no setting of this name. With the last of them put back, there is none.
    const bool isGone = what == NumberStore::Do::PutBack && without && sameValue(changed, without);
    d.put(key, isGone ? nullptr : changed);
    // What the game was given for it may be changed, too: it isn't the right one again when the game sets the old number.
    if (const auto given = d.handedOut.find(key); given != d.handedOut.end()) given->second.first = nullptr;
    if (without && !isGone) d.byPlayer.emplace(key, without);
    if (what != NumberStore::Do::PutBack || d.save(d.app())) return now;
    d.put(key, isOwn ? value : nullptr);   // the player's is still in the file, too: once more, please
    if (isOwn && without) d.byPlayer.emplace(key, without);
    return std::nullopt;
}
} // namespace

void registerDefaults(Process& p, ObjC::Runtime& r) {
    auto& d = D(p);
    const auto settings = [](Ctx& x) {   // what the game reads: its own, and what it said is there without
        auto& d = D(x);
        std::lock_guard<std::mutex> lk(d.mu);
        auto all = d.app().values;
        for (const auto& [key, value] : d.registered) if (!Defaults::find(all, key)) all.emplace_back(key, value);
        return all;
    };
    p.numbers().add({"settings", false,
        [settings](Ctx& x, const NumberStore::Wanted& wanted, std::vector<NumberStore::Spot>& out) {
            for (const auto& [key, value] : settings(x))
                eachNumber(value, placeOf(key), [&](const std::string& name, double v, bool whole) { if (wanted(v, whole)) out.push_back({0, name, v, whole, 0, 0, {}}); });
        },
        &settingAt,
        [](Ctx& x, const NumberStore::Spot& spot) {
            auto& d = D(x);
            std::lock_guard<std::mutex> lk(d.mu);
            const Setting in = settingWith(d, spot.key);
            std::vector<size_t> all;
            listsAt(in.value, placeOf(in.key), spot.key, all);
            return all;
        }});
    ObjC::ClassBuilder ud = r.defineClass("NSUserDefaults", "NSObject");
    d.cls = ud.cls();
    ud.cm<&ud_standard>("standardUserDefaults").cm<&ud_reset>("resetStandardUserDefaults", "v@:");
    ud.m<&ud_init>("init").m<&ud_initWithSuite>("initWithSuiteName:").m<&ud_initWithSuite>("initWithUser:")
      .m<&ud_object>("objectForKey:").m<&ud_setObject>("setObject:forKey:", "v@:@@").m<&ud_remove>("removeObjectForKey:", "v@:@")
      .m<&ud_string>("stringForKey:").m<&ud_array>("arrayForKey:").m<&ud_dict>("dictionaryForKey:").m<&ud_data>("dataForKey:")
      .m<&ud_stringArray>("stringArrayForKey:").m<&ud_integer>("integerForKey:", "i@:@").m<&ud_bool>("boolForKey:", "c@:@")
      .m<&ud_float>("floatForKey:", "f@:@").m<&ud_double>("doubleForKey:", "d@:@").m<&ud_url>("URLForKey:")
      .m<&ud_setInteger>("setInteger:forKey:", "v@:i@").m<&ud_setBool>("setBool:forKey:", "v@:c@")
      .m<&ud_setFloat>("setFloat:forKey:", "v@:f@").m<&ud_setDouble>("setDouble:forKey:", "v@:d@")
      .m<&ud_setURL>("setURL:forKey:", "v@:@@").m<&ud_register>("registerDefaults:", "v@:@")
      .m<&ud_sync>("synchronize", "c@:").m<&ud_dictRep>("dictionaryRepresentation")
      .m<&ud_persistentDomain>("persistentDomainForName:").m<&ud_setPersistentDomain>("setPersistentDomain:forName:", "v@:@@")
      .m<&ud_removePersistentDomain>("removePersistentDomainForName:", "v@:@")
      .m<&ud_objectIsForced>("objectIsForcedForKey:", "c@:@").m<&ud_addSuite>("addSuiteNamed:", "v@:@")
      .m<&ud_addSuite>("removeSuiteNamed:", "v@:@")
      // KVC on NSUserDefaults goes straight to the defaults (as Foundation's override does).
      .m<&ud_object>("valueForKey:").m<&ud_setObject>("setValue:forKey:", "v@:@@");
    for (const char* n : {"NSUserDefaultsDidChangeNotification", "NSGlobalDomain", "NSArgumentDomain", "NSRegistrationDomain"}) {
        const uint32_t cell = p.defineDataBlock(std::string("_") + n, 4);
        p.mem().write<uint32_t>(cell, constString(p, n));
    }
    for (const char* n : {"kCFPreferencesCurrentApplication", "kCFPreferencesAnyApplication", "kCFPreferencesCurrentHost",
                          "kCFPreferencesAnyHost", "kCFPreferencesCurrentUser", "kCFPreferencesAnyUser"}) {
        const uint32_t cell = p.defineDataBlock(std::string("_") + n, 4);
        p.mem().write<uint32_t>(cell, constString(p, n));
    }
    p.def<&cfp_copyAppValue>("_CFPreferencesCopyAppValue");
    p.def<&cfp_setAppValue>("_CFPreferencesSetAppValue");
    p.def<&cfp_getAppBool>("_CFPreferencesGetAppBooleanValue");
    p.def<&cfp_getAppInt>("_CFPreferencesGetAppIntegerValue");
    p.def<&cfp_sync>("_CFPreferencesAppSynchronize");
    p.def<&cfp_copyValue>("_CFPreferencesCopyValue");
    p.def<&cfp_setValue>("_CFPreferencesSetValue");
    p.def<&cfp_syncFull>("_CFPreferencesSynchronize");
    // Flush periodically and on exit, like cfprefsd would.
    mainRunLoop(p).addTimer(5.0, 5.0, true, [&p](CPU::Cpu&) { D(p).synchronize(); });
    p.onExit([&p] { D(p).synchronize(); });
}

void flushUserDefaults(Process& p) { D(p).synchronize(); }

} // namespace Hydrogen::Runtime::Foundation
