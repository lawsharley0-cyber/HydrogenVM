// What a player chooses on a game's page, seen from inside the game: the date ("Time machine"), the language, the iPad
// version, vibration, and how loud music and effects are. Next to each choice stands the same game without it, which has
// to see what it always saw.
#include "loader/Languages.hpp"
#include "runtime/Session.hpp"
#include "runtime/audio/Audio.hpp"
#include "runtime/android/Jni.hpp"
#include "runtime/android/SDLLaunch.hpp"
#include "runtime/foundation/Foundation.hpp"
#include "runtime/uikit/UIKit.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <vector>

using namespace Hydrogen;
using namespace Hydrogen::Runtime;
namespace fs = std::filesystem;

namespace {

using Check = std::function<void(bool, const char*)>;

struct Folder {
    fs::path path;
    explicit Folder(const char* name) : path(fs::temp_directory_path() / (std::string("hvm-player-settings-") + name)) {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~Folder() { std::error_code ec; fs::remove_all(path, ec); }
    void put(const std::string& name, const std::string& text) const {
        fs::create_directories((path / name).parent_path());
        std::ofstream(path / name, std::ios::binary) << text;
    }
    std::string str() const { return path.string(); }
};

// A game that is running, for as long as this lives.
struct Game {
    Process p;
    CPU::Cpu& cpu;
    Ctx x;
    ObjC::Runtime& r;
    explicit Game(ProcessConfig cfg) : p(quiet(std::move(cfg))), cpu(p.mainThread().cpu), x{p, cpu, p.mem()}, r(ObjC::rt(p)) {
        cpu.r[CPU::kSP] = p.heap().allocZeroed(65536) + 65536 - 256;
    }
    static ProcessConfig quiet(ProcessConfig cfg) {
        if (cfg.homePath.empty()) cfg.homePath = (fs::temp_directory_path() / "hvm-player-settings-home").string();
        cfg.log = [](LogLevel, const std::string&) {};
        return cfg;
    }
    uint32_t call(const char* symbol, std::initializer_list<uint32_t> args = {}) {
        return uint32_t(p.callGuest(cpu, p.lookupSymbol(symbol).value(), args));
    }
    double callDouble(const char* symbol) { return asDouble(p.callGuest(cpu, p.lookupSymbol(symbol).value(), {})); }
    uint32_t send(uint32_t obj, const char* sel, std::initializer_list<uint32_t> args = {}) { return uint32_t(r.send(cpu, obj, sel, args)); }
    uint32_t cls(const char* name) { return r.getClass(name); }
    uint32_t text(const std::string& s) { return Foundation::makeString(x, s); }
    std::string str(uint32_t s) { return s ? Foundation::utf8(x, s) : "(nil)"; }
    std::vector<std::string> list(uint32_t array) {
        std::vector<std::string> out;
        for (uint32_t i = 0, n = array ? send(array, "count") : 0; i < n; ++i) out.push_back(str(send(array, "objectAtIndex:", {i})));
        return out;
    }
    uint32_t array(std::initializer_list<const char*> items) {
        std::vector<ObjC::id> all;
        for (const char* s : items) all.push_back(text(s));
        return Foundation::makeArray(x, all);
    }
    static double asDouble(uint64_t bits) { double d; std::memcpy(&d, &bits, 8); return d; }

    // Android: a method of Java, as the game's code calls it.
    Android::JValue java(const char* cls, const char* name, const char* sig, Android::jobject self, std::vector<Android::JValue> args = {}) {
        auto& j = Android::jni(p);
        return j.invoke(x, j.methodId(cls, name, sig, false), self, args);
    }
    // The same from interpreted Java: a function of tests/android/java/player-settings.smali.
    Android::JValue interpreted(const char* name, const char* sig, std::vector<Android::JValue> args = {}) {
        auto& j = Android::jni(p);
        j.interpretsDex = true;
        const auto result = j.invoke(x, j.methodId("test/PlayerSettings", name, sig, true), j.classFor("test/PlayerSettings"), args);
        j.interpretsDex = false;
        return result;
    }
    std::string javaText(const char* cls, const char* name, Android::jobject self) {
        return Android::jni(p).string(Android::jobject(java(cls, name, "()Ljava/lang/String;", self)));
    }
};

ProcessConfig androidGame(const Folder& home) {
    fs::path dex = "tests/android/java/player-settings.dex";
    if (!fs::exists(dex)) dex = fs::path(__FILE__).parent_path().parent_path() / "android/java/player-settings.dex";
    fs::copy_file(dex, home.path / "classes.dex", fs::copy_options::overwrite_existing);
    ProcessConfig cfg;
    cfg.bundlePath = cfg.homePath = home.str();
    cfg.androidLib = home.str() + "/libgame.so";
    cfg.phoneMode = true;
    return cfg;
}

int64_t secondsNow() { return int64_t(std::time(nullptr)); }
bool near(double a, double b, double by = 5) { return std::abs(a - b) <= by; }

// ----------------------------------------------------------------------- language ---

void languageNames(const Check& check) {
    using namespace Loader;
    bool ok = true;
    const std::pair<const char*, const char*> folders[] = {
        {"German", "de"}, {"de", "de"}, {"de_DE", "de"}, {"de-AT", "de-AT"}, {"zh_CN", "zh-Hans"}, {"zh_TW", "zh-Hant"}, {"zh-Hant", "zh-Hant"},
        {"zh-Hant-HK", "zh-Hant"}, {"zh", "zh-Hans"}, {"Chinese", "zh-Hans"}, {"pt", "pt"}, {"pt-BR", "pt-BR"}, {"pt_PT", "pt-PT"}, {"English", "en"}, {"en-GB", "en-GB"},
        {"no", "nb"}, {"iw", "he"}, {"in", "id"}, {"Base", ""}, {"", ""}, {"Klingon", ""}, {"-", ""}};
    for (const auto& [folder, tag] : folders)
        if (languageTag(folder) != tag) { ok = false; std::printf("    %s.lproj is \"%s\", not \"%s\"\n", folder, languageTag(folder).c_str(), tag); }
    check(ok, "language: folder names from every iOS version map to one tag each, and Base is no language");

    const std::vector<std::string> offered = {"Base", "en", "German", "fr_CA", "pt", "zh_CN", "zh-Hant"};
    check(languageFor("de", offered) == "German" && languageFor("fr", offered) == "fr_CA" && languageFor("pt-PT", offered) == "pt" &&
          languageFor("zh-Hans", offered) == "zh_CN" && languageFor("zh-Hant", offered) == "zh-Hant" && languageFor("ja", offered).empty() &&
          languageFor("", offered).empty() && languageFor("es", {"es-MX", "es"}) == "es" && languageFor("es-MX", {"es", "es-MX"}) == "es-MX" &&
          languageFor("es-AR", {"es-MX", "es"}) == "es" && languageFor("es-CL", {"es-MX", "es-AR"}) == "es-MX",
          "language: the game's folder closest to the player's language wins");
    check(languageTag("es-419") == "es-419" && languageTag("es_419") == "es-419" && languageTag("es-4x9") == "es" && phoneLanguage("es-419").tag() == "es-419" &&
          phoneLanguage("es-419").identifier() == "es_419" && languageFor("es-419", {"es", "es-419"}) == "es-419" && languageFor("es", {"es-419", "es"}) == "es",
          "language: Spanish for Latin America, whose region is a number, is one of its own");

    const PhoneLanguage usual = phoneLanguage(""), de = phoneLanguage("de"), swiss = phoneLanguage("de-CH"), tw = phoneLanguage("zh-Hant"), he = phoneLanguage("he");
    check(usual.tag() == "en" && usual.identifier() == "en_US" && usual.language3 == "eng" && usual.region3 == "USA" &&
          phoneLanguage("Klingon").identifier() == "en_US" && de.tag() == "de" && de.identifier() == "de_DE" && de.language3 == "deu" && de.region3 == "DEU" &&
          swiss.tag() == "de-CH" && swiss.identifier() == "de_CH" && swiss.region3 == "CHE" && tw.tag() == "zh-Hant" && tw.identifier() == "zh_TW" &&
          he.language == "he" && he.androidLanguage() == "iw" && phoneLanguage("id").androidLanguage() == "in",
          "language: a phone set to it answers its region and three-letter codes too, and English without a choice");

    Folder game("languages");
    game.put("en.lproj/Localizable.strings", "\"a\" = \"a\";");
    game.put("German.lproj/Localizable.strings", "\"a\" = \"a\";");
    game.put("zh_CN.lproj/Localizable.strings", "\"a\" = \"a\";");
    game.put("Base.lproj/Main.nib", "x");
    fs::create_directories(game.path / "fr.lproj");
    game.put("es.lproj", "a file, not a folder");
    auto info = Plist::Value::makeDict();
    auto listed = Plist::Value::makeArray();
    for (const char* s : {"ja", "de"}) listed->array.push_back(Plist::Value::makeString(s));
    info->set("CFBundleLocalizations", listed);
    check(gameLanguages(game.str(), info.get()) == std::vector<std::string>{"en", "de", "ja", "zh-Hans"} &&
          gameLanguages(game.str(), nullptr) == std::vector<std::string>{"en", "de", "zh-Hans"} && gameLanguages(game.str() + "/missing", nullptr).empty(),
          "language: a game's page lists what the game really has, English first and nothing twice");
}

void languageInIOSGame(const Check& check) {
    Folder game("ios-language");
    game.put("en.lproj/Localizable.strings", "\"play\" = \"Play\";\n\"only english\" = \"yes\";");
    game.put("German.lproj/Localizable.strings", "\"play\" = \"Spielen\";");
    game.put("en.lproj/title.txt", "english title");
    game.put("German.lproj/title.txt", "german title");
    game.put("en.lproj/credits.txt", "english only");
    const auto play = [](Game& g) {
        const auto bundle = g.send(g.cls("NSBundle"), "mainBundle");
        return g.str(g.send(bundle, "localizedStringForKey:value:table:", {g.text("play"), 0, 0}));
    };
    const auto file = [](Game& g, const char* name) {
        const auto bundle = g.send(g.cls("NSBundle"), "mainBundle");
        const auto path = g.send(bundle, "pathForResource:ofType:", {g.text(name), g.text("txt")});
        return path ? fs::path(g.str(path)).parent_path().filename().string() : "";
    };
    const auto current = [](Game& g, const char* key) {
        return g.str(g.send(g.send(g.cls("NSLocale"), "currentLocale"), "objectForKey:", {g.text(key)}));
    };
    const auto languages = [](Game& g) { return g.list(g.send(g.cls("NSLocale"), "preferredLanguages")); };
    const auto defaults = [](Game& g, const char* key) { return g.send(g.send(g.cls("NSUserDefaults"), "standardUserDefaults"), "objectForKey:", {g.text(key)}); };
    const auto preferred = [](Game& g, uint32_t names) { return g.list(g.send(g.cls("NSBundle"), "preferredLocalizationsFromArray:", {names})); };

    ProcessConfig cfg;
    cfg.bundlePath = game.str();
    {
        Game g(cfg);
        check(play(g) == "Play" && file(g, "title") == "en.lproj" && languages(g) == std::vector<std::string>{"en"} &&
              g.str(g.send(g.send(g.cls("NSLocale"), "currentLocale"), "localeIdentifier")) == "en_US" &&
              g.list(defaults(g, "AppleLanguages")) == std::vector<std::string>{"en"} && g.str(defaults(g, "AppleLocale")) == "en_US" &&
              current(g, "NSLocaleCountryCode") == "US" && preferred(g, g.array({"fr", "English"})) == std::vector<std::string>{"English"},
              "language: without a choice an iPhone game runs in English, as before");
    }
    cfg.language = "de";
    {
        Game g(cfg);
        check(play(g) == "Spielen" && file(g, "title") == "German.lproj" &&
              g.list(g.send(g.send(g.cls("NSBundle"), "mainBundle"), "preferredLocalizations")) == std::vector<std::string>{"German"},
              "language: an iPhone game with a German translation shows it to a player who chose German");
        check(file(g, "credits") == "en.lproj", "language: what the translation leaves out still comes from the English part");
        check(languages(g) == std::vector<std::string>{"de", "en"} && g.str(g.send(g.send(g.cls("NSLocale"), "currentLocale"), "localeIdentifier")) == "de_DE" &&
              g.list(defaults(g, "AppleLanguages")) == std::vector<std::string>{"de", "en"} && g.str(defaults(g, "AppleLocale")) == "de_DE" &&
              current(g, "NSLocaleLanguageCode") == "de" && current(g, "NSLocaleCountryCode") == "DE" &&
              g.str(g.call("_CFLocaleGetIdentifier", {g.call("_CFLocaleCopyCurrent")})) == "de_DE" &&
              g.list(g.call("_CFLocaleCopyPreferredLanguages")) == std::vector<std::string>{"de", "en"},
              "language: every way a game asks for the phone's language and region gives the player's");
        check(preferred(g, g.array({"en", "fr", "de"})) == std::vector<std::string>{"de"} && preferred(g, g.array({"fr", "en"})) == std::vector<std::string>{"en"} &&
              preferred(g, g.array({"fr", "ja"})) == std::vector<std::string>{"fr"} &&
              g.list(g.call("_CFBundleCopyPreferredLocalizationsFromArray", {g.array({"en", "de"})})) == std::vector<std::string>{"de"},
              "language: of a game's own list of languages the player's is picked, then English, then the first");
        const auto numbers = current(g, "NSLocaleDecimalSeparator");
        check(numbers == ".", "language: numbers keep the point, which is what the number formatter writes");
    }
    cfg.language = "ja";
    {
        Game g(cfg);
        check(play(g) == "Play" && file(g, "title") == "en.lproj", "language: a game without the player's language stays in English");
    }

    // A game made elsewhere: no English in it at all.
    Folder french("french-game");
    french.put("fr.lproj/Localizable.strings", "\"play\" = \"Jouer\";");
    french.put("fr.lproj/title.txt", "titre");
    french.put("it.lproj/Localizable.strings", "\"play\" = \"Gioca\";");
    cfg.bundlePath = french.str();
    cfg.language = "it";
    {
        Game g(cfg);
        check(play(g) == "Gioca" && file(g, "title") == "fr.lproj", "language: a half translated game finds the rest where it found it before");
    }

    // A bundle inside the game, with other folder names than the game's, and with a language the game doesn't have.
    game.put("Parts.bundle/de.lproj/Localizable.strings", "\"play\" = \"Los\";");
    game.put("Parts.bundle/en.lproj/Localizable.strings", "\"play\" = \"Go\";");
    game.put("Parts.bundle/en.lproj/title.txt", "go");
    game.put("Parts.bundle/de.lproj/title.txt", "los");
    game.put("Few.bundle/en.lproj/Localizable.strings", "\"play\" = \"Only English\";");
    cfg.bundlePath = game.str();
    const auto inside = [&](const char* language, const char* name) {
        cfg.language = language;
        Game g(cfg);
        const auto bundle = g.send(g.cls("NSBundle"), "bundleWithPath:", {g.text(g.p.guestPath(game.str() + "/" + name))});
        const auto path = g.send(bundle, "pathForResource:ofType:", {g.text("title"), g.text("txt")});
        const auto chosen = g.list(g.send(bundle, "preferredLocalizations"));
        return g.str(g.send(bundle, "localizedStringForKey:value:table:", {g.text("play"), 0, 0})) + " " +
               (path ? fs::path(g.str(path)).parent_path().filename().string() : "none") + " " + (chosen.empty() ? "none" : chosen[0]) + ", " + play(g);
    };
    check(inside("de", "Parts.bundle") == "Los de.lproj de, Spielen" && inside("de", "Few.bundle") == "Only English none en, Spielen" &&
          inside("", "Parts.bundle") == "Go en.lproj en, Play",
          "language: a bundle inside the game answers in the player's language too, by its own names for it");
}

void namedLocales(const Check& check) {
    ProcessConfig cfg;
    cfg.language = "de";
    Game g(cfg);
    const auto named = [&](const char* identifier) {
        return g.send(g.send(g.cls("NSLocale"), "alloc"), "initWithLocaleIdentifier:", {g.text(identifier)});
    };
    const auto value = [&](uint32_t locale, const char* key) { return g.str(g.send(locale, "objectForKey:", {g.text(key)})); };
    const auto canada = named("fr_CA"), taiwan = named("zh_Hant_TW"), plain = named("ja");
    check(g.str(g.send(canada, "localeIdentifier")) == "fr_CA" && value(canada, "NSLocaleLanguageCode") == "fr" && value(canada, "NSLocaleCountryCode") == "CA" &&
          value(taiwan, "NSLocaleScriptCode") == "Hant" && value(taiwan, "NSLocaleCountryCode") == "TW" && value(plain, "NSLocaleLanguageCode") == "ja" &&
          !g.send(plain, "objectForKey:", {g.text("NSLocaleCountryCode")}),
          "locale: one made from an identifier answers for that identifier, not for the phone");
    const auto system = g.send(g.cls("NSLocale"), "systemLocale"), conv = g.send(g.cls("NSLocale"), "localeWithLocaleIdentifier:", {g.text("en_GB")});
    check(g.str(g.send(system, "localeIdentifier")) == "en_US" && g.str(g.send(conv, "localeIdentifier")) == "en_GB" &&
          g.str(g.send(g.send(g.cls("NSLocale"), "currentLocale"), "localeIdentifier")) == "de_DE" &&
          g.str(g.call("_CFLocaleGetIdentifier", {g.call("_CFLocaleCreate", {0, g.text("fr_FR")})})) == "fr_FR",
          "locale: the system's stays the same on every phone, and the C functions agree");
}

// "Boot into Android": what a game puts in the status bar waits in a file for Android's home screen (Notices.java reads it).
void noticesOfAndroidGame(const Check& check) {
    Folder home("android-notices");
    ProcessConfig cfg = androidGame(home);
    cfg.androidNotices = home.str() + "/phone/data/system/notifications.txt";
    fs::create_directories(fs::path(cfg.androidNotices).parent_path());
    std::ofstream(cfg.androidNotices) << "other.game\t-\t7\t1\t0\t0\t0\t16\t-\t=Hi\t-\t0\t0\t-\n";
    Game g(cfg);
    auto& j = Android::jni(g.p);
    const auto text = [&](const char* s) { return Android::JValue(j.newString(s)); };
    const auto lines = [&] {
        std::ifstream in(cfg.androidNotices);
        std::vector<std::string> out;
        for (std::string line; std::getline(in, line);) out.push_back(line);
        return out;
    };
    const char *kN = "android/app/Notification", *kB = "android/app/Notification$Builder", *kM = "android/app/NotificationManager";
    const std::string b = std::string(")L") + kB + ";";
    const auto manager = Android::jobject(g.java("android/content/Context", "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;", j.newObject("android/app/Activity"), {text("notification")}));
    const auto builder = j.newObject(kB);
    g.java(kB, "<init>", "(Landroid/content/Context;)V", builder, {0});
    g.java(kB, "setContentTitle", ("(Ljava/lang/CharSequence;" + b).c_str(), builder, {text("Energy is full")});
    g.java(kB, "setContentText", ("(Ljava/lang/CharSequence;" + b).c_str(), builder, {text("100% \xc3\xbc\tnow")});
    g.java(kB, "setSmallIcon", ("(I" + b).c_str(), builder, {0x7f020001});
    g.java(kB, "setWhen", ("(J" + b).c_str(), builder, {1234567890123});
    g.java(kB, "setAutoCancel", ("(Z" + b).c_str(), builder, {1});
    const auto made = g.java(kB, "build", "()Landroid/app/Notification;", builder);
    g.java(kM, "notify", "(ILandroid/app/Notification;)V", manager, {3, made});
    const auto* info = g.p.infoPlist();
    const std::string own = info ? info->getString("CFBundleIdentifier", "app") : "app";
    auto now = lines();
    check(now.size() == 2 && now[0].starts_with("other.game\t") && now[1] == own + "\t-\t3\t1234567890123\t2130837505\t0\t0\t16\t-\t=Energy%20is%20full\t=100%25%20%C3%BC%09now\t0\t0\t-",
          "notifications: an Android game's own one is kept for Android's status bar, beside those of other games");
    {
        const auto form = [&](const char* name, int n) {
            const auto rules = g.java("libcore/icu/NativePluralRules", "forLocaleImpl", "(Ljava/lang/String;)I", 0, {text(name)});
            return int(uint32_t(g.java("libcore/icu/NativePluralRules", "quantityForIntImpl", "(II)I", 0, {rules, uint32_t(n)})));
        };
        enum { Zero, One, Two, Few, Many, Other };
        check(form("en_US", 1) == One && form("en_US", 0) == Other && form("ru_RU", 21) == One && form("ru_RU", 3) == Few && form("ru_RU", 12) == Many && form("ja_JP", 1) == Other &&
              form("fr_FR", 0) == One && form("ar_EG", 103) == Few && form("ar_EG", 100) == Other && form("cs_CZ", 4) == Few && form("pl_PL", 22) == Few && form("pl_PL", 5) == Many,
              "plurals: the form that a number takes in a language, for Android's own words and a game's");
    }
    const auto old = j.newObject(kN);   // as games from before Android 3 do it
    g.java(kN, "<init>", "(ILjava/lang/CharSequence;J)V", old, {5, text("Come back"), 9});
    g.java(kN, "setLatestEventInfo", "(Landroid/content/Context;Ljava/lang/CharSequence;Ljava/lang/CharSequence;Landroid/app/PendingIntent;)V", old, {0, text("Farm"), text("Ripe"), 0});
    g.java(kM, "notify", "(ILandroid/app/Notification;)V", manager, {3, old});
    now = lines();
    const bool replaced = now.size() == 2 && now[1] == own + "\t-\t3\t9\t5\t0\t0\t0\t=Come%20back\t=Farm\t=Ripe\t0\t0\t-";
    g.java(kM, "notify", "(Ljava/lang/String;ILandroid/app/Notification;)V", manager, {text("tag"), 3, old});
    g.java(kM, "cancel", "(I)V", manager, {3});
    now = lines();
    const bool one = now.size() == 2 && now[1].starts_with(own + "\t=tag\t3\t");
    g.java(kM, "cancelAll", "()V", manager);
    check(replaced && one && lines().size() == 1, "notifications: the same number replaces one, and a game takes away only its own");
}

void languageInAndroidGame(const Check& check) {
    Folder home("android-language");
    const auto phone = [&](const char* language, const char* expected) {
        ProcessConfig cfg = androidGame(home);
        cfg.language = language;
        Game g(cfg);
        const char* kLocale = "java/util/Locale";
        const auto own = Android::jobject(g.java(kLocale, "getDefault", "()Ljava/util/Locale;", Android::jni(g.p).classFor(kLocale)));
        const uint32_t out = g.p.heap().allocZeroed(8);
        g.call("android:AConfiguration_getLanguage", {0, out});
        g.call("android:AConfiguration_getCountry", {0, out + 2});
        const std::string native = {char(g.p.mem().read<uint8_t>(out)), char(g.p.mem().read<uint8_t>(out + 1)), '_',
                                    char(g.p.mem().read<uint8_t>(out + 2)), char(g.p.mem().read<uint8_t>(out + 3))};
        const std::string answers = g.javaText(kLocale, "getLanguage", own) + " " + g.javaText(kLocale, "getCountry", own) + " " + g.javaText(kLocale, "toString", own) + " " +
                                    g.javaText(kLocale, "getISO3Language", own) + " " + g.javaText(kLocale, "getISO3Country", own) + " " + native + " " +
                                    Android::jni(g.p).string(Android::jobject(g.interpreted("language", "()Ljava/lang/String;")));
        if (answers != expected) std::printf("    \"%s\": %s\n", language, answers.c_str());
        return answers == expected;
    };
    check(phone("", "en US en_US eng USA en_US en_US"), "language: without a choice an Android game runs in English, as before");
    check(phone("de", "de DE de_DE deu DEU de_DE de_DE") && phone("pt-BR", "pt BR pt_BR por BRA pt_BR pt_BR") &&
          phone("he", "iw IL iw_IL heb ISR iw_IL iw_IL"),
          "language: Java, interpreted Java and native code of an Android game see the player's language, with Java's old names");
}

// --------------------------------------------------------------------------- date ---

void timeMachine(const Check& check) {
    constexpr int64_t kTwelveYears = 12 * 365 * 86400;
    const auto clocks = [](Game& g) {   // every clock with a date a game can read, in seconds since 1970
        std::vector<double> all;
        const uint32_t out = g.p.heap().allocZeroed(32);
        auto& mem = g.p.mem();
        all.push_back(g.call("_time", {0}));
        g.call("_gettimeofday", {out, 0});
        all.push_back(mem.read<uint32_t>(out));
        all.push_back(g.callDouble("_CFAbsoluteTimeGetCurrent") + 978307200.0);
        const auto date = g.send(g.cls("NSDate"), "date");
        all.push_back(Game::asDouble(g.r.send(g.cpu, date, "timeIntervalSince1970")));
        return all;
    };
    const auto all = [](const std::vector<double>& values, double expected) {
        for (double v : values) if (!near(v, expected)) return false;
        return !values.empty();
    };
    {
        Game g{ProcessConfig{}};
        check(all(clocks(g), double(secondsNow())), "time machine: without a choice every clock shows today");
    }
    ProcessConfig cfg;
    cfg.clockShiftSeconds = -kTwelveYears;
    {
        Game g(cfg);
        check(all(clocks(g), double(secondsNow() - kTwelveYears)), "time machine: every clock of an iPhone game shows the player's date");
        const auto before = g.call("_mach_absolute_time");
        check(before != 0 && near(double(guestWallShiftNs()) / 1e9, double(-kTwelveYears), 0.001), "time machine: only the date moves");
    }
    check(near(double(guestWallNowNs()) / 1e9, double(secondsNow())), "time machine: the next game is back in today");
    {
        // The recording can't be written, because a folder has its name: the game doesn't start.
        Folder broken("date-broken");
        ProcessConfig none = cfg;
        none.homePath = broken.str();
        none.recordPath = broken.str() + "/Library";
        bool failed = false;
        try { Game g(none); } catch (const std::exception&) { failed = true; }
        check(failed && guestWallShiftNs() == 0, "time machine: also after a game that couldn't start");
    }

    // The day that `hvm run --date` is given.
    {
        std::tm noon{};
        noon.tm_year = 126; noon.tm_mon = 6; noon.tm_mday = 15; noon.tm_hour = 12; noon.tm_min = 30; noon.tm_isdst = -1;
        const int64_t now = int64_t(std::mktime(&noon));
        const auto lands = [&](const char* day) -> std::string {
            const auto away = secondsToDay(day, now);
            if (!away) return "none";
            const std::time_t then = std::time_t(now + *away);
            char text[32];
            std::strftime(text, sizeof text, "%Y-%m-%d %H:%M", ::localtime(&then));
            return text;
        };
        check(lands("2011-12-24") == "2011-12-24 12:30" && lands("2012-02-29") == "2012-02-29 12:30" && lands("2011-12-24T18:00") == "2011-12-24 18:00" && lands("2026-07-15") == "2026-07-15 12:30",
              "time machine: a day is found, at the time that it is now or the one that is asked for");
        bool none = true;
        for (const char* bad : {"", "2011", "2011-12", "2011-12-24x", "2011-12-24T18", "2011-12-24T18:00:00", "2011-12-24 18:00", "2011-02-30", "2011-13-01", "2011-00-10", "2011-12-24T24:00",
                                "2011-12-24T12:60", "9999-01-01", "0001-01-01", "1700-01-01", "christmas"})
            if (lands(bad) != "none") { none = false; std::printf("    \"%s\" is taken as %s\n", bad, lands(bad).c_str()); }
        check(none, "time machine: a day that doesn't exist, or that the clock can't show, is none");
    }

    Folder home("android-date");
    ProcessConfig android = androidGame(home);
    android.clockShiftSeconds = -kTwelveYears;
    {
        Game g(android);
        const double java = double(int64_t(g.java("java/lang/System", "currentTimeMillis", "()J", 0))) / 1000;
        const double interpreted = double(int64_t(g.interpreted("now", "()J"))) / 1000;
        const auto date = Android::jni(g.p).newObject("java/util/Date");
        g.java("java/util/Date", "<init>", "()V", date);
        const double today = double(int64_t(g.java("java/util/Date", "getTime", "()J", date))) / 1000;
        const uint32_t out = g.p.heap().allocZeroed(32);
        g.call("android:clock_gettime", {0, out});
        check(near(java, double(secondsNow() - kTwelveYears)) && near(interpreted, double(secondsNow() - kTwelveYears)) &&
              near(today, double(secondsNow() - kTwelveYears)) && near(g.p.mem().read<uint32_t>(out), double(secondsNow() - kTwelveYears)),
              "time machine: Java, interpreted Java and native code of an Android game show the player's date");

        // A timer set to a point in time: a quarter of a second from now, by the game's own clock.
        auto& mem = g.p.mem();
        const int64_t due = guestWallNowNs() + 250'000'000;
        mem.write<uint32_t>(out + 8, 0);
        mem.write<uint32_t>(out + 12, 0);
        mem.write<uint32_t>(out + 16, uint32_t(due / 1'000'000'000));
        mem.write<uint32_t>(out + 20, uint32_t(due % 1'000'000'000));
        const auto fd = g.call("android:timerfd_create", {0, 0});
        const bool set = int32_t(fd) >= 0 && g.call("android:timerfd_settime", {fd, 1, out + 8, 0}) == 0;
        mem.write<uint32_t>(out + 24, 0);
        const bool waiting = set && g.call("android:timerfd_gettime", {fd, out + 8}) == 0 && mem.read<uint32_t>(out + 16) == 0 &&
                             mem.read<uint32_t>(out + 20) > 0 && mem.read<uint32_t>(out + 20) <= 250'000'000;
        check(waiting, "time machine: an Android timer set to a time of day goes off then, not years later");
        if (int32_t(fd) >= 0) g.call("android:close", {fd});
    }

    // A recorded session brings its own date along; the choice on the game's page doesn't get in its way.
    Folder rec("date-recording");
    const std::string file = rec.str() + "/session.hvmrec";
    {
        ProcessConfig recorded = cfg;
        recorded.recordPath = file;
        Game g(recorded);
    }
    {
        ProcessConfig again;
        again.replayPath = file;
        again.clockShiftSeconds = 3600 * 24 * 365;
        Game g(again);
        check(all(clocks(g), double(secondsNow() - kTwelveYears)), "time machine: a recording notes the game's date, and its replay shows that one");
    }
    {
        // One from before recordings noted a date.
        const std::string old = rec.str() + "/old.hvmrec";
        std::ofstream(old) << "HVMREC 1 seed=0000000000000001 app=old\n";
        ProcessConfig again;
        again.replayPath = old;
        again.clockShiftSeconds = 3600 * 24 * 365;
        Game g(again);
        check(all(clocks(g), double(secondsNow())), "time machine: the replay of an old recording without a date isn't moved by the choice either");
    }
    check(near(double(guestWallNowNs()) / 1e9, double(secondsNow())), "time machine: today again after a replay");
}

void summerAndWinterTime(const Check& check) {
    const char* old = std::getenv("TZ");
    const std::optional<std::string> before = old ? std::optional<std::string>(old) : std::nullopt;
    ::setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);   // Berlin's rule, spelled out: no time zone files needed
    ::tzset();
    const auto offsets = [](Game& g) {
        const auto zone = g.send(g.cls("NSTimeZone"), "localTimeZone");
        const auto at = [&](double since1970) {
            const auto date = Foundation::makeDate(g.x, since1970 - 978307200.0);
            return std::to_string(int32_t(g.send(zone, "secondsFromGMTForDate:", {date}))) + (g.send(zone, "isDaylightSavingTimeForDate:", {date}) & 0xFF ? "s " : "w ") +
                   g.str(g.send(zone, "abbreviationForDate:", {date}));
        };
        return at(1310000000) + ", " + at(1325000000);   // 7 July and 27 December 2011
    };
    const auto today = [](Game& g) {
        const auto zone = g.send(g.cls("NSTimeZone"), "localTimeZone");
        return std::to_string(int32_t(g.send(zone, "secondsFromGMT"))) + (g.send(zone, "isDaylightSavingTime") & 0xFF ? "s " : "w ") + g.str(g.send(zone, "abbreviation"));
    };
    {
        Game g{ProcessConfig{}};
        const std::string both = offsets(g);
        if (both != "7200s CEST, 3600w CET") std::printf("    %s\n", both.c_str());
        check(both == "7200s CEST, 3600w CET", "time zone: a date in July has summer time, one in December doesn't, whatever today is");
    }
    const auto on = [&](int64_t since1970) {
        ProcessConfig cfg;
        cfg.clockShiftSeconds = since1970 - secondsNow();
        Game g(cfg);
        return today(g);
    };
    check(on(1310000000) == "7200s CEST" && on(1325000000) == "3600w CET", "time machine: the phone's time zone follows the player's date");
    if (before) ::setenv("TZ", before->c_str(), 1); else ::unsetenv("TZ");
    ::tzset();
}

// ------------------------------------------------------------------- iPad version ---

Plist::ValuePtr madeFor(std::initializer_list<int> families) {
    auto info = Plist::Value::makeDict();
    auto family = Plist::Value::makeArray();
    for (int f : families) family->array.push_back(Plist::Value::makeInt(f));
    info->set("UIDeviceFamily", family);
    return info;
}

void iPadVersion(const Check& check) {
    Folder game("universal");
    game.put("menu.txt", "plain");
    game.put("menu~iphone.txt", "phone");
    game.put("menu~ipad.txt", "tablet");
    game.put("only~ipad.txt", "tablet");
    const auto look = [&](std::initializer_list<int> families, bool wanted) {
        ProcessConfig cfg;
        cfg.bundlePath = game.str();
        cfg.tabletVersion = wanted;
        Game g(cfg);
        g.p.setInfoPlist(madeFor(families));
        const auto device = g.send(g.cls("UIDevice"), "currentDevice");
        const uint32_t out = g.p.heap().allocZeroed(64);
        const auto sysctl = [&](const char* name) {
            const uint32_t key = g.p.heap().allocZeroed(32);
            g.p.mem().copyIn(key, name, std::strlen(name) + 1);
            g.p.mem().write<uint32_t>(out, 32);
            return g.call("_sysctlbyname", {key, out + 4, out, 0, 0}) == 0 ? g.p.readCString(out + 4) : std::string("(none)");
        };
        const auto path = g.send(g.send(g.cls("NSBundle"), "mainBundle"), "pathForResource:ofType:", {g.text("menu"), g.text("txt")});
        return g.str(g.send(device, "model")) + " " + std::to_string(g.send(device, "userInterfaceIdiom")) + " " + sysctl("hw.machine") + " " + sysctl("hw.model") + " " +
               fs::path(g.str(path)).filename().string();
    };
    const std::string phone = "iPhone 0 iPhone5,2 N41AP menu~iphone.txt", tablet = "iPad 1 iPad2,1 K93AP menu~ipad.txt";
    check(look({1, 2}, false) == phone && look({1}, false) == phone && look({}, false) == phone, "iPad version: without a choice a game for both runs as on an iPhone, as before");
    check(look({1, 2}, true) == tablet, "iPad version: a game for both runs as on an iPad when the player wants it, with its iPad files");
    check(look({1}, true) == phone && look({}, true) == phone, "iPad version: a game made for the iPhone alone stays one");
    check(look({2}, false) == tablet, "iPad version: a game made for the iPad alone finds its iPad files too");
}

// ---------------------------------------------------------------------- vibration ---

std::string words(const std::vector<Vibration>& all) {
    std::string out;
    for (const Vibration& v : all) {
        out += v.classic ? "buzz" : v.pattern.empty() ? "stop" : "pattern";
        for (uint32_t ms : v.pattern) out += " " + std::to_string(ms);
        if (v.repeatFrom >= 0) out += " again from " + std::to_string(v.repeatFrom);
        out += "; ";
    }
    return out;
}

// A tenth of a second of silence at 8 kHz, one channel.
std::string shortWav() {
    const std::string samples(1600, '\0');
    std::string wav;
    const auto text = [&](const char* s) { wav += s; };
    const auto number = [&](uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) wav += char(v >> (8 * i)); };
    text("RIFF"); number(uint32_t(36 + samples.size()), 4); text("WAVEfmt ");
    number(16, 4); number(1, 2); number(1, 2); number(8000, 4); number(16000, 4); number(2, 2); number(16, 2);
    text("data"); number(uint32_t(samples.size()), 4);
    return wav + samples;
}

void vibrationInIOSGame(const Check& check) {
    Folder home("ios-vibration");
    home.put("click.wav", shortWav());
    constexpr uint32_t kVibrate = 4095;   // kSystemSoundID_Vibrate, as games write it
    std::vector<Vibration> felt;
    ProcessConfig cfg;
    cfg.homePath = home.str();
    cfg.vibrate = [&](const Vibration& v) { felt.push_back(v); };
    const auto sound = [&](Game& g) {
        const uint32_t out = g.p.heap().allocZeroed(4);
        g.call("_AudioServicesCreateSystemSoundID", {Foundation::makeFileURL(g.x, home.str() + "/click.wav"), out});
        return g.p.mem().read<uint32_t>(out);
    };
    {
        Game g(cfg);
        g.call("_AudioServicesPlaySystemSound", {kVibrate});
        g.call("_AudioServicesPlayAlertSound", {kVibrate});
        check(words(felt) == "buzz; buzz; ", "vibration: an iPhone game's vibrate sound buzzes, once each time");
        felt.clear();
        const uint32_t click = sound(g);
        g.call("_AudioServicesPlaySystemSound", {click});
        g.call("_AudioServicesPlaySystemSound", {12345});
        g.call("_AudioServicesPlayAlertSound", {12345});
        check(click && felt.empty(), "vibration: other sounds stay sounds, and one that doesn't exist does nothing");
        g.call("_AudioServicesPlayAlertSound", {click});
        check(words(felt) == "buzz; ", "vibration: an alert is a sound with a buzz, as on an iPhone");
        const uint32_t made = g.p.heap().allocZeroed(4);
        bool reserved = false;
        for (uint32_t i = 0; i < kVibrate + 5; ++i) {
            g.call("_AudioServicesCreateSystemSoundID", {0, made});
            reserved |= g.p.mem().read<uint32_t>(made) == kVibrate;
        }
        check(!reserved && g.p.mem().read<uint32_t>(made) > kVibrate, "vibration: no sound of the game gets the number of the buzz, however many it makes");

        // A game that buzzes again and again starts the next one when this one is over.
        int ended = 0;
        const uint32_t done = g.p.defineFunction("test_vibration_done", [&](Ctx& x) { ended += x.cpu.r[0] == kVibrate && x.cpu.r[1] == 77; });
        const auto wait = [&](double seconds) {
            uint32_t words[2];
            std::memcpy(words, &seconds, 8);
            g.call("_CFRunLoopRunInMode", {g.p.mem().read<uint32_t>(*g.p.lookupSymbol("_kCFRunLoopDefaultMode")), words[0], words[1], 0});
        };
        g.call("_AudioServicesAddSystemSoundCompletion", {kVibrate, 0, 0, done, 77});
        g.call("_AudioServicesPlaySystemSound", {kVibrate});
        wait(0.15);
        const int early = ended;
        wait(0.6);
        check(early == 0 && ended == 1, "vibration: the game hears that a buzz is over after about as long as one takes");
    }
    felt.clear();
    cfg.vibrate = nullptr;
    Game still(cfg);
    still.call("_AudioServicesPlaySystemSound", {kVibrate});
    still.call("_AudioServicesPlayAlertSound", {sound(still)});
    check(felt.empty(), "vibration: switched off, nothing buzzes and nothing breaks");
}

void vibrationInAndroidGame(const Check& check) {
    Folder home("android-vibration");
    std::vector<Vibration> felt;
    ProcessConfig cfg = androidGame(home);
    cfg.vibrate = [&](const Vibration& v) { felt.push_back(v); };
    const char* kMotor = "android/os/Vibrator";
    const auto pattern = [](Game& g, const std::vector<int64_t>& times) {
        auto& j = Android::jni(g.p);
        const auto array = j.newArray('J', uint32_t(times.size()));
        std::memcpy(j.get(array)->data.data(), times.data(), times.size() * 8);
        return Android::JValue(array);
    };
    {
        Game g(cfg);
        const auto motor = Android::jni(g.p).newObject(kMotor);
        const auto once = [&](int64_t ms) { g.java(kMotor, "vibrate", "(J)V", motor, {Android::JValue(ms)}); };
        check(g.java(kMotor, "hasVibrator", "()Z", motor) == 1, "vibration: an Android game sees that the phone can vibrate");
        once(35); once(0); once(-5); once(5'000'000'000);
        check(words(felt) == "pattern 0 35; pattern 0 60000; ", "vibration: an Android game's buzz lasts as long as it asks for, within reason");
        felt.clear();
        g.java(kMotor, "vibrate", "([JI)V", motor, {pattern(g, {0, 100, 50, 200}), Android::JValue(uint32_t(-1))});
        g.java(kMotor, "vibrate", "([JI)V", motor, {pattern(g, {10, 100, 50}), 1});
        g.java(kMotor, "cancel", "()V", motor);
        check(words(felt) == "pattern 0 100 50 200; pattern 10 100 50 again from 1; stop; ", "vibration: patterns play once or until the game stops them");
        felt.clear();
        g.java(kMotor, "vibrate", "([JI)V", motor, {pattern(g, {}), 0});
        g.java(kMotor, "vibrate", "([JI)V", motor, {pattern(g, {500}), 0});
        g.java(kMotor, "vibrate", "([JI)V", motor, {pattern(g, {500, 0, 500}), 0});
        g.java(kMotor, "vibrate", "([JI)V", motor, {0, 0});
        g.java(kMotor, "vibrate", "([JI)V", motor, {pattern(g, {-3, 20}), 9});
        check(words(felt) == "stop; stop; pattern 0 20; ", "vibration: a pattern of pauses is silence, and a place to repeat from that doesn't exist is none");
        felt.clear();
        g.java(kMotor, "vibrate", "([JI)V", motor, {pattern(g, {0, 0, 0}), 0});
        check(felt.empty(), "vibration: a pattern without any length leaves what buzzes alone, as on Android");
        felt.clear();
        g.interpreted("vibrate", "(Landroid/os/Vibrator;[JI)V", {motor, pattern(g, {0, 30, 20, 30}), Android::JValue(uint32_t(-1))});
        check(words(felt) == "pattern 0 30 20 30; stop; ", "vibration: patterns and stopping work for interpreted Java too");
        felt.clear();
        const auto view = Android::jni(g.p).newObject("android/view/View");
        const auto tick = g.java("android/view/View", "performHapticFeedback", "(I)Z", view, {1});
        const auto tick2 = g.java("android/view/View", "performHapticFeedback", "(II)Z", view, {1, 2});
        check(tick == 1 && tick2 == 1 && words(felt) == "pattern 0 20; pattern 0 20; ", "vibration: a button's short tick");
    }
    felt.clear();
    cfg.vibrate = nullptr;
    Game g(cfg);
    const auto motor = Android::jni(g.p).newObject(kMotor);
    const auto has = g.java(kMotor, "hasVibrator", "()Z", motor);
    g.java(kMotor, "vibrate", "(J)V", motor, {35});
    g.java(kMotor, "cancel", "()V", motor);
    check(has == 0 && felt.empty(), "vibration: switched off, an Android game sees a phone without a motor");
}

// ------------------------------------------------------- your music, the game's sounds ---

void musicAndEffects(const Check& check) {
    using namespace Audio;
    const auto constant = [](double seconds, int16_t value) {
        return std::make_shared<const std::vector<int16_t>>(size_t(seconds * Mixer::kRate) * 2, value);
    };
    // How loud a mixer is now, after it had time to fade.
    const auto level = [](Mixer& m, double seconds = 0.3) {
        std::vector<float> l(441), r(441);
        for (int i = 0; i < int(seconds * 100); ++i) m.render(l.data(), r.data(), l.size());
        return std::lround(l.back() * 32768);
    };
    // Each kind of sound on its own, with the music off, the effects off, and both as the game has them.
    struct Heard { long noMusic, noEffects, both; };
    const auto heard = [&](const std::function<void(Mixer&)>& start) {
        const auto with = [&](float music, float effects) { Mixer m; m.setPlayerLevels(music, effects); start(m); return level(m); };
        return Heard{with(0, 1), with(1, 0), with(1, 1)};
    };
    const auto is = [](const Heard& h, long noMusic, long noEffects) { return h.noMusic == noMusic && h.noEffects == noEffects && h.both == 1000; };
    const Heard song = heard([&](Mixer& m) { m.play(constant(9, 1000), Mixer::kRate, {}); });
    const Heard streamed = heard([&](Mixer& m) { m.enqueue(m.createStream({}, false), constant(1, 1000), Mixer::kRate, 1); });
    const Heard shot = heard([&](Mixer& m) { m.play(constant(1, 1000), Mixer::kRate, {}); });
    const Heard engine = heard([&](Mixer& m) { m.play(constant(0.1, 1000), Mixer::kRate, {1, 0, 1, true}); });
    const Heard mix = heard([&](Mixer& m) { m.enqueue(m.createStream({}), constant(1, 1000), Mixer::kRate, 1); });
    check(is(song, 0, 1000) && is(streamed, 0, 1000), "your music: the music level reaches songs and streams, and leaves effects alone");
    check(is(shot, 1000, 0) && is(engine, 1000, 0), "your music: a short sound is an effect, also one that repeats like an engine");
    check(is(mix, 1000, 1000), "your music: a finished mix stays whole");

    Mixer m;
    m.play(constant(9, 16000), Mixer::kRate, {});
    const long full = level(m);
    m.setPlayerLevels(0, 1);
    std::vector<float> l(441), r(441);
    float last = 16000 / 32768.0f, jump = 0;
    int blocks = 0;   // of 10 ms, until it is silent
    while (last != 0 && blocks < 100) {
        m.render(l.data(), r.data(), l.size());
        for (float v : l) { jump = std::max(jump, std::abs(v - last)); last = v; }
        ++blocks;
    }
    m.setPlayerLevels(0.5f, 1);
    check(full == 16000 && blocks >= 14 && blocks <= 17 && jump < 0.001f && level(m) == 8000 && m.stats().finishedMixVoices == 0,
          "your music: a level fades instead of clicking, and comes back to where the player put it");

    // A game that queues everything it plays on one OpenAL source has mixed it itself. With other sources, that one is its music.
    for (const uint32_t sources : {1u, 4u}) {
        const Folder place("openal");
        ProcessConfig c;
        c.homePath = place.str();
        Game al(c);
        auto& mem = al.p.mem();
        const uint32_t names = al.p.heap().allocZeroed(64), pcm = al.p.heap().allocZeroed(352800);   // 2 seconds
        for (uint32_t i = 0; i < 176400; ++i) mem.write<int16_t>(pcm + 2 * i, 1000);
        al.call("_alGenSources", {sources, names});
        al.call("_alGenBuffers", {1, names + 32});
        const uint32_t source = mem.read<uint32_t>(names), buffer = mem.read<uint32_t>(names + 32);
        al.call("_alBufferData", {buffer, 0x1103 /* AL_FORMAT_STEREO16 */, pcm, 352800, 44100});
        al.p.mixer().setPlayerLevels(0, 1);
        al.call("_alSourceQueueBuffers", {source, 1, names + 32});
        al.call("_alSourcePlay", {source});
        level(al.p.mixer());
        al.call("_alSourcePlay", {source});   // from the start again
        const long now = level(al.p.mixer());
        if (sources == 1) check(now == 1000 && al.p.mixer().stats().finishedMixVoices == 2, "your music: a game that plays everything through one OpenAL source stays whole, and the player is told");
        else check(now == 0, "your music: a queue next to other OpenAL sources is the game's music");
        // The game starts its music first and makes a source for its effects then.
        al.call("_alGenSources", {1, names + 48});
        float before = float(now) / 32768, step = 0;
        int blocks = 0;   // of 10 ms, until it is silent
        for (; before != 0 && blocks < 50; ++blocks) {
            al.p.mixer().render(l.data(), r.data(), l.size());
            for (float v : l) { step = std::max(step, std::abs(v - before)); before = v; }
        }
        level(al.p.mixer());
        al.call("_alGenSources", {1, names + 56});   // and one more
        const auto heardNow = al.p.mixer().stats();
        al.call("_alGetSourcei", {source, 0x1010 /* AL_SOURCE_STATE */, names + 52});
        check((sources == 1 ? blocks >= 14 && blocks <= 17 : blocks == 0) && step < 0.0001f && level(al.p.mixer()) == 0 && mem.read<uint32_t>(names + 52) == 0x1012 /* AL_PLAYING */ &&
              heardNow.finishedMixVoices == 0 && heardNow.musicVoices == 2, "your music: also when that other source comes later, without a click");
    }

    const Folder home("music");
    ProcessConfig cfg;
    cfg.homePath = home.str();
    Game g(cfg);
    const uint32_t session = g.send(g.cls("AVAudioSession"), "sharedInstance");
    const uint32_t size = g.p.heap().allocZeroed(8), out = size + 4;
    const auto asks = [&] {
        g.p.mem().write<uint32_t>(size, 4);
        g.call("_AudioSessionGetProperty", {0x6f746872, size, out});
        const bool now = g.send(session, "isOtherAudioPlaying") & 0xFF, hint = g.send(session, "secondaryAudioShouldBeSilencedHint") & 0xFF;
        const bool old = g.p.mem().read<uint32_t>(out) != 0;
        return now == hint && hint == old ? int(now) : -1;
    };
    const int quiet = asks();
    g.p.mixer().setOtherMusic(true);
    check(quiet == 0 && asks() == 1, "your music: a game that asks whether other music plays gets the true answer");
}
void androidLaunchEvents(const Check& check) {
    const Folder home("android-events");
    Game g(androidGame(home));
    const auto loop = g.call("android:ALooper_prepare", {1});
    const auto buf = g.p.heap().allocZeroed(32);
    if (g.call("android:pipe", {buf}) != 0) { check(false, "Android: create activity pipe"); return; }
    auto word = [&](unsigned off) { return g.p.mem().read<uint32_t>(buf + off); };
    const auto rd = word(0), wr = word(4);
    auto poll = [&] { return int32_t(g.call("android:ALooper_pollOnce", {0, buf+8, buf+12, buf+16})); };
    g.call("android:ALooper_addFd", {loop, rd, 1, 1, 0, 99});
    check(poll() == -3, "Android: activity pipe starts empty");
    g.call("android:ALooper_addFd", {loop, rd, 2, 1, 0, 88});
    g.call("android:write", {wr, buf, 1});
    check(poll() == 2 && word(8) == rd && word(12) == 1 && word(16) == 88, "Android: native activity wakes up with latest registration");
    g.call("android:read", {rd, buf+20, 1});
    check(poll() == -3, "Android: drained pipe no longer wakes activity");
    g.call("android:close", {wr});
    check(poll() == 2 && (word(12) & 8), "Android: looper reports pipe hangup");
    g.call("android:ALooper_removeFd", {loop, rd});
    check(poll() == -3, "Android: looper stops watching removed descriptor");
    g.call("android:close", {rd});
    auto& j = Android::jni(g.p);
    const auto mounted = j.newString("mounted");
    check(g.java("java/lang/String", "equals", "(Ljava/lang/Object;)Z", mounted, {j.newString("mounted")}) &&
          !g.java("java/lang/String", "equals", "(Ljava/lang/Object;)Z", mounted, {0}), "Android: mounted storage compares by value");
    const auto display = j.newObject("android/view/Display");
    check(g.java("android/view/Display", "getRotation", "()I", display) == 1 &&
          g.java("android/view/Display", "getDisplayId", "()I", display) == 0, "Android: landscape rotation is independent of display ID");
    const char* uri = "android/net/Uri";
    auto encoded = g.java(uri, "encode", "(Ljava/lang/String;)Ljava/lang/String;", j.classFor(uri), {j.newString("a+b /é")});
    check(j.string(Android::jobject(encoded)) == "a%2Bb%20%2F%C3%A9", "Android: URI encoding uses escaped UTF-8 bytes");
    const char* intents = "android/content/Intent";
    const auto intent = j.newObject(intents);
    g.java(intents, "<init>", "(Ljava/lang/String;)V", intent, {j.newString("game.PLAY")});
    g.java(intents, "setClassName", "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;", intent, {j.newString("p"), j.newString("other.Screen")});
    g.java(intents, "putExtra", "(Ljava/lang/String;I)Landroid/content/Intent;", intent, {j.newString("level"), 3});
    const auto written = j.string(Android::jobject(g.java(intents, "toString", "()Ljava/lang/String;", intent)));
    check(written.starts_with("Intent { act=game.PLAY cmp=") && written.ends_with("/other.Screen (has extras) }"), "Android: an Intent says what is in it");
    check(g.java("android/util/Log", "println", "(ILjava/lang/String;Ljava/lang/String;)I", j.classFor("android/util/Log"), {5, j.newString("tag"), j.newString("text")}) == 10,
          "Android: a log line with its level as a number");
}
void sdlLaunchPaths(const Check& check) {
    const Folder home("android-sdl");
    auto config = androidGame(home);
    config.bundlePath = home.str() + "/Source Engine.app";
    fs::create_directory(config.bundlePath);
    fs::copy_file(home.path / "classes.dex", config.bundlePath + "/classes.dex");
    Game g(config);
    const auto lib = home.str() + "/lib";
    auto env = Android::prepareSDLLaunch(g.p, "libmain.so", "SDL_main", lib);
    check(env["XASH3D_BASEDIR"].empty() && env["VALVE_GAME_PATH"].empty(), "SDL: unrelated games keep their own environment");
    env = Android::prepareSDLLaunch(g.p, "liblauncher.so", "LauncherMainAndroid", lib);
    check(env["VALVE_GAME_PATH"] == g.p.guestPath(home.str() + "/Documents"), "SDL: Source keeps a legacy Documents installation");
    home.put("Documents/Half-Life 2/srceng/hl2/gameinfo.txt", "test");
    home.put("Source Engine.app/assets/extras_dir.vpk", "extras");
    const auto apk = g.p.guestPath(config.bundlePath + "/base.apk");
    check(g.p.hostPath(apk) == config.bundlePath + "/base.apk" &&
          g.p.hostPath(apk + "/assets/extras_dir.vpk") == config.bundlePath + "/assets/extras_dir.vpk" &&
          g.p.hostPath(apk + "/assetsX") == config.bundlePath + "/base.apk/assetsX",
          "Android: virtual APK asset paths leave the ZIP and unrelated paths alone");
    env = Android::prepareSDLLaunch(g.p, "liblauncher.so", "LauncherMainAndroid", lib);
    check(env["VALVE_GAME_PATH"] == g.p.guestPath(home.str() + "/Documents/Half-Life 2/srceng") &&
          env["EXTRAS_VPK_PATH"] == g.p.guestPath(config.bundlePath + "/assets/extras_dir.vpk"), "Source: nested installation and launcher extras");
    fs::remove_all(home.path / "Documents/Half-Life 2");
    home.put("Library/Caches/sdcard/srceng/hl2/gameinfo.txt", "test");
    env = Android::prepareSDLLaunch(g.p, "liblauncher.so", "LauncherMainAndroid", lib);
    check(env["VALVE_GAME_PATH"] == g.p.guestPath(home.str() + "/Library/Caches/sdcard/srceng"), "SDL: Source also finds the Android external storage layout");
    home.put("hl2/gameinfo.txt", "test");
    home.put("platform/platform_misc_dir.vpk", "test");
    env = Android::prepareSDLLaunch(g.p, "liblauncher.so", "LauncherMainAndroid", lib);
    check(env["VALVE_GAME_PATH"] == g.p.guestHomePath() &&
          g.p.hostPath(env["GAME_PATH"] + "/hl2/gameinfo.txt") == home.str() + "/hl2/gameinfo.txt",
          "Source: iPhone Files layout with hl2 and platform alongside Documents wins over cached data");
    env = Android::prepareSDLLaunch(g.p, "libxash.so", "SDL_main", lib);
    const auto activity = Android::jni(g.p).staticFields["hvm.activity"];
    check(activity != 0 && g.java("com/ea/blast/MainActivity", "getContext", "()Landroid/content/Context;", Android::jobject(activity)) == activity,
          "SDL: the concrete activity returns its context");
    const auto engineAssets = g.java("com/ea/blast/MainActivity", "getAssets", "(Z)Landroid/content/res/AssetManager;", Android::jobject(activity), {1});
    const auto modAssets = g.java("com/ea/blast/MainActivity", "getAssets", "(Z)Landroid/content/res/AssetManager;", Android::jobject(activity), {0});
    check(engineAssets && engineAssets == Android::jni(g.p).staticFields["hvm.assets"] && !modAssets,
          "SDL: direct FWGS launch has engine assets but no calling mod package");
    const auto root = home.str() + "/Documents/xash";
    check(env["XASH3D_BASEDIR"] == g.p.guestPath(root) && env["XASH3D_GAME"] == "valve" &&
          fs::is_directory(root + "/valve"), "SDL: FWGS finds its valve folder under the guest base directory");
    home.put("Library/Caches/sdcard/xash/valve/liblist.gam", "test");
    env = Android::prepareSDLLaunch(g.p, "libxash.so", "SDL_main", lib);
    check(env["XASH3D_BASEDIR"] == g.p.guestPath(home.str() + "/Library/Caches/sdcard/xash"), "FWGS: empty default folder does not hide SD card data");
    home.put("Documents/srceng/hl2/gameinfo.txt", "test");
    env = Android::prepareSDLLaunch(g.p, "liblauncher.so", "LauncherMainAndroid", lib);
    check(env["VALVE_GAME_PATH"] == g.p.guestPath(home.str() + "/Documents/srceng") &&
          env["APP_LIB_PATH"] == g.p.guestPath(lib), "SDL: Source finds the srceng installation and native libraries");
}

void musicInAndroidGame(const Check& check) {
    const Folder home("android-music");
    Game g(androidGame(home));
    const char* const kManager = "android/media/AudioManager";
    const auto manager = Android::jni(g.p).newObject(kManager);
    const bool quiet = g.java(kManager, "isMusicActive", "()Z", manager) != 0;
    g.p.mixer().setOtherMusic(true);
    check(!quiet && g.java(kManager, "isMusicActive", "()Z", manager) != 0, "your music: an Android game that asks gets the true answer too");
}

} // namespace

int runPlayerSettingsTests(const std::function<void(bool, const char*)>& check) {
    int failures = 0;
    const Check ck = [&](bool ok, const char* what) { check(ok, what); failures += !ok; };
    languageNames(ck);
    languageInIOSGame(ck);
    namedLocales(ck);
    languageInAndroidGame(ck);
    noticesOfAndroidGame(ck);
    timeMachine(ck);
    summerAndWinterTime(ck);
    iPadVersion(ck);
    vibrationInIOSGame(ck);
    vibrationInAndroidGame(ck);
    musicAndEffects(ck);
    musicInAndroidGame(ck);
    androidLaunchEvents(ck);
    sdlLaunchPaths(ck);
    return failures;
}
