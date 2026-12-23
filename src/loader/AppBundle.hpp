// HydrogenVM — .ipa import and .app bundle inspection.
#pragma once
#include "Plist.hpp"
#include <string>
#include <vector>

namespace Hydrogen::Loader {

struct AppInfo {
    std::string bundlePath;        // …/Foo.app
    std::string executablePath;    // …/Foo.app/Foo
    std::string bundleId;
    std::string name;              // CFBundleName / executable
    std::string displayName;       // CFBundleDisplayName, falls back to name
    std::string version;
    std::string minimumOS;
    std::vector<std::string> iconPaths;   // existing icon files, best first (may be CgBI PNGs)
    std::vector<int> deviceFamily;        // UIDeviceFamily: 1 iPhone, 2 iPad
    uint32_t cpuSubtype = 0;
    bool encrypted = false;
    bool runnable = false;         // 32-bit ARM, not encrypted
    std::string problem;           // why it can't run, for the UI
    std::string androidLibrary;    // an Android app (Apk.hpp): its native library, else ""
    std::string engine;            // Android: the game engine ("Unity (Mono)", "Cocos2d-x", ...), "" if unknown
    std::string engineSupport;     // Android: "driver" (HydrogenVM plays it), "planned" or "none"
    size_t restoredDataFiles = 0;  // importIpa: files put in the app's home from the IPA's Container/
    std::vector<std::string> expansionFiles;   // importApk: the names of the .obb files that came with it
    Plist::ValuePtr infoPlist;
};

// Read Info.plist and the executable header of an extracted bundle.
AppInfo readBundle(const std::string& appPath);

// Extract Payload/<X>.app from an .ipa into `appsRoot/<bundle id>/<X>.app`
// (replacing any previous copy) and return its info. Throws on bad archives.
AppInfo importIpa(const std::string& ipaPath, const std::string& appsRoot);

// Puts a new version of an app, made ready in `staging` as `appName` with its data beside it, into the app's folder. What
// the app has saved never leaves that folder, so whatever goes wrong can't take it along. Data goes in between; `replace`:
// also over a file that is there already. Returns how many files of data went in. `staging` is left with the old program.
size_t installApp(const std::string& staging, const std::string& container, const std::string& appName, bool replace);

} // namespace Hydrogen::Loader
