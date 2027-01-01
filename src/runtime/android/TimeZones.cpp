// The time zones behind java.util.TimeZone (boot/java/libcore/util/ZoneInfoDB.java): those of the device that the emulator
// runs on, out of its own zone files.
#include "runtime/Session.hpp"
#include "runtime/android/JavaExtras.hpp"
#include "runtime/android/Jni.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace Hydrogen::Runtime::Android {
namespace {

const char* const kFolders[] = {"/usr/share/zoneinfo", "/var/db/timezone/zoneinfo"};

// An id as the zone files have it: never a way out of their folder.
bool plainId(const std::string& id) {
    if (id.empty() || id.size() > 64 || id.front() == '/' || id.back() == '/' || id.find("..") != std::string::npos || id.find("//") != std::string::npos) return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isalnum(c) || c == '/' || c == '_' || c == '-' || c == '+'; });
}

int64_t dayNumber(int64_t y, int m, int d) {   // days since 1970
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

// "CET-1CEST,M3.5.0,M10.5.0/3": how a zone goes on after the last change in its file.
struct Rule {
    struct Turn { char kind = 'M'; int month = 0, week = 0, day = 0; int64_t second = 7200; };
    int32_t standard = 0, summer = 0;
    bool turns = false;
    Turn toSummer, toStandard;

    static std::optional<Rule> parse(const std::string& text) {
        Rule rule;
        size_t at = 0;
        const auto name = [&] {
            const size_t from = at;
            if (at < text.size() && text[at] == '<') {
                at = text.find('>', at);
                if (at == std::string::npos) return false;
                ++at;
            } else {
                while (at < text.size() && std::isalpha(static_cast<unsigned char>(text[at]))) ++at;
            }
            return at > from;
        };
        const auto number = [&](int& out) {
            const size_t from = at;
            out = 0;
            while (at < text.size() && at - from < 4 && std::isdigit(static_cast<unsigned char>(text[at]))) out = out * 10 + (text[at++] - '0');
            return at > from;
        };
        const auto clock = [&](int64_t& out) {   // [+-]h[:mm[:ss]]
            int64_t sign = 1;
            if (at < text.size() && (text[at] == '-' || text[at] == '+')) sign = text[at++] == '-' ? -1 : 1;
            int part = 0;
            if (!number(part)) return false;
            out = part * 3600LL;
            for (const int unit : {60, 1}) {
                if (at >= text.size() || text[at] != ':') break;
                ++at;
                if (!number(part)) return false;
                out += int64_t(part) * unit;
            }
            out *= sign;
            return true;
        };
        const auto turn = [&](Turn& out) {
            if (at >= text.size() || text[at++] != ',' || at >= text.size()) return false;
            if (text[at] == 'M') {
                ++at;
                if (!number(out.month) || at >= text.size() || text[at++] != '.' || !number(out.week) || at >= text.size() || text[at++] != '.' || !number(out.day)) return false;
                if (out.month < 1 || out.month > 12 || out.week < 1 || out.week > 5 || out.day > 6) return false;
            } else {
                out.kind = text[at] == 'J' ? 'J' : '0';
                if (text[at] == 'J') ++at;
                if (!number(out.day)) return false;
            }
            if (at < text.size() && text[at] == '/') { ++at; return clock(out.second); }
            return true;
        };
        int64_t west = 0;
        if (!name() || !clock(west)) return std::nullopt;
        rule.standard = int32_t(-west);
        if (at == text.size()) return rule;
        if (!name()) return std::nullopt;
        west -= 3600;
        if (at < text.size() && text[at] != ',' && !clock(west)) return std::nullopt;
        rule.summer = int32_t(-west);
        rule.turns = true;
        if (!turn(rule.toSummer) || !turn(rule.toStandard) || at != text.size()) return std::nullopt;
        return rule;
    }

    static int64_t when(const Turn& t, int year, int32_t before) {
        int64_t day = 0;
        if (t.kind == 'M') {
            const int64_t first = dayNumber(year, t.month, 1), next = t.month == 12 ? dayNumber(year + 1, 1, 1) : dayNumber(year, t.month + 1, 1);
            const int weekday = int(((first + 4) % 7 + 7) % 7);
            day = first + (t.day - weekday + 7) % 7 + (t.week - 1) * 7;
            if (day >= next) day -= 7;
        } else {
            day = dayNumber(year, 1, 1) + t.day;
            if (t.kind == 'J') {   // counts from 1, and never the 29th of February
                const bool leap = dayNumber(year + 1, 1, 1) - dayNumber(year, 1, 1) == 366;
                if (!leap || t.day < 60) --day;
            }
        }
        return day * 86400 + t.second - before;
    }
};

struct Zone {
    std::vector<std::pair<int32_t, int32_t>> changes, types;   // when, type; offset, 1 in summer
};

std::optional<Zone> readZone(const std::string& id) {
    if (!plainId(id)) return std::nullopt;
    std::string file;
    for (const char* folder : kFolders) {
        const auto path = std::filesystem::path(folder) / id;
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error)) continue;
        std::ifstream in(path, std::ios::binary);
        file.assign(std::istreambuf_iterator<char>(in), {});
        break;
    }
    const auto be = [&](size_t at, int size) {
        int64_t v = at < file.size() && (uint8_t(file[at]) & 0x80) ? -1 : 0;
        for (int i = 0; i < size; ++i) v = int64_t(uint64_t(v) << 8 | uint8_t(file[at + size_t(i)]));
        return v;
    };
    struct Block { size_t times, body, end; int64_t changes, types; };
    const auto block = [&](size_t at, int wide) -> std::optional<Block> {
        if (file.size() < at + 44 || file.compare(at, 4, "TZif") != 0) return std::nullopt;
        std::array<int64_t, 6> n{};   // UTC marks, standard marks, leap seconds, changes, types, letters
        for (size_t i = 0; i < 6; ++i) if ((n[i] = be(at + 20 + i * 4, 4)) < 0 || n[i] > 100'000) return std::nullopt;
        const size_t times = at + 44, body = times + size_t(n[3]) * size_t(wide);
        const size_t end = body + size_t(n[3] + n[4] * 6 + n[5] + n[2] * (wide + 4) + n[1] + n[0]);
        if (end > file.size() || n[4] < 1 || n[4] > 255) return std::nullopt;
        return Block{times, body, end, n[3], n[4]};
    };
    auto b = block(0, 4);
    if (!b) return std::nullopt;
    int wide = 4;
    if (file[4] >= '2') {   // the same again with room for every year, and the rule after it
        b = block(b->end, 8);
        if (!b) return std::nullopt;
        wide = 8;
    }
    Zone zone;
    for (int64_t i = 0; i < b->types; ++i) {
        const size_t at = b->body + size_t(b->changes + i * 6);
        zone.types.emplace_back(int32_t(be(at, 4)), file[at + 4] ? 1 : 0);
    }
    int32_t before = 0;
    bool early = false;
    for (int64_t i = 0; i < b->changes; ++i) {
        const int64_t when = be(b->times + size_t(i * wide), wide);
        const int32_t type = uint8_t(file[b->body + size_t(i)]);
        if (type >= b->types) return std::nullopt;
        if (when < INT32_MIN) { before = type; early = true; continue; }
        if (when > INT32_MAX) break;
        zone.changes.emplace_back(int32_t(when), type);
    }
    if (early) zone.changes.insert(zone.changes.begin(), {INT32_MIN, before});
    if (wide == 8 && file.size() > b->end + 2 && file[b->end] == '\n') {
        const auto rule = Rule::parse(file.substr(b->end + 1, file.find('\n', b->end + 1) - b->end - 1));
        if (rule && rule->turns) {
            const auto type = [&](int32_t offset, int32_t summer) {
                const std::pair<int32_t, int32_t> wanted{offset, summer};
                const auto it = std::find(zone.types.begin(), zone.types.end(), wanted);
                if (it != zone.types.end()) return int32_t(it - zone.types.begin());
                zone.types.push_back(wanted);
                return int32_t(zone.types.size() - 1);
            };
            const int32_t summer = type(rule->summer, 1), standard = type(rule->standard, 0);
            const int64_t last = zone.changes.empty() ? INT32_MIN : zone.changes.back().first;
            std::vector<std::pair<int32_t, int32_t>> more;
            for (int year = 1970; year < 2038; ++year)
                for (const auto& [when, to] : {std::pair{Rule::when(rule->toSummer, year, rule->standard), summer}, std::pair{Rule::when(rule->toStandard, year, rule->summer), standard}})
                    if (when > last && when <= INT32_MAX) more.emplace_back(int32_t(when), to);
            std::sort(more.begin(), more.end());
            zone.changes.insert(zone.changes.end(), more.begin(), more.end());
        }
    }
    if (zone.types.size() > 255) return std::nullopt;
    return zone;
}

std::string systemZone() {
    if (const char* set = std::getenv("TZ"); set && *set) {
        const std::string id = *set == ':' ? set + 1 : set;
        if (plainId(id)) return id;
    }
#ifdef __APPLE__
    if (const CFTimeZoneRef zone = CFTimeZoneCopySystem()) {
        char id[128] = "";
        const bool ok = CFStringGetCString(CFTimeZoneGetName(zone), id, sizeof id, kCFStringEncodingUTF8);
        CFRelease(zone);
        if (ok && plainId(id)) return id;
    }
#endif
    std::error_code error;
    const std::string path = std::filesystem::canonical("/etc/localtime", error).string();
    const size_t at = path.rfind("zoneinfo/");
    return !error && at != std::string::npos && plainId(path.substr(at + 9)) ? path.substr(at + 9) : std::string();
}

std::vector<std::string> allZones() {
    std::vector<std::string> out;
    for (const char* folder : kFolders) {
        std::error_code error;
        for (std::filesystem::recursive_directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
            const std::string id = it->path().lexically_relative(folder).generic_string();
            // right/ and posix/ hold the same zones again; the rest of the files has small letters or a point in its name.
            if (id.starts_with("right") || id.starts_with("posix") || id.starts_with("localtime") || !std::isupper(static_cast<unsigned char>(id[0])) || !plainId(id) || id == "Factory") continue;
            std::error_code ignored;
            if (it->is_regular_file(ignored)) out.push_back(id);
        }
        if (!out.empty()) break;
    }
    if (out.empty()) out = {"GMT", "UTC"};
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

void registerTimeZones(Jni& j) {
    const std::string db = "libcore/util/ZoneInfoDB";
    j.method(db, "names", "()[Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto&) {
        const auto ids = allZones();
        const jobject array = j.newArray('L', uint32_t(ids.size()));
        std::lock_guard<std::recursive_mutex> lock(j.mu);
        j.get(array)->cls = "[Ljava/lang/String;";
        for (size_t i = 0; i < ids.size(); ++i) {
            const jobject id = j.newString(ids[i]);
            j.get(array)->refs[i] = id;
        }
        return JValue(array);
    });
    j.method(db, "system", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newString(systemZone())); });
    j.method(db, "systemOffset", "()I", [](Jni&, Ctx&, jobject, const auto&) {
        const std::time_t now = std::time_t(guestWallNowNs() / 1'000'000'000);
        std::tm t{};
        localtime_r(&now, &t);
        return JValue(uint32_t(int32_t(t.tm_gmtoff)));
    });
    j.method(db, "rules", "(Ljava/lang/String;)[I", [](Jni& j, Ctx&, jobject, const auto& a) {
        const auto zone = readZone(j.string(jobject(a[0])));
        if (!zone) return JValue(0);
        std::vector<int32_t> out{int32_t(zone->changes.size()), int32_t(zone->types.size())};
        for (const auto* list : {&zone->changes, &zone->types}) for (const auto& [x, y] : *list) { out.push_back(x); out.push_back(y); }
        const jobject array = j.newArray('I', uint32_t(out.size()));
        std::lock_guard<std::recursive_mutex> lock(j.mu);
        std::memcpy(j.get(array)->data.data(), out.data(), out.size() * 4);
        return JValue(array);
    });
}

} // namespace Hydrogen::Runtime::Android
