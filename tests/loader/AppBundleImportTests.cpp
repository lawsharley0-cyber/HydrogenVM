#include "loader/Apk.hpp"
#include "loader/AppBundle.hpp"
#include "loader/Zip.hpp"
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
#include <zlib.h>

namespace fs = std::filesystem;
using Hydrogen::Loader::AppInfo;
using Hydrogen::Loader::importIpa;

class ZipBuilder {
public:
    void add(const std::string& name, const std::string& content, uint32_t mode = 0) {
        entries_.push_back({name, content, mode});
    }

    std::vector<uint8_t> build() const {
        std::vector<uint8_t> out;
        std::vector<uint8_t> cd;
        for (const auto& e : entries_) {
            uint32_t crc = crc32(0, reinterpret_cast<const uint8_t*>(e.content.data()), e.content.size());
            uint32_t size = e.content.size();
            uint32_t offset = out.size();

            // Local file header
            add32(out, 0x04034b50);
            add16(out, 20); // version
            add16(out, 0); // flags
            add16(out, 0); // compression
            add16(out, 0); // mod time
            add16(out, 0); // mod date
            add32(out, crc);
            add32(out, size);
            add32(out, size);
            add16(out, e.name.size());
            add16(out, 0); // extra length
            out.insert(out.end(), e.name.begin(), e.name.end());
            out.insert(out.end(), e.content.begin(), e.content.end());

            // Central directory
            add32(cd, 0x02014b50);
            add16(cd, e.mode ? 3 << 8 | 20 : 20); // version made by: 3 is Unix, with the mode below
            add16(cd, 20); // version needed
            add16(cd, 0); // flags
            add16(cd, 0); // compression
            add16(cd, 0); // time
            add16(cd, 0); // date
            add32(cd, crc);
            add32(cd, size);
            add32(cd, size);
            add16(cd, e.name.size());
            add16(cd, 0); // extra
            add16(cd, 0); // comment
            add16(cd, 0); // disk start
            add16(cd, 0); // internal attr
            add32(cd, e.mode << 16); // external attr
            add32(cd, offset);
            cd.insert(cd.end(), e.name.begin(), e.name.end());
        }

        uint32_t cdOffset = out.size();
        uint32_t cdSize = cd.size();
        out.insert(out.end(), cd.begin(), cd.end());

        // End of central directory
        add32(out, 0x06054b50);
        add16(out, 0); // disk number
        add16(out, 0); // cd disk
        add16(out, entries_.size());
        add16(out, entries_.size());
        add32(out, cdSize);
        add32(out, cdOffset);
        add16(out, 0); // comment length

        return out;
    }

private:
    struct Entry { std::string name, content; uint32_t mode; };
    std::vector<Entry> entries_;

    static void add16(std::vector<uint8_t>& b, uint16_t v) {
        b.push_back(v & 0xff);
        b.push_back((v >> 8) & 0xff);
    }
    static void add32(std::vector<uint8_t>& b, uint32_t v) {
        b.push_back(v & 0xff);
        b.push_back((v >> 8) & 0xff);
        b.push_back((v >> 16) & 0xff);
        b.push_back((v >> 24) & 0xff);
    }
};

int main(int argc, char** argv) {
    const fs::path root = argc > 1 ? argv[1] : "build/app-bundle-test-fixtures";
    const fs::path appsRoot = root / "apps";
    std::error_code ec;
    fs::create_directories(root, ec);
    int passed = 0, failed = 0;

    auto check = [&](const std::string& name, const std::vector<uint8_t>& zipData, bool valid, const std::string& expectedBundleId) {
        const fs::path ipaPath = root / (name + ".ipa");
        fs::remove_all(appsRoot, ec);
        fs::create_directories(appsRoot, ec);

        {
            std::ofstream file(ipaPath, std::ios::binary);
            file.write(reinterpret_cast<const char*>(zipData.data()), zipData.size());
        }

        bool ok = false;
        try {
            AppInfo info = importIpa(ipaPath.string(), appsRoot.string());
            if (valid) {
                ok = (info.bundleId == expectedBundleId);
                if (!ok) std::printf("  expected bundle id %s, got %s\n", expectedBundleId.c_str(), info.bundleId.c_str());

                // verify extraction output
                const fs::path expectedAppDir = appsRoot / expectedBundleId / "MyApp.app";
                if (!fs::exists(expectedAppDir, ec) || !fs::is_directory(expectedAppDir, ec)) {
                    ok = false;
                    std::printf("  expected extraction output %s to exist\n", expectedAppDir.c_str());
                } else if (!fs::exists(expectedAppDir / "Info.plist", ec)) {
                    ok = false;
                    std::printf("  expected Info.plist to be extracted\n");
                }
            }
        } catch (const std::exception& e) {
            ok = !valid;
            if (valid) std::printf("unexpected exception for %s: %s\n", name.c_str(), e.what());
        }

        fs::remove(ipaPath, ec);
        fs::remove_all(appsRoot, ec);
        std::printf("%s %s\n", ok ? "PASS" : "FAIL", name.c_str());
        ok ? ++passed : ++failed;
    };

    {
        ZipBuilder z;
        z.add("Payload/MyApp.app/Info.plist",
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
              "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
              "<plist version=\"1.0\">\n"
              "<dict>\n"
              "    <key>CFBundleIdentifier</key>\n"
              "    <string>com.example.myapp</string>\n"
              "    <key>CFBundleExecutable</key>\n"
              "    <string>MyApp</string>\n"
              "</dict>\n"
              "</plist>");
        z.add("Payload/MyApp.app/MyApp", "not a real macho but it doesn't matter for this test because importIpa fails gracefully if probeMachO fails on an existing file, wait, readBundle fails if it doesn't exist. So we add it.");
        check("valid_ipa", z.build(), true, "com.example.myapp");
    }

    {
        ZipBuilder z;
        z.add("Payload/NotAnApp.txt", "hello");
        check("no_app_dir", z.build(), false, "");
    }

    {
        ZipBuilder z;
        z.add("Payload/Nested/MyApp.app/Info.plist", "bad");
        check("nested_app_dir", z.build(), false, "");
    }

    {
        // A "with data" IPA: Container/ next to Payload/ goes into the app's home; a file the
        // app already has there (a save from an earlier install) is kept.
        const char* plist = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict>"
                            "<key>CFBundleIdentifier</key><string>com.example.withdata</string>"
                            "<key>CFBundleExecutable</key><string>MyApp</string></dict></plist>";
        ZipBuilder z;
        z.add("Payload/MyApp.app/Info.plist", plist);
        z.add("Payload/MyApp.app/MyApp", "x");
        z.add("Container/Library/Caches/dlcs/pack_1.jpk", "cache bytes");
        z.add("Container/Documents/save.dat", "from the ipa");
        const fs::path ipaPath = root / "with_data.ipa";
        fs::remove_all(appsRoot, ec);
        fs::create_directories(appsRoot / "com.example.withdata" / "Documents", ec);
        { std::ofstream keep(appsRoot / "com.example.withdata" / "Documents" / "save.dat"); keep << "player save"; }
        { const auto data = z.build(); std::ofstream file(ipaPath, std::ios::binary); file.write(reinterpret_cast<const char*>(data.data()), data.size()); }
        bool ok = false;
        try {
            AppInfo info = importIpa(ipaPath.string(), appsRoot.string());
            const fs::path home = appsRoot / "com.example.withdata";
            std::ifstream cache(home / "Library" / "Caches" / "dlcs" / "pack_1.jpk"), save(home / "Documents" / "save.dat");
            std::string c((std::istreambuf_iterator<char>(cache)), {}), sv((std::istreambuf_iterator<char>(save)), {});
            ok = c == "cache bytes" && sv == "player save" && info.restoredDataFiles == 1 && fs::exists(home / "MyApp.app" / "MyApp");
            if (!ok) std::printf("  cache '%s', save '%s', restored %zu\n", c.c_str(), sv.c_str(), info.restoredDataFiles);
        } catch (const std::exception& e) { std::printf("  exception: %s\n", e.what()); }
        fs::remove(ipaPath, ec);
        fs::remove_all(appsRoot, ec);
        std::printf("%s with_data_container\n", ok ? "PASS" : "FAIL");
        ok ? ++passed : ++failed;
    }

    // What a game has saved survives an update, whatever the update brings and however it ends.
    const auto write = [&](const fs::path& file, const std::string& text) {
        fs::create_directories(file.parent_path(), ec);
        std::ofstream(file, std::ios::binary) << text;
    };
    const auto files = [&](const fs::path& folder) {   // all of them, and where the links lead
        std::map<std::string, std::string> all;
        for (const auto& e : fs::recursive_directory_iterator(folder, ec)) {
            const std::string name = e.path().lexically_relative(folder).string();
            if (e.is_symlink()) { all[name] = "-> " + fs::read_symlink(e.path(), ec).string(); continue; }
            if (!e.is_regular_file()) continue;
            std::ifstream in(e.path(), std::ios::binary);
            all[name] = std::string(std::istreambuf_iterator<char>(in), {});
        }
        return all;
    };
    const auto verdict = [&](bool ok, const char* name) {
        std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
        ok ? ++passed : ++failed;
    };
    const auto save = [](const ZipBuilder& z, const fs::path& file) {
        const auto data = z.build();
        std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        return file.string();
    };
    {
        // An Android game with its data file in one archive. The update brings a new one, and another.
        const auto archive = [&](const std::string& version, const std::vector<std::string>& data) {
            ZipBuilder base, all;
            base.add("AndroidManifest.xml", std::string(8, '\0'));
            base.add("assets/level.txt", "level " + version);
            base.add("assets/extra." + version + ".obb", "extra " + version);
            const auto apk = base.build();
            all.add("base.apk", std::string(apk.begin(), apk.end()));
            for (const auto& name : data) all.add("Android/obb/com.x/" + name, name + " " + version);
            return save(all, root / "com.x.xapk");
        };
        const fs::path home = appsRoot / "com.x";
        const std::string obb = "Library/Caches/sdcard/Android/obb/com.x/";
        bool ok = false, links = false;
        try {
            Hydrogen::Loader::importApk(archive("1", {"main.obb"}), appsRoot.string());
            const std::map<std::string, std::string> saves = {
                {"Documents/a.sav", "a"}, {"Library/shared_prefs/game.prefs", "level 7"}, {"Library/files/b.sav", "b"}, {"SaveBackups/1/Documents/a.sav", "older"},
                {"Library/Caches/sdcard/Android/data/com.x/files/c.sav", "c"}, {obb + "downloaded.obb", "its own"}};
            for (const auto& [name, text] : saves) write(home / name, text);
            fs::rename(home / "com.x.app", home / "Its old name.app", ec);
            const AppInfo info = Hydrogen::Loader::importApk(archive("2", {"main.obb", "patch.obb"}), appsRoot.string());
            auto want = saves;
            want.insert({{obb + "main.obb", "main.obb 2"}, {obb + "patch.obb", "patch.obb 2"}, {obb + "extra.1.obb", "extra 1"}, {obb + "extra.2.obb", "extra 2"},
                         {"com.x.app/assets/level.txt", "level 2"}, {"com.x.app/assets/extra.2.obb", "extra 2"}});
            auto have = files(home);
            std::erase_if(have, [](const auto& f) { return f.first == "com.x.app/Info.plist" || f.first == "com.x.app/AndroidManifest.xml"; });
            ok = have == want && info.expansionFiles == std::vector<std::string>{"main.obb", "patch.obb", "extra.2.obb"} &&
                 std::distance(fs::directory_iterator(appsRoot), {}) == 1;
            if (!ok) for (const auto& [name, text] : have) std::printf("  %s '%s'\n", name.c_str(), text.c_str());
            // The game has moved its card to another of its folders and made a link to it: its data goes there, and the save stays in reach.
            const fs::path card = home / "Library/Caches/sdcard";
            fs::rename(card, home / "Documents/card");
            fs::create_symlink("../../Documents/card", card);
            Hydrogen::Loader::importApk(archive("3", {"main.obb"}), appsRoot.string());
            have = files(home);
            links = fs::is_symlink(card) && have["Documents/card/Android/obb/com.x/main.obb"] == "main.obb 3" && have["Documents/card/Android/data/com.x/files/c.sav"] == "c";
            // Or the card is one of those folders.
            for (const std::string to : {"Documents", "Library", "Data"}) {
                fs::remove(card);
                fs::create_symlink("../../" + to, card);
                write(home / to / "Android/data/com.x/files/d.sav", "d");
                Hydrogen::Loader::importApk(archive("3", {"main.obb"}), appsRoot.string());
                have = files(home);
                links = links && fs::is_symlink(card) && have[to + "/Android/obb/com.x/main.obb"] == "main.obb 3" && have[to + "/Android/data/com.x/files/d.sav"] == "d";
                fs::remove_all(home / to / "Android");
            }
            // A link out of its data isn't followed, whether to another game, the program or the player's backups. What is there stays.
            for (const char* to : {"../../../com.y/Documents", "../../com.x.app", "../../SaveBackups", "../..", "../../Documents/far", "../../Documents/none"}) {
                write(appsRoot / "com.y/Documents/y.sav", "y");
                fs::remove(home / "Documents/far");
                fs::create_symlink("../../com.y/Documents", home / "Documents/far");
                fs::remove_all(card);
                fs::create_symlink(to, card);
                Hydrogen::Loader::importApk(archive("4", {"main.obb"}), appsRoot.string());
                have = files(home);
                links = links && !fs::is_symlink(card) && have[obb + "main.obb"] == "main.obb 4" && have["Library/files/b.sav"] == "b" && have["Documents/card/Android/data/com.x/files/c.sav"] == "c" &&
                        files(home / "SaveBackups").size() == 1 && files(appsRoot / "com.y") == std::map<std::string, std::string>{{"Documents/y.sav", "y"}};
            }
        } catch (const std::exception& e) { links = false; std::printf("  exception: %s\n", e.what()); }
        verdict(ok, "android_update_with_data_keeps_the_save");
        verdict(links, "update_follows_links_only_to_the_games_data");
        // APK import also extracts res/ so Game Museum and Android resources can access drawables and raw audio.
        {
            ZipBuilder resApk;
            resApk.add("AndroidManifest.xml", std::string(8, '\0'));
            resApk.add("assets/a.txt", "asset");
            resApk.add("res/drawable/hero.png", "pngdata");
            resApk.add("res/raw/bgm.ogg", "oggdata");
            const std::string p = save(resApk, root / "com.res.test.apk");
            Hydrogen::Loader::importApk(p, appsRoot.string());
            const auto resHave = files(appsRoot / "com.res.test");
            verdict(resHave.count("com.res.test.app/res/drawable/hero.png") == 1 &&
                    resHave.count("com.res.test.app/res/raw/bgm.ogg") == 1,
                    "android_import_extracts_res_for_museum");
        }
        fs::remove_all(appsRoot, ec);
    }
    {
        // An .ipa that breaks off in the data it brings.
        const auto ipa = [&](bool broken) {
            ZipBuilder z;
            z.add("Payload/MyApp.app/Info.plist", "<plist version=\"1.0\"><dict><key>CFBundleIdentifier</key><string>com.example.update</string><key>CFBundleExecutable</key><string>MyApp</string></dict></plist>");
            z.add("Payload/MyApp.app/MyApp", "new");
            z.add("Container/Documents/data/new.dat", "new");
            z.add("Container/Documents/link/in.dat", "new");
            z.add("Container/Documents/out/in.dat", "new");
            z.add("Container/Old.app/old.dat", "new");   // a program, no data
            z.add("Container/Documents/data/a.app/in.dat", "new");
            z.add("Container/Documents/alias", "data", 0120777);
            z.add(broken ? "Container/../out.dat" : "Container/Library/new.dat", "new");
            return save(z, root / "update.ipa");
        };
        const fs::path home = appsRoot / "com.example.update";
        write(home / "MyApp.app/MyApp", "old");
        write(home / "MyApp.app/old.dat", "old");
        write(home / "Documents/save.dat", "player save");
        write(home / "Library/kept/more.dat", "more");
        fs::create_symlink("../Library/kept", home / "Documents/link", ec);
        fs::create_symlink("../..", home / "Documents/out", ec);
        const auto before = files(home);
        bool refused = false, ok = false;
        try { importIpa(ipa(true), appsRoot.string()); } catch (const std::exception&) { refused = true; }
        verdict(refused && files(home) == before && std::distance(fs::directory_iterator(appsRoot), {}) == 1, "a_failed_update_changes_nothing");
        try {
            const AppInfo info = importIpa(ipa(false), appsRoot.string());
            auto have = files(home);
            have.erase("MyApp.app/Info.plist");
            ok = info.restoredDataFiles == 5 && have == std::map<std::string, std::string>{{"MyApp.app/MyApp", "new"}, {"Documents/save.dat", "player save"},
                {"Documents/data/new.dat", "new"}, {"Documents/data/a.app/in.dat", "new"}, {"Documents/link", "-> ../Library/kept"}, {"Documents/alias", "-> data"}, {"Documents/out", "-> ../.."},
                {"Library/kept/more.dat", "more"}, {"Library/kept/in.dat", "new"}, {"Library/new.dat", "new"}};
            if (!ok) for (const auto& [name, text] : have) std::printf("  %s '%s'\n", name.c_str(), text.c_str());
        } catch (const std::exception& e) { std::printf("  exception: %s\n", e.what()); }
        verdict(ok, "and_the_next_one_still_keeps_the_save");
        // A file in the place of the program is no reason to refuse the update.
        fs::remove_all(home / "MyApp.app", ec);
        write(home / "MyApp.app", "a file");
        try { importIpa(ipa(false), appsRoot.string()); ok = files(home)["MyApp.app/MyApp"] == "new"; } catch (const std::exception& e) { ok = false; std::printf("  exception: %s\n", e.what()); }
        verdict(ok, "a_file_in_the_programs_place");
        fs::remove_all(appsRoot, ec);
    }

    std::printf("AppBundle tests: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
