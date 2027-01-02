// A game reaches its own home and program and nothing else of the app's folder: not the other games, the backups or the
// mods (ProcessConfig::containerPath). Everything is asked the way a game asks, and the other game's folder is compared
// before and after.
#include "runtime/android/Jni.hpp"
#include "runtime/foundation/Foundation.hpp"
#include "runtime/libc/HttpClient.hpp"
#include "runtime/objc/ObjC.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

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
// A server that answers everything.
struct Server : HttpClient {
    void fetch(HttpRequest request, std::function<void(HttpResponse)> done) override {
        HttpResponse r;
        r.status = 200, r.url = request.url, r.body = "downloaded";
        done(r);
    }
};
} // namespace

void runFolderLockTests(const std::function<void(bool, const char*)>& check) {
    std::error_code ec;
    // Not in /tmp: for a game that is its own tmp folder.
    fs::path root;
    for (const fs::path& place : {fs::temp_directory_path(), fs::current_path(), fs::path(std::getenv("HOME") ? std::getenv("HOME") : "/")}) {
        root = place / ("hvm_folder_lock_" + std::to_string(getpid()));
        fs::remove_all(root, ec);
        if (root.string().rfind("/tmp/", 0) != 0 && root.string().rfind("/var/tmp/", 0) != 0 && fs::create_directories(root, ec)) break;
    }
    const fs::path app = root / "app", home = app / "Documents/Apps/game", bundle = app / "Library/Games/game/Game.app", other = app / "Documents/Apps/other";
    put(other / "Documents/save.dat", "theirs");
    put(other / "Library/Preferences/com.other.plist", "<plist version=\"1.0\"><dict><key>theirs</key><string>1</string></dict></plist>");
    put(app / "Library/Games/game/backups/1/Documents/save.dat", "backup");
    put(home / "Documents/save.dat", "mine");
    put(bundle / "data/level.txt", "level");
    put(root / "outside.txt", "system");
    fs::create_symlink(root / "outside.txt", other / "Documents/out", ec);
    put(home / "SaveBackups/1/Documents/save.dat", "kept");
    const uint32_t soundSize = 300000, header[] = {0x46464952, soundSize + 36, 0x45564157, 0x20746d66, 16, 0x20001, 44100, 176400, 0x100004, 0x61746164, soundSize};
    const std::string sound = std::string(reinterpret_cast<const char*>(header), sizeof header) + std::string(soundSize, '\1');   // long enough to be read as it is played
    for (const fs::path& game : {home, other}) put(game / "Documents/song.wav", sound);
    for (const char* name : {"same.db", "same.db-journal", "same.db-wal"}) put(other / "Documents" / name, "");   // of a game that was closed while it saved
    fs::create_directory_symlink(app, root / "alias");   // as /var is /private/var
    const auto before = contents(other), backups = contents(app / "Library/Games/game/backups"), kept = contents(home / "SaveBackups");
    {
        ProcessConfig cfg;
        cfg.homePath = home.string();
        cfg.bundlePath = bundle.string();
        cfg.containerPath = app.string();
        cfg.internetAccess = true;
        cfg.httpClient = std::make_shared<Server>();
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
                                        (app / "Library/Games/game/backups/1/Documents/save.dat").string(), (other / "Documents/out").string(),
                                        gh + "/SaveBackups/1/Documents/save.dat", (home / "savebackups/new.dat").string()}) {
            locked = locked && read(path).empty();
            write(path);
        }
        const uint32_t list = uint32_t(rt.send(cpu, files, "contentsOfDirectoryAtPath:error:", {s(other.string()), 0}));
        locked = locked && !list && !call("_opendir", {t(other.string())}) && int32_t(call("_chdir", {t(other.string())})) == -1 &&
                 int32_t(call("_mkdir", {t((other / "new").string()), 0755})) == -1 && int32_t(call("_mkdir", {t(gh + "/savebackups"), 0755})) == -1 && int32_t(call("_rename", {t(other.string()), t(docs + "taken")})) == -1;
        // On a disk that ignores case this is the folder that is there. So look at the names, not for one.
        for (const auto& e : fs::directory_iterator(home, ec)) locked = locked && e.path().filename() != "savebackups";
        check(locked && !missing && contents(other) == before && contents(app / "Library/Games/game/backups") == backups &&
              !kept.empty() && contents(home / "SaveBackups") == kept,
              "folder lock: another game's files and the backups aren't there for it");

        // Names that the system's calls read differently than they look, or not at all.
        const std::string cut = docs + "save.dat" + std::string(1, '\0') + "/more";
        std::string deep = docs;
        while (deep.size() < 5000) deep += "d/";
        const uint32_t found = uint32_t(rt.send(cpu, files, "contentsAtPath:", {s(cut)}));
        // Two links make a short path longer than one can be. Where it leads can't be looked at, but the file could be opened.
        std::string half;
        for (int i = 0; i < 12; ++i) half += std::string(200, 'n') + "/";
        for (const char* at : {"Documents/", "Documents/long/"}) {
            fs::create_directories(home / at / half, ec);
            fs::create_directory_symlink(half, home / at / "long", ec);
        }
        fs::create_symlink(save, home / "Documents/long/long/evil", ec);
        const bool tooLong = get(home / "Documents/long/long/evil") == "theirs" && read(docs + "long/long/evil").empty();
        fs::remove_all(home / "Documents/long/long", ec);
        fs::remove(home / "Documents/long", ec);
        fs::remove_all(home / "Documents" / std::string(200, 'n'), ec);
        check(!found && tooLong && !fs::exists(home / "Documents" / std::string(200, 'n')) && p.hostPath(cut).starts_with("/dev/null/") && p.hostPath(deep).starts_with("/dev/null/") && read(docs + "save.dat") == "mine",
              "folder lock: a name with a NUL in it and one that is too long lead nowhere");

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
        for (const char* folder : {"Documents/", "Library/Preferences/"})   // the names that a file is first written under
            for (int n = 0; n < 3; ++n) fs::create_symlink(other / "Documents/save.dat", home / (folder + (".hvmtmp" + std::to_string(n))), ec);
        put(home / "Documents/own.dat.hvmtmp", "the game's");
        for (const char* end : {".tmp", ".tmp.tmp"})
            for (const char* name : {"Documents/own.dat", "Documents/list.plist", "Library/Preferences/com.mine.plist", "Library/Preferences/HydrogenVM.UbiquitousKeyValueStore.plist"})
                fs::create_symlink(other / "Documents/save.dat", home / (std::string(name) + end), ec);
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
        const uint32_t list1 = uint32_t(rt.send(cpu, rt.getClass("NSArray"), "arrayWithObject:", {s("entry")}));
        const uint32_t cloud = uint32_t(rt.send(cpu, rt.getClass("NSUbiquitousKeyValueStore"), "defaultStore"));
        rt.send(cpu, cloud, "setObject:forKey:", {s("7"), s("n")});
        const bool wrote = uint32_t(rt.send(cpu, list1, "writeToFile:atomically:", {s(docs + "list.plist"), 1})) && uint32_t(rt.send(cpu, cloud, "synchronize")) &&
                           !uint32_t(rt.send(cpu, data, "writeToFile:atomically:", {s(docs + "a"), 1})) && !fs::exists(home / "Documents/.hvmtmp3") && read(docs + "own.dat") == "bad" && get(home / "Documents/list.plist").find("entry") != std::string::npos;
        bool untouched = get(home / "Documents/own.dat.hvmtmp") == "the game's";
        for (const char* folder : {"Documents/", "Library/Preferences/"})
            for (int n = 0; n < 3; ++n) untouched = untouched && fs::is_symlink(home / (folder + (".hvmtmp" + std::to_string(n))));
        // Its home is a folder of the game's, but not what is next to it, not even for a moment.
        const auto longAgo = fs::file_time_type::clock::now() - std::chrono::hours(24);
        fs::last_write_time(app / "Documents/Apps", longAgo, ec);
        const auto nextTo = fs::last_write_time(app / "Documents/Apps", ec);
        untouched = untouched && !uint32_t(rt.send(cpu, data, "writeToFile:atomically:", {s(gh), 1})) && fs::last_write_time(app / "Documents/Apps", ec) == nextTo;
        // Nor is the name of the player's backups free for a file.
        untouched = untouched && !uint32_t(rt.send(cpu, data, "writeToFile:atomically:", {s(gh + "/savebackups"), 1})) && contents(home / "SaveBackups") == kept;
        for (const auto& e : fs::directory_iterator(home, ec)) untouched = untouched && e.path().filename() != "savebackups";
        // Their folders are links to where another game's would be made, then the game's own again.
        const std::vector<std::string> asides{"Library/Preferences", "tmp"};
        for (const std::string& folder : asides) {
            fs::rename(home / folder, home / "Library/Kept", ec);
            fs::create_directory_symlink(folder == "tmp" ? other / "Documents" : other / "Library/New", home / folder, ec);
            if (folder == "tmp") {
                const int32_t shared = int32_t(call("_shm_open", {t("/seg"), 0x202, 0600}));
                locked = shared == -1;
                call("_tmpnam", {0});
            } else {
                call("_CFPreferencesSetAppValue", {s("n"), s("8"), s("com.mine")});
                prefer("com.new");
                rt.send(cpu, cloud, "synchronize");
            }
            fs::remove(home / folder, ec);
            fs::rename(home / "Library/Kept", home / folder, ec);
        }
        prefer("com.new");
        const bool later = get(home / "Library/Preferences/com.new.plist").find("<string>7</string>") != std::string::npos;
        check(hidden && own && wrote && later && locked && !missing && contents(other) == before, "folder lock: what is written for the game stays in its folders, and comes there again");
        check(untouched, "writing a file for the game leaves every other file alone");

        // Whole or not at all, also under a name that a file can have while it is written.
        const std::string big(48u << 20, 'x'), temporary = (home / "Documents/.hvmtmp3").string();
        std::atomic<int> writes{0}, looks{0};   // an odd writes: it is being written
        std::atomic<bool> over{false};
        bool partly = false, written = true;
        std::thread watch([&] {
            std::error_code none;
            while (!over) {
                const int during = writes;
                if (const auto size = fs::file_size(temporary, none); !none && size != big.size()) partly = true;
                if (during % 2 && during == writes) ++looks;
            }
        });
        for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30); written && looks < 20 && std::chrono::steady_clock::now() < until;) {
            fs::remove(temporary, ec);
            ++writes;
            written = p.writeFile(temporary, big);
            ++writes;
        }
        over = true;
        watch.join();
        check(written && looks >= 20 && !partly && fs::file_size(temporary, ec) == big.size(), "a file is never there by half while it is written");
        fs::remove(temporary, ec);

        // A stream that can't write any more says so, and is no open one.
        std::string events;
        const uint32_t client = p.registerHostFunction("lock stream", [&](Ctx& x) { events += std::to_string(x.cpu.r[1]) + " "; });
        const uint32_t stream = call("_CFWriteStreamCreateWithFile", {0, uint32_t(rt.send(cpu, rt.getClass("NSURL"), "fileURLWithPath:", {s(docs + "stream.txt")}))});
        auto turn = [&] { for (int i = 0; i < 5; ++i) Foundation::mainRunLoop(p).runModeOnce(cpu, 0, "kCFRunLoopDefaultMode"); };
        call("_CFWriteStreamSetClient", {stream, 31, client, p.heap().allocZeroed(20)});
        call("_CFWriteStreamScheduleWithRunLoop", {stream, call("_CFRunLoopGetMain", {}), s("kCFRunLoopDefaultMode")});
        const bool streams = call("_CFWriteStreamOpen", {stream}) == 1 && call("_CFWriteStreamWrite", {stream, t("abc"), 3}) == 3;
        turn();
        const std::string while_ = std::exchange(events, "");
        fs::remove(home / "Documents/stream.txt", ec);
        fs::create_symlink(other / "Documents/save.dat", home / "Documents/stream.txt", ec);
        const bool ended = int32_t(call("_CFWriteStreamWrite", {stream, t("abc"), 3})) == -1 && call("_CFWriteStreamGetStatus", {stream}) == 7 && !call("_CFWriteStreamCanAcceptBytes", {stream});
        turn();
        const uint32_t why = call("_CFWriteStreamCopyError", {stream});
        const int32_t number = why ? int32_t(rt.send(cpu, why, "code")) : 0;
        call("_CFWriteStreamClose", {stream});
        if (while_ != "1 4 4 " || events != "8 " || number != 20) std::printf("    %s, %s, %d\n", while_.c_str(), events.c_str(), number);
        check(streams && while_ == "1 4 4 " && ended && events == "8 " && number == 20 && !missing && contents(other) == before, "a stream that can't write any more has an error and is told once");

        // A download, where its file can be made and where it can't.
        std::string file;   // what the delegate is told: the file's content and the error's number
        int error = 1;
        ObjC::ClassBuilder delegate = rt.defineClass("LockDownload", "NSObject");
        delegate.method("URLSession:downloadTask:didFinishDownloadingToURL:", [&](Ctx& x) { file = get(Foundation::urlFilePath(x, x.mem.read<uint32_t>(x.cpu.r[CPU::kSP]))); }, "v@:@@@")
                .method("URLSession:task:didCompleteWithError:", [&](Ctx& x) {
                    const uint32_t e = x.mem.read<uint32_t>(x.cpu.r[CPU::kSP]);
                    error = e ? int(int32_t(rt.send(x.cpu, e, "code"))) : 0;
                }, "v@:@@@");
        auto download = [&] {
            file = "none", error = 1;
            const uint32_t config = uint32_t(rt.send(cpu, rt.getClass("NSURLSessionConfiguration"), "defaultSessionConfiguration"));
            const uint32_t me = uint32_t(rt.send(cpu, rt.getClass("LockDownload"), "new"));
            const uint32_t session = uint32_t(rt.send(cpu, rt.getClass("NSURLSession"), "sessionWithConfiguration:delegate:delegateQueue:", {config, me, 0}));
            const uint32_t url = uint32_t(rt.send(cpu, rt.getClass("NSURL"), "URLWithString:", {s("http://example.com/file")}));
            rt.send(cpu, uint32_t(rt.send(cpu, session, "downloadTaskWithURL:", {url})), "resume");
            for (int i = 0; i < 50 && error == 1; ++i) Foundation::mainRunLoop(p).runModeOnce(cpu, 0, "kCFRunLoopDefaultMode");
            return file + " " + std::to_string(error);
        };
        const std::string arrived = download();
        fs::rename(home / "tmp", home / "Library/Kept", ec);
        fs::create_directory_symlink(other / "Documents", home / "tmp", ec);
        const std::string refusedOne = download();
        fs::remove(home / "tmp", ec);
        fs::rename(home / "Library/Kept", home / "tmp", ec);
        if (arrived != "downloaded 0" || refusedOne != "none -3000") std::printf("    %s, %s\n", arrived.c_str(), refusedOne.c_str());
        check(arrived == "downloaded 0" && refusedOne == "none -3000" && contents(other) == before, "a download whose file can't be made is told as an error, not as a file");

        // A long sound is opened again when it is to be decoded. The file can be another one by then.
        auto openSound = [&](bool swapped) {
            const uint32_t out = p.heap().allocZeroed(8);
            const uint32_t url = uint32_t(rt.send(cpu, rt.getClass("NSURL"), "fileURLWithPath:", {s(docs + "song.wav")}));
            const uint32_t opened = uint32_t(call("_AudioFileOpenURL", {url, 1, 0, out}));
            if (swapped) fs::remove(home / "Documents/song.wav", ec), fs::create_symlink(other / "Documents/song.wav", home / "Documents/song.wav", ec);
            return opened == 0 && uint32_t(call("_ExtAudioFileWrapAudioFileID", {p.mem().read<uint32_t>(out), 0, out + 4})) == 0;
        };
        const bool ownSound = openSound(false);
        check(ownSound && !openSound(true) && fs::is_symlink(home / "Documents/song.wav"), "folder lock: a long sound isn't read through a link that came later");

        // An interface file that is a folder: the file in it can be a link too.
        fs::create_directories(bundle / "Page.nib", ec);
        fs::create_symlink(other / "Documents/save.dat", bundle / "Page.nib/runtime.nib", ec);
        fs::create_directories(bundle / "Other.nib", ec);
        fs::create_symlink(other / "Documents/save.dat", bundle / "Other.nib/any.nib", ec);
        for (const char* name : {"Page", "Other"})
            try { rt.send(cpu, uint32_t(rt.send(cpu, rt.getClass("NSBundle"), "mainBundle")), "loadNibNamed:owner:options:", {s(name), 0, 0}); } catch (...) {}
        check(log.find("nib " + bundle.string()) == std::string::npos, "folder lock: an interface file isn't read through a link either");

        // A database, and the ones its SQL names.
        const uint32_t out = p.heap().allocZeroed(4);
        const int32_t openedOther = int32_t(call("_sqlite3_open", {t((other / "Documents/new.db").string()), out}));
        call("_sqlite3_close", {p.mem().read<uint32_t>(out)});   // SQLite hands one out also when it couldn't open the file
        const int32_t openedOwn = int32_t(call("_sqlite3_open", {t(docs + "own.db"), out}));
        const uint32_t db = p.mem().read<uint32_t>(out);
        auto sql = [&](const std::string& text) { return int32_t(call("_sqlite3_exec", {db, t(text), 0, 0, 0})); };
        const bool works = sql("CREATE TABLE a(b); INSERT INTO a VALUES(1); ATTACH ':memory:' AS m; CREATE TABLE m.c(d); VACUUM") == 0 &&
                           sql("ATTACH '" + docs + "two.db' AS two; CREATE TABLE two.e(f)") == 0 && fs::file_size(home / "Documents/two.db", ec) > 0;
        // The name can also come with the call.
        auto attach = [&](const std::string& file, const std::string& as) {
            call("_sqlite3_prepare_v2", {db, t("ATTACH ? AS " + as), 0xffffffff, out, 0});
            const uint32_t statement = p.mem().read<uint32_t>(out);
            if (!statement) return -1;
            call("_sqlite3_bind_text", {statement, 1, t(file), 0xffffffff, 0});
            const int32_t rc = int32_t(call("_sqlite3_step", {statement}));
            call("_sqlite3_finalize", {statement});
            return rc;
        };
        const bool bound = attach(docs + "three.db", "three") == 101 && attach((other / "Documents/new.db").string(), "o") != 101 &&
                           attach("file:" + (other / "Documents/new.db").string() + "?vfs=unix", "o") != 101;
        const std::string theirs = (other / "Documents/new.db").string();
        const uint32_t inMemory = p.heap().allocZeroed(4);
        const bool memory = call("_sqlite3_open", {t(":memory:"), inMemory}) == 0 && call("_sqlite3_exec", {p.mem().read<uint32_t>(inMemory), t("CREATE TABLE a(b)"), 0, 0, 0}) == 0;
        call("_sqlite3_open_v2", {t("file:" + theirs + "?vfs=unix"), inMemory, 0x46, 0});
        call("_sqlite3_exec", {p.mem().read<uint32_t>(inMemory), t("CREATE TABLE a(b)"), 0, 0, 0});
        const bool refused = sql("ATTACH '" + theirs + "' AS o") != 0 && sql("ATTACH '" + theirs.substr(0, 1) + "'||'" + theirs.substr(1) + "' AS o") != 0 &&
                             sql("ATTACH 'file:" + theirs + "?vfs=unix' AS o") != 0 && sql("VACUUM INTO '" + theirs + "'") != 0 &&
                             sql("PRAGMA temp_store_directory='" + (home / "Documents").string() + "'") != 0;   // it would be so for every game
        // Also when the name leads there only later.
        // Its other files come and go by the name it had when it was opened: a journal, and in the other way of saving a log.
        const uint32_t third = p.heap().allocZeroed(4);
        auto step = [&](const char* text) { return int32_t(call("_sqlite3_exec", {p.mem().read<uint32_t>(third), t(text), 0, 0, 0})); };
        auto swap = [&](bool away) {
            if (!away) fs::remove(home / "Documents/dbs", ec);
            fs::rename(home / (away ? "Documents/dbs" : "Documents/moved-dbs"), home / (away ? "Documents/moved-dbs" : "Documents/dbs"), ec);
            if (away) fs::create_directory_symlink(other / "Documents", home / "Documents/dbs", ec);
        };
        fs::create_directories(home / "Documents/dbs", ec);
        bool swapped = true;
        for (const bool log : {false, true}) {
            call("_sqlite3_open", {t(docs + "dbs/same.db"), third});
            swapped = swapped && step(log ? "PRAGMA journal_mode=WAL; INSERT INTO a VALUES(1)" : "CREATE TABLE a(b); BEGIN; INSERT INTO a VALUES(1)") == 0;
            if (log) {   // before its first use
                call("_sqlite3_close", {p.mem().read<uint32_t>(third)});
                call("_sqlite3_open", {t(docs + "dbs/same.db"), third});
            }
            swap(true);
            swapped = swapped && step(log ? "INSERT INTO a VALUES(2)" : "COMMIT") != 0;
            call("_sqlite3_close", {p.mem().read<uint32_t>(third)});
            swap(false);
        }
        call("_sqlite3_close", {db});
        check(openedOther != 0 && openedOwn == 0 && works && bound && memory && refused && swapped && !missing && contents(other) == before,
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
        named = named && glob(docs + "none*/../save.dat", 0).empty() && glob(docs + "a*/../save.dat", 0) == Names{docs + "a/../save.dat"} && glob(docs + "save.dat", 0) == all &&
                glob("~/Documents/save.dat", 0x800) == all && glob(docs + "a", 0x8) == Names{docs + "a/"};
        named = named && call("_chdir", {t(docs)}) == 0 && glob("s*.dat", 0) == Names{"save.dat"} && glob("a/../s*.dat", 0) == Names{"a/../save.dat"} && call("_chdir", {t("/")}) == 0;
        check(named && !missing, "folder lock: glob finds the game's files only, also relative to the game's folder and its home");

        // ".." after a link is above where the link leads, not above the link. In the game's own folders too.
        put(home / "Library/Deep/x.dat", "there");
        put(home / "Documents/x.dat", "not this one");
        fs::create_directories(home / "Library/Deep/in/most", ec);
        link("../Library/Deep/in", docs + "away");
        const std::string byLink = docs + "away/../x.dat", byHost = (home / "Documents").string() + "/away/most/../../x.dat";
        bool above = read(byLink) == "there" && read(byHost) == "there" && read(docs + "away/most/../../../Deep/x.dat") == "there" && read(docs + "a/../x.dat") == "not this one";
        for (const auto& [folder, name] : {std::pair{docs, "away/../x.dat"}, {docs + "away", "../x.dat"}, {docs + "a", "../away/./most/../../x.dat"}})
            above = above && call("_chdir", {t(folder)}) == 0 && read(name) == "there";
        above = above && call("_chdir", {t(docs)}) == 0 && call("_chdir", {t("away/..")}) == 0 && read("x.dat") == "there" && read("in/../x.dat") == "there" && call("_chdir", {t("/")}) == 0;
        rt.send(cpu, data, "writeToFile:atomically:", {s(byLink), 1});
        above = above && get(home / "Library/Deep/x.dat") == "bad" && get(home / "Documents/x.dat") == "not this one";
        std::string far = docs;   // and a name that is far too long takes no time
        for (int n = 0; n < 60000; ++n) far += "a/";
        for (int n = 0; n < 60000; ++n) far += "../";
        const auto began = std::chrono::steady_clock::now();
        const std::string farRead = read(far + "x.dat"), farName = far.substr(docs.size()) + "x.dat";
        above = above && farRead.empty() && call("_chdir", {t(docs)}) == 0 && read(farName).empty() && call("_chdir", {t("/")}) == 0 && std::chrono::steady_clock::now() - began < std::chrono::seconds(2);
        check(above && !missing, "\"..\" after a link leads to the folder above its target");
        // After nothing, or after a file, it leads nowhere. Only the parents of the game's folders needn't be on this device.
        put(home / "Documents/x.dat", "not this one");
        const std::string asGuest = "/var/mobile/Applications/../Applications/" + fs::path(gh).filename().string() + "/Documents/x.dat";
        bool nowhere = read(docs + "a/../x.dat") == "not this one" && read(p.guestBundlePath() + "/../Documents/x.dat") == "not this one" && read(asGuest) == "not this one";
        for (const std::string& in : {docs, (home / "Documents/").string()})
            for (const char* name : {"none/../x.dat", "save.dat/../x.dat", "a/none/../../x.dat", "none/../a/../x.dat"}) {
                nowhere = nowhere && read(in + name).empty();
                write(in + name);
            }
        check(nowhere && get(home / "Documents/x.dat") == "not this one" && !missing, "\"..\" after a folder that isn't there leads nowhere");
        // Nor is it made in another game's folder, on the way to one of the game's own.
        const std::string mineAgain = "/../../" + fs::relative(home, app / "Documents/Apps").string() + "/Documents/";
        rt.send(cpu, files, "createDirectoryAtPath:withIntermediateDirectories:attributes:error:", {s(other.string() + "/none" + mineAgain + "made"), 1, 0, 0});
        rt.send(cpu, files, "createDirectoryAtPath:withIntermediateDirectories:attributes:error:", {s(docs + "new/../made"), 1, 0, 0});
        check(!fs::exists(other / "none") && contents(other) == before && fs::is_directory(home / "Documents/made") && !missing, "folder lock: no folder is made in another game's on the way to one of its own");
        fs::remove_all(home / "Documents/made", ec);
        fs::remove_all(home / "Documents/new", ec);

        // A '/' at the end asks for a folder.
        bool folders = call("_chdir", {t(docs)}) == 0;
        for (const std::string& in : {std::string(), std::string("a/../"), docs, docs + "a/../", (home / "Documents/a/../").string()}) {
            const uint32_t info = p.heap().allocZeroed(256);
            for (const char* name : {"save.dat/", "save.dat/.", "none/"}) folders = folders && int32_t(call("_stat", {t(in + name), info})) == -1 && int32_t(call("_open", {t(in + name), 0})) == -1;
            for (const char* name : {"save.dat", "a/", "a/."}) folders = folders && call("_stat", {t(in + name), info}) == 0;
        }
        check(folders && call("_chdir", {t("/")}) == 0 && !missing, "a file with a '/' behind its name isn't there");

        // The working directory is the folder, not the way to it.
        put(home / "Documents/a/x.dat", "in a");
        put(home / "Library/Deep/in/x.dat", "elsewhere");
        const uint32_t room = p.heap().allocZeroed(1024);
        auto where = [&] { return call("_getcwd", {room, 1024}) ? p.readCString(room) : std::string(); };
        auto turnTo = [&](const std::string& target) { fs::remove(home / "Documents/turn", ec); return link(target, docs + "turn") == 0; };
        bool same = true;
        for (const bool byClass : {false, true})
            for (const auto& [to, folder, text] : {std::tuple{docs + "turn", docs + "a", "in a"}, {docs + "turn/..", gh + "/Documents", "not this one"}, {(home / "Documents/turn").string(), docs + "a", "in a"}}) {
                same = same && turnTo("a") && (byClass ? uint32_t(rt.send(cpu, files, "changeCurrentDirectoryPath:", {s(to)})) & 0xff : call("_chdir", {t(to)}) == 0) && where() == folder && read("x.dat") == text &&
                        turnTo("../Library/Deep/in") && where() == folder && read("x.dat") == text;
                call("_chdir", {t("/")});
            }
        same = same && int32_t(call("_chdir", {t(docs + "save.dat")})) == -1 && int32_t(call("_chdir", {t(docs + "none")})) == -1;
        check(same && where() == "/" && !missing, "the working directory stays the same folder when a link on the way to it changes");

        // A link of the game's own is its to look at, move and take away, wherever it leads. What is there stays out of reach.
        const uint32_t st = p.heap().allocZeroed(256), type = s("NSFileType");
        bool itsOwn = true;
        for (const std::string target : {"../../other/Documents/save.dat", "../../other", "../../../../Library/Games/game/backups", "../SaveBackups"}) {   // a full path would be kept as a harmless one
            const std::string at = docs + "lead", to = docs + "led";
            for (const char* how : {"_unlink", "_remove", "remove", "moved"}) {
                itsOwn = itsOwn && link(target, at) == 0 && call("_lstat", {t(at), st}) == 0 && int32_t(call("_readlink", {t(at), room, 1024})) > 0 &&
                         int32_t(call("_stat", {t(at), st})) == -1 && int32_t(call("_lstat", {t(at + "/"), st})) == -1 && read(at).empty() && link(docs + "save.dat", at) == -1;
                const uint32_t about = uint32_t(rt.send(cpu, files, "attributesOfItemAtPath:error:", {s(at), 0}));
                itsOwn = itsOwn && about && Foundation::utf8(x, uint32_t(rt.send(cpu, about, "objectForKey:", {type}))) == "NSFileTypeSymbolicLink";
                if (how == std::string("moved")) {
                    itsOwn = itsOwn && call("_rename", {t(at), t(to)}) == 0 && uint32_t(rt.send(cpu, files, "moveItemAtPath:toPath:error:", {s(to), s(at), 0})) &&
                             !uint32_t(rt.send(cpu, files, "copyItemAtPath:toPath:error:", {s(docs + "save.dat"), s(at), 0})) && fs::is_symlink(home / "Documents/lead");
                    put(home / "tmp/new", "mine");
                    itsOwn = itsOwn && call("_rename", {t(gh + "/tmp/new"), t(at)}) == 0 && read(at) == "mine" && call("_unlink", {t(at)}) == 0;
                } else if (how[0] == '_') itsOwn = itsOwn && call(how, {t(at)}) == 0;
                else itsOwn = itsOwn && uint32_t(rt.send(cpu, files, "removeItemAtPath:error:", {s(at), 0}));
                itsOwn = itsOwn && !fs::exists(fs::symlink_status(home / "Documents/lead", ec)) && !fs::exists(fs::symlink_status(home / "Documents/led", ec));
            }
        }
        check(itsOwn && !missing && contents(other) == before && contents(app / "Library/Games/game/backups") == backups && contents(home / "SaveBackups") == kept,
              "folder lock: a game can take its own link away, wherever that leads");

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
        bool told = target && Foundation::utf8(x, target) == docs + "save.dat" && read(docs + "a/kept") == "mine";
        // A relative one is told as it was given, by both, and with the size that it has. A full one is told as such.
        const auto answers = [&](const std::string& at, const std::string& to) {
            const uint32_t said = uint32_t(rt.send(cpu, files, "destinationOfSymbolicLinkAtPath:error:", {s(at), 0}));
            std::memset(p.mem().host(room), 0, 1024);
            const int32_t length = int32_t(call("_readlink", {t(at), room, 1024})), size = int32_t(to.size());
            const bool all = said && Foundation::utf8(x, said) == to && length == size && p.readCString(room) == to && call("_lstat", {t(at), st}) == 0 && p.mem().read<uint32_t>(st + 60) == to.size();
            std::memset(p.mem().host(room), 0, 1024);
            return all && call("_readlink", {t(at), room, 4}) == 4 && p.readCString(room) == to.substr(0, 4) && p.mem().read<uint32_t>(room + 4) == 0;
        };
        for (const std::string to : {"../save.dat", "./b/../../save.dat", ".//../save.dat", ".///../save.dat", "none/yet"}) {
            fs::remove(home / "Documents/a/way", ec);
            rt.send(cpu, files, "createSymbolicLinkAtPath:withDestinationPath:error:", {s(docs + "a/way"), s(to), 0});
            told = told && answers(docs + "a/way", to) && read(docs + "a/way") == (to == "none/yet" ? "" : "mine");
        }
        told = told && answers(docs + "a/kept", docs + "save.dat") && answers(docs + "data", p.guestBundlePath() + "/data");
        // A full one stays as it is too. ".." after a link is the folder above where that leads.
        put(home / "Library/Deep/x.dat", "deep");
        turnTo("../Library/Deep/in");
        for (const auto& [to, text] : {std::pair{docs + "turn/../x.dat", "deep"}, {docs + "a/./x.dat", "in a"}, {docs + "a", ""}, {gh + "/Documents", ""}, {gh, ""}, {gh + "/Library/Deep/x.dat", "deep"}}) {
            fs::remove(home / "Documents/a/way", ec);
            told = told && link(to, docs + "a/way") == 0 && answers(docs + "a/way", to) && (!*text || read(docs + "a/way") == text);
        }
        const auto errorAt = [&](const std::string& at) { return int32_t(call("_readlink", {t(at), room, 1024})) == -1 ? p.mem().read<uint32_t>(p.currentThread().errnoAddr) : 0; };
        told = told && call("_readlink", {t(docs + "a/way"), room, 0}) == 0 && errorAt(docs + "none") == 2 && errorAt(docs + "save.dat") == 22 && errorAt(docs + "save.dat/x") == 20;
        for (const auto& [name, code] : {std::pair{"none", 4u}, {"save.dat", 512u}}) {   // NSFileNoSuchFileError, NSFileWriteUnknownError
            const uint32_t nothing = uint32_t(rt.send(cpu, files, "destinationOfSymbolicLinkAtPath:error:", {s(docs + name), room}));
            told = told && !nothing && uint32_t(rt.send(cpu, p.mem().read<uint32_t>(room), "code")) == code;
        }
        // The same in a folder that is reached through a link and is really somewhere else.
        link("a/b", docs + "short");
        for (const char* name : {"short/one", "short/two"}) {
            if (std::string(name) == "short/one") link(docs + "save.dat", docs + name);
            else rt.send(cpu, files, "createSymbolicLinkAtPath:withDestinationPath:error:", {s(docs + name), s(docs + "save.dat"), 0});
            const uint32_t to = uint32_t(rt.send(cpu, files, "destinationOfSymbolicLinkAtPath:error:", {s(docs + name), 0}));
            told = told && read(docs + name) == "mine" && to && Foundation::utf8(x, to) == docs + "save.dat";
        }
        check(told && !missing, "a game reads its links as it made them");
        fs::create_directories(root / "moved", ec);
        fs::copy(home / "Documents", root / "moved/Documents", fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
        put(root / "moved/Documents/save.dat", "copy");
        check(get(root / "moved/Documents/a/kept") == "copy", "a link made with NSFileManager leads to the same file after the folder has moved");

        // A game that clears everything it can, its home included, can save again.
        const bool stays = int32_t(call("_rename", {t(gh), t(p.guestBundlePath() + "/home")})) == -1 &&
                           !uint32_t(rt.send(cpu, files, "moveItemAtPath:toPath:error:", {s(gh), s(p.guestBundlePath() + "/home"), 0})) && fs::exists(home / "Documents/save.dat");
        rt.send(cpu, files, "removeItemAtPath:error:", {s(gh), 0});
        const bool kept = stays && get(home / "SaveBackups/1/Documents/save.dat") == "kept" && !fs::exists(home / "Documents");
        fs::remove_all(home, ec);
        rt.send(cpu, files, "createDirectoryAtPath:withIntermediateDirectories:attributes:error:", {s(docs), 1, 0, 0});
        rt.send(cpu, data, "writeToFile:atomically:", {s(docs + "again.dat"), 1});
        const bool again = read(docs + "again.dat") == "bad";
        fs::remove_all(home, ec);
        fs::create_directory_symlink(other, home, ec);
        const std::string through = read(docs + "save.dat");
        fs::remove(home, ec);
        check(kept && again && through.empty() && contents(other) == before,
              "folder lock: the home can be emptied, without the player's backups in it, and made again, but not moved away or swapped for a link");
    }
    {   // Linux takes no buffer without room for the answer.
        ProcessConfig cfg;
        cfg.homePath = (root / "android").string();
        cfg.bundlePath = bundle.string();
        cfg.androidLib = (bundle / "lib/libgame.so").string();
        put(root / "android/Documents/save.dat", "mine");
        fs::create_symlink("save.dat", root / "android/Documents/link", ec);
        Process p(cfg);
        auto& cpu = p.mainThread().cpu;
        cpu.r[CPU::kSP] = p.heap().allocZeroed(65536) + 65536 - 256;
        if (!p.currentThread().errnoAddr) p.currentThread().errnoAddr = p.heap().allocZeroed(4);
        const uint32_t link = p.allocCString(p.guestHomePath() + "/Documents/link"), room = p.heap().allocZeroed(64);
        const auto readlink = [&](uint32_t size) { return int32_t(p.callGuest(cpu, p.lookupSymbol("_readlink").value_or(0), {link, room, size})); };
        check(readlink(64) == 8 && p.readCString(room) == "save.dat" && readlink(0) == -1 && p.mem().read<uint32_t>(p.currentThread().errnoAddr) == 22, "readlink without room is an error for an Android game");
    }
    {   // "Boot into Android": Android's own files are in the app's folder too.
        const fs::path system = app / "Library/AndroidSystem";
        put(system / "fonts/Clock.ttf", "font");
        ProcessConfig cfg;
        cfg.homePath = (app / "Library/AndroidPhone").string();
        cfg.bundlePath = (system / "apps/Launcher.app").string();
        cfg.androidSystem = system.string();
        cfg.androidApps = {bundle.string()};
        cfg.containerPath = app.string();
        fs::create_directories(cfg.bundlePath, ec);
        fs::create_directories(cfg.homePath, ec);
        Process p(cfg);
        check(get(p.hostPath("/system/fonts/Clock.ttf")) == "font" && get(p.hostPath("/data/app/0/data/level.txt")) == "level" &&
              get(p.hostPath((other / "Documents/save.dat").string())).empty() && get(p.hostPath("/system/../Documents/Apps/other/Documents/save.dat")).empty(),
              "folder lock: Android's own apps reach Android's files and the installed games, but no game's save");
    }
    // Its home and its program's folder aren't the game's to take away or to replace. With a link to another game's folder in
    // their place, that one would be taken for its own at the next start.
    {
        const fs::path mine = app / "Documents/Apps/second", program = app / "Library/Games/second/S.app";
        fs::create_directories(program, ec);
        const auto start = [&](const fs::path& container) {
            ProcessConfig cfg;
            cfg.homePath = mine.string();
            cfg.bundlePath = program.string();
            cfg.containerPath = container.string();
            auto p = std::make_unique<Process>(cfg);
            p->mainThread().cpu.r[CPU::kSP] = p->heap().allocZeroed(65536) + 65536 - 256;
            if (!p->currentThread().errnoAddr) p->currentThread().errnoAddr = p->heap().allocZeroed(4);
            return p;
        };
        const auto is = [&](const fs::path& folder) { struct stat st; return ::lstat(folder.c_str(), &st) == 0 && S_ISDIR(st.st_mode) ? uint64_t(st.st_ino) : 0; };
        {
            const auto p = start(app);
            auto& cpu = p->mainThread().cpu;
            Ctx x{*p, cpu, p->mem()};
            auto& rt = ObjC::rt(*p);
            const auto call = [&](const char* name, std::initializer_list<std::string> args) {
                std::vector<uint32_t> all;
                for (const std::string& a : args) all.push_back(p->allocCString(a));
                return uint32_t(p->callGuest(cpu, *p->lookupSymbol(name), all)) == 0;   // the other half is what was in r1
            };
            const uint32_t files = uint32_t(rt.send(cpu, rt.getClass("NSFileManager"), "defaultManager"));
            const auto ask = [&](const char* what, const std::string& a, const std::string& b = {}) {
                const uint32_t first = Foundation::makeString(x, a);
                return (uint32_t(b.empty() ? rt.send(cpu, files, what, {first, 0}) : rt.send(cpu, files, what, {first, Foundation::makeString(x, b), 0})) & 0xff) != 0;
            };
            auto& java = Android::jni(*p);
            const auto file = [&](const std::string& path) { const auto f = java.newObject("java/io/File"); java.get(f)->str = path; return f; };
            const auto javaDelete = [&](const std::string& path) { return java.invoke(x, java.methodId("java/io/File", "delete", "()Z", false), file(path), {}) != 0; };
            const auto javaRename = [&](const std::string& from, const std::string& to) { return java.invoke(x, java.methodId("java/io/File", "renameTo", "(Ljava/io/File;)Z", false), file(from), {file(to)}) != 0; };
            put(mine / "Documents/a", "a");
            fs::create_symlink("a", mine / "Documents/b", ec);
            fs::create_symlink("../../other/Documents/save.dat", mine / "Documents/c", ec);
            const std::string own = p->guestHomePath() + "/Documents/";
            check(javaRename(own + "a", own + "d") && javaRename(own + "c", own + "e") && fs::is_symlink(mine / "Documents/e") && javaDelete(own + "b") && javaDelete(own + "d") && javaDelete(own + "e") && !javaDelete(own + "a") &&
                  fs::is_empty(mine / "Documents", ec) && contents(other) == before, "folder lock: an Android game can move and delete its own files and links");
            fs::create_symlink("Documents", mine / "SaveBackups", ec);
            const std::string kept = p->guestHomePath() + "/SaveBackups";
            check(!call("_unlink", {kept}) && !call("_remove", {kept}) && !javaDelete(kept) && !ask("removeItemAtPath:error:", kept) && !javaRename(kept, own + "f") && fs::is_symlink(mine / "SaveBackups"),
                  "folder lock: the place of the player's backups isn't the game's, whatever is there");
            bool safe = true;
            for (const auto& [folder, guest, aside] : {std::tuple{mine, p->guestHomePath(), p->guestBundlePath()}, {program, p->guestBundlePath(), p->guestHomePath()}}) {
                const std::string alias = (root / "alias" / fs::relative(folder, app)).string(), theirs = fs::relative(other, folder.parent_path()).string();
                for (const std::string& name : {guest, folder.string(), guest + "/", guest + "//", guest + "/.", guest + "/in/..", alias, alias + "/"}) {
                    for (int way = 0; way < 12; ++way) {
                        for (const fs::path& all : {mine, program}) for (const auto& e : fs::directory_iterator(all, ec)) fs::remove_all(e.path(), ec);
                        safe = safe && fs::is_empty(mine, ec) && fs::is_empty(program, ec);   // or it would stay for that reason
                        const uint64_t before = is(folder);
                        const std::string to = aside + "/taken", empty = aside + "/empty";
                        fs::create_directory((aside == p->guestHomePath() ? mine : program) / "empty", ec);
                        const bool done = way == 0 ? call("_rmdir", {name}) : way == 1 ? call("_remove", {name}) : way == 2 ? call("_unlink", {name}) : way == 3 ? call("_rename", {name, to}) :
                                          way == 4 ? call("_rename", {empty, name}) : way == 5 ? ask("removeItemAtPath:error:", name) : way == 6 ? ask("moveItemAtPath:toPath:error:", name, to) :
                                          way == 7 ? ask("moveItemAtPath:toPath:error:", empty, name) : way == 8 ? call("_symlink", {theirs, name}) : way == 9 ? javaDelete(name) :
                                          way == 10 ? javaRename(name, to) : javaRename(empty, name);
                        if (done || !before || is(folder) != before) { std::printf("    %s: way %d\n", name.c_str(), way); safe = false; fs::remove_all(folder, ec); fs::create_directories(folder, ec); }
                    }
                }
                // And when something else has taken it away meanwhile, no link comes there.
                for (const std::string& name : {guest, folder.string(), guest + "/", alias}) {
                    for (int way = 0; way < 7; ++way) {
                        fs::remove_all(folder, ec);
                        const std::string lead = aside + "/lead";
                        fs::remove(aside == p->guestHomePath() ? mine / "lead" : program / "lead", ec);
                        call("_symlink", {theirs, lead});
                        const bool done = way == 0 ? call("_symlink", {theirs, name}) : way == 1 ? ask("createSymbolicLinkAtPath:withDestinationPath:error:", name, theirs) : way == 2 ? call("_rename", {lead, name}) :
                                          way == 3 ? ask("linkItemAtPath:toPath:error:", lead, name) : way == 4 ? ask("copyItemAtPath:toPath:error:", lead, name) : way == 5 ? ask("moveItemAtPath:toPath:error:", lead, name) : javaRename(lead, name);
                        if (done || fs::is_symlink(folder)) { std::printf("    %s: link %d\n", name.c_str(), way); safe = false; fs::remove(folder, ec); }
                    }
                    fs::create_directories(folder, ec);
                }
            }
            check(safe && contents(other) == before, "folder lock: the home and the program's folder can't be taken away or replaced");
        }
        bool refused = true;
        for (const auto& [folder, container] : {std::pair{mine, app}, {program, app}, {mine, root / "alias"}, {program, root / "alias"}}) {
            fs::remove_all(folder, ec);
            fs::create_directory_symlink(other, folder, ec);
            const auto p = start(container);
            const std::string save = (folder == mine ? p->guestHomePath() : p->guestBundlePath()) + "/Documents/save.dat";
            refused = refused && fs::is_symlink(folder) && p->hostPath(save).starts_with("/dev/null/") && p->hostPath((folder / "Documents/save.dat").string()).starts_with("/dev/null/") &&
                      p->hostPath((other / "Documents/save.dat").string()).starts_with("/dev/null/") && !p->writeFile((folder / "Documents/save.dat").string(), "bad") && !p->makeFolder((folder / "Documents/new").string());
            fs::remove(folder, ec);
            fs::create_directories(folder, ec);
        }
        check(refused && contents(other) == before, "folder lock: a link in the place of the home or the program's folder doesn't make another game's folder its own");
        // A link that stands outside of the app's folder isn't a game's work, but of whoever started it.
        fs::create_directories(root / "lone/S.app", ec);
        fs::create_directory_symlink("lone", root / "by-link", ec);
        ProcessConfig cfg;
        cfg.homePath = cfg.containerPath = (root / "by-link").string();
        cfg.bundlePath = (root / "by-link/S.app").string();
        Process lone(cfg);
        check(lone.writeFile(lone.homePath() + "/Documents/save.dat", "mine") && lone.hostPath(lone.guestHomePath() + "/Documents/save.dat") == lone.homePath() + "/Documents/save.dat" && get(root / "lone/Documents/save.dat") == "mine",
              "folder lock: the app's folder itself, and a home that is all of it, can be behind a link");
        const auto p = start(app);
        check(p->writeFile((mine / "Documents/save.dat").string(), "mine") && p->hostPath(p->guestHomePath() + "/Documents/save.dat") == (mine / "Documents/save.dat").string(), "and with its own folders back it can save");
    }
    // The same game twice, stopped the first time in the middle of a change to its database.
    int32_t changed[2] = {-1, -1};
    for (int32_t& result : changed) {
        ProcessConfig cfg;
        cfg.homePath = home.string();
        cfg.bundlePath = bundle.string();
        Process p(cfg);
        auto& cpu = p.mainThread().cpu;
        cpu.r[CPU::kSP] = p.heap().allocZeroed(65536) + 65536 - 256;
        const uint32_t out = p.heap().allocZeroed(4);
        auto call = [&](const char* name, std::initializer_list<uint32_t> args) { return uint32_t(p.callGuest(cpu, *p.lookupSymbol(name), args)); };
        call("_sqlite3_open", {p.allocCString(p.guestHomePath() + "/Documents/left.db"), out});
        result = int32_t(call("_sqlite3_exec", {p.mem().read<uint32_t>(out), p.allocCString("BEGIN IMMEDIATE; CREATE TABLE a(b)"), 0, 0, 0}));
        call("_sqlite3_prepare_v2", {p.mem().read<uint32_t>(out), p.allocCString("SELECT * FROM a"), 0xffffffff, out, 0});
    }
    check(changed[0] == 0 && changed[1] == 0, "a database that a stopped game had open isn't locked when it starts again");
    fs::remove_all(root, ec);
}
