// HydrogenVM — what a game puts in Android's status bar: NotificationManager, Notification and its Builder, PendingIntent.
// A game runs by itself, so its notices go to the file that Android's home screen reads (ProcessConfig::androidNotices, in
// the format of tools/android_system/phone/.../Notices.java). Without one they are in the log, and nowhere else.
#include "runtime/Process.hpp"
#include "runtime/GuestClock.hpp"
#include "runtime/android/JavaExtras.hpp"
#include "runtime/android/Jni.hpp"
#include "runtime/android/dex/Heap.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>

namespace Hydrogen::Runtime::Android {
namespace fs = std::filesystem;
namespace {

constexpr const char *kNotice = "android/app/Notification", *kBuilder = "android/app/Notification$Builder", *kManager = "android/app/NotificationManager";

uint64_t field(Jni& j, jobject h, const std::string& name) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    JObject* o = j.get(h);
    if (!o) return 0;
    const auto it = o->fields.find(name);
    return it == o->fields.end() ? 0 : it->second;
}
void setField(Jni& j, jobject h, const std::string& name, uint64_t v, bool object = false) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (object) if (JObject* value = j.get(jobject(v))) value->permanent = true;
    if (JObject* o = j.get(h)) o->fields[name] = v;
}
// A CharSequence as the player reads it.
uint64_t text(Jni& j, Ctx& x, JValue v) {
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        const JObject* o = j.get(jobject(v));
        if (!o || o->cls == "java/lang/String") return o ? v : 0;
    }
    return j.invoke(x, j.methodId("java/lang/Object", "toString", "()Ljava/lang/String;", false), jobject(v), {});
}

// android.net.Uri.encode, which Notices.java takes back.
std::string written(Jni& j, uint64_t text) {
    if (!text) return "-";
    std::string out = "=";
    for (const char c : j.string(jobject(text))) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u) || std::strchr("_-!.~'()*", c)) out += c;
        else { char hex[4]; std::snprintf(hex, sizeof hex, "%%%02X", u); out += hex; }
    }
    return out;
}

std::string package(Process& p) {
    const auto* info = p.infoPlist();
    return info ? info->getString("CFBundleIdentifier", "app") : "app";
}

// The file with one line for each notice, without this game's that `gone` names, and with `line` at the end.
void change(Process& p, const std::function<bool(std::string_view)>& gone, const std::string& line) {
    const std::string& path = p.config().androidNotices;
    if (path.empty()) return;
    static std::mutex one;
    std::lock_guard lock(one);
    std::string all;
    {
        std::ifstream in(path, std::ios::binary);
        for (std::string had; std::getline(in, had);) if (!had.starts_with(package(p) + "\t") || !gone(std::string_view(had).substr(package(p).size() + 1))) all += had + "\n";
    }
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    {
        std::ofstream out(path + ".new", std::ios::binary | std::ios::trunc);
        out << all << line;
        if (!out.flush()) { p.log(LogLevel::Error, "Android: the game's notification can't be kept: " + path); return; }
    }
    fs::rename(path + ".new", path, ec);
    if (ec) p.log(LogLevel::Error, "Android: the game's notification can't be kept: " + ec.message());
}
std::string key(const std::string& tag, int32_t id) { return tag + "\t" + std::to_string(id) + "\t"; }

void show(Jni& j, Ctx& x, uint64_t tag, int32_t id, jobject n) {
    if (!n) throw Dex::JavaException{u"Ljava/lang/NullPointerException;"};
    const auto at = [&](const char* name) { return field(j, n, name); };
    const auto number = [&](const char* name) { return std::to_string(int32_t(uint32_t(at(name)))); };
    const uint64_t ticker = text(j, x, at("tickerText")), title = at("hvm.title") ? at("hvm.title") : ticker;
    const std::string mine = key(written(j, tag), id);
    // No intent: a tap opens the game as its icon does.
    change(x.proc, [&](std::string_view had) { return had.starts_with(mine); },
           package(x.proc) + "\t" + mine + std::to_string(int64_t(at("when"))) + "\t" + number("icon") + "\t" + number("iconLevel") + "\t" + number("number") + "\t" + number("flags") + "\t" +
               written(j, ticker) + "\t" + written(j, title) + "\t" + written(j, at("hvm.text")) + "\t0\t0\t-\n");
    x.proc.log(LogLevel::Info, "Android: the game's notification: " + (title ? j.string(jobject(title)) : std::string("(no title)")) + (at("hvm.text") ? " / " + j.string(jobject(at("hvm.text"))) : ""));
}

uint64_t now() { return uint64_t(guestWallNowNs() / 1000000); }

} // namespace

void registerJavaNotices(Jni& j) {
    for (const char* cls : {kNotice, kBuilder, kManager, "android/app/PendingIntent"}) j.superclasses[cls] = "java/lang/Object";

    const auto intent = [](Jni& j, Ctx&, jobject, const auto& a) {
        const jobject made = j.newObject("android/app/PendingIntent");
        setField(j, made, "hvm.intent", a[2], true);
        return JValue(made);
    };
    for (const char* kind : {"getActivity", "getBroadcast", "getService"}) j.method("android/app/PendingIntent", kind, "(Landroid/content/Context;ILandroid/content/Intent;I)Landroid/app/PendingIntent;", intent);
    j.method("android/app/PendingIntent", "getActivity", "(Landroid/content/Context;ILandroid/content/Intent;ILandroid/os/Bundle;)Landroid/app/PendingIntent;", intent);

    j.method(kNotice, "<init>", "()V", [](Jni& j, Ctx&, jobject self, const auto&) { setField(j, self, "when", now()); return JValue(0); });
    j.method(kNotice, "<init>", "(ILjava/lang/CharSequence;J)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        setField(j, self, "icon", a[0]), setField(j, self, "tickerText", a[1], true), setField(j, self, "when", a[2]);
        return JValue(0);
    });
    j.method(kNotice, "setLatestEventInfo", "(Landroid/content/Context;Ljava/lang/CharSequence;Ljava/lang/CharSequence;Landroid/app/PendingIntent;)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        setField(j, self, "hvm.title", text(j, x, a[1]), true), setField(j, self, "hvm.text", text(j, x, a[2]), true), setField(j, self, "contentIntent", a[3], true);
        return JValue(0);
    });

    // The Builder's fields have the names that they get in the Notification.
    const std::string b = std::string(")L") + kBuilder + ";";
    j.method(kBuilder, "<init>", "(Landroid/content/Context;)V", [](Jni& j, Ctx&, jobject self, const auto&) { setField(j, self, "when", now()); return JValue(0); });
    for (const auto& [set, name] : {std::pair{"setContentTitle", "hvm.title"}, {"setContentText", "hvm.text"}, {"setTicker", "tickerText"}})
        j.method(kBuilder, set, "(Ljava/lang/CharSequence;" + b, [name = name](Jni& j, Ctx& x, jobject self, const auto& a) { setField(j, self, name, text(j, x, a[0]), true); return JValue(self); });
    for (const auto& [set, type, name] : {std::tuple{"setSmallIcon", "I", "icon"}, {"setNumber", "I", "number"}, {"setWhen", "J", "when"}, {"setDefaults", "I", "defaults"}, {"setPriority", "I", "priority"}})
        j.method(kBuilder, set, "(" + std::string(type) + b, [name = name](Jni& j, Ctx&, jobject self, const auto& a) { setField(j, self, name, a[0]); return JValue(self); });
    j.method(kBuilder, "setSmallIcon", "(II" + b, [](Jni& j, Ctx&, jobject self, const auto& a) { setField(j, self, "icon", a[0]), setField(j, self, "iconLevel", a[1]); return JValue(self); });
    for (const auto& [set, flag] : {std::pair{"setOngoing", 2u}, {"setOnlyAlertOnce", 8u}, {"setAutoCancel", 16u}})
        j.method(kBuilder, set, "(Z" + b, [flag = flag](Jni& j, Ctx&, jobject self, const auto& a) { const auto had = field(j, self, "flags"); setField(j, self, "flags", a[0] ? had | flag : had & ~uint64_t(flag)); return JValue(self); });
    for (const auto& [set, type, name] : {std::tuple{"setContentIntent", "Landroid/app/PendingIntent;", "contentIntent"}, {"setDeleteIntent", "Landroid/app/PendingIntent;", "deleteIntent"},
                                          {"setLargeIcon", "Landroid/graphics/Bitmap;", "largeIcon"}, {"setSound", "Landroid/net/Uri;", "sound"}, {"setVibrate", "[J", "vibrate"}})
        j.method(kBuilder, set, "(" + std::string(type) + b, [name = name](Jni& j, Ctx&, jobject self, const auto& a) { setField(j, self, name, a[0], true); return JValue(self); });
    for (const char* build : {"build", "getNotification"}) j.method(kBuilder, build, "()Landroid/app/Notification;", [](Jni& j, Ctx&, jobject self, const auto&) {
        const jobject made = j.newObject(kNotice);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        const auto fields = j.get(self)->fields;
        if (JObject* o = j.get(made)) o->fields = fields;
        return JValue(made);
    });

    j.method(kManager, "notify", "(ILandroid/app/Notification;)V", [](Jni& j, Ctx& x, jobject, const auto& a) { show(j, x, 0, int32_t(a[0]), jobject(a[1])); return JValue(0); });
    j.method(kManager, "notify", "(Ljava/lang/String;ILandroid/app/Notification;)V", [](Jni& j, Ctx& x, jobject, const auto& a) { show(j, x, a[0], int32_t(a[1]), jobject(a[2])); return JValue(0); });
    const auto cancel = [](Jni& j, Ctx& x, uint64_t tag, int32_t id) {
        const std::string mine = key(written(j, tag), id);
        change(x.proc, [&](std::string_view had) { return had.starts_with(mine); }, "");
        return JValue(0);
    };
    j.method(kManager, "cancel", "(I)V", [cancel](Jni& j, Ctx& x, jobject, const auto& a) { return cancel(j, x, 0, int32_t(a[0])); });
    j.method(kManager, "cancel", "(Ljava/lang/String;I)V", [cancel](Jni& j, Ctx& x, jobject, const auto& a) { return cancel(j, x, a[0], int32_t(a[1])); });
    j.method(kManager, "cancelAll", "()V", [](Jni&, Ctx& x, jobject, const auto&) { change(x.proc, [](std::string_view) { return true; }, ""); return JValue(0); });
}

} // namespace Hydrogen::Runtime::Android
