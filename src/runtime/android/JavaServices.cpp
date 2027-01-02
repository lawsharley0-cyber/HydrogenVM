// HydrogenVM — Android framework services a game's native code asks for through JNI: the
// device description (android.os.Build), system services (window and display metrics,
// telephony, connectivity, vibrator), SharedPreferences kept in a file per name, the launch
// Intent, the package manager's own-package queries, the locale, and interface proxies
// (bitter.jnibridge.JNIBridge, which Unity uses for Runnable and listener callbacks).
//
// The answers describe an offline phone: no network, no SIM, one display the size of the
// game's surface.
#include "runtime/android/Jni.hpp"
#include "runtime/NumberFinder.hpp"
#include "runtime/android/BionicInternal.hpp"
#include "runtime/android/Surface.hpp"
#include "runtime/audio/Audio.hpp"
#include "loader/Apk.hpp"
#include "runtime/Rest.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>
#include <thread>
#include <tuple>
#include <unistd.h>
#include <unordered_map>
#include <utility>

namespace fs = std::filesystem;

namespace Hydrogen::Runtime::Android {
namespace {

std::vector<uint8_t> readHostBytes(const std::string& path) {
    std::error_code error;
    if (!fs::is_regular_file(path, error)) return {};   // a stream opens a folder, and fails as it reads
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), {});
}

std::vector<uint8_t> readFdBytes(int fd, int64_t offset, int64_t length) {
    if (fd < 0) return {};
    const off_t saved = ::lseek(fd, 0, SEEK_CUR);
    const off_t total = ::lseek(fd, 0, SEEK_END);
    if (total < 0) {
        if (saved >= 0) ::lseek(fd, saved, SEEK_SET);
        return {};
    }
    const int64_t start = std::max<int64_t>(0, offset);
    int64_t count = length >= 0 ? length : (int64_t(total) - start);
    if (start + count > int64_t(total)) count = std::max<int64_t>(0, int64_t(total) - start);
    std::vector<uint8_t> out(size_t(count), 0);
    if (count > 0) {
        ::lseek(fd, off_t(start), SEEK_SET);
        size_t got = 0;
        while (got < size_t(count)) {
            const ssize_t n = ::read(fd, out.data() + got, size_t(count) - got);
            if (n <= 0) break;
            got += size_t(n);
        }
        out.resize(got);
    }
    if (saved >= 0) ::lseek(fd, saved, SEEK_SET);
    return out;
}

std::string packageName(Process& p) {
    const auto* info = p.infoPlist();
    return info ? info->getString("CFBundleIdentifier", "app") : std::string("app");
}
std::string str(Jni& j, JValue v) { return j.string(jobject(v)); }
uint64_t& field(Jni& j, jobject h, const std::string& f) {
    static uint64_t none;
    JObject* o = j.get(h);
    if (!o) { none = 0; return none; }
    return o->fields[f];
}
jobject permanentString(Jni& j, const std::string& s) {
    const jobject h = j.newString(s);
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (JObject* o = j.get(h)) o->permanent = true;
    return h;
}
// ------------------------------------------------------- SharedPreferences ---
// One file per preferences name: "type<TAB>key<TAB>value" lines, with \\, \t and \n escaped.
struct Prefs {
    std::string file;
    std::map<std::string, std::pair<char, std::string>> values;   // key -> (type Z I J F S T, text); T: a set of strings, each escaped and with a tab after it
};
std::string escape(const std::string& s) {
    std::string r;
    for (char c : s) {
        if (c == '\\') r += "\\\\"; else if (c == '\t') r += "\\t"; else if (c == '\n') r += "\\n"; else r += c;
    }
    return r;
}
std::string unescape(const std::string& s) {
    std::string r;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) { const char n = s[++i]; r += n == 't' ? '\t' : n == 'n' ? '\n' : n; }
        else r += s[i];
    }
    return r;
}
void loadPrefs(const Process& p, Prefs& pr) {
    std::ifstream in(p.fenced(pr.file));
    std::string line;
    while (std::getline(in, line)) {
        const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1);
        if (a != 1 || b == std::string::npos) continue;
        pr.values[unescape(line.substr(2, b - 2))] = {line[0], unescape(line.substr(b + 1))};
    }
}
bool savePrefs(const Process& p, const Prefs& pr) {
    std::string out;
    for (const auto& [k, v] : pr.values) out += v.first + ("\t" + escape(k)) + "\t" + escape(v.second) + "\n";
    p.makeFolder(fs::path(pr.file).parent_path().string());
    if (p.writeFile(pr.file, out)) return true;
    p.logf(LogLevel::Warning, "SharedPreferences: can't write %s", pr.file.c_str());
    return false;
}
std::string floatText(float v) {
    std::ostringstream os;
    os.precision(9);
    os << v;
    return os.str();
}
std::shared_ptr<Prefs> prefsOf(Jni& j, jobject h) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    JObject* o = j.get(h);
    if (!o) return nullptr;
    if (auto* sp = std::any_cast<std::shared_ptr<Prefs>>(&o->host)) return *sp;
    return nullptr;
}

// --------------------------------------------------------------- proxies ---
// A JNIBridge proxy: an object of the interface's class whose methods go to the library's
// native JNIBridge.invoke(long ptr, Method, Object[]).
jobject boxed(Jni& j, char t, JValue v) {
    const char* cls = nullptr;
    switch (t) {
        case 'Z': cls = "java/lang/Boolean"; break;
        case 'B': cls = "java/lang/Byte"; break;
        case 'C': cls = "java/lang/Character"; break;
        case 'S': cls = "java/lang/Short"; break;
        case 'I': cls = "java/lang/Integer"; break;
        case 'J': cls = "java/lang/Long"; break;
        case 'F': cls = "java/lang/Float"; break;
        case 'D': cls = "java/lang/Double"; break;
        default: return jobject(v);
    }
    const jobject b = j.newObject(cls);
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    field(j, b, "value") = v;
    return b;
}
// A value of the preferences as the object that getAll() has for it.
jobject prefsObject(Jni& j, Ctx& x, const std::pair<char, std::string>& value) {
    const auto& [type, text] = value;
    const auto boxed = [&](const char* name, const char* of, JValue v) {
        const std::string cls = std::string("java/lang/") + name;
        return jobject(j.invoke(x, j.methodId(cls, "valueOf", std::string("(") + of + ")L" + cls + ";", true), 0, {v}));
    };
    switch (type) {
        case 'Z': return boxed("Boolean", "Z", JValue(text == "true"));
        case 'I': return boxed("Integer", "I", JValue(uint32_t(std::stol(text))));
        case 'J': return boxed("Long", "J", JValue(uint64_t(std::stoll(text))));
        case 'F': return boxed("Float", "F", jfloat(std::strtof(text.c_str(), nullptr)));
        case 'T': break;
        default: return j.newString(text);
    }
    const jobject set = j.newObject("java/util/HashSet");
    const uint32_t add = j.methodId("java/util/Set", "add", "(Ljava/lang/Object;)Z", false);
    for (size_t at = 0, end; (end = text.find('\t', at)) != std::string::npos; at = end + 1)
        j.invoke(x, add, set, {JValue(j.newString(unescape(text.substr(at, end - at))))});
    return set;
}

// FMOD's Java output (org.fmod.FMODAudioDevice): a thread that asks the library for mixed
// PCM (fmodProcess into a direct buffer) and writes it to an AudioTrack, which paces it.
// fmodGetInfo: 0 sample rate, 1 DSP buffer length (frames), 2 number of DSP buffers.
void fmodThread(Ctx& x, uint32_t self) {
    if (GuestThread* t = x.proc.currentThreadIfGuest()) t->role.store("FMOD audio thread: mixes the game's sound into an AudioTrack");
    Jni& j = jni(x.proc);
    const std::string kF = "org/fmod/FMODAudioDevice";
    const std::string runKey = "hvm.fmod.running." + std::to_string(self);
    // The value is the start() this thread belongs to: a stop() then start() (Unity's
    // restartFMODAudioDevice) ends this thread instead of leaving two of them mixing.
    uint64_t generation;
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        generation = j.staticFields[runKey];
    }
    auto running = [&] {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        return generation != 0 && j.staticFields[runKey] == generation && !x.proc.stopping();
    };
    auto info = [&](uint32_t what) {
        JValue r = 0;
        j.callNative(x, kF, "fmodGetInfo", self, {what}, &r);
        return int32_t(r);
    };
    int32_t rate = 0;
    while (running() && (rate = info(0)) <= 0) restFor(std::chrono::milliseconds(10));
    if (!running()) return;
    int32_t len = info(1), num = info(2);
    x.proc.logf(LogLevel::Info, "FMOD: Java audio output, %d Hz, %d-frame buffers x %d", rate, len, num);
    if (len <= 0 || len > 16384) len = 1024;
    const uint32_t bytes = uint32_t(len) * 4;   // 16-bit stereo
    const uint32_t buf = x.proc.heap().allocZeroed(bytes);
    const jobject dbb = j.newObject("java/nio/DirectByteBuffer");
    const jobject arr = j.newArray('S', uint32_t(len) * 2);
    const jobject track = j.newObject("android/media/AudioTrack");
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(dbb)) { o->fields["hvm.address"] = buf; o->fields["hvm.capacity"] = bytes; o->permanent = true; }
        if (JObject* o = j.get(arr)) o->permanent = true;
    }
    const uint32_t trackBytes = std::max<uint32_t>(8192, uint32_t(len) * uint32_t(std::max(num, 2)) * 4);
    j.invoke(x, j.methodId("android/media/AudioTrack", "<init>", "(IIIIII)V", false), track, {3, uint32_t(rate), 12, 2, trackBytes, 1});
    j.invoke(x, j.methodId("android/media/AudioTrack", "play", "()V", false), track, {});
    const uint32_t write = j.methodId("android/media/AudioTrack", "write", "([SII)I", false);
    while (running()) {
        j.callNative(x, kF, "fmodProcess", self, {dbb});
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* a = j.get(arr)) std::memcpy(a->data.data(), x.mem.host(buf), bytes);
        }
        j.invoke(x, write, track, {arr, 0, uint32_t(len) * 2});
    }
    j.invoke(x, j.methodId("android/media/AudioTrack", "stop", "()V", false), track, {});
    j.invoke(x, j.methodId("android/media/AudioTrack", "release", "()V", false), track, {});
}

} // namespace

void registerFmodBridge(Process& p) { p.def<&fmodThread>("__hvm_fmod_audio"); }

JValue invokeProxy(Jni& j, Ctx& x, jobject self, const std::string& declaring, const std::string& name, const std::string& sig,
                   const std::vector<JValue>& args) {
    uint64_t ptr = 0;
    std::string iface;
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        if (!o) return 0;
        ptr = o->fields["hvm.proxy"];
        iface = o->fields.count("hvm.interface." + declaring) ? declaring : o->cls;
    }
    if (name == "hashCode") return JValue(self);
    if (name == "equals") return JValue(args.empty() ? 0 : (jobject(args[0]) == self ? 1 : 0));
    if (name == "toString") return JValue(j.newString(iface + "$Proxy"));
    const jobject method = j.newObject("java/lang/reflect/Method");
    const std::string types = argTypes(sig);
    jobject array = 0;
    if (!types.empty()) {
        array = j.newArray('L', uint32_t(types.size()));
        for (size_t i = 0; i < types.size() && i < args.size(); ++i) {
            const jobject b = boxed(j, types[i], args[i]);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* a = j.get(array)) a->refs[i] = b;
        }
    }
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* m = j.get(method)) {
            m->str = name;
            m->fields["hvm.declaring"] = j.classFor(iface);
            m->host = sig;
        }
    }
    JValue r = 0;
    j.callNative(x, "bitter/jnibridge/JNIBridge", "invoke", j.classFor("bitter/jnibridge/JNIBridge"),
                 {uint32_t(ptr), uint32_t(ptr >> 32), method, array}, &r);
    // A primitive result comes back boxed.
    const char rt = returnType(sig);
    if (rt != 'L' && rt != '[' && rt != 'V' && r) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* b = j.get(jobject(r))) return b->fields["value"];
        return 0;
    }
    return rt == 'V' ? 0 : r;
}

// "Change a number": what the game keeps in its preferences. A place is named like "Library/shared_prefs/game.prefs/coins".
void offerNumbers(Jni& j) {
    const auto number = [](const std::pair<char, std::string>& v, bool& whole) -> std::optional<double> {
        const std::string& s = v.second;
        whole = s.find_first_not_of("-0123456789") == std::string::npos;
        if (v.first == 'Z' || s.empty() || s.size() > 24 || std::isspace(uint8_t(s[0]))) return std::nullopt;
        char* end = nullptr;
        const double n = std::strtod(s.c_str(), &end);
        if (*end) return std::nullopt;
        if (v.first == 'F') whole = false;
        return n;
    };
    const auto files = [&j] {
        std::vector<std::shared_ptr<Prefs>> all;
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        for (const auto& [name, handle] : j.staticFields)
            if (name.starts_with("hvm.prefs.")) if (auto pr = prefsOf(j, jobject(handle))) all.push_back(pr);
        return all;
    };
    j.proc.numbers().add({"preferences", false,
        [=](Ctx&, const NumberStore::Wanted& wanted, std::vector<NumberStore::Spot>& out) {
            for (const auto& pr : files()) for (const auto& [key, value] : pr->values) {
                bool whole = false;
                const auto v = number(value, whole);
                if (v && wanted(*v, whole)) out.push_back({0, pr->file + "/" + key, *v, whole, 0, 0, {}});
            }
        },
        [=](Ctx& x, const NumberStore::Spot& spot, NumberStore::Do what, double to) -> std::optional<double> {
            for (const auto& pr : files()) for (auto& [key, value] : pr->values) {
                if (pr->file + "/" + key != spot.key) continue;
                bool whole = false;
                const auto v = number(value, whole);
                if (!v || what == NumberStore::Do::Read) return v;
                // Just as it was, unless the game keeps it in another way by now: 1e12 in words is no good as a long.
                const auto* first = static_cast<const std::pair<char, std::string>*>(spot.first.get());
                const bool isBack = what == NumberStore::Do::PutBack, isSame = isBack && first && first->first == value.first;
                const bool isInt = value.first == 'I', fits = isInt || value.first == 'J' ? to == std::trunc(to) && (!isInt || (to >= INT32_MIN && to <= INT32_MAX)) : true;
                if (isBack && !isSame && !fits) return std::nullopt;   // it can't be what it was
                const std::string text = isSame ? first->second : value.first == 'F' ? floatText(float(to)) : NumberStore::text(to, whole);
                if (!first) spot.first = std::make_shared<std::pair<char, std::string>>(value);
                const std::string players = std::exchange(value.second, text);
                if (savePrefs(x.proc, *pr) || !isBack) return to;
                value.second = players;   // it's still in the file, too: once more, please
                return std::nullopt;
            }
            return std::nullopt;
        }});
}

void registerJavaServices(Jni& j) {
    Process& p = j.proc;

    j.method("com/helper/NDKHelper", "getApplicationName", "()Ljava/lang/String;", [](Jni& j, Ctx& x, jobject, const auto&) {
        const auto* info = x.proc.infoPlist();
        return JValue(j.newString(info ? info->getString("CFBundleDisplayName", packageName(x.proc)) : packageName(x.proc)));
    });
    j.method("java/lang/String", "equals", "(Ljava/lang/Object;)Z", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lock(j.mu);
        auto* other = j.get(jobject(a[0]));
        return JValue(other && other->cls == "java/lang/String" && other->str == j.string(self));
    });

    // android.os.Build: a generic ARM phone on Android 4.4.
    const std::map<std::string, std::string> build = {
        {"MODEL", "HydrogenVM"}, {"MANUFACTURER", "HydrogenVM"}, {"BRAND", "hydrogen"}, {"DEVICE", "hvm"},
        {"PRODUCT", "hvm"}, {"BOARD", "hvm"}, {"HARDWARE", "hvm"}, {"ID", "KTU84P"}, {"DISPLAY", "KTU84P"},
        {"CPU_ABI", "armeabi-v7a"}, {"CPU_ABI2", "armeabi"}, {"SERIAL", "unknown"}, {"TAGS", "release-keys"},
        {"TYPE", "user"}, {"HOST", "hydrogenvm"}, {"USER", "hvm"}, {"BOOTLOADER", "unknown"}, {"RADIO", "unknown"},
        {"FINGERPRINT", "hydrogen/hvm/hvm:4.4.4/KTU84P/1:user/release-keys"}};
    for (const auto& [k, v] : build) j.staticFields["android/os/Build." + k] = permanentString(j, v);
    offerNumbers(j);
    int sdkInt = 19;
    {
        std::ifstream minIn(p.config().bundlePath + "/AndroidManifest.xml", std::ios::binary);
        if (minIn) {
            const std::vector<uint8_t> xml((std::istreambuf_iterator<char>(minIn)), {});
            const Loader::ApkManifest manifest = Loader::parseManifest(xml);
            const int minSdk = manifest.minSdkVersion;
            if (manifest.glEsVersion >= 0x30000) p.service<Library>().gles3Loaded = true;
            if (minSdk > sdkInt) sdkInt = minSdk;
            j.staticFields["hvm.leastSdk"] = uint64_t(std::max(minSdk, 0));
        }
    }
    p.service<Library>().sdk = sdkInt;
    j.staticFields["android/os/Build$VERSION.SDK_INT"] = uint64_t(sdkInt);
    j.staticFields["android/os/Build$VERSION.SDK"] = permanentString(j, std::to_string(sdkInt));
    j.staticFields["android/os/Build$VERSION.RELEASE"] = permanentString(j, androidRelease(sdkInt));
    j.staticFields["android/os/Build$VERSION.INCREMENTAL"] = permanentString(j, "1");
    j.staticFields["android/os/Build$VERSION.CODENAME"] = permanentString(j, "REL");

    // Context.*_SERVICE names and the services HydrogenVM has.
    const std::map<std::string, std::string> services = {
        {"WINDOW_SERVICE", "window"}, {"DISPLAY_SERVICE", "display"}, {"TELEPHONY_SERVICE", "phone"},
        {"CONNECTIVITY_SERVICE", "connectivity"}, {"VIBRATOR_SERVICE", "vibrator"}, {"AUDIO_SERVICE", "audio"},
        {"POWER_SERVICE", "power"}, {"SENSOR_SERVICE", "sensor"}, {"ACTIVITY_SERVICE", "activity"},
        {"WIFI_SERVICE", "wifi"}, {"INPUT_METHOD_SERVICE", "input_method"}, {"LOCATION_SERVICE", "location"},
        {"MEDIA_ROUTER_SERVICE", "media_router"}, {"KEYGUARD_SERVICE", "keyguard"}, {"INPUT_SERVICE", "input"},
        {"UI_MODE_SERVICE", "uimode"}, {"STORAGE_SERVICE", "storage"}, {"NOTIFICATION_SERVICE", "notification"},
        {"ALARM_SERVICE", "alarm"}, {"CLIPBOARD_SERVICE", "clipboard"}, {"ACCOUNT_SERVICE", "account"},
        {"LAYOUT_INFLATER_SERVICE", "layout_inflater"}, {"VIBRATOR_MANAGER_SERVICE", "vibrator_manager"}};
    for (const auto& [k, v] : services) j.staticFields["android/content/Context." + k] = permanentString(j, v);
    const std::map<std::string, std::string> serviceClass = {
        {"window", "android/view/WindowManager"}, {"display", "android/hardware/display/DisplayManager"},
        {"phone", "android/telephony/TelephonyManager"}, {"connectivity", "android/net/ConnectivityManager"},
        {"vibrator", "android/os/Vibrator"}, {"vibrator_manager", "android/os/VibratorManager"},
        {"audio", "android/media/AudioManager"}, {"sensor", "android/hardware/SensorManager"},
        {"power", "android/os/PowerManager"}, {"activity", "android/app/ActivityManager"},
        {"media_router", "android/media/MediaRouter"}, {"input_method", "android/view/inputmethod/InputMethodManager"},
        {"uimode", "android/app/UiModeManager"}, {"keyguard", "android/app/KeyguardManager"},
        {"input", "android/hardware/input/InputManager"}, {"clipboard", "android/content/ClipboardManager"},
        {"layout_inflater", "android/view/LayoutInflater"},
        {"storage", "android/os/storage/StorageManager"}, {"notification", "android/app/NotificationManager"}};
    for (const char* ctx : {"android/content/Context", "android/app/Activity"}) {
        j.method(ctx, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;", [&p, serviceClass](Jni& j, Ctx&, jobject, const auto& a) {
            const std::string name = str(j, a[0]);
            auto it = serviceClass.find(name);
            if (it == serviceClass.end()) {
                p.reportDefaulted("Context.getSystemService(\"" + name + "\") -> null");
                return JValue(0);
            }
            return JValue(singleton(j, it->second));
        });
        j.method(ctx, "getIntent", "()Landroid/content/Intent;", [](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(singleton(j, "android/content/Intent"));
        });
        j.method(ctx, "getPackageManager", "()Landroid/content/pm/PackageManager;", [](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(singleton(j, "android/content/pm/PackageManager"));
        });
        j.method(ctx, "getContentResolver", "()Landroid/content/ContentResolver;", [](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(singleton(j, "android/content/ContentResolver"));
        });
        j.method(ctx, "getWindowManager", "()Landroid/view/WindowManager;", [](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(singleton(j, "android/view/WindowManager"));
        });
        j.method(ctx, "getWindow", "()Landroid/view/Window;", [](Jni& j, Ctx&, jobject self, const auto&) {
            const jobject win = singleton(j, "android/view/Window");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(win)) {
                if (!o->fields["hvm.callback"] && self) o->fields["hvm.callback"] = self;
            }
            return JValue(win);
        });
        j.method(ctx, "getRequestedOrientation", "()I", [](Jni&, Ctx& x, jobject, const auto&) {
            const int32_t asked = requestedOrientation(x.proc);
            return JValue(uint32_t(asked != -1 ? asked : surfaceFor(x.proc).portrait ? 1 : 0));
        });
        j.method(ctx, "checkCallingOrSelfPermission", "(Ljava/lang/String;)I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(ctx, "checkSelfPermission", "(Ljava/lang/String;)I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        // Runs on the calling thread: the game's UI work happens when it asks.
        j.method(ctx, "runOnUiThread", "(Ljava/lang/Runnable;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
            const jobject r = jobject(a[0]);
            if (!r) return JValue(0);
            const uint32_t id = j.methodId("java/lang/Runnable", "run", "()V", false);
            j.invoke(x, id, r, {});
            return JValue(0);
        });
        j.method(ctx, "getSharedPreferences", "(Ljava/lang/String;I)Landroid/content/SharedPreferences;", [&p](Jni& j, Ctx&, jobject, const auto& a) {
            std::string name = str(j, a[0]);
            for (char& c : name) if (c == '/') c = '_';
            const std::string key = "hvm.prefs." + name;
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (auto it = j.staticFields.find(key); it != j.staticFields.end()) return JValue(it->second);
            }
            auto pr = std::make_shared<Prefs>();
            pr->file = (fs::path(p.homePath()) / "Library/shared_prefs" / (name + ".prefs")).string();
            loadPrefs(p, *pr);
            const jobject h = j.newObject("android/content/SharedPreferences");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(h)) { o->permanent = true; o->host = pr; }
            j.staticFields[key] = h;
            return JValue(h);
        });
    }
    j.method("android/app/Activity", "getPreferences", "(I)Landroid/content/SharedPreferences;", [](Jni& j, Ctx& x, jobject self, const auto&) {
        const uint32_t id = j.methodId("android/content/Context", "getSharedPreferences", "(Ljava/lang/String;I)Landroid/content/SharedPreferences;", false);
        return j.invoke(x, id, self, {JValue(j.newString("activity")), 0});
    });

    // SharedPreferences and its Editor (the editor writes through; commit / apply save).
    const std::string kSp = "android/content/SharedPreferences", kEd = "android/content/SharedPreferences$Editor";
    j.superclasses["android/content/SharedPreferences$Editor"] = "java/lang/Object";
    auto getter = [&j, kSp](const char* name, const char* sig, char type) {
        j.method(kSp, name, sig, [type](Jni& j, Ctx&, jobject self, const auto& a) -> JValue {
            auto pr = prefsOf(j, self);
            const std::string key = str(j, a[0]);
            if (!pr) return a.size() > 1 ? a[1] : 0;
            auto it = pr->values.find(key);
            if (it == pr->values.end() || it->second.first != type) return a[1];
            const std::string& v = it->second.second;
            switch (type) {
                case 'S': return JValue(j.newString(v));
                case 'Z': return JValue(v == "true" ? 1 : 0);
                case 'I': return JValue(uint32_t(std::stol(v)));
                case 'J': return JValue(uint64_t(std::stoll(v)));
                case 'F': return jfloat(std::strtof(v.c_str(), nullptr));   // stof() throws at the smallest ones
            }
            return 0;
        });
    };
    getter("getString", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;", 'S');
    getter("getInt", "(Ljava/lang/String;I)I", 'I');
    getter("getLong", "(Ljava/lang/String;J)J", 'J');
    getter("getFloat", "(Ljava/lang/String;F)F", 'F');
    getter("getBoolean", "(Ljava/lang/String;Z)Z", 'Z');
    j.method(kSp, "contains", "(Ljava/lang/String;)Z", [](Jni& j, Ctx&, jobject self, const auto& a) {
        auto pr = prefsOf(j, self);
        return JValue(pr && pr->values.count(str(j, a[0])) ? 1 : 0);
    });
    j.method(kSp, "registerOnSharedPreferenceChangeListener",
             "(Landroid/content/SharedPreferences$OnSharedPreferenceChangeListener;)V",
             [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kSp, "unregisterOnSharedPreferenceChangeListener",
             "(Landroid/content/SharedPreferences$OnSharedPreferenceChangeListener;)V",
             [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kSp, "getAll", "()Ljava/util/Map;", [](Jni& j, Ctx& x, jobject self, const auto&) {
        const jobject m = j.newObject("java/util/HashMap");
        std::map<std::string, std::pair<char, std::string>> items;
        if (auto pr = prefsOf(j, self)) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            items = pr->values;
        }
        const uint32_t putMid = j.methodId("java/util/Map", "put", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;", false);
        for (const auto& [k, v] : items) j.invoke(x, putMid, m, {j.newString(k), prefsObject(j, x, v)});
        return JValue(m);
    });
    j.method(kSp, "getStringSet", "(Ljava/lang/String;Ljava/util/Set;)Ljava/util/Set;", [](Jni& j, Ctx& x, jobject self, const auto& a) -> JValue {
        auto pr = prefsOf(j, self);
        if (!pr) return a[1];
        const auto it = pr->values.find(str(j, a[0]));
        return it == pr->values.end() || it->second.first != 'T' ? a[1] : JValue(prefsObject(j, x, it->second));
    });
    j.method(kSp, "edit", "()Landroid/content/SharedPreferences$Editor;", [kEd](Jni& j, Ctx&, jobject self, const auto&) {
        auto pr = prefsOf(j, self);
        const jobject e = j.newObject(kEd);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(e)) o->host = pr;
        return JValue(e);
    });
    auto putter = [&j, kEd](const char* name, const char* sig, char type) {
        j.method(kEd, name, sig, [type](Jni& j, Ctx&, jobject self, const auto& a) -> JValue {
            if (auto pr = prefsOf(j, self)) {
                std::string v;
                switch (type) {
                    case 'S': v = str(j, a[1]); break;
                    case 'Z': v = a[1] ? "true" : "false"; break;
                    case 'I': v = std::to_string(int32_t(a[1])); break;
                    case 'J': v = std::to_string(int64_t(a[1])); break;
                    case 'F': v = floatText(asFloat(a[1])); break;
                }
                if (type == 'S' && !a[1]) pr->values.erase(str(j, a[0]));
                else pr->values[str(j, a[0])] = {type, v};
            }
            return JValue(self);
        });
    };
    putter("putString", "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/SharedPreferences$Editor;", 'S');
    putter("putInt", "(Ljava/lang/String;I)Landroid/content/SharedPreferences$Editor;", 'I');
    putter("putLong", "(Ljava/lang/String;J)Landroid/content/SharedPreferences$Editor;", 'J');
    putter("putFloat", "(Ljava/lang/String;F)Landroid/content/SharedPreferences$Editor;", 'F');
    putter("putBoolean", "(Ljava/lang/String;Z)Landroid/content/SharedPreferences$Editor;", 'Z');
    j.method(kEd, "putStringSet", "(Ljava/lang/String;Ljava/util/Set;)Landroid/content/SharedPreferences$Editor;", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto pr = prefsOf(j, self);
        if (!pr) return JValue(self);
        const std::string key = str(j, a[0]);
        if (!a[1]) return pr->values.erase(key), JValue(self);
        std::string all;
        const jobject each = jobject(j.invoke(x, j.methodId("java/util/Set", "iterator", "()Ljava/util/Iterator;", false), jobject(a[1]), {}));
        const uint32_t more = j.methodId("java/util/Iterator", "hasNext", "()Z", false), next = j.methodId("java/util/Iterator", "next", "()Ljava/lang/Object;", false);
        while (each && (j.invoke(x, more, each, {}) & 1)) all += escape(str(j, j.invoke(x, next, each, {}))) + "\t";
        pr->values[key] = {'T', all};
        return JValue(self);
    });
    j.method(kEd, "remove", "(Ljava/lang/String;)Landroid/content/SharedPreferences$Editor;", [](Jni& j, Ctx&, jobject self, const auto& a) {
        if (auto pr = prefsOf(j, self)) pr->values.erase(str(j, a[0]));
        return JValue(self);
    });
    j.method(kEd, "clear", "()Landroid/content/SharedPreferences$Editor;", [](Jni& j, Ctx&, jobject self, const auto&) {
        if (auto pr = prefsOf(j, self)) pr->values.clear();
        return JValue(self);
    });
    j.method(kEd, "commit", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
        if (auto pr = prefsOf(j, self)) savePrefs(j.proc, *pr);
        return JValue(1);
    });
    j.method(kEd, "apply", "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
        if (auto pr = prefsOf(j, self)) savePrefs(j.proc, *pr);
        return JValue(0);
    });

    // Unity 4.0/4.1's com.unity3d.player.PlayerPrefs (Subway Surfers 1.13), as the game's DEX
    // has it: a SharedPreferences and one Editor, changes committed on the next read (Sync). The
    // constructor calls the native InitPlayerPrefs(), where the player keeps this object and the
    // Get/Set methods; until then its PlayerPrefs calls go through a null object.
    {
        const std::string kPp = "com/unity3d/player/PlayerPrefs";
        auto field = [](Jni& j, jobject self, const char* name) -> uint64_t {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o) return 0;
            auto it = o->fields.find(name);
            return it == o->fields.end() ? 0 : it->second;
        };
        auto setField = [](Jni& j, jobject self, const char* name, uint64_t v) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->fields[name] = v;
        };
        auto sync = [field, setField, kEd](Jni& j, Ctx& x, jobject self) {
            if (!field(j, self, "c")) return;
            setField(j, self, "c", 0);
            j.invoke(x, j.methodId(kEd, "commit", "()Z", false), jobject(field(j, self, "b")), {});
        };
        j.method(kPp, "<init>", "(Landroid/content/SharedPreferences;)V", [kPp, kSp, kEd, setField](Jni& j, Ctx& x, jobject self, const auto& a) {
            const jobject prefs = jobject(a[0]);
            const jobject editor = jobject(j.invoke(x, j.methodId(kSp, "edit", "()L" + kEd + ";", false), prefs, {}));
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(self)) o->permanent = true;
                if (JObject* o = j.get(prefs)) o->permanent = true;
                if (JObject* o = j.get(editor)) o->permanent = true;
            }
            setField(j, self, "a", prefs);
            setField(j, self, "b", editor);
            setField(j, self, "c", 0);
            j.callNative(x, kPp, "InitPlayerPrefs", self, {}, nullptr, "()V");
            return JValue(0);
        });
        j.method(kPp, "Sync", "()V", [sync](Jni& j, Ctx& x, jobject self, const auto&) { sync(j, x, self); return JValue(0); });
        // Getters: Sync, then the SharedPreferences getter of the same signature.
        for (const auto& [name, getter, sig] : std::initializer_list<std::tuple<const char*, const char*, const char*>>{
                 {"GetString", "getString", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;"},
                 {"GetInt", "getInt", "(Ljava/lang/String;I)I"},
                 {"GetFloat", "getFloat", "(Ljava/lang/String;F)F"}}) {
            const std::string spGetter = getter, spSig = sig;
            j.method(kPp, name, sig, [sync, field, kSp, spGetter, spSig](Jni& j, Ctx& x, jobject self, const auto& a) {
                sync(j, x, self);
                return j.invoke(x, j.methodId(kSp, spGetter, spSig, false), jobject(field(j, self, "a")), {a[0], a[1]});
            });
        }
        j.method(kPp, "HasKey", "(Ljava/lang/String;)Z", [sync, field, kSp](Jni& j, Ctx& x, jobject self, const auto& a) {
            sync(j, x, self);
            return j.invoke(x, j.methodId(kSp, "contains", "(Ljava/lang/String;)Z", false), jobject(field(j, self, "a")), {a[0]});
        });
        // Setters: the Editor's putter, marked for the next Sync; they answer true.
        for (const auto& [name, putter, sig] : std::initializer_list<std::tuple<const char*, const char*, const char*>>{
                 {"SetString", "putString", "(Ljava/lang/String;Ljava/lang/String;)"},
                 {"SetInt", "putInt", "(Ljava/lang/String;I)"},
                 {"SetFloat", "putFloat", "(Ljava/lang/String;F)"}}) {
            const std::string edPutter = putter, edSig = std::string(sig) + "L" + kEd + ";";
            j.method(kPp, name, std::string(sig) + "Z", [field, setField, kEd, edPutter, edSig](Jni& j, Ctx& x, jobject self, const auto& a) {
                j.invoke(x, j.methodId(kEd, edPutter, edSig, false), jobject(field(j, self, "b")), {a[0], a[1]});
                setField(j, self, "c", 1);
                return JValue(1);
            });
        }
        j.method(kPp, "DeleteKey", "(Ljava/lang/String;)V", [field, setField, kEd](Jni& j, Ctx& x, jobject self, const auto& a) {
            j.invoke(x, j.methodId(kEd, "remove", "(Ljava/lang/String;)L" + kEd + ";", false), jobject(field(j, self, "b")), {a[0]});
            setField(j, self, "c", 1);
            return JValue(0);
        });
        j.method(kPp, "DeleteAll", "()V", [field, setField, kEd](Jni& j, Ctx& x, jobject self, const auto&) {
            j.invoke(x, j.methodId(kEd, "clear", "()L" + kEd + ";", false), jobject(field(j, self, "b")), {});
            setField(j, self, "c", 1);
            return JValue(0);
        });
    }

    // The launch Intent: MAIN, no data, no extras.
    const std::string kIntent = "android/content/Intent";
    j.method(kIntent, "getAction", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(j.newString("android.intent.action.MAIN"));
    });
    j.quietClasses.insert(kIntent);   // getData, getExtras, ...: null
    j.method(kIntent, "getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kIntent, "getDataString", "()Ljava/lang/String;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kIntent, "getBooleanExtra", "(Ljava/lang/String;Z)Z", [](Jni&, Ctx&, jobject, const auto& a) { return a[1]; });
    j.method(kIntent, "getIntExtra", "(Ljava/lang/String;I)I", [](Jni&, Ctx&, jobject, const auto& a) { return a[1]; });

    // Window / display: one display the size of the game's surface, 60 Hz, 320 dpi.
    const std::string kWm = "android/view/WindowManager", kDisp = "android/view/Display", kDm = "android/util/DisplayMetrics";
    j.method(kWm, "getDefaultDisplay", "()Landroid/view/Display;", [kDisp](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(singleton(j, kDisp));
    });
    j.method("android/hardware/display/DisplayManager", "getDisplay", "(I)Landroid/view/Display;", [kDisp](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(singleton(j, kDisp));
    });
    j.method("android/hardware/display/DisplayManager", "getDisplays", "()[Landroid/view/Display;", [kDisp](Jni& j, Ctx&, jobject, const auto&) {
        const jobject arr = j.newArray('L', 1);
        const jobject d = singleton(j, kDisp);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* a = j.get(arr)) a->refs[0] = d;
        return JValue(arr);
    });
    auto fillMetrics = [](Jni& j, jobject m) {
        const Surface surf = surfaceFor(j.proc);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(m);
        if (!o) return;
        o->fields["widthPixels"] = uint32_t(surf.width);
        o->fields["heightPixels"] = uint32_t(surf.height);
        o->fields["densityDpi"] = 320;
        o->fields["density"] = jfloat(2.0f);
        o->fields["scaledDensity"] = jfloat(2.0f);
        o->fields["xdpi"] = jfloat(320.0f);
        o->fields["ydpi"] = jfloat(320.0f);
    };
    j.staticFields[kDm + ".DENSITY_DEVICE"] = 320;
    for (const char* n : {"getMetrics", "getRealMetrics"})
        j.method(kDisp, n, "(Landroid/util/DisplayMetrics;)V", [fillMetrics](Jni& j, Ctx&, jobject, const auto& a) {
            fillMetrics(j, jobject(a[0]));
            return JValue(0);
        });
    j.method(kDm, "<init>", "()V", [fillMetrics](Jni& j, Ctx&, jobject self, const auto&) { fillMetrics(j, self); return JValue(0); });
    for (const char* n : {"getWidth"}) j.method(kDisp, n, "()I", [](Jni&, Ctx& x, jobject, const auto&) { return JValue(uint32_t(surfaceFor(x.proc).width)); });
    for (const char* n : {"getHeight"}) j.method(kDisp, n, "()I", [](Jni&, Ctx& x, jobject, const auto&) { return JValue(uint32_t(surfaceFor(x.proc).height)); });
    j.method(kDisp, "getDisplayId", "()I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    for (const char* n : {"getRotation", "getOrientation"})
        j.method(kDisp, n, "()I", [](Jni&, Ctx& x, jobject, const auto&) { return JValue(surfaceFor(x.proc).portrait ? 0 : 1); });
    j.method(kDisp, "getRefreshRate", "()F", [](Jni&, Ctx&, jobject, const auto&) { return jfloat(60.0f); });
    j.method(kDisp, "getName", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newString("Built-in Screen")); });
    j.method("android/content/res/Resources", "getDisplayMetrics", "()Landroid/util/DisplayMetrics;", [fillMetrics, kDm](Jni& j, Ctx&, jobject, const auto&) {
        const jobject m = j.newObject(kDm);
        fillMetrics(j, m);
        return JValue(m);
    });

    // Telephony: no SIM; connectivity: offline (no active network).
    const std::string kTm = "android/telephony/TelephonyManager";
    for (const char* n : {"getNetworkOperatorName", "getNetworkOperator", "getSimOperator", "getSimOperatorName"})
        j.method(kTm, n, "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newString("")); });
    for (const char* n : {"getNetworkCountryIso", "getSimCountryIso"})
        j.method(kTm, n, "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newString("us")); });
    j.method(kTm, "getDeviceId", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newString("000000000000000")); });
    for (const char* n : {"getPhoneType", "getNetworkType", "getSimState", "getCallState", "getDataState"})
        j.method(kTm, n, "()I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.quietClasses.insert("android/net/ConnectivityManager");   // getActiveNetworkInfo -> null: offline
    j.quietClasses.insert("android/net/NetworkInfo");
    j.quietClasses.insert("android/os/Vibrator");               // what JavaUi.cpp answers; VibrationEffect is newer than us
    j.quietClasses.insert("android/media/MediaRouter");
    j.quietClasses.insert("android/app/ApplicationErrorReport");
    j.quietClasses.insert("android/view/Window");
    j.quietClasses.insert("android/os/PowerManager");
    j.quietClasses.insert("android/view/inputmethod/InputMethodManager");

    // Settings: a fixed android_id.
    for (const char* cls : {"android/provider/Settings$Secure", "android/provider/Settings$System"})
        j.method(cls, "getString", "(Landroid/content/ContentResolver;Ljava/lang/String;)Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto& a) {
            return JValue(str(j, a[1]) == "android_id" ? j.newString("4879647263656e00") : jobject(0));
        });
    j.staticFields["android/provider/Settings$Secure.ANDROID_ID"] = permanentString(j, "android_id");

    // PackageManager: the game's own package, version 1.0; nothing else installed.
    const std::string kPm = "android/content/pm/PackageManager";
    const std::string kSig = "android/content/pm/Signature";
    j.superclasses[kSig] = "java/lang/Object";
    j.method(kSig, "toByteArray", "()[B", [](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(j.newArray('B', 4));
    });
    j.method(kSig, "toCharsString", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(j.newString("00000000"));
    });
    j.method(kPm, "getPackageInfo", "(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;", [&p](Jni& j, Ctx&, jobject, const auto& a) {
        if (str(j, a[0]) != packageName(p)) return JValue(0);
        const jobject pi = j.newObject("android/content/pm/PackageInfo");
        const jobject name = j.newString(packageName(p));
        const jobject ver = j.newString(p.infoPlist() ? p.infoPlist()->getString("CFBundleShortVersionString", "1.0") : std::string("1.0"));
        const jobject sig = j.newObject("android/content/pm/Signature");
        const jobject sigs = j.newArray('L', 1);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* s = j.get(sigs)) { s->cls = "[Landroid/content/pm/Signature;"; s->refs[0] = sig; }
        if (JObject* o = j.get(pi)) {
            o->fields["packageName"] = name;
            o->fields["versionName"] = ver;
            o->fields["versionCode"] = 1;
            o->fields["firstInstallTime"] = 0;
            o->fields["lastUpdateTime"] = 0;
            o->fields["signatures"] = sigs;
        }
        return JValue(pi);
    });
    j.method(kPm, "getApplicationInfo", "(Ljava/lang/String;I)Landroid/content/pm/ApplicationInfo;", [&p](Jni& j, Ctx&, jobject, const auto&) {
        const jobject ai = j.newObject("android/content/pm/ApplicationInfo");
        const jobject dir = j.newString(p.guestPath(p.config().bundlePath) + "/base.apk");
        const jobject lib = j.newString(p.guestPath(p.config().bundlePath) + "/lib/armeabi-v7a");
        const jobject data = j.newString(p.guestPath(p.homePath()));
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(ai)) {
            o->fields["sourceDir"] = dir;
            o->fields["publicSourceDir"] = dir;
            o->fields["nativeLibraryDir"] = lib;
            o->fields["dataDir"] = data;
            o->fields["targetSdkVersion"] = 19;
            o->fields["flags"] = 0;
        }
        return JValue(ai);
    });
    j.method(kPm, "hasSystemFeature", "(Ljava/lang/String;)Z", [](Jni& j, Ctx&, jobject, const auto& a) {
        const std::string f = str(j, a[0]);
        return JValue(f.rfind("android.hardware.touchscreen", 0) == 0 || f == "android.hardware.opengles.aep" ? 1 : 0);
    });
    j.method(kPm, "checkPermission", "(Ljava/lang/String;Ljava/lang/String;)I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kPm, "resolveActivity", "(Landroid/content/Intent;I)Landroid/content/pm/ResolveInfo;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kPm, "getInstallerPackageName", "(Ljava/lang/String;)Ljava/lang/String;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });

    const std::string kBridge = "bitter/jnibridge/JNIBridge";
    // Older Unity passes one Class, newer players pass a Class[] even for Runnable.
    const auto makeProxy = [](Jni& j, Ctx&, jobject, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        const auto* type = j.get(jobject(a[1]));
        if (!type) return JValue(0);
        std::vector<std::string> interfaces;
        if (type->isClass) interfaces.push_back(type->cls);
        else for (const auto ref : type->refs) {
            const auto* cls = j.get(ref);
            if (!cls || !cls->isClass) return JValue(0);
            interfaces.push_back(cls->cls);
        }
        if (interfaces.empty()) return JValue(0);
        const jobject h = j.newObject(interfaces.front());
        auto* proxy = j.get(h);
        proxy->fields["hvm.proxy"] = a[0];
        for (const auto& cls : interfaces) proxy->fields["hvm.interface." + cls] = 1;
        return JValue(h);
    };
    j.method(kBridge, "newInterfaceProxy", "(JLjava/lang/Class;)Ljava/lang/Object;", makeProxy);
    j.method(kBridge, "newInterfaceProxy", "(J[Ljava/lang/Class;)Ljava/lang/Object;", makeProxy);
    j.method(kBridge, "disableInterfaceProxy", "(Ljava/lang/Object;)V", [](Jni& j, Ctx&, jobject, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(jobject(a[0]))) o->fields["hvm.proxy"] = 0;
        return JValue(0);
    });

    // Unity's Java side: input devices (none beyond the touchscreen), splash and indicator.
    j.method("android/view/InputDevice", "getDeviceIds", "()[I", [](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(j.newArray('I', 0));
    });
    for (const char* n : {"setFullscreen"})
        j.method("com/unity3d/player/UnityPlayer", n, "(Z)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    for (const char* n : {"startActivityIndicator", "stopActivityIndicator"})
        j.method("com/unity3d/player/UnityPlayer", n, "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("com/unity3d/player/UnityPlayer", "getSplashMode", "()I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    // UnityPlayer.restartFMODAudioDevice(): its FMODAudioDevice stopped and started again (the
    // driver keeps the device it started in "hvm.unity.fmod").
    j.method("com/unity3d/player/UnityPlayer", "restartFMODAudioDevice", "()V", [](Jni& j, Ctx& x, jobject, const auto&) {
        jobject device;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            device = jobject(j.staticFields["hvm.unity.fmod"]);
        }
        if (!device) return JValue(0);
        j.invoke(x, j.methodId("org/fmod/FMODAudioDevice", "stop", "()V", false), device, {});
        j.invoke(x, j.methodId("org/fmod/FMODAudioDevice", "start", "()V", false), device, {});
        return JValue(0);
    });
    // Unity 4 asks its Java side for the window size; the player answers with
    // nativeResize(width, height, realWidth, realHeight). The window is the whole screen.
    j.method("com/unity3d/player/UnityPlayer", "triggerResizeCall", "()V", [](Jni& j, Ctx& x, jobject self, const auto&) {
        const Surface s = surfaceFor(x.proc);
        j.callNative(x, "com/unity3d/player/UnityPlayer", "nativeResize", self,
                     {uint32_t(s.width), uint32_t(s.height), uint32_t(s.width), uint32_t(s.height)}, nullptr, "(IIII)V");
        return JValue(0);
    });
    for (const char* ctx : {"android/content/Context", "android/app/Activity"})
        j.method(ctx, "setRequestedOrientation", "(I)V", [](Jni&, Ctx& x, jobject, const auto& a) { requestOrientation(x.proc, int32_t(a[0])); return JValue(0); });
    // ReflectionHelper.getMethodID(class, name, signature, isStatic): a Method for FromReflectedMethod.
    j.method("com/unity3d/player/ReflectionHelper", "getMethodID", "(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/String;Z)Ljava/lang/reflect/Method;",
             [](Jni& j, Ctx&, jobject, const auto& a) {
        const std::string name = str(j, a[1]), sig = str(j, a[2]);
        const jobject m = j.newObject("java/lang/reflect/Method");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(m)) { o->str = name; o->host = sig; o->fields["hvm.declaring"] = a[0]; o->fields["hvm.static"] = a[3] & 0xFF; }
        return JValue(m);
    });
    // Class.forName: every class "exists". A game's Java-side plugins (ads, purchases, social
    // SDKs) have no host implementation; their methods answer 0 / null (reported as missing), so
    // the game's own setup code carries on instead of throwing (Unity's AndroidJavaClass calls
    // forName through reflection, with an Object return type).
    for (const char* sig : {"(Ljava/lang/String;)Ljava/lang/Class;", "(Ljava/lang/String;)Ljava/lang/Object;"})
        j.method("java/lang/Class", "forName", sig, [](Jni& j, Ctx&, jobject, const auto& a) {
            std::string name = str(j, a[0]);
            for (char& c : name) if (c == '.') c = '/';
            return JValue(j.classFor(name));
        });

    // ReflectionHelper.getFieldID(class, name, signature, isStatic): a Field for FromReflectedField.
    j.method("com/unity3d/player/ReflectionHelper", "getFieldID", "(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/String;Z)Ljava/lang/reflect/Field;",
             [](Jni& j, Ctx&, jobject, const auto& a) {
        const std::string name = str(j, a[1]), sig = str(j, a[2]);
        const jobject f = j.newObject("java/lang/reflect/Field");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(f)) { o->str = name; o->host = sig; o->fields["hvm.declaring"] = a[0]; o->fields["hvm.static"] = a[3] & 0xFF; }
        return JValue(f);
    });
    j.method("java/lang/Object", "getClass", "()Ljava/lang/Class;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::string cls = "java/lang/Object";
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) cls = o->isClass ? "java/lang/Class" : o->cls;
        }
        return JValue(j.classFor(cls));
    });
    // UnityPlayer.currentActivity, and its loadLibrary (the game's libraries are already loaded).
    j.method("com/unity3d/player/UnityPlayer", "loadLibrary", "(Ljava/lang/String;)Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });

    // Libraries: everything the game ships is loaded at start, so loading one again succeeds and
    // findLibrary names its file.
    for (const char* sig : {"(Ljava/lang/String;)V"}) {
        j.method("java/lang/System", "load", sig, [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method("java/lang/System", "loadLibrary", sig, [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    }
    j.method("java/lang/ClassLoader", "findLibrary", "(Ljava/lang/String;)Ljava/lang/String;", [&p](Jni& j, Ctx&, jobject, const auto& a) {
        const std::string dir = p.guestPath(p.service<Library>().libDir);
        return JValue(j.newString(dir + "/lib" + str(j, a[0]) + ".so"));
    });
    j.method("java/lang/Class", "getName", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::string n;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) n = o->cls;
        }
        for (char& c : n) if (c == '/') c = '.';
        return JValue(j.newString(n));
    });
    for (const char* ctx : {"android/content/Context", "android/app/Activity"})
        j.method(ctx, "getClassLoader", "()Ljava/lang/ClassLoader;", [](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(singleton(j, "java/lang/ClassLoader"));
        });

    // FMOD's Java audio device.
    const std::string kFmod = "org/fmod/FMODAudioDevice";
    j.method(kFmod, "start", "()V", [&p](Jni& j, Ctx& x, jobject self, const auto&) {
        const std::string runKey = "hvm.fmod.running." + std::to_string(self);
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (j.staticFields[runKey]) return JValue(0);
            j.staticFields[runKey] = ++j.staticFields["hvm.fmod.starts." + std::to_string(self)];
            if (JObject* o = j.get(self)) o->permanent = true;
        }
        // FMOD Ex of Unity 4.0/4.1 keeps this device and its methods in fmodInitJni(), which the
        // Java start() calls before starting the thread; later FMODs have no such native.
        j.callNative(x, "org/fmod/FMODAudioDevice", "fmodInitJni", self, {}, nullptr, "()I");
        if (auto fn = p.lookupSymbol("__hvm_fmod_audio")) x.proc.startThread(*fn, self, 512u << 10, true);
        return JValue(0);
    });
    for (const char* n : {"stop", "close"})
        j.method(kFmod, n, "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            j.staticFields["hvm.fmod.running." + std::to_string(self)] = 0;
            return JValue(0);
        });
    j.method(kFmod, "isRunning", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        return JValue(j.staticFields["hvm.fmod.running." + std::to_string(self)] ? 1 : 0);
    });
    // No microphone.
    j.method(kFmod, "startAudioRecord", "(III)I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(uint32_t(-1)); });
    j.method(kFmod, "stopAudioRecord", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });

    // Boxed primitives the proxies and games use.
    for (const auto& [cls, sig] : std::vector<std::pair<std::string, std::string>>{
             {"java/lang/Integer", "I"}, {"java/lang/Long", "J"}, {"java/lang/Float", "F"}, {"java/lang/Double", "D"},
             {"java/lang/Boolean", "Z"}, {"java/lang/Short", "S"}, {"java/lang/Byte", "B"}, {"java/lang/Character", "C"}}) {
        static const std::map<char, std::string> getterName = {{'I', "intValue"}, {'J', "longValue"}, {'F', "floatValue"},
            {'D', "doubleValue"}, {'Z', "booleanValue"}, {'S', "shortValue"}, {'B', "byteValue"}, {'C', "charValue"}};
        j.method(cls, getterName.at(sig[0]), "()" + sig, [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            return JValue(field(j, self, "value"));
        });
        j.method(cls, "<init>", "(" + sig + ")V", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            field(j, self, "value") = a[0];
            return JValue(0);
        });
        j.method(cls, "valueOf", "(" + sig + ")L" + cls + ";", [cls = cls](Jni& j, Ctx&, jobject, const auto& a) {
            const jobject b = j.newObject(cls);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            field(j, b, "value") = a[0];
            return JValue(b);
        });
    }

    // android.media.MediaPlayer: streams long files on the shared mixer, decodes short ones.
    struct MediaPlayerState {
        std::mutex mu;
        uint32_t voice = 0;
        std::shared_ptr<Audio::AudioSource> source;
        Audio::Pcm pcm;
        int sampleRate = 44100;
        double durationSec = 0.0;
        double positionSec = 0.0;
        float leftVol = 1.0f, rightVol = 1.0f;
        bool looping = false;
        bool prepared = false;
        bool playing = false;
        std::string dataPath;
        int fd = -1;
        int64_t fdOffset = 0, fdLength = -1;
        jobject onPrepared = 0, onCompletion = 0, onError = 0, onSeekComplete = 0;
        ~MediaPlayerState() {
            if (fd >= 0) ::close(fd);
        }
        Audio::VoiceParams params() const {
            Audio::VoiceParams vp;
            vp.gain = 0.5f * (leftVol + rightVol);
            const float sum = leftVol + rightVol;
            vp.pan = sum > 0.0f ? std::clamp((rightVol - leftVol) / sum, -1.0f, 1.0f) : 0.0f;
            vp.loop = looping;
            return vp;
        }
    };
    auto mpState = [](Jni& j, jobject self) -> std::shared_ptr<MediaPlayerState> {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        if (!o) return nullptr;
        auto* s = std::any_cast<std::shared_ptr<MediaPlayerState>>(&o->host);
        return s ? *s : nullptr;
    };
    auto mpLoad = [](Process& proc, MediaPlayerState& mp) -> bool {
        if (mp.prepared) return true;
        mp.source.reset();
        mp.pcm.reset();
        mp.durationSec = 0.0;
        if (!mp.dataPath.empty()) {
            std::string path = mp.dataPath;
            if (path.rfind("file://", 0) == 0) path.erase(0, 7);
            std::string host = proc.hostPath(path);
            if (!fs::exists(host)) {
                const std::string asset = proc.fenced(proc.bundlePath() + "/assets/" + path);
                if (fs::exists(asset)) host = asset;
            }
            if (auto src = Audio::openStream(host)) {
                mp.source = std::move(src);
                mp.sampleRate = mp.source->sampleRate();
                mp.durationSec = mp.sampleRate > 0 ? double(mp.source->frames()) / mp.sampleRate : 0.0;
                mp.prepared = true;
                return true;
            }
            std::vector<uint8_t> bytes = readHostBytes(host);
            if (!bytes.empty()) {
                Audio::DecodedAudio dec = Audio::decode(bytes.data(), bytes.size());
                if (!dec.stereoPcm.empty()) {
                    mp.pcm = std::make_shared<std::vector<int16_t>>(std::move(dec.stereoPcm));
                    mp.sampleRate = dec.sampleRate > 0 ? dec.sampleRate : 44100;
                    mp.durationSec = dec.duration > 0.0 ? dec.duration : double(mp.pcm->size() / 2) / mp.sampleRate;
                    mp.prepared = true;
                    return true;
                }
            }
        } else if (mp.fd >= 0) {
            std::vector<uint8_t> bytes = readFdBytes(mp.fd, mp.fdOffset, mp.fdLength);
            if (!bytes.empty()) {
                if (auto src = Audio::openStream(bytes)) {
                    mp.source = std::move(src);
                    mp.sampleRate = mp.source->sampleRate();
                    mp.durationSec = mp.sampleRate > 0 ? double(mp.source->frames()) / mp.sampleRate : 0.0;
                    mp.prepared = true;
                    return true;
                }
                Audio::DecodedAudio dec = Audio::decode(bytes.data(), bytes.size());
                if (!dec.stereoPcm.empty()) {
                    mp.pcm = std::make_shared<std::vector<int16_t>>(std::move(dec.stereoPcm));
                    mp.sampleRate = dec.sampleRate > 0 ? dec.sampleRate : 44100;
                    mp.durationSec = dec.duration > 0.0 ? dec.duration : double(mp.pcm->size() / 2) / mp.sampleRate;
                    mp.prepared = true;
                    return true;
                }
            }
        }
        return false;
    };
    const std::string kMP = "android/media/MediaPlayer";
    j.method(kMP, "<init>", "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
        auto mp = std::make_shared<MediaPlayerState>();
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) { o->host = mp; o->permanent = true; }
        return JValue(0);
    });
    j.method(kMP, "setDataSource", "(Ljava/lang/String;)V", [mpState](Jni& j, Ctx&, jobject self, const auto& a) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        const std::string path = str(j, a[0]);
        std::lock_guard<std::mutex> lk(mp->mu);
        mp->dataPath = path;
        if (mp->fd >= 0) { ::close(mp->fd); mp->fd = -1; }
        mp->prepared = false;
        return JValue(0);
    });
    j.method(kMP, "setDataSource", "(Ljava/io/FileDescriptor;)V", [mpState](Jni& j, Ctx&, jobject self, const auto& a) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        int rawFd = -1;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* f = j.get(jobject(a[0]))) rawFd = int(f->fields["descriptor"]);
        }
        std::lock_guard<std::mutex> lk(mp->mu);
        if (mp->fd >= 0) ::close(mp->fd);
        mp->fd = rawFd >= 0 ? ::dup(rawFd) : -1;
        mp->fdOffset = 0;
        mp->fdLength = -1;
        mp->dataPath.clear();
        mp->prepared = false;
        return JValue(0);
    });
    j.method(kMP, "setDataSource", "(Ljava/io/FileDescriptor;JJ)V", [mpState](Jni& j, Ctx&, jobject self, const auto& a) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        int rawFd = -1;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* f = j.get(jobject(a[0]))) rawFd = int(f->fields["descriptor"]);
        }
        std::lock_guard<std::mutex> lk(mp->mu);
        if (mp->fd >= 0) ::close(mp->fd);
        mp->fd = rawFd >= 0 ? ::dup(rawFd) : -1;
        mp->fdOffset = int64_t(a[1]);
        mp->fdLength = int64_t(a[2]);
        mp->dataPath.clear();
        mp->prepared = false;
        return JValue(0);
    });
    j.method(kMP, "setDataSource", "(Landroid/content/res/AssetFileDescriptor;)V", [mpState](Jni& j, Ctx&, jobject self, const auto& a) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        int rawFd = -1;
        int64_t len = -1;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* afd = j.get(jobject(a[0]))) {
                len = int64_t(afd->fields["hvm.length"]);
                if (JObject* f = j.get(jobject(afd->fields["hvm.fd"]))) rawFd = int(f->fields["descriptor"]);
            }
        }
        std::lock_guard<std::mutex> lk(mp->mu);
        if (mp->fd >= 0) ::close(mp->fd);
        mp->fd = rawFd >= 0 ? ::dup(rawFd) : -1;
        mp->fdOffset = 0;
        mp->fdLength = len;
        mp->dataPath.clear();
        mp->prepared = false;
        return JValue(0);
    });
    j.method(kMP, "prepare", "()V", [mpState, mpLoad](Jni& j, Ctx& x, jobject self, const auto&) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        std::lock_guard<std::mutex> lk(mp->mu);
        mpLoad(x.proc, *mp);
        return JValue(0);
    });
    j.method(kMP, "prepareAsync", "()V", [mpState, mpLoad](Jni& j, Ctx& x, jobject self, const auto&) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        jobject listener = 0;
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(mp->mu);
            ok = mpLoad(x.proc, *mp);
            listener = mp->onPrepared;
        }
        if (ok && listener) {
            const uint32_t mid = j.methodId("android/media/MediaPlayer$OnPreparedListener", "onPrepared", "(Landroid/media/MediaPlayer;)V", false);
            j.invoke(x, mid, listener, {self});
        }
        return JValue(0);
    });
    j.method(kMP, "start", "()V", [mpState, mpLoad](Jni& j, Ctx& x, jobject self, const auto&) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        std::lock_guard<std::mutex> lk(mp->mu);
        if (!mp->prepared) mpLoad(x.proc, *mp);
        auto& mixer = x.proc.mixer();
        if (mp->voice != 0) {
            if (mixer.playing(mp->voice) || mp->positionSec < mp->durationSec) {
                mixer.setParams(mp->voice, mp->params());
                mixer.setPaused(mp->voice, false);
                mp->playing = true;
                return JValue(0);
            }
            mixer.release(mp->voice);
            mp->voice = 0;
        }
        if (mp->source) {
            mp->voice = mixer.playSource(mp->source, mp->params(), mp->positionSec);
            mp->playing = mp->voice != 0;
        } else if (mp->pcm && !mp->pcm->empty()) {
            mp->voice = mixer.play(mp->pcm, mp->sampleRate, mp->params(), mp->positionSec, false);
            mp->playing = mp->voice != 0;
        }
        return JValue(0);
    });
    j.method(kMP, "pause", "()V", [mpState](Jni& j, Ctx& x, jobject self, const auto&) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        std::lock_guard<std::mutex> lk(mp->mu);
        if (mp->voice != 0) {
            mp->positionSec = x.proc.mixer().positionSeconds(mp->voice);
            x.proc.mixer().setPaused(mp->voice, true);
        }
        mp->playing = false;
        return JValue(0);
    });
    j.method(kMP, "stop", "()V", [mpState](Jni& j, Ctx& x, jobject self, const auto&) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        std::lock_guard<std::mutex> lk(mp->mu);
        if (mp->voice != 0) {
            x.proc.mixer().stop(mp->voice);
            x.proc.mixer().release(mp->voice);
            mp->voice = 0;
        }
        mp->playing = false;
        mp->positionSec = 0.0;
        return JValue(0);
    });
    j.method(kMP, "reset", "()V", [mpState](Jni& j, Ctx& x, jobject self, const auto&) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        std::lock_guard<std::mutex> lk(mp->mu);
        if (mp->voice != 0) {
            x.proc.mixer().stop(mp->voice);
            x.proc.mixer().release(mp->voice);
            mp->voice = 0;
        }
        mp->source.reset();
        mp->pcm.reset();
        mp->playing = false;
        mp->prepared = false;
        mp->looping = false;
        mp->positionSec = 0.0;
        mp->durationSec = 0.0;
        mp->dataPath.clear();
        if (mp->fd >= 0) { ::close(mp->fd); mp->fd = -1; }
        return JValue(0);
    });
    j.method(kMP, "release", "()V", [mpState](Jni& j, Ctx& x, jobject self, const auto&) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        std::lock_guard<std::mutex> lk(mp->mu);
        if (mp->voice != 0) {
            x.proc.mixer().stop(mp->voice);
            x.proc.mixer().release(mp->voice);
            mp->voice = 0;
        }
        mp->source.reset();
        mp->pcm.reset();
        mp->playing = false;
        mp->prepared = false;
        if (mp->fd >= 0) { ::close(mp->fd); mp->fd = -1; }
        return JValue(0);
    });
    j.method(kMP, "seekTo", "(I)V", [mpState](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        jobject listener = 0;
        {
            std::lock_guard<std::mutex> lk(mp->mu);
            mp->positionSec = std::max(0.0, double(int32_t(a[0])) / 1000.0);
            if (mp->voice != 0) x.proc.mixer().seekSeconds(mp->voice, mp->positionSec);
            listener = mp->onSeekComplete;
        }
        if (listener) {
            const uint32_t mid = j.methodId("android/media/MediaPlayer$OnSeekCompleteListener", "onSeekComplete", "(Landroid/media/MediaPlayer;)V", false);
            j.invoke(x, mid, listener, {self});
        }
        return JValue(0);
    });
    j.method(kMP, "setLooping", "(Z)V", [mpState](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        std::lock_guard<std::mutex> lk(mp->mu);
        mp->looping = (uint32_t(a[0]) & 0xFF) != 0;
        if (mp->voice != 0) x.proc.mixer().setParams(mp->voice, mp->params());
        return JValue(0);
    });
    j.method(kMP, "isLooping", "()Z", [mpState](Jni& j, Ctx&, jobject self, const auto&) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        std::lock_guard<std::mutex> lk(mp->mu);
        return JValue(mp->looping ? 1 : 0);
    });
    j.method(kMP, "setVolume", "(FF)V", [mpState](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        std::lock_guard<std::mutex> lk(mp->mu);
        mp->leftVol = std::clamp(asFloat(a[0]), 0.0f, 1.0f);
        mp->rightVol = std::clamp(asFloat(a[1]), 0.0f, 1.0f);
        if (mp->voice != 0) x.proc.mixer().setParams(mp->voice, mp->params());
        return JValue(0);
    });
    j.method(kMP, "isPlaying", "()Z", [mpState](Jni& j, Ctx& x, jobject self, const auto&) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        jobject completion = 0;
        bool nowPlaying = false;
        {
            std::lock_guard<std::mutex> lk(mp->mu);
            if (mp->playing && mp->voice != 0) {
                if (x.proc.mixer().playing(mp->voice)) {
                    nowPlaying = true;
                } else {
                    mp->playing = false;
                    completion = mp->onCompletion;
                }
            }
        }
        if (completion) {
            const uint32_t mid = j.methodId("android/media/MediaPlayer$OnCompletionListener", "onCompletion", "(Landroid/media/MediaPlayer;)V", false);
            j.invoke(x, mid, completion, {self});
        }
        return JValue(nowPlaying ? 1 : 0);
    });
    j.method(kMP, "getCurrentPosition", "()I", [mpState](Jni& j, Ctx& x, jobject self, const auto&) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        std::lock_guard<std::mutex> lk(mp->mu);
        const double sec = mp->voice != 0 ? x.proc.mixer().positionSeconds(mp->voice) : mp->positionSec;
        return JValue(int32_t(sec * 1000.0));
    });
    j.method(kMP, "getDuration", "()I", [mpState](Jni& j, Ctx&, jobject self, const auto&) {
        auto mp = mpState(j, self);
        if (!mp) return JValue(0);
        std::lock_guard<std::mutex> lk(mp->mu);
        return JValue(int32_t(mp->durationSec * 1000.0));
    });
    j.method(kMP, "setAudioStreamType", "(I)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kMP, "setWakeMode", "(Landroid/content/Context;I)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kMP, "setScreenOnWhilePlaying", "(Z)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kMP, "setOnPreparedListener", "(Landroid/media/MediaPlayer$OnPreparedListener;)V", [mpState](Jni& j, Ctx&, jobject self, const auto& a) {
        if (auto mp = mpState(j, self)) { std::lock_guard<std::mutex> lk(mp->mu); mp->onPrepared = jobject(a[0]); }
        return JValue(0);
    });
    j.method(kMP, "setOnCompletionListener", "(Landroid/media/MediaPlayer$OnCompletionListener;)V", [mpState](Jni& j, Ctx&, jobject self, const auto& a) {
        if (auto mp = mpState(j, self)) { std::lock_guard<std::mutex> lk(mp->mu); mp->onCompletion = jobject(a[0]); }
        return JValue(0);
    });
    j.method(kMP, "setOnErrorListener", "(Landroid/media/MediaPlayer$OnErrorListener;)V", [mpState](Jni& j, Ctx&, jobject self, const auto& a) {
        if (auto mp = mpState(j, self)) { std::lock_guard<std::mutex> lk(mp->mu); mp->onError = jobject(a[0]); }
        return JValue(0);
    });
    j.method(kMP, "setOnSeekCompleteListener", "(Landroid/media/MediaPlayer$OnSeekCompleteListener;)V", [mpState](Jni& j, Ctx&, jobject self, const auto& a) {
        if (auto mp = mpState(j, self)) { std::lock_guard<std::mutex> lk(mp->mu); mp->onSeekComplete = jobject(a[0]); }
        return JValue(0);
    });

    // android.media.SoundPool & SoundPool$Builder
    struct SoundPoolState {
        struct Sound { int id = 0; Audio::Pcm pcm; int rate = 44100; };
        struct Stream {
            uint32_t voice = 0;
            int soundId = 0;
            float left = 1.0f, right = 1.0f, rate = 1.0f;
            int loop = 0;
            int priority = 0;
            Audio::VoiceParams params() const {
                Audio::VoiceParams vp;
                vp.gain = 0.5f * (left + right);
                const float sum = left + right;
                vp.pan = sum > 0.0f ? std::clamp((right - left) / sum, -1.0f, 1.0f) : 0.0f;
                vp.pitch = std::clamp(rate, 0.5f, 2.0f);
                vp.loop = loop != 0;
                return vp;
            }
        };
        std::mutex mu;
        int nextSoundId = 1;
        int nextStreamId = 1;
        std::unordered_map<int, Sound> sounds;
        std::unordered_map<int, Stream> streams;
        jobject onLoadComplete = 0;
    };
    auto spState = [](Jni& j, jobject self) -> std::shared_ptr<SoundPoolState> {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        if (!o) return nullptr;
        auto* s = std::any_cast<std::shared_ptr<SoundPoolState>>(&o->host);
        return s ? *s : nullptr;
    };
    auto spStoreDecoded = [](Jni& j, Ctx& x, jobject self, SoundPoolState& sp, const std::vector<uint8_t>& bytes) -> int {
        if (bytes.empty()) return 0;
        Audio::DecodedAudio dec = Audio::decode(bytes.data(), bytes.size());
        if (dec.stereoPcm.empty()) return 0;
        int sid = 0;
        jobject listener = 0;
        {
            std::lock_guard<std::mutex> lk(sp.mu);
            sid = sp.nextSoundId++;
            SoundPoolState::Sound snd;
            snd.id = sid;
            snd.pcm = std::make_shared<std::vector<int16_t>>(std::move(dec.stereoPcm));
            snd.rate = dec.sampleRate > 0 ? dec.sampleRate : 44100;
            sp.sounds[sid] = std::move(snd);
            listener = sp.onLoadComplete;
        }
        if (listener) {
            const uint32_t mid = j.methodId("android/media/SoundPool$OnLoadCompleteListener", "onLoadComplete", "(Landroid/media/SoundPool;II)V", false);
            j.invoke(x, mid, listener, {self, uint32_t(sid), 0});
        }
        return sid;
    };
    const std::string kSP = "android/media/SoundPool";
    j.method(kSP, "<init>", "(III)V", [](Jni& j, Ctx&, jobject self, const auto&) {
        auto sp = std::make_shared<SoundPoolState>();
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) { o->host = sp; o->permanent = true; }
        return JValue(0);
    });
    j.method(kSP, "load", "(Ljava/lang/String;I)I", [spState, spStoreDecoded](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        std::string path = str(j, a[0]);
        std::string host = x.proc.hostPath(path);
        if (!fs::exists(host)) {
            const std::string asset = x.proc.fenced(x.proc.bundlePath() + "/assets/" + path);
            if (fs::exists(asset)) host = asset;
        }
        return JValue(spStoreDecoded(j, x, self, *sp, readHostBytes(host)));
    });
    j.method(kSP, "load", "(Landroid/content/Context;II)I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kSP, "load", "(Landroid/content/res/AssetFileDescriptor;I)I", [spState, spStoreDecoded](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        int rawFd = -1;
        int64_t len = -1;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* afd = j.get(jobject(a[0]))) {
                len = int64_t(afd->fields["hvm.length"]);
                if (JObject* f = j.get(jobject(afd->fields["hvm.fd"]))) rawFd = int(f->fields["descriptor"]);
            }
        }
        return JValue(spStoreDecoded(j, x, self, *sp, readFdBytes(rawFd, 0, len)));
    });
    j.method(kSP, "load", "(Ljava/io/FileDescriptor;JJI)I", [spState, spStoreDecoded](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        int rawFd = -1;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* f = j.get(jobject(a[0]))) rawFd = int(f->fields["descriptor"]);
        }
        return JValue(spStoreDecoded(j, x, self, *sp, readFdBytes(rawFd, int64_t(a[1]), int64_t(a[2]))));
    });
    j.method(kSP, "play", "(IFFIIF)I", [spState](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        const int soundId = int(int32_t(a[0]));
        const float left = std::clamp(asFloat(a[1]), 0.0f, 1.0f);
        const float right = std::clamp(asFloat(a[2]), 0.0f, 1.0f);
        const int priority = int(int32_t(a[3]));
        const int loop = int(int32_t(a[4]));
        const float rate = asFloat(a[5]);
        std::lock_guard<std::mutex> lk(sp->mu);
        auto it = sp->sounds.find(soundId);
        if (it == sp->sounds.end() || !it->second.pcm || it->second.pcm->empty()) return JValue(0);
        SoundPoolState::Stream st;
        st.soundId = soundId;
        st.left = left;
        st.right = right;
        st.priority = priority;
        st.loop = loop;
        st.rate = rate > 0.0f ? rate : 1.0f;
        st.voice = x.proc.mixer().play(it->second.pcm, it->second.rate, st.params(), 0.0, loop == 0);
        if (st.voice == 0) return JValue(0);
        const int streamId = sp->nextStreamId++;
        sp->streams[streamId] = st;
        return JValue(streamId);
    });
    j.method(kSP, "stop", "(I)V", [spState](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        std::lock_guard<std::mutex> lk(sp->mu);
        auto it = sp->streams.find(int(int32_t(a[0])));
        if (it != sp->streams.end()) {
            x.proc.mixer().stop(it->second.voice);
            x.proc.mixer().release(it->second.voice);
            sp->streams.erase(it);
        }
        return JValue(0);
    });
    j.method(kSP, "pause", "(I)V", [spState](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        std::lock_guard<std::mutex> lk(sp->mu);
        auto it = sp->streams.find(int(int32_t(a[0])));
        if (it != sp->streams.end()) x.proc.mixer().setPaused(it->second.voice, true);
        return JValue(0);
    });
    j.method(kSP, "resume", "(I)V", [spState](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        std::lock_guard<std::mutex> lk(sp->mu);
        auto it = sp->streams.find(int(int32_t(a[0])));
        if (it != sp->streams.end()) x.proc.mixer().setPaused(it->second.voice, false);
        return JValue(0);
    });
    j.method(kSP, "autoPause", "()V", [spState](Jni& j, Ctx& x, jobject self, const auto&) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        std::lock_guard<std::mutex> lk(sp->mu);
        for (const auto& [_, st] : sp->streams) x.proc.mixer().setPaused(st.voice, true);
        return JValue(0);
    });
    j.method(kSP, "autoResume", "()V", [spState](Jni& j, Ctx& x, jobject self, const auto&) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        std::lock_guard<std::mutex> lk(sp->mu);
        for (const auto& [_, st] : sp->streams) x.proc.mixer().setPaused(st.voice, false);
        return JValue(0);
    });
    j.method(kSP, "setVolume", "(IFF)V", [spState](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        std::lock_guard<std::mutex> lk(sp->mu);
        auto it = sp->streams.find(int(int32_t(a[0])));
        if (it != sp->streams.end()) {
            it->second.left = std::clamp(asFloat(a[1]), 0.0f, 1.0f);
            it->second.right = std::clamp(asFloat(a[2]), 0.0f, 1.0f);
            x.proc.mixer().setParams(it->second.voice, it->second.params());
        }
        return JValue(0);
    });
    j.method(kSP, "setRate", "(IF)V", [spState](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        std::lock_guard<std::mutex> lk(sp->mu);
        auto it = sp->streams.find(int(int32_t(a[0])));
        if (it != sp->streams.end()) {
            it->second.rate = asFloat(a[1]);
            x.proc.mixer().setParams(it->second.voice, it->second.params());
        }
        return JValue(0);
    });
    j.method(kSP, "setLoop", "(II)V", [spState](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        std::lock_guard<std::mutex> lk(sp->mu);
        auto it = sp->streams.find(int(int32_t(a[0])));
        if (it != sp->streams.end()) {
            it->second.loop = int(int32_t(a[1]));
            x.proc.mixer().setParams(it->second.voice, it->second.params());
        }
        return JValue(0);
    });
    j.method(kSP, "setPriority", "(II)V", [spState](Jni& j, Ctx&, jobject self, const auto& a) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        std::lock_guard<std::mutex> lk(sp->mu);
        auto it = sp->streams.find(int(int32_t(a[0])));
        if (it != sp->streams.end()) it->second.priority = int(int32_t(a[1]));
        return JValue(0);
    });
    j.method(kSP, "unload", "(I)Z", [spState](Jni& j, Ctx&, jobject self, const auto& a) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        std::lock_guard<std::mutex> lk(sp->mu);
        return JValue(sp->sounds.erase(int(int32_t(a[0]))) ? 1 : 0);
    });
    j.method(kSP, "release", "()V", [spState](Jni& j, Ctx& x, jobject self, const auto&) {
        auto sp = spState(j, self);
        if (!sp) return JValue(0);
        std::lock_guard<std::mutex> lk(sp->mu);
        for (const auto& [_, st] : sp->streams) {
            x.proc.mixer().stop(st.voice);
            x.proc.mixer().release(st.voice);
        }
        sp->streams.clear();
        sp->sounds.clear();
        return JValue(0);
    });
    j.method(kSP, "setOnLoadCompleteListener", "(Landroid/media/SoundPool$OnLoadCompleteListener;)V", [spState](Jni& j, Ctx&, jobject self, const auto& a) {
        if (auto sp = spState(j, self)) { std::lock_guard<std::mutex> lk(sp->mu); sp->onLoadComplete = jobject(a[0]); }
        return JValue(0);
    });
    const std::string kSPB = "android/media/SoundPool$Builder";
    j.method(kSPB, "<init>", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kSPB, "setMaxStreams", "(I)Landroid/media/SoundPool$Builder;", [](Jni&, Ctx&, jobject self, const auto&) { return JValue(self); });
    j.method(kSPB, "setAudioAttributes", "(Landroid/media/AudioAttributes;)Landroid/media/SoundPool$Builder;", [](Jni&, Ctx&, jobject self, const auto&) { return JValue(self); });
    j.method(kSPB, "build", "()Landroid/media/SoundPool;", [](Jni& j, Ctx&, jobject, const auto&) {
        const jobject pool = j.newObject("android/media/SoundPool");
        auto sp = std::make_shared<SoundPoolState>();
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(pool)) { o->host = sp; o->permanent = true; }
        return JValue(pool);
    });
}

} // namespace Hydrogen::Runtime::Android
