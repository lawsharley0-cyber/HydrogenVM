// A game reaches its own home and program and nothing else of the app's folder: not the other games, the backups or the
// mods (ProcessConfig::containerPath). Everything is asked the way a game asks, and the other game's folder is compared
// before and after.
#include "runtime/foundation/Foundation.hpp"
#include "runtime/objc/ObjC.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <unistd.h>

using namespace Hydrogen;
using namespace Hydrogen::Runtime;
namespace fs = std::filesystem;

namespace {
void put(const fs::path& file, const std::string& text) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream(file, std::ios::binary) << text;
}
std::string get(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
std::map<std::string, std::string> contents(const fs::path& folder) {
    std::map<std::string, std::string> all;
    std::error_code ec;
    for (const auto& e : fs::recursive_directory_iterator(folder, ec)) all[e.path().string()] = e.is_regular_file(ec) ? get(e.path()) : "";
    return all;
}
} // namespace

void runFolderLockTests(const std::function<void(bool, const char*)>& check) {
    std::error_code ec;
    // Not in /tmp: for a game that is its own tmp folder.
    fs::path root;
    for (const fs::path& place : {fs::temp_directory_path(), fs::current_path(), fs::path(std::getenv("HOME") ? std::getenv("HOME") : "/")}) {
        root = place / ("hvm_folder_lock_" + std::to_string(getpid()));
        if (root.string().rfind("/tmp/", 0) != 0 && root.string().rfind("/var/tmp/", 0) != 0) break;
    }
    fs::remove_all(root, ec);
    const fs::path app = root / "app", home = app / "Documents/Apps/game", bundle = app / "Library/Games/game/Game.app", other = app / "Documents/Apps/other";
    put(other / "Documents/save.dat", "theirs");
    put(other / "Library/Preferences/com.other.plist", "<plist version=\"1.0\"><dict><key>theirs</key><string>1</string></dict></plist>");
    put(app / "Library/Games/game/backups/1/Documents/save.dat", "backup");
    put(home / "Documents/save.dat", "mine");
    put(bundle / "data/level.txt", "level");
    put(root / "outside.txt", "system");
    fs::create_directory_symlink(app, root / "alias");   // as /var is /private/var
    const auto before = contents(other), backups = contents(app / "Library/Games/game/backups");
    {
        ProcessConfig cfg;
        cfg.homePath = home.string();
        cfg.bundlePath = bundle.string();
        cfg.containerPath = app.string();
        std::string log;
        cfg.log = [&log](LogLevel, const std::string& line) { log += line + "\n"; };
        Process p(cfg);
        auto& cpu = p.mainThread().cpu;
        cpu.r[CPU::kSP] = p.heap().allocZeroed(65536) + 65536 - 256;
        if (!p.currentThread().errnoAddr) p.currentThread().errnoAddr = p.heap().allocZeroed(4);
        Ctx x{p, cpu, p.mem()};
        auto& rt = ObjC::rt(p);
        bool missing = false;
        auto call = [&](const char* name, std::initializer_list<uint32_t> args) {
            const auto sym = p.lookupSymbol(name);
            if (!sym) { std::printf("    missing: %s\n", name); missing = true; return 0u; }
            return uint32_t(p.callGuest(cpu, *sym, args));
        };
        auto t = [&](const std::string& s) { return p.allocCString(s); };
        auto s = [&](const std::string& text) { return Foundation::makeString(x, text); };
        const uint32_t files = uint32_t(rt.send(cpu, rt.getClass("NSFileManager"), "defaultManager"));
        const std::string gh = p.guestHomePath(), docs = gh + "/Documents/";
        // What the game reads there, "" for nothing. Every way to open a file has to give the same.
        auto read = [&](const std::string& path) {
            std::string got;
            const uint32_t buf = p.heap().allocZeroed(64);
            if (const int32_t fd = int32_t(call("_open", {t(path), 0, 0})); fd >= 0) {
                const int32_t n = int32_t(call("_read", {uint32_t(fd), buf, 63}));
                if (n > 0) got = p.readCString(buf);
                call("_close", {uint32_t(fd)});
            }
            const uint32_t data = uint32_t(rt.send(cpu, files, "contentsAtPath:", {s(path)}));
            const uint32_t length = data ? uint32_t(rt.send(cpu, data, "length")) : 0;
            const uint32_t f = call("_fopen", {t(path), t("r")});
            if (f) call("_fclose", {f});
            const bool there = call("_access", {t(path), 0}) == 0;
            if (length != got.size() || (f != 0) != !got.empty() || there != !got.empty()) return std::string("ways differ");
            return got;
        };
        // Tries to change what is there in every way.
        auto write = [&](const std::string& path) {
            if (const int32_t fd = int32_t(call("_open", {t(path), 0x601, 0644})); fd >= 0) { call("_write", {uint32_t(fd), t("bad"), 3}); call("_close", {uint32_t(fd)}); }
            if (const uint32_t f = call("_fopen", {t(path), t("w")})) call("_fclose", {f});
            const uint32_t data = uint32_t(rt.send(cpu, s("bad"), "dataUsingEncoding:", {4}));
            rt.send(cpu, data, "writeToFile:atomically:", {s(path), 1});
            rt.send(cpu, files, "createFileAtPath:contents:attributes:", {s(path), data, 0});
            rt.send(cpu, files, "copyItemAtPath:toPath:error:", {s(docs + "save.dat"), s(path + "2"), 0});
            call("_truncate", {t(path), 0, 0});
            put(home / "tmp/new", "bad");
            call("_rename", {t(gh + "/tmp/new"), t(path)});
            call("_unlink", {t(path)});
            rt.send(cpu, files, "removeItemAtPath:error:", {s(path), 0});
        };
        auto link = [&](const std::string& target, const std::string& at) { return int32_t(call("_symlink", {t(target), t(at)})); };

        const std::string save = (other / "Documents/save.dat").string();
        check(read(docs + "save.dat") == "mine" && read(p.guestBundlePath() + "/data/level.txt") == "level" && read((home / "Documents/save.dat").string()) == "mine" &&
              read((root / "alias/Documents/Apps/game/Documents/save.dat").string()) == "mine" && read((root / "outside.txt").string()) == "system" && !missing,
              "folder lock: a game reaches its own files by any name, and the system's");
        bool locked = true;
        for (const std::string& path : {save, (root / "alias/Documents/Apps/other/Documents/save.dat").string(), (home / "../other/Documents/save.dat").string(),
                                        (app / "Library/Games/game/backups/1/Documents/save.dat").string()}) {
            locked = locked && read(path).empty();
            write(path);
        }
        const uint32_t list = uint32_t(rt.send(cpu, files, "contentsOfDirectoryAtPath:error:", {s(other.string()), 0}));
        locked = locked && !list && !call("_opendir", {t(other.string())}) && int32_t(call("_chdir", {t(other.string())})) == -1 &&
                 int32_t(call("_mkdir", {t((other / "new").string()), 0755})) == -1 && int32_t(call("_rename", {t(other.string()), t(docs + "taken")})) == -1;
        check(locked && !missing && contents(other) == before && contents(app / "Library/Games/game/backups") == backups,
              "folder lock: another game's files and the backups aren't there for it");

        // Links. The file at the end may not exist yet, a link may lead on to another one, and one that was fine can be moved.
        link("../../other/Documents", docs + "folder");
        link("../../other/Documents/save.dat", docs + "file");
        link("../../other/Documents/new.dat", docs + "new");
        link("folder/save.dat", docs + "chain");
        link(save, docs + "full");
        call("_mkdir", {t(docs + "a"), 0755});
        call("_mkdir", {t(docs + "a/b"), 0755});
        link("../../../other/Documents/save.dat", docs + "a/b/deep");
        const bool harmless = read(docs + "a/b/deep").empty() && call("_rename", {t(docs + "a/b/deep"), t(docs + "a/moved")}) == 0;
        link("loop", docs + "loop");
        rt.send(cpu, files, "createSymbolicLinkAtPath:withDestinationPath:error:", {s(docs + "class"), s(save), 0});
        locked = harmless;
        for (const char* name : {"folder/save.dat", "file", "new", "chain", "full", "a/moved", "loop", "class", "folder/../Documents/save.dat"}) {
            const std::string got = read(docs + name);
            if (!got.empty()) { std::printf("    %s: %s\n", name, got.c_str()); locked = false; }
            write(docs + name);
        }
        check(locked && !missing && contents(other) == before, "folder lock: a link doesn't lead out of the game's folders, wherever it stands");

        // What HydrogenVM writes for the game, in a place or under a name the game has a say in.
        fs::create_symlink(other / "Documents/save.dat", home / "Documents/own.dat.hvmtmp", ec);
        const uint32_t data = uint32_t(rt.send(cpu, s("bad"), "dataUsingEncoding:", {4}));
        rt.send(cpu, data, "writeToFile:atomically:", {s(docs + "own.dat"), 1});
        auto prefer = [&](const std::string& name) {
            call("_CFPreferencesSetAppValue", {s("n"), s("7"), s(name)});
            call("_CFPreferencesAppSynchronize", {s(name)});
        };
        const std::string theirName = "../../../other/Library/Preferences/com.other";
        const bool hidden = !call("_CFPreferencesCopyAppValue", {s("theirs"), s(theirName)});
        prefer(theirName);
        prefer("com.mine");
        const bool own = get(home / "Library/Preferences/com.mine.plist").find("<string>7</string>") != std::string::npos;
        fs::rename(home / "Library/Preferences", home / "Library/Kept", ec);
        fs::create_directory_symlink(other / "Library/Preferences", home / "Library/Preferences", ec);
        call("_CFPreferencesSetAppValue", {s("n"), s("8"), s("com.mine")});
        prefer("com.new");
        check(hidden && own && !missing && contents(other) == before, "folder lock: preferences and a file written in two steps stay in the game's folders");

        // A database, and the ones its SQL names.
        const uint32_t out = p.heap().allocZeroed(4);
        const int32_t openedOther = int32_t(call("_sqlite3_open", {t((other / "Documents/new.db").string()), out}));
        call("_sqlite3_close", {p.mem().read<uint32_t>(out)});   // SQLite hands one out also when it couldn't open the file
        const int32_t openedOwn = int32_t(call("_sqlite3_open", {t(docs + "own.db"), out}));
        const uint32_t db = p.mem().read<uint32_t>(out);
        auto sql = [&](const std::string& text) { return int32_t(call("_sqlite3_exec", {db, t(text), 0, 0, 0})); };
        const bool works = sql("CREATE TABLE a(b); INSERT INTO a VALUES(1); ATTACH ':memory:' AS m; CREATE TABLE m.c(d); VACUUM") == 0 &&
                           sql("ATTACH '" + (home / "Documents/two.db").string() + "' AS two; CREATE TABLE two.e(f)") == 0;
        const std::string theirs = (other / "Documents/new.db").string();
        const bool refused = sql("ATTACH '" + theirs + "' AS o") != 0 && sql("ATTACH '" + theirs.substr(0, 1) + "'||'" + theirs.substr(1) + "' AS o") != 0 &&
                             sql("ATTACH 'file:" + theirs + "?vfs=unix' AS o") != 0 && sql("VACUUM INTO '" + theirs + "'") != 0 &&
                             sql("PRAGMA temp_store_directory='" + other.string() + "'") != 0;
        call("_sqlite3_close", {db});
        check(openedOther != 0 && openedOwn == 0 && works && refused && !missing && log.find("ATTACH of " + theirs) != std::string::npos && contents(other) == before,
              "folder lock: SQL can attach the game's own databases and no others");

        // glob(3): names in other folders aren't told, and "~" and a relative pattern start in the game's folders.
        auto glob = [&](const std::string& pattern, uint32_t flags) {
            const uint32_t g = p.heap().allocZeroed(64);
            std::vector<std::string> found;
            if (call("_glob", {t(pattern), flags, 0, g}) == 0)
                for (uint32_t i = 0; i < p.mem().read<uint32_t>(g); ++i) found.push_back(p.readCString(p.mem().read<uint32_t>(p.mem().read<uint32_t>(g + 16) + i * 4)));
            return found;
        };
        using Names = std::vector<std::string>;
        const Names all{docs + "save.dat"};
        bool named = glob(docs + "s*.dat", 0) == all && glob("~/Documents/s*.dat", 0x800) == all && glob(docs.substr(1) + "s*.dat", 0) == Names{docs.substr(1) + "save.dat"} &&
                     glob((app / "Documents/Apps/*/Documents/s*.dat").string(), 0).empty() && glob(docs + "f*/*", 0).empty() && glob("{" + other.string() + "/*,x}", 0x80).empty();
        named = named && call("_chdir", {t(docs)}) == 0 && glob("s*.dat", 0) == Names{"save.dat"} && call("_chdir", {t("/")}) == 0;
        check(named && !missing, "folder lock: glob finds the game's files only, also relative to the game's folder and its home");

        // Links that stay inside go on working, also through a file that is made only then.
        const bool made = link(docs + "save.dat", docs + "ok") == 0 && link("made.dat", docs + "later") == 0 && link(p.guestBundlePath() + "/data", docs + "data") == 0;
        const int32_t fd = int32_t(call("_open", {t(docs + "later"), 0x601, 0644}));
        call("_write", {uint32_t(fd), t("new"), 3});
        call("_close", {uint32_t(fd)});
        check(made && read(docs + "ok") == "mine" && read(docs + "made.dat") == "new" && read(docs + "data/level.txt") == "level" && !missing,
              "folder lock: links inside the game's folders still work");

        // NSFileManager's links. iOS gives the app's folder a new path with an update, and a copy with mods has a home of its own.
        rt.send(cpu, files, "createSymbolicLinkAtPath:withDestinationPath:error:", {s(docs + "a/kept"), s(docs + "save.dat"), 0});
        const uint32_t target = uint32_t(rt.send(cpu, files, "destinationOfSymbolicLinkAtPath:error:", {s(docs + "a/kept"), 0}));
        const bool told = target && Foundation::utf8(x, target) == docs + "save.dat" && read(docs + "a/kept") == "mine";
        fs::create_directories(root / "moved", ec);
        fs::copy(home / "Documents", root / "moved/Documents", fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
        put(root / "moved/Documents/save.dat", "copy");
        check(told && get(root / "moved/Documents/a/kept") == "copy", "a link made with NSFileManager leads to the same file after the folder has moved");

        // A game that clears everything it can, its home included, can save again.
        rt.send(cpu, files, "removeItemAtPath:error:", {s(gh), 0});
        rt.send(cpu, files, "createDirectoryAtPath:withIntermediateDirectories:attributes:error:", {s(docs), 1, 0, 0});
        rt.send(cpu, data, "writeToFile:atomically:", {s(docs + "again.dat"), 1});
        const bool again = read(docs + "again.dat") == "bad";
        fs::remove_all(home, ec);
        fs::create_directory_symlink(other, home, ec);
        const std::string through = read(docs + "save.dat");
        fs::remove(home, ec);
        check(again && through.empty() && contents(other) == before, "folder lock: the home can be emptied and made again, but not swapped for a link");
    }
    fs::remove_all(root, ec);
}
