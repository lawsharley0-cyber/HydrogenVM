// HydrogenVM — /system/fonts and the lists in /system/etc, for games that bring their own way to draw letters: Flutter's
// engine reads the list and can't start without one, and cocos2d and SDL games open DroidSans.ttf by its path. The files are
// Roboto, as the engine itself has it (boot/NOTICE.txt), and are written into the game's tmp when one is asked for.
#include "runtime/android/Android.hpp"
#include "runtime/android/BionicInternal.hpp"
#include "runtime/android/dex/Drawing.hpp"
#include <filesystem>
#include <mutex>

namespace Hydrogen::Runtime::Android {
namespace {

constexpr std::string_view kNames[] = {"Roboto-Regular.ttf", "Roboto-Bold.ttf", "Roboto-Italic.ttf"};   // as Dex::robotoFile counts
constexpr std::pair<std::string_view, std::string_view> kOlder[] = {{"DroidSans.ttf", kNames[0]}, {"DroidSans-Bold.ttf", kNames[1]}};   // Android 4 has these as links

// Android 5 and newer; then Android 4, which has the rest in a second file.
constexpr std::string_view kList = R"(<?xml version="1.0" encoding="utf-8"?>
<familyset version="22">
    <family name="sans-serif">
        <font weight="400" style="normal">Roboto-Regular.ttf</font>
        <font weight="700" style="normal">Roboto-Bold.ttf</font>
        <font weight="400" style="italic">Roboto-Italic.ttf</font>
    </family>
    <alias name="arial" to="sans-serif" />
    <alias name="helvetica" to="sans-serif" />
    <alias name="tahoma" to="sans-serif" />
    <alias name="verdana" to="sans-serif" />
    <family>
        <font weight="400" style="normal">Roboto-Regular.ttf</font>
    </family>
</familyset>
)", kOlderList = R"(<?xml version="1.0" encoding="utf-8"?>
<familyset>
    <family>
        <nameset><name>sans-serif</name><name>arial</name><name>helvetica</name><name>tahoma</name><name>verdana</name></nameset>
        <fileset><file>Roboto-Regular.ttf</file><file>Roboto-Bold.ttf</file><file>Roboto-Italic.ttf</file></fileset>
    </family>
</familyset>
)", kFallback = R"(<?xml version="1.0" encoding="utf-8"?>
<familyset>
    <family><fileset><file>Roboto-Regular.ttf</file></fileset></family>
</familyset>
)";

struct Made {
    explicit Made(Process&) {}
    std::mutex mu;
    bool all = false;
};

// The host path of one of them; "" for everything else.
std::string resolve(Process& p, const std::string& guest) {
    const bool font = guest.starts_with("/system/fonts");
    if (!font && !guest.starts_with("/system/etc/")) return {};
    const std::filesystem::path root = std::filesystem::path(p.homePath()) / "tmp" / ".hvm-fonts";
    std::string name = font ? guest.substr(std::min<size_t>(guest.size(), 14)) : guest.substr(12);
    for (const auto& [old, now] : kOlder) if (font && name == old) name = now;
    const bool folder = font && name.empty();
    if (folder && !p.config().androidSystem.empty()) return {};   // Android's folder has more in it
    const bool known = font ? folder || std::ranges::find(kNames, name) != std::end(kNames) : name == "fonts.xml" || name == "system_fonts.xml" || name == "fallback_fonts.xml";
    if (!known) return {};
    auto& made = p.service<Made>();
    std::lock_guard<std::mutex> lk(made.mu);
    if (!made.all) {
        p.makeFolder((root / "fonts").string());
        for (int i = 0; i < int(std::size(kNames)); ++i) {
            const auto bytes = Dex::robotoFile(i);
            p.writeFile((root / "fonts" / kNames[i]).string(), {reinterpret_cast<const char*>(bytes.data()), bytes.size()});
        }
        p.writeFile((root / "fonts.xml").string(), kList);
        p.writeFile((root / "system_fonts.xml").string(), kOlderList);
        p.writeFile((root / "fallback_fonts.xml").string(), kFallback);
        made.all = true;
    }
    return (font ? folder ? root / "fonts" : root / "fonts" / name : root / name).string();
}

} // namespace

void installSystemFonts(Process& p) {
    p.systemPath = [&p](const std::string& guest) { return resolve(p, guest); };
}

} // namespace Hydrogen::Runtime::Android
