// HydrogenVM — more of what Android games' own Java code asks for: Bundle, the phone's shared folders, channels, dates,
// UUIDs, languages and small helpers of java.lang. Registered from registerJavaExtras.
#include "runtime/android/Jni.hpp"
#include "runtime/android/JavaExtras.hpp"
#include "runtime/android/dex/JniBridge.hpp"
#include "runtime/android/dex/Machine.hpp"
#include "runtime/GuestClock.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <random>

namespace Hydrogen::Runtime::Android {
namespace fs = std::filesystem;
namespace {

std::string str(Jni& j, JValue v) { return j.string(jobject(v)); }
[[noreturn]] void raise(const char16_t* type) { throw Dex::JavaException{type}; }
uint64_t field(Jni& j, jobject h, const std::string& name) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    JObject* o = j.get(h);
    if (!o) return 0;
    const auto it = o->fields.find(name);
    return it == o->fields.end() ? 0 : it->second;
}
void setField(Jni& j, jobject h, const std::string& name, uint64_t v) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (JObject* o = j.get(h)) o->fields[name] = v;
}
void keep(Jni& j, jobject h) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (JObject* o = j.get(h)) o->permanent = true;
}
JValue call(Jni& j, Ctx& x, jobject self, const char* cls, const char* name, const char* sig, const std::vector<JValue>& args = {}) {
    return j.invoke(x, j.methodId(cls, name, sig, false), self, args);
}

// ------------------------------------------------------------------ Bundle: values by name ---

void registerBundle(Jni& j) {
    const std::string b = "android/os/Bundle", mark = "value.";
    j.superclasses["android/os/PersistableBundle"] = "android/os/BaseBundle";
    const auto names = [mark](Jni& j, jobject self) {
        std::vector<std::string> all;
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self))
            for (const auto& [k, v] : o->fields) if (k.starts_with(mark)) all.push_back(k.substr(mark.size()));
        return all;
    };
    const auto has = [mark](Jni& j, jobject self, const std::string& n) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return o && o->fields.contains(mark + n);
    };
    const auto copy = [mark, names](Jni& j, jobject from, jobject to) {
        for (const auto& n : names(j, from)) setField(j, to, mark + n, field(j, from, mark + n));
    };
    for (const std::string& cls : {std::string("android/os/BaseBundle"), b}) {
        for (const char* sig : {"()V", "(I)V", "(Ljava/lang/ClassLoader;)V"}) j.method(cls, "<init>", sig, [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(cls, "<init>", "(Landroid/os/Bundle;)V", [copy](Jni& j, Ctx&, jobject self, const auto& a) { copy(j, jobject(a[0]), self); return JValue(0); });
        j.method(cls, "putAll", "(Landroid/os/Bundle;)V", [copy](Jni& j, Ctx&, jobject self, const auto& a) { copy(j, jobject(a[0]), self); return JValue(0); });
        j.method(cls, "size", "()I", [names](Jni& j, Ctx&, jobject self, const auto&) { return JValue(names(j, self).size()); });
        j.method(cls, "isEmpty", "()Z", [names](Jni& j, Ctx&, jobject self, const auto&) { return JValue(names(j, self).empty()); });
        j.method(cls, "containsKey", "(Ljava/lang/String;)Z", [has](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(has(j, self, str(j, a[0]))); });
        j.method(cls, "keySet", "()Ljava/util/Set;", [names](Jni& j, Ctx& x, jobject self, const auto&) {
            std::vector<jobject> items;
            for (const auto& n : names(j, self)) items.push_back(j.newString(n));
            return JValue(Dex::makeCollectionFromJni(x.proc, j, true, items));
        });
        const auto drop = [mark](Jni& j, jobject self, const std::string& n) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->fields.erase(mark + n);
        };
        j.method(cls, "remove", "(Ljava/lang/String;)V", [drop](Jni& j, Ctx&, jobject self, const auto& a) { drop(j, self, str(j, a[0])); return JValue(0); });
        j.method(cls, "clear", "()V", [drop, names](Jni& j, Ctx&, jobject self, const auto&) { for (const auto& n : names(j, self)) drop(j, self, n); return JValue(0); });
        for (const auto& [name, type] : std::initializer_list<std::pair<const char*, std::string>>{
                 {"Int", "I"}, {"Boolean", "Z"}, {"Long", "J"}, {"Float", "F"}, {"Double", "D"}, {"Byte", "B"}, {"Short", "S"}, {"Char", "C"},
                 {"String", "Ljava/lang/String;"}, {"CharSequence", "Ljava/lang/CharSequence;"}, {"Bundle", "Landroid/os/Bundle;"}, {"Parcelable", "Landroid/os/Parcelable;"},
                 {"Serializable", "Ljava/io/Serializable;"}, {"StringArray", "[Ljava/lang/String;"}, {"IntArray", "[I"}, {"ByteArray", "[B"}, {"FloatArray", "[F"},
                 {"LongArray", "[J"}, {"BooleanArray", "[Z"}, {"ParcelableArray", "[Landroid/os/Parcelable;"}, {"StringArrayList", "Ljava/util/ArrayList;"},
                 {"IntegerArrayList", "Ljava/util/ArrayList;"}, {"ParcelableArrayList", "Ljava/util/ArrayList;"}}) {
            const bool object = type[0] == 'L' || type[0] == '[';
            j.method(cls, std::string("put") + name, "(Ljava/lang/String;" + type + ")V", [mark, object](Jni& j, Ctx&, jobject self, const auto& a) {
                if (object && a[1]) keep(j, jobject(a[1]));
                setField(j, self, mark + str(j, a[0]), a[1]);
                return JValue(0);
            });
            j.method(cls, std::string("get") + name, "(Ljava/lang/String;)" + type, [mark](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(field(j, self, mark + str(j, a[0]))); });
            j.method(cls, std::string("get") + name, "(Ljava/lang/String;" + type + ")" + type, [mark, has](Jni& j, Ctx&, jobject self, const auto& a) {
                const std::string n = str(j, a[0]);
                return has(j, self, n) ? JValue(field(j, self, mark + n)) : JValue(a[1]);
            });
        }
    }
}

// ------------------------------------------------------------ shared folders and channels ---

void registerPlaces(Jni& j) {
    const std::string e = "android/os/Environment";
    for (const auto& [name, folder] : std::initializer_list<std::pair<const char*, const char*>>{
             {"DIRECTORY_DOWNLOADS", "Download"}, {"DIRECTORY_DOCUMENTS", "Documents"}, {"DIRECTORY_PICTURES", "Pictures"}, {"DIRECTORY_MUSIC", "Music"},
             {"DIRECTORY_MOVIES", "Movies"}, {"DIRECTORY_DCIM", "DCIM"}, {"DIRECTORY_ALARMS", "Alarms"}, {"DIRECTORY_NOTIFICATIONS", "Notifications"},
             {"DIRECTORY_RINGTONES", "Ringtones"}, {"DIRECTORY_PODCASTS", "Podcasts"}}) {
        const jobject s = j.newString(folder);
        keep(j, s);
        j.staticFields[e + "." + name] = s;
    }
    j.method(e, "getExternalStoragePublicDirectory", "(Ljava/lang/String;)Ljava/io/File;", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const jobject root = jobject(j.invoke(x, j.methodId("android/os/Environment", "getExternalStorageDirectory", "()Ljava/io/File;", true), j.classFor("android/os/Environment"), {}));
        const std::string where = str(j, call(j, x, root, "java/io/File", "getPath", "()Ljava/lang/String;")) + "/" + str(j, a[0]);
        const jobject f = j.newObject("java/io/File");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(f)) o->str = where;
        return JValue(f);
    });
    for (const char* n : {"isExternalStorageEmulated", "isExternalStorageRemovable", "isExternalStorageManager", "isExternalStorageLegacy"})
        j.method(e, n, "()Z", [yes = std::string(n).ends_with("Emulated")](Jni&, Ctx&, jobject, const auto&) { return JValue(yes); });

    // open(name, mode): SDL asks this way, and looks for the exception when the file isn't there.
    j.method("android/content/res/AssetManager", "open", "(Ljava/lang/String;I)Ljava/io/InputStream;", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        const JValue in = call(j, x, self, "android/content/res/AssetManager", "open", "(Ljava/lang/String;)Ljava/io/InputStream;", {a[0]});
        if (!in && !Dex::pendingException(x.proc)) Dex::pendingException(x.proc) = j.newObject("java/io/FileNotFoundException");
        return in;
    });

    // How native libraries of the time look into a buffer (libGDX's own GL calls).
    const std::string nio = "java/nio/NIOAccess";
    j.method(nio, "getBasePointer", "(Ljava/nio/Buffer;)J", [](Jni& j, Ctx&, jobject, const auto& a) {
        const uint32_t base = uint32_t(field(j, jobject(a[0]), "hvm.address"));
        return JValue(base ? base + uint32_t(field(j, jobject(a[0]), "hvm.position") * std::max<uint64_t>(field(j, jobject(a[0]), "hvm.elemSize"), 1)) : 0);
    });
    j.method(nio, "getBaseArray", "(Ljava/nio/Buffer;)Ljava/lang/Object;", [](Jni& j, Ctx& x, jobject, const auto& a) {
        return field(j, jobject(a[0]), "hvm.address") ? JValue(0) : call(j, x, jobject(a[0]), "java/nio/ByteBuffer", "array", "()[B");
    });
    j.method(nio, "getBaseArrayOffset", "(Ljava/nio/Buffer;)I", [](Jni& j, Ctx& x, jobject, const auto& a) {
        return JValue(uint32_t(call(j, x, jobject(a[0]), "java/nio/ByteBuffer", "arrayOffset", "()I")) + uint32_t(call(j, x, jobject(a[0]), "java/nio/Buffer", "position", "()I")));
    });
}

// --------------------------------------------------------------------------- dates, ids, ---

constexpr const char* kMonths[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
constexpr const char* kDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

int64_t nowMs() { return int64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()); }
std::tm split(int64_t ms) {
    const int64_t s = ms >= 0 ? ms / 1000 : -((-ms + 999) / 1000);
    const std::time_t t = std::time_t(s);
    std::tm tm{};
    gmtime_r(&t, &tm);
    return tm;
}
// A date written after a pattern of SimpleDateFormat's.
std::string written(const std::string& pattern, int64_t ms) {
    const std::tm t = split(ms);
    std::string out;
    const auto number = [&](int v, size_t width) { std::string s = std::to_string(v); if (s.size() < width) s.insert(0, width - s.size(), '0'); out += s; };
    for (size_t i = 0; i < pattern.size();) {
        const char c = pattern[i];
        if (c == '\'') {
            const size_t end = pattern.find('\'', i + 1);
            if (end == i + 1) out += '\'';
            else out += pattern.substr(i + 1, end == std::string::npos ? end : end - i - 1);
            i = end == std::string::npos ? pattern.size() : end + 1;
            continue;
        }
        size_t n = 1;
        while (i + n < pattern.size() && pattern[i + n] == c) ++n;
        switch (c) {
            case 'y': case 'Y': n == 2 ? number((t.tm_year + 1900) % 100, 2) : number(t.tm_year + 1900, n); break;
            case 'M': case 'L': if (n > 2) out += std::string(kMonths[t.tm_mon]).substr(0, n == 3 ? 3 : std::string::npos); else number(t.tm_mon + 1, n); break;
            case 'd': number(t.tm_mday, n); break;
            case 'D': number(t.tm_yday + 1, n); break;
            case 'E': out += std::string(kDays[t.tm_wday]).substr(0, n < 4 ? 3 : std::string::npos); break;
            case 'H': number(t.tm_hour, n); break;
            case 'h': number((t.tm_hour + 11) % 12 + 1, n); break;
            case 'm': number(t.tm_min, n); break;
            case 's': number(t.tm_sec, n); break;
            case 'S': number(int(((ms % 1000) + 1000) % 1000), n); break;
            case 'a': out += t.tm_hour < 12 ? "AM" : "PM"; break;
            case 'z': out += "GMT"; break;
            case 'Z': out += "+0000"; break;
            case 'X': out += "Z"; break;
            default: out.append(n, c);
        }
        i += n;
    }
    return out;
}
// ... and read after one: numbers only (false: the text doesn't fit).
bool readDate(const std::string& pattern, const std::string& text, int64_t& ms) {
    std::tm t{};
    t.tm_year = 70; t.tm_mday = 1;
    int milli = 0;
    bool evening = false;
    size_t at = 0;
    for (size_t i = 0; i < pattern.size();) {
        const char c = pattern[i];
        size_t n = 1;
        while (i + n < pattern.size() && pattern[i + n] == c) ++n;
        i += n;
        if (c == '\'') continue;
        if (!std::isalpha(static_cast<unsigned char>(c)) || (i >= n + 1 && pattern[i - n - 1] == '\'')) {
            for (size_t k = 0; k < n; ++k) if (at < text.size() && text[at] == c) ++at; else return false;
            continue;
        }
        if (c == 'M' && n > 2) {
            int found = -1;
            for (int m = 0; m < 12; ++m) if (text.compare(at, 3, kMonths[m], 3) == 0) found = m;
            if (found < 0) return false;
            at += std::string(kMonths[found]).size() <= text.size() - at && text.compare(at, std::string(kMonths[found]).size(), kMonths[found]) == 0 ? std::string(kMonths[found]).size() : 3;
            t.tm_mon = found;
            continue;
        }
        if (c == 'a') { evening = text.compare(at, 2, "PM") == 0; at += 2; continue; }
        if (std::strchr("zZXE", c)) { while (at < text.size() && !std::strchr(" ,", text[at])) ++at; continue; }
        const bool tight = i < pattern.size() && std::isalpha(static_cast<unsigned char>(pattern[i]));
        int v = 0;
        size_t digits = 0;
        while (at < text.size() && std::isdigit(static_cast<unsigned char>(text[at])) && digits < (tight ? n : 9)) { v = v * 10 + text[at++] - '0'; ++digits; }
        if (!digits) return false;
        switch (c) {
            case 'y': t.tm_year = digits <= 2 ? v + (v < 70 ? 100 : 0) : v - 1900; break;
            case 'M': t.tm_mon = v - 1; break;
            case 'd': t.tm_mday = v; break;
            case 'H': case 'h': t.tm_hour = v; break;
            case 'm': t.tm_min = v; break;
            case 's': t.tm_sec = v; break;
            case 'S': milli = v; break;
            default: break;
        }
    }
    if (evening && t.tm_hour < 12) t.tm_hour += 12;
    ms = int64_t(timegm(&t)) * 1000 + milli;
    return true;
}

void registerDates(Jni& j) {
    const std::string cal = "java/util/Calendar", date = "java/util/Date", greg = "java/util/GregorianCalendar", format = "java/text/SimpleDateFormat";
    j.superclasses[greg] = cal;
    const auto get = [](Jni& j, jobject h) { return int64_t(field(j, h, "hvm.ms")); };
    const auto make = [](Jni& j, const std::string& cls, int64_t ms) { const jobject h = j.newObject(cls); setField(j, h, "hvm.ms", uint64_t(ms)); return h; };
    for (const char* sig : {"()", "(Ljava/util/TimeZone;)", "(Ljava/util/Locale;)", "(Ljava/util/TimeZone;Ljava/util/Locale;)"}) {
        j.method(cal, "getInstance", std::string(sig) + "Ljava/util/Calendar;", [make, greg](Jni& j, Ctx&, jobject, const auto&) { return JValue(make(j, greg, nowMs())); });
        j.method(greg, "<init>", std::string(sig) + "V", [](Jni& j, Ctx&, jobject self, const auto&) { setField(j, self, "hvm.ms", uint64_t(nowMs())); return JValue(0); });
    }
    // Calendar's numbers for the parts of a date (Calendar.YEAR and so on).
    const auto with = [](int64_t ms, int32_t part, int64_t value, bool add) {
        std::tm t = split(ms);
        const int64_t rest = ((ms % 1000) + 1000) % 1000;
        const auto put = [&](int& f, int64_t off) { f = int(add ? f + value : value + off); };
        switch (part) {
            case 1: put(t.tm_year, -1900); break;
            case 2: put(t.tm_mon, 0); break;
            case 3: case 4: t.tm_mday += int(add ? value * 7 : 0); break;
            case 5: put(t.tm_mday, 0); break;
            case 6: t.tm_mday += int(add ? value : value - 1 - t.tm_yday); break;
            case 7: t.tm_mday += int(add ? value : value - 1 - t.tm_wday); break;
            case 9: t.tm_hour = int(add ? t.tm_hour + 12 * value : t.tm_hour % 12 + 12 * value); break;
            case 10: t.tm_hour = int(add ? t.tm_hour + value : t.tm_hour / 12 * 12 + value); break;
            case 11: put(t.tm_hour, 0); break;
            case 12: put(t.tm_min, 0); break;
            case 13: put(t.tm_sec, 0); break;
            case 14: return add ? ms + value : ms - rest + value;
            default: break;
        }
        // The last day of a shorter month, not some day of the next one.
        if (add && (part == 1 || part == 2)) {
            std::tm first = t; first.tm_mday = 1;
            const std::tm norm = split(int64_t(timegm(&first)) * 1000);
            std::tm next = norm; next.tm_mon += 1;
            const std::tm last = split(int64_t(timegm(&next)) * 1000 - 1000 - (norm.tm_hour * 3600LL + norm.tm_min * 60 + norm.tm_sec) * 1000);
            t.tm_mday = std::min(t.tm_mday, last.tm_mday);
        }
        return int64_t(timegm(&t)) * 1000 + rest;
    };
    j.method(cal, "getTimeInMillis", "()J", [get](Jni& j, Ctx&, jobject self, const auto&) { return JValue(get(j, self)); });
    j.method(cal, "setTimeInMillis", "(J)V", [](Jni& j, Ctx&, jobject self, const auto& a) { setField(j, self, "hvm.ms", a[0]); return JValue(0); });
    j.method(cal, "getTime", "()Ljava/util/Date;", [get, make, date](Jni& j, Ctx&, jobject self, const auto&) { return JValue(make(j, date, get(j, self))); });
    j.method(cal, "setTimeZone", "(Ljava/util/TimeZone;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(cal, "getFirstDayOfWeek", "()I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
    j.method(cal, "clear", "()V", [](Jni& j, Ctx&, jobject self, const auto&) { setField(j, self, "hvm.ms", 0); return JValue(0); });
    for (const bool add : {false, true})
        j.method(cal, add ? "add" : "set", "(II)V", [get, with, add](Jni& j, Ctx&, jobject self, const auto& a) {
            setField(j, self, "hvm.ms", uint64_t(with(get(j, self), int32_t(a[0]), int32_t(a[1]), add)));
            return JValue(0);
        });
    for (const auto& [sig, n] : std::initializer_list<std::pair<const char*, size_t>>{{"(III)V", 3}, {"(IIIII)V", 5}, {"(IIIIII)V", 6}})
        for (const std::string& name : {std::string("set"), std::string("<init>")})
            j.method(name == "set" ? cal : greg, name, sig, [get, n = n, fresh = name != "set"](Jni& j, Ctx&, jobject self, const auto& a) {
                std::tm t = split(fresh ? 0 : get(j, self));
                int* parts[] = {&t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec};
                for (size_t i = 0; i < n; ++i) *parts[i] = int32_t(a[i]) - (i ? 0 : 1900);
                setField(j, self, "hvm.ms", uint64_t(int64_t(timegm(&t)) * 1000));
                return JValue(0);
            });
    const auto old = j.impls.find(cal + ".get(I)I");
    j.method(cal, "get", "(I)I", [get, old = old == j.impls.end() ? JMethod() : old->second](Jni& j, Ctx& x, jobject self, const auto& a) {
        const std::tm t = split(get(j, self));
        switch (int32_t(a[0])) {
            case 3: return JValue(uint32_t((t.tm_yday + 7 - t.tm_wday + 6) / 7));   // WEEK_OF_YEAR, weeks from Sunday
            case 9: return JValue(t.tm_hour >= 12);
            case 10: return JValue(uint32_t(t.tm_hour % 12));
            case 14: return JValue(uint32_t(((get(j, self) % 1000) + 1000) % 1000));
            default: return old ? old(j, x, self, a) : JValue(0);
        }
    });
    for (const char* n : {"getActualMaximum", "getMaximum"})
        j.method(cal, n, "(I)I", [get, actual = std::string(n) == "getActualMaximum"](Jni& j, Ctx&, jobject self, const auto& a) {
            const std::tm t = split(get(j, self));
            const int y = t.tm_year + 1900;
            const bool leap = (y % 4 == 0 && y % 100) || y % 400 == 0;
            switch (int32_t(a[0])) {
                case 1: return JValue(292278994);
                case 2: return JValue(11);
                case 5: return JValue(actual ? (t.tm_mon == 1 ? 28 + leap : 31 - (t.tm_mon % 7) % 2) : 31);
                case 6: return JValue(actual ? 365 + leap : 366);
                case 7: return JValue(7);
                case 9: return JValue(1);
                case 10: return JValue(11);
                case 11: return JValue(23);
                case 12: case 13: return JValue(59);
                case 14: return JValue(999);
                default: return JValue(53);
            }
        });
    const auto compare = [get](Jni& j, jobject a, JValue b) { const int64_t p = get(j, a), q = get(j, jobject(b)); return p < q ? -1 : p > q; };
    for (const std::string& c : {cal, date}) {
        const std::string sig = "(L" + c + ";)I", other = c == cal ? "(Ljava/lang/Object;)Z" : "(Ljava/util/Date;)Z";
        j.method(c, "compareTo", sig, [compare](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(uint32_t(compare(j, self, a[0]))); });
        j.method(c, "before", other, [compare](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(compare(j, self, a[0]) < 0); });
        j.method(c, "after", other, [compare](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(compare(j, self, a[0]) > 0); });
        j.method(c, "equals", "(Ljava/lang/Object;)Z", [compare](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(a[0] && compare(j, self, a[0]) == 0); });
    }
    j.method(date, "toString", "()Ljava/lang/String;", [get](Jni& j, Ctx&, jobject self, const auto&) { return JValue(j.newString(written("EEE MMM dd HH:mm:ss 'GMT' yyyy", get(j, self)))); });

    j.method(format, "<init>", "(Ljava/lang/String;)V", [](Jni& j, Ctx&, jobject self, const auto& a) { keep(j, jobject(a[0])); setField(j, self, "hvm.date", a[0]); return JValue(0); });
    j.method(format, "<init>", "(Ljava/lang/String;Ljava/util/Locale;)V", [](Jni& j, Ctx&, jobject self, const auto& a) { keep(j, jobject(a[0])); setField(j, self, "hvm.date", a[0]); return JValue(0); });
    const auto pattern = [](Jni& j, jobject self) { const std::string p = str(j, field(j, self, "hvm.date")); return p.empty() ? std::string("MMM d, yyyy") : p; };
    for (const char* n : {"java/text/DateFormat", "java/text/SimpleDateFormat"}) {
        j.method(n, "format", "(Ljava/util/Date;)Ljava/lang/String;", [get, pattern](Jni& j, Ctx&, jobject self, const auto& a) {
            if (!a[0]) raise(u"Ljava/lang/NullPointerException;");
            return JValue(j.newString(written(pattern(j, self), get(j, jobject(a[0])))));
        });
        j.method(n, "parse", "(Ljava/lang/String;)Ljava/util/Date;", [make, pattern, date](Jni& j, Ctx&, jobject self, const auto& a) {
            int64_t ms = 0;
            if (!readDate(pattern(j, self), str(j, a[0]), ms)) raise(u"Ljava/text/ParseException;");
            return JValue(make(j, date, ms));
        });
    }
}

void registerSmall(Jni& j) {
    // Android's own way to draw views, never open to apps. Compose tries it and draws with views when it isn't there; an empty answer would have it draw nothing.
    j.method("android/view/RenderNode", "create", "(Ljava/lang/String;Landroid/view/View;)Landroid/view/RenderNode;",
             [](Jni&, Ctx&, jobject, const auto&) -> JValue { throw Dex::JavaException{u"Ljava/lang/NoClassDefFoundError;", 0, u"android.view.RenderNode"}; });
    const std::string locale = "java/util/Locale";
    const auto parts = [](Jni& j, jobject self) { return std::pair(str(j, field(j, self, "hvm.lang")), str(j, field(j, self, "hvm.country"))); };
    j.method(locale, "forLanguageTag", "(Ljava/lang/String;)Ljava/util/Locale;", [](Jni& j, Ctx&, jobject, const auto& a) {
        const std::string tag = str(j, a[0]);
        const size_t cut = tag.find('-'), last = tag.rfind('-');
        const jobject h = j.newObject("java/util/Locale");
        setField(j, h, "hvm.lang", j.newString(tag.substr(0, cut)));
        setField(j, h, "hvm.country", j.newString(cut == std::string::npos || tag.size() - last != 3 ? "" : tag.substr(last + 1)));
        setField(j, h, "hvm.variant", j.newString(""));
        keep(j, h);
        return JValue(h);
    });
    j.method(locale, "toLanguageTag", "()Ljava/lang/String;", [parts](Jni& j, Ctx&, jobject self, const auto&) {
        const auto [l, c] = parts(j, self);
        return JValue(j.newString(l.empty() ? "und" : c.empty() ? l : l + "-" + c));
    });
    for (const char* n : {"getScript", "getVariant"}) j.method(locale, n, "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newString("")); });

    const std::string uuid = "java/util/UUID";
    j.superclasses[uuid] = "java/lang/Object";
    const auto id = [](Jni& j, uint64_t hi, uint64_t lo) { const jobject h = j.newObject("java/util/UUID"); setField(j, h, "hvm.hi", hi); setField(j, h, "hvm.lo", lo); return JValue(h); };
    j.method(uuid, "<init>", "(JJ)V", [](Jni& j, Ctx&, jobject self, const auto& a) { setField(j, self, "hvm.hi", a[0]); setField(j, self, "hvm.lo", a[1]); return JValue(0); });
    j.method(uuid, "randomUUID", "()Ljava/util/UUID;", [id](Jni& j, Ctx&, jobject, const auto&) {
        std::random_device r;
        const auto half = [&] { return uint64_t(r()) << 32 | r(); };
        return id(j, (half() & ~0xF000ull) | 0x4000, (half() & ~(3ull << 62)) | 1ull << 63);
    });
    j.method(uuid, "fromString", "(Ljava/lang/String;)Ljava/util/UUID;", [id](Jni& j, Ctx&, jobject, const auto& a) {
        unsigned p[5]{};
        unsigned long long tail = 0;
        int end = 0;
        const std::string s = str(j, a[0]);
        if (std::sscanf(s.c_str(), "%8x-%4x-%4x-%4x-%12llx%n", &p[0], &p[1], &p[2], &p[3], &tail, &end) != 5 || size_t(end) != s.size()) raise(u"Ljava/lang/IllegalArgumentException;");
        return id(j, uint64_t(p[0]) << 32 | p[1] << 16 | p[2], uint64_t(p[3]) << 48 | tail);
    });
    const auto same = [](Jni& j, jobject a, jobject b) { return b && field(j, a, "hvm.hi") == field(j, b, "hvm.hi") && field(j, a, "hvm.lo") == field(j, b, "hvm.lo"); };
    j.method(uuid, "equals", "(Ljava/lang/Object;)Z", [same](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(same(j, self, jobject(a[0]))); });
    j.method(uuid, "hashCode", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { const uint64_t v = field(j, self, "hvm.hi") ^ field(j, self, "hvm.lo"); return JValue(uint32_t(v >> 32) ^ uint32_t(v)); });
    j.method(uuid, "getMostSignificantBits", "()J", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(field(j, self, "hvm.hi")); });
    j.method(uuid, "getLeastSignificantBits", "()J", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(field(j, self, "hvm.lo")); });
    j.method(uuid, "toString", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        const unsigned long long hi = field(j, self, "hvm.hi"), lo = field(j, self, "hvm.lo");
        char s[40];
        std::snprintf(s, sizeof s, "%08llx-%04llx-%04llx-%04llx-%012llx", hi >> 32, (hi >> 16) & 0xFFFF, hi & 0xFFFF, lo >> 48, lo & 0xFFFFFFFFFFFFull);
        return JValue(j.newString(s));
    });

    j.method("java/util/Objects", "hash", "([Ljava/lang/Object;)I", [](Jni& j, Ctx& x, jobject, const auto& a) {
        std::vector<jobject> items;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(jobject(a[0]))) items = o->refs; else return JValue(0);
        }
        uint32_t h = 1;
        for (const jobject i : items) h = h * 31 + (i ? uint32_t(call(j, x, i, "java/lang/Object", "hashCode", "()I")) : 0);
        return JValue(h);
    });
    const std::string n = "java/util/concurrent/atomic/AtomicInteger";
    const auto add = [&](const char* name, const char* sig, int by, bool after) {
        j.method(n, name, sig, [by, after](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o) return JValue(0);
            const uint32_t was = uint32_t(o->fields["value"]), now = was + uint32_t(by ? by : int32_t(a[0]));
            o->fields["value"] = now;
            return JValue(after ? now : was);
        });
    };
    add("decrementAndGet", "()I", -1, true); add("getAndDecrement", "()I", -1, false);
    add("addAndGet", "(I)I", 0, true); add("getAndAdd", "(I)I", 0, false);

    // Whether a class of the app has an annotation is read from its file; what stands in one isn't yet.
    const std::string c = "java/lang/Class";
    for (const char* cls : {"java/lang/Class", "java/lang/reflect/Method", "java/lang/reflect/Field", "java/lang/reflect/Constructor"}) {
        j.method(cls, "getAnnotation", "(Ljava/lang/Class;)Ljava/lang/annotation/Annotation;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(cls, "isAnnotationPresent", "(Ljava/lang/Class;)Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        for (const char* m : {"getAnnotations", "getDeclaredAnnotations"})
            j.method(cls, m, "()[Ljava/lang/annotation/Annotation;", [](Jni& j, Ctx&, jobject, const auto&) {
                const jobject arr = j.newArray('L', 0);
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(arr)) o->cls = "[Ljava/lang/annotation/Annotation;";
                return JValue(arr);
            });
    }
    j.method(c, "isAnnotationPresent", "(Ljava/lang/Class;)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        std::string cls, with;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) cls = o->cls;
            if (JObject* o = j.get(jobject(a[0]))) with = o->cls;
        }
        return JValue(!cls.empty() && !with.empty() && Dex::classAnnotatedFromJni(x.proc, cls, with));
    });
    j.method(c, "desiredAssertionStatus", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(c, "asSubclass", "(Ljava/lang/Class;)Ljava/lang/Class;", [](Jni&, Ctx&, jobject self, const auto&) { return JValue(self); });
    j.method("java/lang/Object", "finalize", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/Throwable", "setStackTrace", "([Ljava/lang/StackTraceElement;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
}

} // namespace

// The rules of Unicode's language data, for whole numbers.
Plural pluralOf(std::string_view locale, int32_t n) {
    const std::string_view lang = locale.substr(0, locale.find_first_of("_-"));
    const auto is = [&](std::initializer_list<std::string_view> those) { return std::find(those.begin(), those.end(), lang) != those.end(); };
    const int ten = std::abs(n % 10), hundred = std::abs(n % 100);
    const bool teen = hundred >= 11 && hundred <= 19;
    if (is({"ja", "ko", "zh", "vi", "th", "id", "in", "ms", "tr", "hu", "fa", "az"})) return Plural::Other;
    if (is({"fr", "ff", "kab", "hi", "am", "ak", "bh", "fil", "tl", "guw", "ln", "mg", "nso", "ti", "wa"})) return n == 0 || n == 1 ? Plural::One : Plural::Other;
    if (is({"ru", "uk", "be", "sr", "hr", "bs", "sh"})) return ten == 1 && hundred != 11 ? Plural::One : ten >= 2 && ten <= 4 && !teen ? Plural::Few : Plural::Many;
    if (lang == "pl") return n == 1 ? Plural::One : ten >= 2 && ten <= 4 && !teen ? Plural::Few : Plural::Many;
    if (is({"cs", "sk"})) return n == 1 ? Plural::One : n >= 2 && n <= 4 ? Plural::Few : Plural::Other;
    if (lang == "ar") return n == 0 ? Plural::Zero : n == 1 ? Plural::One : n == 2 ? Plural::Two : hundred >= 3 && hundred <= 10 ? Plural::Few : hundred >= 11 ? Plural::Many : Plural::Other;
    if (lang == "sl") return hundred == 1 ? Plural::One : hundred == 2 ? Plural::Two : hundred == 3 || hundred == 4 ? Plural::Few : Plural::Other;
    if (lang == "lt") return teen ? Plural::Other : ten == 1 ? Plural::One : ten >= 2 ? Plural::Few : Plural::Other;
    if (lang == "lv") return n == 0 ? Plural::Zero : ten == 1 && hundred != 11 ? Plural::One : Plural::Other;
    if (is({"ro", "mo"})) return n == 1 ? Plural::One : n == 0 || (hundred >= 1 && hundred <= 19) ? Plural::Few : Plural::Other;
    if (lang == "mk") return ten == 1 && hundred != 11 ? Plural::One : Plural::Other;
    return n == 1 ? Plural::One : Plural::Other;
}

// libcore.icu.NativePluralRules: what it holds on to is the language's name in a list.
static void registerPlurals(Jni& j) {
    static std::mutex mu;
    static std::vector<std::string> names;
    const char* cls = "libcore/icu/NativePluralRules";
    j.method(cls, "forLocaleImpl", "(Ljava/lang/String;)I", [](Jni& j, Ctx&, jobject, const auto& a) {
        const std::string name = str(j, a[0]);
        std::lock_guard lock(mu);
        auto at = std::find(names.begin(), names.end(), name);
        if (at == names.end()) at = names.insert(at, name);
        return JValue(uint32_t(at - names.begin()) + 1);
    });
    j.method(cls, "quantityForIntImpl", "(II)I", [](Jni&, Ctx&, jobject, const auto& a) {
        std::lock_guard lock(mu);
        return JValue(uint32_t(pluralOf(names.at(uint32_t(a[0]) - 1), int32_t(a[1]))));
    });
    j.method(cls, "finalizeImpl", "(I)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
}

void registerJavaExtrasMore(Jni& j) {
    registerPlurals(j);
    registerBundle(j);
    registerPlaces(j);
    registerDates(j);
    registerTimeZones(j);
    registerBigNumbers(j);
    registerEngineFiles(j.proc, j);
    registerSmall(j);
}

} // namespace Hydrogen::Runtime::Android
