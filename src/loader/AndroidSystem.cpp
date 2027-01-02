#include "AndroidSystem.hpp"
#include "Apk.hpp"
#include "Zip.hpp"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace fs = std::filesystem;

namespace Hydrogen::Loader {

bool installAndroidSystem(const std::string& archive, const std::string& place) {
    // The app's folders end in '/'. With it, "folder.part" would be inside the folder that it is to become.
    const std::string folder = place.substr(0, place.find_last_not_of('/') + 1);
    const ZipReader zip(archive);
    const auto* stamp = zip.find("version.txt");
    if (!stamp || !zip.find("classes.dex") || !zip.find("resources.arsc")) throw ZipError("This isn't HydrogenVM's Android system.");
    const auto wanted = zip.read(*stamp);
    {
        std::ifstream in(fs::path(folder) / "version.txt", std::ios::binary);
        if (in && std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {}) == wanted) return false;
    }
    const fs::path half = folder + ".part", old = folder + ".old", apps = half / "apps", imported = half / "imported";
    fs::remove_all(half);
    fs::remove_all(old);
    fs::create_directories(half);
    zip.extract("", half.string());
    std::vector<fs::path> packages;
    if (fs::exists(apps))
        for (const auto& one : fs::directory_iterator(apps))
            if (one.path().extension() == ".apk") packages.push_back(one.path());
    for (const auto& package : packages) {
        fs::rename(importApk(package.string(), imported.string()).bundlePath, apps / (package.stem().string() + ".app"));
        fs::remove(package);
    }
    fs::remove_all(imported);
    std::error_code none;
    fs::rename(folder, old, none);   // not there the first time
    fs::rename(half, folder);
    fs::remove_all(old, none);
    return true;
}

} // namespace Hydrogen::Loader
