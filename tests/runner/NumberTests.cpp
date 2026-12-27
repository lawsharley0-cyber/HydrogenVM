// "Change a number" (runtime/NumberFinder.hpp): a small game keeps the same number in every way that a real one does, and
// next to it stands what only looks like it. The player types what is on the screen, and never the address.
#include "runtime/NumberFinder.hpp"
#include "runtime/Process.hpp"
#include "runtime/Rest.hpp"
#include "runtime/Session.hpp"
#include "runtime/android/Jni.hpp"
#include "runtime/foundation/Foundation.hpp"

#include <atomic>
#include <bit>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>

using namespace Hydrogen;
using namespace Hydrogen::Runtime;
namespace fs = std::filesystem;

namespace {

using Check = std::function<void(bool, const char*)>;
using Answer = NumberFinder::Answer;
using Result = NumberFinder::Result;

struct Game {
    fs::path home;
    Process p;
    CPU::Cpu& cpu;
    Ctx x;
    ObjC::Runtime& r;
    std::vector<std::string>* log;
    explicit Game(const char* name, bool android = false, std::vector<std::string>* lines = nullptr, const std::string& record = {}, bool internet = false)
        : home(fs::temp_directory_path() / ("hvm-numbers-" + std::to_string(::getpid()) + "-" + name)), p(config(home, android, lines, record, internet)),
          cpu(p.mainThread().cpu), x{p, cpu, p.mem()}, r(ObjC::rt(p)), log(lines) {
        p.mainThread().stackBase = p.heap().allocZeroed(65536);
        p.mainThread().stackSize = 65536;
        cpu.r[CPU::kSP] = p.mainThread().stackBase + 65536 - 1024;
    }
    ~Game() { std::error_code ec; fs::remove_all(home, ec); }
    static ProcessConfig config(const fs::path& home, bool android, std::vector<std::string>* lines, const std::string& record, bool internet) {
        fs::remove_all(home);
        fs::create_directories(home);
        ProcessConfig cfg;
        cfg.homePath = home.string();
        cfg.recordPath = record;
        cfg.internetAccess = internet;
        cfg.log = [lines](LogLevel, const std::string& line) { if (lines) lines->push_back(line); };
        if (android) {
            fs::path dex = "tests/android/java/numbers.dex";
            if (!fs::exists(dex)) dex = fs::path(__FILE__).parent_path().parent_path() / "android/java/numbers.dex";
            fs::copy_file(dex, home / "classes.dex", fs::copy_options::overwrite_existing);
            cfg.bundlePath = cfg.homePath;
            cfg.androidLib = cfg.homePath + "/libgame.so";
            cfg.phoneMode = true;
        }
        return cfg;
    }
    // The player pauses the game, does this and goes on. This thread is the game's main thread.
    template <class Work> auto paused(Work work) {
        decltype(work()) result{};
        p.setBackgrounded(true);
        p.enterBackground();
        std::thread player([&] { result = work(); p.enterForeground(); });
        p.waitWhileBackgrounded();
        player.join();
        return result;
    }
    Result find(double value, double step = 1) { return paused([&] { return p.numbers().find({value, step}); }); }
    Result change(double to) { return paused([&] { return p.numbers().change(to); }); }
    std::vector<NumberFinder::Number> list() { return paused([&] { return p.numbers().list(); }); }

    // The next picture. It comes late enough for another look into the game's lists.
    void picture() {
        std::this_thread::sleep_for(std::chrono::milliseconds(110));
        p.noteTick();
    }
    // Another of the game's threads, inside of a function of ours.
    uint32_t inside(const char* name, void (*what)(Ctx&)) { return p.startThread(p.registerHostFunction(name, what), 0, 64u << 10, false); }

    uint32_t block(uint32_t size = 64) { return p.heap().allocZeroed(size); }
    template <class T> void put(uint32_t at, T v) { p.mem().write<T>(at, v); }
    template <class T> T get(uint32_t at) { return p.mem().read<T>(at); }
    uint32_t send(uint32_t obj, const char* sel, std::initializer_list<uint32_t> args = {}) { return uint32_t(r.send(cpu, obj, sel, args)); }
    uint32_t string(const char* text) { return Foundation::constString(p, text); }
    uint32_t number(int64_t v) { return Foundation::makeNumberInt(x, v, true); }
    int32_t intOf(uint32_t obj) { return int32_t(send(obj, "intValue")); }
};

// ------------------------------------------------------------------------------ in memory ---

void kindsInMemory(const Check& check) {
    Game g("kinds");
    const uint32_t a = g.block(), b = g.block(), decoy = g.block();
    const uint32_t key = 0x5A17C0DE;
    const auto keep = [&](int coins) {
        g.put<int32_t>(a, coins);
        g.put<int16_t>(a + 10, int16_t(coins));
        g.put<float>(a + 16, float(coins));
        g.put<double>(a + 20, coins);          // 4 bytes off: an iPhone's structs have them there
        g.put<uint32_t>(b, key);
        g.put<uint32_t>(b + 4, key ^ uint32_t(coins));
        g.put<uint32_t>(b + 16, key);
        g.put<uint32_t>(b + 20, key ^ std::bit_cast<uint32_t>(float(coins)));
    };
    keep(350);
    for (uint32_t i = 0; i < 8; ++i) g.put<int32_t>(decoy + i * 4, 350);   // the price of something, for one
    const Result first = g.find(350);
    keep(320);
    g.put<int32_t>(decoy + 4, 319);
    const Result second = g.find(320);
    check(first.answer == Answer::Done && first.places >= 11 && second.answer == Answer::Done && second.places == 6,
          "numbers: only the places that went along with the number are left");
    const Result done = g.change(9999);
    check(done.answer == Answer::Done && done.places == 6 && g.get<int32_t>(a) == 9999 && g.get<int16_t>(a + 10) == 9999 && g.get<float>(a + 16) == 9999 && g.get<double>(a + 20) == 9999,
          "numbers: whole numbers of both sizes and both kinds of fractions are found and changed");
    check((g.get<uint32_t>(b) ^ g.get<uint32_t>(b + 4)) == 9999 && std::bit_cast<float>(g.get<uint32_t>(b + 16) ^ g.get<uint32_t>(b + 20)) == 9999 && g.get<uint32_t>(b) == key,
          "numbers: so are those that a game hides behind a key");
    bool others = g.get<int32_t>(decoy) == 350 && g.get<int32_t>(decoy + 4) == 319 && g.get<int16_t>(a + 8) == 0 && g.get<int16_t>(a + 12) == 0;
    check(others, "numbers: nothing else changes");

    // One that needs 64 bits, and one that fits in a byte.
    Game big("big");
    const uint32_t c = big.block();
    big.put<int64_t>(c + 4, 5'000'000'000);
    big.put<uint8_t>(c + 33, 200);
    const Result wide = big.find(5'000'000'000);
    const Result most = big.change(7'000'000'000);
    check(wide.places == 1 && most.answer == Answer::Done && big.get<int64_t>(c + 4) == 7'000'000'000, "numbers: a number with 64 bits");
    big.p.numbers().startOver();
    big.find(200);
    big.put<uint8_t>(c + 33, 199);
    const Result byte = big.find(199);
    const bool tooBig = big.change(256).answer == Answer::TooBig;
    check(byte.places == 1 && byte.most == 255 && tooBig && big.get<uint8_t>(c + 33) == 199 && big.change(255).answer == Answer::Done && big.get<uint8_t>(c + 33) == 255 && big.get<uint8_t>(c + 34) == 0,
          "numbers: the player hears how much fits, and nothing spills over");

    // Two small ones that went along by chance have no room for it, and the player isn't told what those say.
    Game mixed("mixed");
    const uint32_t m = mixed.block();
    for (const int points : {1090, 1070}) {
        mixed.put<int32_t>(m, points);
        mixed.put<int16_t>(m + 8, int16_t(points));
        mixed.put<int16_t>(m + 14, int16_t(points));
        mixed.find(points);
    }
    const Result points = mixed.change(500000);
    check(points.places == 3 && mixed.get<int32_t>(m) == 500000 && mixed.list()[0].value == 500000, "numbers: the list says what the widest place has");

    // A slip of the finger: 32 for 320.
    Game slip("slip");
    const uint32_t s = slip.block();
    slip.put<int32_t>(s, 7350);
    slip.find(7350);
    slip.put<int32_t>(s, 7320);
    const Result typo = slip.find(732), right = slip.find(7320);
    check(typo.answer == Answer::None && right.answer == Answer::Done && right.places == 1, "numbers: a wrong number doesn't end the search");
    slip.p.numbers().startOver();
    check(slip.find(987654321).answer == Answer::None && slip.find(7320).places == 1, "numbers: nor is one that isn't there the beginning of one");

    // The coins, and two copies that the game made of them: one for the save, one for the best day.
    Game copies("copies");
    const uint32_t e = copies.block();
    const auto all = [&](int v) { for (uint32_t i = 0; i < 3; ++i) copies.put<int32_t>(e + i * 8, v); };
    all(812);
    copies.find(812);
    all(806);
    copies.find(806);
    const int id = copies.change(9000).id;
    copies.put<int32_t>(e + 8, 8940);   // the player buys something
    const double now = copies.list()[0].value;
    copies.paused([&] { return copies.p.numbers().set(id, 9500); });
    check(now == 8940 && copies.get<int32_t>(e) == 9500 && copies.get<int32_t>(e + 8) == 9500 && copies.get<int32_t>(e + 16) == 9500,
          "numbers: the place that moves is the one on the screen, and the copies follow");

    // Below zero.
    Game minus("minus");
    const uint32_t d = minus.block();
    minus.put<int32_t>(d, -40);
    minus.put<int16_t>(d + 8, -40);
    minus.find(-40);
    minus.put<int32_t>(d, -55);
    minus.put<int16_t>(d + 8, -55);
    const Result below = minus.find(-55);
    const Result up = minus.change(12);
    const auto listed = minus.list();
    check(below.places == 2 && up.answer == Answer::Done && minus.get<int32_t>(d) == 12 && minus.get<int16_t>(d + 8) == 12 && listed.size() == 1 && listed[0].before == -55 && listed[0].value == 12,
          "numbers: one below zero");
}

void whatTheScreenShows(const Check& check) {
    Game g("shown");
    const uint32_t a = g.block();
    g.put<int32_t>(a, 12534);      // 12.5K on the screen
    g.put<int32_t>(a + 8, 12601);  // 12.6K
    g.put<float>(a + 16, 12466.5f);
    const Result first = g.find(12500, 100);
    g.put<int32_t>(a, 13077);
    g.put<float>(a + 16, 13120.25f);
    const Result second = g.find(13100, 100);
    const Result third = g.change(50000);
    check(first.answer == Answer::Done && second.places == 2 && third.places == 2 && g.get<int32_t>(a) == 50000 && g.get<float>(a + 16) == 50000 && g.get<int32_t>(a + 8) == 12601,
          "numbers: 12.5K is what a game shortens like that");
    const int id = third.id;
    const Result back = g.paused([&] { return g.p.numbers().putBack(id); });
    check(back.answer == Answer::Done && g.get<int32_t>(a) == 13077 && g.get<float>(a + 16) == 13120.25f, "numbers: put back is exactly what was there, not what the screen said");

    Game m("money");
    const uint32_t b = m.block();
    m.put<int32_t>(b, 250);        // cents
    m.put<float>(b + 8, 2.5f);
    m.put<int32_t>(b + 16, 2);
    const Result cents = m.find(2.5, 0.01);
    m.put<int32_t>(b, 300);
    m.put<float>(b + 8, 3);
    const Result whole = m.find(3);   // the player leaves the ".00" away
    const Result rich = m.change(99.95);
    check(cents.places >= 2 && whole.places == 2 && rich.answer == Answer::Done && m.get<int32_t>(b) == 9995 && std::abs(m.get<float>(b + 8) - 99.95f) < 0.001f,
          "numbers: 2.50 may be 250 cents");

    Game f("rounded");
    const uint32_t c = f.block();
    f.put<float>(c, 349.62f);      // a game rounds it, or cuts it off
    f.put<float>(c + 8, 351.0f);
    f.put<float>(c + 16, 123456789.0f);
    const Result near = f.find(350);
    f.p.numbers().startOver();
    const Result far = f.find(123456789);
    check(near.places == 1 && far.places == 1, "numbers: a fraction is found by what the screen makes of it");
}

void whatIsLeftAlone(const Check& check) {
    Game g("alone");
    // 350 by chance: half of another number, and two words that have nothing to do with each other.
    const uint32_t a = g.block();
    g.put<int32_t>(a, 350);
    g.put<uint32_t>(a + 8, 0x10002000);
    g.put<uint32_t>(a + 12, 0x10002000 ^ 350);
    g.put<uint16_t>(a + 20, 350);
    g.put<uint16_t>(a + 22, 7);
    const Result first = g.find(350);
    const Result done = g.change(1000);
    check(first.places == 1 && done.places == 1 && g.get<int32_t>(a) == 1000 && g.get<uint32_t>(a + 12) == (0x10002000u ^ 350) && g.get<uint16_t>(a + 20) == 350,
          "numbers: what is likely chance stays as it is until the number has moved once");

    // Eight bytes that begin in one piece of memory and end in the next. The heap has them side by side.
    Game e("edge");
    uint32_t left = e.block(16), right = e.block(16);
    while (right != left + 16) left = right, right = e.block(16);
    e.put<double>(left + 12, 6543.25);
    check(e.find(6543.25, 0.01).answer == Answer::None, "numbers: one that sticks out of its piece of memory is none");
    // The game gives a place back before the player has typed the new number.
    const uint32_t gone = e.block(48), large = e.block(512 * 1024), stays = e.block(48);
    for (const uint32_t at : {gone, large, stays}) e.put<int32_t>(at + 8, 8642);
    const Result all = e.find(8642);
    check(all.places == 3, "numbers: a search that found nothing doesn't matter to the next one");
    e.p.heap().free(gone);
    e.p.heap().free(large);
    const bool isAgain = e.block(512 * 1024) == large;   // it is something else now, that happens to have the same number
    e.put<int32_t>(large + 8, 8642);
    const Result only = e.change(9000);
    check(isAgain && only.places == 1 && e.get<int32_t>(gone + 8) == 8642 && e.get<int32_t>(large + 8) == 8642 && e.get<int32_t>(stays + 8) == 9000,
          "numbers: nothing is changed in memory that was given back before");

    // Below the stack pointer is what functions left there when they returned.
    Game s("stack");
    const uint32_t dead = s.p.mainThread().stackBase + 4096, live = s.cpu.r[CPU::kSP] + 64;
    s.put<int32_t>(dead, 4711);
    s.put<int32_t>(live, 4711);
    const Result one = s.find(4711);
    const Result more = s.change(5000);
    check(one.places == 1 && more.places == 1 && s.get<int32_t>(live) == 5000 && s.get<int32_t>(dead) == 4711, "numbers: the part of a stack that is in use counts, the rest doesn't");
    // Memory that the game can't write to holds no coins.
    Game c("constant");
    c.p.mem().map(0x30000000, 4096, Memory::kProtRW);
    c.put<int32_t>(0x30000000, 4711);
    c.p.mem().protect(0x30000000, 4096, Memory::kProtRead);
    check(c.find(4711).answer == Answer::None, "numbers: what a game can't change itself is never the number");
}

void everywhereAndNowhere(const Check& check) {
    Game g("limits");
    check(g.find(0).answer == Answer::Everywhere && g.find(77777).answer == Answer::None, "numbers: 0 is everywhere, and a number that isn't there is nowhere");
    g.p.numbers().startOver();
    // Ten million bytes with a 3: too many to remember, but the lives are still found.
    const uint32_t bytes = 0x30000000, size = 10u << 20;
    g.p.mem().map(bytes, size, Memory::kProtRW);
    std::memset(g.p.mem().host(bytes), 3, size);
    const uint32_t lives = g.block();
    g.put<int32_t>(lives, 3);
    g.find(3);
    g.put<int32_t>(lives, 2);
    const Result two = g.find(2);
    check(two.places == 1 && g.change(99).answer == Answer::Done && g.get<int32_t>(lives) == 99, "numbers: a small number among millions of small ones");
    g.p.numbers().startOver();
    const uint32_t words = 0x40000000, count = uint32_t(NumberFinder::kMostHits) + 1000;
    g.p.mem().map(words, (count * 4 + 4095) & ~4095u, Memory::kProtRW);
    for (uint32_t i = 0; i < count; ++i) g.put<int32_t>(words + i * 4, 8);
    const Result eights = g.find(8);
    g.put<int32_t>(lives, 12);
    check(eights.answer == Answer::Everywhere && g.find(12).places >= 1 && g.find(12).answer == Answer::Done, "numbers: too many places end a search, and the next one begins anew");
}

// ------------------------------------------------------------------------ outside of memory ---

// A game asks for more memory than it uses. A number of eight bytes whose upper half is zero may end in a page that was never
// written, and it is still one of eight bytes: it can become a larger one.
void atTheEndOfWhatIsUsed(const Check& check) {
    Game g("untouched");
    const uint32_t base = 0x00400000, page = 16384, at = base + page - 4;
    g.p.mem().map(base, 4 * page, Memory::kProtRW);
    // And another one in the same page, so that two are to be kept in order.
    const uint32_t before = at - 1000;
    for (const uint32_t to : {at, before}) g.put<uint32_t>(to, 3000000000u);
    const auto found = g.find(3e9);
    for (const uint32_t to : {at, before}) g.put<uint32_t>(to, 3000000100u);
    const auto again = g.find(3000000100.0);
    const auto changed = g.change(5e9);
    check(found.places == 2 && again.places == 2 && changed.answer == Answer::Done && g.get<uint64_t>(at) == 5000000000ull && g.get<uint64_t>(before) == 5000000000ull,
          "change a number: one that ends in memory the game never used");
}

void objectsAndSettings(const Check& check) {
    Game g("objects");
    const uint32_t defaults = g.send(g.r.getClass("NSUserDefaults"), "standardUserDefaults");
    const uint32_t player = g.block();                          // an object with a number object
    const uint32_t shared = g.number(350);
    g.put<uint32_t>(player + 4, shared);
    const uint32_t price = g.block();                           // another one has the same, for its price
    g.put<uint32_t>(price + 4, shared);
    uint32_t bag = g.send(g.send(g.r.getClass("NSMutableDictionary"), "alloc"), "init");
    g.send(bag, "setObject:forKey:", {g.number(350), g.string("coins")});
    g.send(bag, "setObject:forKey:", {g.number(350), g.string("best")});
    const uint32_t list = g.send(g.send(g.r.getClass("NSMutableArray"), "alloc"), "init");
    g.send(list, "addObject:", {g.number(7)});
    g.send(list, "addObject:", {g.number(350)});
    g.send(defaults, "setInteger:forKey:", {350, g.string("purse")});
    g.send(defaults, "setObject:forKey:", {g.string("350"), g.string("text")});
    g.send(defaults, "setObject:forKey:", {bag, g.string("saved")});
    g.send(defaults, "setInteger:forKey:", {350, g.string("goal")});
    const Result first = g.find(350);

    // The game puts other objects there, and copies its lists.
    g.put<uint32_t>(player + 4, g.number(320));
    bag = g.send(bag, "mutableCopy");
    g.send(bag, "setObject:forKey:", {g.number(320), g.string("coins")});
    g.send(list, "replaceObjectAtIndex:withObject:", {1, g.number(320)});
    g.send(defaults, "setInteger:forKey:", {320, g.string("purse")});
    g.send(defaults, "setObject:forKey:", {g.string("320"), g.string("text")});
    g.send(defaults, "setObject:forKey:", {bag, g.string("saved")});
    const uint32_t handed = g.send(defaults, "objectForKey:", {g.string("purse")});   // it knows this object
    const Result second = g.find(320);
    check(first.answer == Answer::Done && second.answer == Answer::Done && second.places == 6, "numbers: number objects, dictionaries, lists and settings are searched too");
    const Result done = g.change(5000);
    const uint32_t saved = g.send(defaults, "dictionaryForKey:", {g.string("saved")});
    check(done.answer == Answer::Done && g.intOf(g.get<uint32_t>(player + 4)) == 5000 && g.intOf(g.send(bag, "objectForKey:", {g.string("coins")})) == 5000 &&
              g.intOf(g.send(list, "objectAtIndex:", {1})) == 5000 && int32_t(g.send(defaults, "integerForKey:", {g.string("purse")})) == 5000 &&
              g.intOf(g.send(defaults, "objectForKey:", {g.string("purse")})) == 5000 && int32_t(g.send(defaults, "integerForKey:", {g.string("text")})) == 5000 &&
              g.intOf(g.send(saved, "objectForKey:", {g.string("coins")})) == 5000,
          "numbers: the game reads the new number in each of them");
    check(g.intOf(shared) == 350 && g.intOf(g.get<uint32_t>(price + 4)) == 350 && g.intOf(handed) == 320 && g.intOf(g.send(bag, "objectForKey:", {g.string("best")})) == 350 &&
              int32_t(g.send(defaults, "integerForKey:", {g.string("goal")})) == 350 && g.intOf(g.send(list, "objectAtIndex:", {0})) == 7,
          "numbers: whoever else has the old number object keeps the old number");
    g.send(bag, "setObject:forKey:", {g.number(4990), g.string("coins")});   // the game lets go of what it finds there
    g.put<uint32_t>(player + 4, g.number(4990));
    g.send(defaults, "setObject:forKey:", {g.string("0"), g.string("text")});   // something else by now
    g.send(list, "removeAllObjects");
    const Result back = g.paused([&] { return g.p.numbers().putBack(done.id); });
    check(back.answer == Answer::Done && int32_t(g.send(defaults, "integerForKey:", {g.string("purse")})) == 320 && g.intOf(g.get<uint32_t>(player + 4)) == 320 &&
              g.intOf(g.send(bag, "objectForKey:", {g.string("coins")})) == 320 && int32_t(g.send(defaults, "integerForKey:", {g.string("text")})) == 0,
          "numbers: put back reaches what moved and what didn't, but not what went its own way");
    g.send(defaults, "synchronize");
    std::ifstream file(g.home / "Library/Preferences/com.hydrogenvm.unknown.plist");
    const std::string text((std::istreambuf_iterator<char>(file)), {});
    check(text.find("320") != std::string::npos, "numbers: settings are saved with the game's own");

    // A number in words keeps all of its digits, and gets its own ones back. And names that look alike are two.
    Game w("words");
    const uint32_t store = w.send(w.r.getClass("NSUserDefaults"), "standardUserDefaults");
    const auto inside = [&](uint32_t value, uint32_t key) { return w.send(w.r.getClass("NSDictionary"), "dictionaryWithObject:forKey:", {value, key}); };
    const auto textOf = [&](uint32_t key) { return Foundation::utf8(w.x, w.send(store, "stringForKey:", {key})); };
    w.send(store, "setObject:forKey:", {w.string("00777.50"), w.string("bank")});
    w.find(777.5, 0.1);
    const int words = w.change(123456.789012).id;
    const std::string now = textOf(w.string("bank"));
    w.paused([&] { return w.p.numbers().putBack(words); });
    check(now == "123456.789012" && textOf(w.string("bank")) == "00777.50", "numbers: a setting in words comes back as it was");
    w.send(store, "setObject:forKey:", {w.number(9000), w.string("player/coins")});
    w.send(store, "setObject:forKey:", {inside(w.number(3500), w.string("coins")), w.string("player")});
    w.p.numbers().startOver();
    w.find(3500);
    w.change(4000);
    const uint32_t player2 = w.send(store, "dictionaryForKey:", {w.string("player")});
    check(int32_t(w.send(store, "integerForKey:", {w.string("player/coins")})) == 9000 && w.intOf(w.send(player2, "objectForKey:", {w.string("coins")})) == 4000,
          "numbers: a setting with a slash in its name isn't one inside of another");
    const uint32_t mixed = w.send(w.send(w.r.getClass("NSMutableDictionary"), "alloc"), "init"), one1 = w.number(1), name1 = w.string("#1");
    w.send(mixed, "setObject:forKey:", {w.number(9000), name1});
    w.send(mixed, "setObject:forKey:", {w.number(6100), one1});
    w.p.numbers().startOver();
    w.find(6100);
    w.change(6200);
    check(w.intOf(w.send(mixed, "objectForKey:", {name1})) == 9000 && w.intOf(w.send(mixed, "objectForKey:", {one1})) == 6200, "numbers: a key that is a number isn't one that looks like it");

    // What the game said is there without a setting of its own.
    Game n("registered");
    const uint32_t ud = n.send(n.r.getClass("NSUserDefaults"), "standardUserDefaults");
    const uint32_t start = n.send(n.r.getClass("NSDictionary"), "dictionaryWithObject:forKey:", {Foundation::makeNumberDouble(n.x, 61.5), n.string("energy")});
    n.send(ud, "registerDefaults:", {start});
    const Result energy = n.find(61.5, 0.1);
    const int madeUp = n.change(100).id;
    const auto isSaved = [&] { return n.send(n.send(ud, "persistentDomainForName:", {n.string("com.hydrogenvm.unknown")}), "objectForKey:", {n.string("energy")}) != 0; };
    const auto isNow = [&] { return std::bit_cast<float>(uint32_t(n.r.send(n.cpu, ud, "floatForKey:", {n.string("energy")}))); };
    const bool made = isSaved() && isNow() == 100;
    n.paused([&] { return n.p.numbers().putBack(madeUp); });
    check(made && !isSaved() && isNow() == 61.5f, "numbers: put back, that setting is gone again");
    n.p.numbers().startOver();
    n.find(61.5, 0.1);
    n.change(100);
    check(energy.answer == Answer::Done && std::abs(double(std::bit_cast<float>(uint32_t(n.r.send(n.cpu, ud, "floatForKey:", {n.string("energy")})))) - 100) < 0.01,
          "numbers: a setting that the game never made is made");
    // Two in one setting: it is the game's again when both are back, and what it says about it later counts.
    const auto both = [&](double coins, double lives) {
        const uint32_t all = n.send(n.r.getClass("NSMutableDictionary"), "dictionary");
        n.send(all, "setObject:forKey:", {Foundation::makeNumberDouble(n.x, coins), n.string("coins")});
        n.send(all, "setObject:forKey:", {Foundation::makeNumberDouble(n.x, lives), n.string("lives")});
        return all;
    };
    const auto promise = [&](double coins, double lives) {
        n.send(ud, "registerDefaults:", {n.send(n.r.getClass("NSDictionary"), "dictionaryWithObject:forKey:", {both(coins, lives), n.string("player")})});
    };
    const auto coins = [&] { return n.intOf(n.send(n.send(ud, "objectForKey:", {n.string("player")}), "objectForKey:", {n.string("coins")})); };
    promise(71.5, 71.5);
    n.p.numbers().startOver();
    n.find(71.5, 0.1);
    const Result pair = n.change(300);
    const bool isMine = coins() == 300;
    n.paused([&] { return n.p.numbers().putBack(pair.id); });
    const bool isTheirs = coins() == 71;
    promise(80, 90);
    check(isMine && isTheirs && coins() == 80, "numbers: put back, a setting with two of them is gone again, too");
    n.p.numbers().startOver();
    n.find(80);
    const int own = n.change(301).id;
    n.send(ud, "setObject:forKey:", {both(80, 90), n.string("player")});   // the game's own from here on
    check(coins() == 80, "numbers: a game that sets its old number again gets that one");
    n.paused([&] { return n.p.numbers().putBack(own); });
    promise(81, 91);
    check(coins() == 80, "numbers: what the game has set since is its own");
    // The game says something else about it while the player's number is there. That counts once the player's is gone.
    n.send(ud, "removeObjectForKey:", {n.string("player")});
    promise(72.5, 73.5);
    n.p.numbers().startOver();
    n.find(72.5, 0.1);
    const int meanwhile = n.change(302).id;
    promise(82, 92);
    const bool isStillMine = coins() == 302;
    n.paused([&] { return n.p.numbers().putBack(meanwhile); });
    check(isStillMine && coins() == 82, "numbers: put back, a setting is what the game says about it by now");
    // In words, and then as a number.
    n.send(ud, "setObject:forKey:", {n.string("1e6"), n.string("bank")});
    n.p.numbers().startOver();
    n.find(1e6);
    const int inWords = n.change(5000).id;
    n.send(ud, "setInteger:forKey:", {5000, n.string("bank")});
    n.paused([&] { return n.p.numbers().putBack(inWords); });
    check(n.send(ud, "integerForKey:", {n.string("bank")}) == 1'000'000, "numbers: and a setting in the way that the game keeps it by now");
    // Where that has no room for the number, it isn't back.
    n.send(ud, "setObject:forKey:", {n.string("61.75"), n.string("bank")});
    n.p.numbers().startOver();
    n.find(61.75, 0.01);
    const int fraction = n.change(5000).id;
    n.send(ud, "setInteger:forKey:", {5000, n.string("bank")});
    const Result noRoom = n.paused([&] { return n.p.numbers().putBack(fraction); });
    const bool isLeft = n.send(ud, "integerForKey:", {n.string("bank")}) == 5000;
    n.send(ud, "setObject:forKey:", {n.string("5000"), n.string("bank")});
    const Result hasRoom = n.paused([&] { return n.p.numbers().putBack(fraction); });
    check(noRoom.answer == Answer::Partly && isLeft && hasRoom.answer == Answer::Done && Foundation::utf8(n.x, n.send(ud, "stringForKey:", {n.string("bank")})) == "61.75",
          "numbers: a setting that can't keep a fraction isn't put back to another number");
    // The phone is full, say. It's saved right away, or it isn't back.
    const fs::path place = n.home / "Library/Preferences/com.hydrogenvm.unknown.plist";
    const auto inFile = [&](const char* text) { std::ifstream in(place); return std::string((std::istreambuf_iterator<char>(in)), {}).find(text) != std::string::npos; };
    const uint32_t part = n.block();
    n.put<int32_t>(part + 8, 6425);
    n.send(ud, "setInteger:forKey:", {6575, n.string("bank")});
    n.p.numbers().startOver();
    n.find(6500, 100);
    const int unsaved = n.change(98765).id;
    n.send(ud, "synchronize");
    const bool wasSaved = inFile("98765");
    fs::remove(place);
    fs::create_directories(place / "in the way");
    const Result onlyThere = n.paused([&] { return n.p.numbers().putBack(unsaved); });
    fs::remove_all(place);
    const Result there = n.paused([&] { return n.p.numbers().putBack(unsaved); });
    check(wasSaved && onlyThere.answer == Answer::Partly && there.answer == Answer::Done && n.get<int32_t>(part + 8) == 6425 && inFile("6575") && !inFile("98765") &&
              n.send(ud, "integerForKey:", {n.string("bank")}) == 6575, "numbers: a setting is put back only when it's saved, too");
    n.send(ud, "setInteger:forKey:", {76500, n.string("bank")});
    n.p.numbers().startOver();
    n.find(76500);
    const int taken = n.change(98764).id;
    n.send(ud, "removeObjectForKey:", {n.string("bank")});
    n.send(ud, "registerDefaults:", {n.send(n.r.getClass("NSDictionary"), "dictionaryWithObject:forKey:", {n.number(98764), n.string("bank")})});
    fs::remove(place);
    fs::create_directories(place / "in the way");
    n.paused([&] { return n.p.numbers().putBack(taken); });
    fs::remove_all(place);
    n.send(ud, "registerDefaults:", {n.send(n.r.getClass("NSDictionary"), "dictionaryWithObject:forKey:", {n.number(12), n.string("bank")})});
    check(n.send(ud, "integerForKey:", {n.string("bank")}) == 12, "numbers: a setting that the game took away doesn't come about by that");
    promise(83.5, 93);
    n.send(ud, "removeObjectForKey:", {n.string("player")});
    n.p.numbers().startOver();
    n.find(83.5, 0.1);
    const int madeUnsaved = n.change(303).id;
    n.send(ud, "synchronize");
    fs::remove(place);
    fs::create_directories(place / "in the way");
    const bool notYet = n.paused([&] { return n.p.numbers().putBack(madeUnsaved); }).answer == Answer::Partly && coins() == 303;
    fs::remove_all(place);
    n.paused([&] { return n.p.numbers().putBack(madeUnsaved); });
    promise(84, 94);
    check(notYet && coins() == 84 && !inFile("303"), "numbers: and one that the player's change made is gone from the file, too");
    const auto level = [&](const char* key, float v) { n.send(ud, "setFloat:forKey:", {std::bit_cast<uint32_t>(v), n.string(key)}); };
    level("fuel", 199.8f);
    level("size", 199.4f);   // could be shown as 200 and as 199, but never moves
    n.p.numbers().startOver();
    n.find(200);
    level("fuel", 198.7f);
    const Result fuel = n.find(199);
    check(fuel.places == 1 && n.change(150).answer == Answer::Done && std::bit_cast<float>(uint32_t(n.r.send(n.cpu, ud, "floatForKey:", {n.string("size")}))) == 199.4f,
          "numbers: a setting that stays the same isn't one that moved");
    // YES is no 1.
    Game y("yes");
    y.put<uint32_t>(y.block() + 4, Foundation::makeBool(y.x, true));
    const Result one = y.find(1);
    y.p.numbers().startOver();
    const uint32_t word = y.block();
    y.put<uint32_t>(word + 4, y.number(1));
    check(y.find(1).places == one.places + 1, "numbers: yes and no aren't numbers");
}

void javaGames(const Check& check) {
    Game g("java", true);
    auto& j = Android::jni(g.p);
    j.interpretsDex = true;
    const auto java = [&](const char* name, const char* sig, const std::vector<Android::JValue>& args = {}) { return j.invoke(g.x, j.methodId("test/Purse", name, sig, true), 0, args); };
    const auto keep = [&](int coins, int lives, int64_t gold, int shots) {
        java("set", "(IIJI)V", {Android::JValue(uint32_t(coins)), Android::JValue(uint32_t(lives)), Android::JValue(uint64_t(gold)), Android::JValue(uint32_t(shots))});
    };
    java("start", "()V");
    keep(350, 350, 350, 350);
    const Result first = g.find(350);
    keep(320, 320, 320, 320);
    const Result second = g.find(320);
    const Result done = g.change(5000);
    check(first.places >= 4 && second.places == 4 && done.places == 4 && int32_t(java("coins", "()I")) == 5000 && int32_t(java("lives", "()I")) == 5000 &&
              int64_t(java("gold", "()J")) == 5000 && int32_t(java("shots", "()I")) == 5000,
          "numbers: what a Java game keeps in its classes, objects and arrays");
    // Two fields of the same name, and one that only has room for a byte.
    const auto more = [&](int twin, int64_t longTwin, int tiny) { java("more", "(IJB)V", {Android::JValue(uint32_t(twin)), Android::JValue(uint64_t(longTwin)), Android::JValue(uint32_t(tiny))}); };
    more(7, 3500, 100);
    g.p.numbers().startOver();
    g.find(3500);
    more(7, 3200, 100);
    g.find(3200);
    const Result twin = g.change(4444);
    check(twin.places == 1 && int32_t(java("twinInt", "()I")) == 7 && int64_t(java("twinLong", "()J")) == 4444, "numbers: a Java class may have two fields of the same name");
    g.p.numbers().startOver();
    g.find(100);
    more(7, 4444, 99);
    g.find(99);
    const Result over = g.change(999);
    const int room = int32_t(java("tiny", "()I"));
    check(over.answer == Answer::TooBig && over.most == 127 && room == 99 && g.change(120).answer == Answer::Done && int32_t(java("tiny", "()I")) == 120, "numbers: a Java byte has room for 127");
    // There is one more below zero.
    const auto small = [&](int v) { java("setSmall", "(S)V", {Android::JValue(uint32_t(v))}); };
    const auto lowest = [&](int least, const std::function<void(int)>& give, const char* name) {
        const auto now = [&] { return int32_t(java(name, "()I")); };
        g.p.numbers().startOver();
        give(least + 1);
        g.find(least + 1);
        give(least);
        g.find(least);
        const int id = g.change(5).id;
        const bool isFive = now() == 5;
        const Result under = g.paused([&] { return g.p.numbers().set(id, least - 1); }), back = g.paused([&] { return g.p.numbers().set(id, least); });
        const bool isBack = back.answer == Answer::Done && now() == least;
        g.paused([&] { return g.p.numbers().set(id, 5); });
        return id && isFive && under.answer == Answer::TooBig && under.most == least && isBack && g.paused([&] { return g.p.numbers().putBack(id); }).answer == Answer::Done && now() == least;
    };
    check(lowest(-128, [&](int v) { more(7, 4444, v); }, "tiny") && lowest(-32768, small, "small"), "numbers: down to the last number below zero, and back to it");

    keep(4990, 5000, 5000, 5000);
    g.p.numbers().startOver();
    g.find(4990);
    keep(4980, 5000, 5000, 5000);
    check(g.find(4980).places == 1 && g.change(1).answer == Answer::Done && int32_t(java("coins", "()I")) == 1 && int32_t(java("lives", "()I")) == 5000, "numbers: and only the one that moved");

    const auto call = [&](const char* cls, const char* name, const char* sig, uint32_t self, const std::vector<Android::JValue>& args) { return j.invoke(g.x, j.methodId(cls, name, sig, false), self, args); };
    const std::string kPrefs = "android/content/SharedPreferences", kEditor = "android/content/SharedPreferences$Editor";
    const uint32_t activity = j.newObject("android/app/Activity");
    const uint32_t prefs = uint32_t(call("android/content/Context", "getSharedPreferences", "(Ljava/lang/String;I)Landroid/content/SharedPreferences;", activity, {Android::JValue(j.newString("game")), 0}));
    const auto save = [&](int gems) {
        const uint32_t editor = uint32_t(call(kPrefs.c_str(), "edit", "()Landroid/content/SharedPreferences$Editor;", prefs, {}));
        call(kEditor.c_str(), "putInt", "(Ljava/lang/String;I)Landroid/content/SharedPreferences$Editor;", editor, {Android::JValue(j.newString("gems")), Android::JValue(uint32_t(gems))});
        call(kEditor.c_str(), "commit", "()Z", editor, {});
    };
    save(47);
    g.p.numbers().startOver();
    g.find(47);
    save(46);
    const Result gems = g.find(46);
    g.change(900);
    const auto kept = int32_t(call(kPrefs.c_str(), "getInt", "(Ljava/lang/String;I)I", prefs, {Android::JValue(j.newString("gems")), 0}));
    std::ifstream file(g.home / "Library/shared_prefs/game.prefs");
    const std::string text((std::istreambuf_iterator<char>(file)), {});
    check(gems.places == 1 && kept == 900 && text.find("gems\t900") != std::string::npos, "numbers: an Android game's preferences, and their file");

    // Held, and with more digits than the file has: that is no reason to write the file with every picture.
    const auto run = [&](float meters) {
        const uint32_t editor = uint32_t(call(kPrefs.c_str(), "edit", "()Landroid/content/SharedPreferences$Editor;", prefs, {}));
        call(kEditor.c_str(), "putFloat", "(Ljava/lang/String;F)Landroid/content/SharedPreferences$Editor;", editor, {Android::JValue(j.newString("meters")), Android::JValue(std::bit_cast<uint32_t>(meters))});
        call(kEditor.c_str(), "commit", "()Z", editor, {});
    };
    const auto meters = [&] { return std::bit_cast<float>(uint32_t(call(kPrefs.c_str(), "getFloat", "(Ljava/lang/String;F)F", prefs, {Android::JValue(j.newString("meters")), 0}))); };
    run(812.25f);
    g.p.numbers().startOver();
    g.find(812);
    run(640.5f);
    g.find(640);
    const int id = g.change(1000).id;
    g.paused([&] { g.p.numbers().hold(id, true); return g.p.numbers().set(id, 123456.789012); });
    fs::remove(g.home / "Library/shared_prefs/game.prefs");
    g.picture();
    const bool quiet = !fs::exists(g.home / "Library/shared_prefs/game.prefs") && meters() == 123456.789012f;
    run(5);
    g.picture();
    check(id && quiet && meters() == 123456.789012f, "numbers: a held one is written only when it changes");
    // Smaller than any that Java's getFloat() can give back.
    g.paused([&] { g.p.numbers().hold(id, false); return g.p.numbers().set(id, 1e-50); });
    const bool isZero = meters() == 0;
    run(1e-40f);
    check(isZero && meters() == 1e-40f, "numbers: the smallest fractions don't stop an Android game");
    // A number in words keeps all of its digits, and gets its own ones back.
    const auto write = [&](const char* text) {
        const uint32_t editor = uint32_t(call(kPrefs.c_str(), "edit", "()Landroid/content/SharedPreferences$Editor;", prefs, {}));
        call(kEditor.c_str(), "putString", "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/SharedPreferences$Editor;", editor, {Android::JValue(j.newString("bank")), Android::JValue(j.newString(text))});
    };
    const auto bank = [&] { return j.string(uint32_t(call(kPrefs.c_str(), "getString", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;", prefs, {Android::JValue(j.newString("bank")), 0}))); };
    write("00777.50");
    g.p.numbers().startOver();
    g.find(777.5, 0.1);
    const int words = g.change(123456.789012).id;
    const std::string now = bank();
    g.paused([&] { return g.p.numbers().putBack(words); });
    check(now == "123456.789012" && bank() == "00777.50", "numbers: words in an Android game's preferences come back as they were");
    // By then the game keeps it as a number.
    write("1e12");
    g.p.numbers().startOver();
    g.find(1e12);
    const int large = g.change(5000).id;
    const uint32_t editor = uint32_t(call(kPrefs.c_str(), "edit", "()Landroid/content/SharedPreferences$Editor;", prefs, {}));
    call(kEditor.c_str(), "putLong", "(Ljava/lang/String;J)Landroid/content/SharedPreferences$Editor;", editor, {Android::JValue(j.newString("bank")), Android::JValue(uint64_t(5000))});
    g.paused([&] { return g.p.numbers().putBack(large); });
    check(int64_t(call(kPrefs.c_str(), "getLong", "(Ljava/lang/String;J)J", prefs, {Android::JValue(j.newString("bank")), 0})) == 1'000'000'000'000, "numbers: and in the way that the game keeps them by now");
    // Where that has no room for the number, it isn't back.
    const auto asInt = [&] {
        const uint32_t editor = uint32_t(call(kPrefs.c_str(), "edit", "()Landroid/content/SharedPreferences$Editor;", prefs, {}));
        call(kEditor.c_str(), "putInt", "(Ljava/lang/String;I)Landroid/content/SharedPreferences$Editor;", editor, {Android::JValue(j.newString("bank")), Android::JValue(5000)});
    };
    const auto noRoom = [&](const char* text, double shown, double step) {
        write(text);
        g.p.numbers().startOver();
        g.find(shown, step);
        const int id = g.change(5000).id;
        asInt();
        const Result no = g.paused([&] { return g.p.numbers().putBack(id); });
        const bool isLeft = call(kPrefs.c_str(), "getInt", "(Ljava/lang/String;I)I", prefs, {Android::JValue(j.newString("bank")), 0}) == 5000;
        write("5000");
        return no.answer == Answer::Partly && isLeft && g.paused([&] { return g.p.numbers().putBack(id); }).answer == Answer::Done && bank() == text;
    };
    const bool noFraction = noRoom("61.75", 61.75, 0.01), noBillions = noRoom("3000000000", 3e9, 1);
    check(noFraction && noBillions, "numbers: preferences that can't keep a number aren't put back to another one");
    // The phone is full, say: back in the game, but the file still has the player's number.
    const fs::path place = g.home / "Library/shared_prefs/game.prefs";
    const auto saved = [&] { std::ifstream in(place); return std::string((std::istreambuf_iterator<char>(in)), {}); };
    write("7654");
    g.p.numbers().startOver();
    g.find(7654);
    const int unsaved = g.change(5000).id;
    const bool wasSaved = saved().find("5000") != std::string::npos;
    fs::remove(place);
    fs::create_directories(place / "in the way");
    const Result onlyThere = g.paused([&] { return g.p.numbers().putBack(unsaved); });
    fs::remove_all(place);
    const Result there = g.paused([&] { return g.p.numbers().putBack(unsaved); });
    check(wasSaved && onlyThere.answer == Answer::Partly && there.answer == Answer::Done && bank() == "7654" && saved().find("7654") != std::string::npos && saved().find("5000") == std::string::npos,
          "numbers: put back only when it's saved, too");
    // Together with one in the memory that was another number: what isn't saved yet is still part of it the next time.
    const uint32_t part = g.block();
    g.put<int32_t>(part + 8, 6425);
    write("6575");
    g.p.numbers().startOver();
    g.find(6500, 100);
    const int both = g.change(98765).id;
    fs::remove(place);
    fs::create_directories(place / "in the way");
    const Result half = g.paused([&] { return g.p.numbers().putBack(both); });
    const bool isPlayers = bank() == "98765";
    fs::remove_all(place);
    const Result all = g.paused([&] { return g.p.numbers().putBack(both); });
    check(half.answer == Answer::Partly && isPlayers && all.answer == Answer::Done && g.get<int32_t>(part + 8) == 6425 && bank() == "6575" && saved().find("6575") != std::string::npos,
          "numbers: another try saves what wasn't saved the first time");
}

// ---------------------------------------------------------------------------- the player ---

void keepsOneThere(const Check& check) {
    std::vector<std::string> log;
    Game g("hold", false, &log);
    const uint32_t player = g.block(48), words = 0x00200000;   // where a game's own code and classes are
    g.p.mem().map(words, 4096, Memory::kProtRW);
    g.put<int32_t>(player + 8, 55);
    g.find(55);
    g.put<int32_t>(player + 8, 54);
    g.find(54);
    const int id = g.change(99).id;
    g.put<int32_t>(player + 8, 98);
    g.p.noteTick();
    const bool free = g.get<int32_t>(player + 8) == 98 && g.list()[0].value == 98;
    g.paused([&] { g.p.numbers().set(id, 80); return g.p.numbers().hold(id, true); });
    bool kept = true;
    for (int hit = 0; hit < 5; ++hit) {
        g.put<int32_t>(player + 8, 80 - 7 * hit);
        g.p.noteTick();
        kept &= g.get<int32_t>(player + 8) == 80;
    }
    g.put<int32_t>(player + 8, 3);
    g.p.noteShown();   // a game with a loop of its own
    check(free && kept && g.get<int32_t>(player + 8) == 80 && g.list()[0].held, "numbers: one that is held comes back with the next picture, and only then");
    // Something else gets the memory.
    g.p.heap().free(player);
    g.put<int32_t>(player + 8, 12);
    g.p.noteTick();
    const auto after = g.list();
    check(g.get<int32_t>(player + 8) == 12 && after.size() == 1 && after[0].lost && !after[0].held && !g.p.numbersHeld, "numbers: never in memory that the game gave back");
    const Result gone = g.paused([&] { return g.p.numbers().set(id, 5); });
    g.p.numbers().forget(id);
    check(gone.answer == Answer::None && g.get<int32_t>(player + 8) == 12 && g.list().empty(), "numbers: the player hears that it is gone");

    // The next piece of memory has the same size, the same address and nothing at its beginning either.
    const uint32_t large = g.block(512 * 1024);
    g.put<int32_t>(large + 400, 7310);
    g.p.numbers().startOver();
    g.find(7310);
    const int reused = g.change(7500).id;
    g.paused([&] { return g.p.numbers().hold(reused, true); });
    g.p.heap().free(large);
    const bool isSame = g.block(512 * 1024) == large;
    g.put<int32_t>(large + 400, 7400);
    g.p.noteTick();
    check(isSame && g.get<int32_t>(large + 400) == 7400 && g.list().at(0).lost, "numbers: nor in what the heap gave out again");
    g.p.numbers().forget(reused);

    // Whole pages that the game had for itself, with a number across two of them. It gives one back, or maps something over it.
    const uint32_t pages = 0x00400000, inHeap = (g.block(16384) + 4095) & ~4095u;
    const auto mapsAgain = [&](uint32_t from, const std::function<void()>& again) {
        g.put<double>(from + 4092, 7610.25);
        g.p.numbers().startOver();
        g.find(7610);
        const int own = g.change(8000).id;
        g.paused([&] { return g.p.numbers().hold(own, true); });
        g.put<double>(from + 4092, 7900);
        g.p.noteTick();
        const bool stayed = g.get<double>(from + 4092) == 8000;
        again();
        g.put<double>(from + 4092, 7900);
        g.p.noteTick();
        const bool isLost = g.get<double>(from + 4092) == 7900 && g.list().back().lost;
        const bool isLeft = g.paused([&] { return g.p.numbers().set(own, 5); }).answer == Answer::None && g.get<double>(from + 4092) == 7900;
        g.p.numbers().forget(own);
        g.put<double>(from + 4092, 0);
        return own && stayed && isLost && isLeft;
    };
    g.p.mem().map(pages, 8192);
    const bool unmapped = mapsAgain(pages, [&] { g.p.mem().unmap(pages + 4096, 4096); g.p.mem().map(pages + 4096, 4096); });
    const bool over = mapsAgain(inHeap, [&] { g.p.mem().map(inHeap, 4096); });
    check(unmapped && over, "numbers: nor where the game has mapped something else since");

    // Parts of a piece that a game shares out by itself: there, what an object begins with tells.
    const uint32_t vtableA = words + 0x100, vtableB = words + 0x200, object = g.block(48);
    g.put<uint32_t>(vtableA, words + 0x800);
    g.put<uint32_t>(vtableB, words + 0x900);
    g.put<uint32_t>(object, vtableA);
    g.put<int32_t>(object + 12, 6120);
    g.p.numbers().startOver();
    g.find(6120);
    const int other = g.change(6500).id;
    g.paused([&] { return g.p.numbers().hold(other, true); });
    g.put<int32_t>(object + 12, 6400);
    g.p.noteTick();
    const bool held = g.get<int32_t>(object + 12) == 6500;
    g.put<uint32_t>(object, vtableB);
    g.put<int32_t>(object + 12, 6400);
    g.p.noteTick();
    check(held && g.get<int32_t>(object + 12) == 6400, "numbers: nor in what became another object");
    bool told = false;
    for (const auto& line : log) told |= line.find("Numbers: the player changed one to 99 in 1 place (int32)") != std::string::npos;
    check(told && g.p.numbers().used(), "numbers: the log says that the player changed something");
}

// A number object that is held: the game puts another one there with every change.
void keepsObjects(const Check& check) {
    Game g("holdobjects");
    const uint32_t bag = g.send(g.send(g.r.getClass("NSMutableDictionary"), "alloc"), "init"), key = g.string("energy");
    const auto say = [&](int v) { g.send(bag, "setObject:forKey:", {g.number(v), key}); };
    say(5120);
    g.find(5120);
    say(5119);
    g.find(5119);
    const int id = g.change(7000).id;
    g.paused([&] { return g.p.numbers().hold(id, true); });
    std::vector<uint32_t> objects;
    bool kept = true;
    for (int hit = 1; hit < 5; ++hit) {
        say(7000 - hit);
        g.picture();
        objects.push_back(g.send(bag, "objectForKey:", {key}));
        kept &= g.intOf(objects.back()) == 7000;
    }
    check(kept && std::all_of(objects.begin(), objects.end(), [&](uint32_t o) { return o == objects[0]; }), "numbers: one object is enough for a number that is held");
    // A game may draw from another thread. That one looks into the lists only while the main thread does nothing with them.
    static std::atomic<int> step;
    step = 0;
    const auto show = [&](bool isBusy) {
        std::this_thread::sleep_for(std::chrono::milliseconds(110));
        say(6000);
        step = 0;
        const uint32_t thread = g.inside(isBusy ? "numbers_show_busy" : "numbers_show", [](Ctx& x) { x.proc.noteShown(); step = 1; });
        while (isBusy && !step) {}   // the main thread is in the middle of something
        uint32_t returned = 0;
        g.p.joinThread(thread, &returned);
        return g.intOf(g.send(bag, "objectForKey:", {key}));
    };
    const int busy = show(true), atRest = show(false);
    check(busy == 6000 && atRest == 7000, "numbers: a held one in a list comes back only when no other thread is at it");
}

// A place in a list is a position. What stands there may be something else once the list is longer or shorter.
void keepsPositions(const Check& check) {
    std::vector<std::string> log;
    Game g("positions", false, &log);
    const auto listOf = [&](std::initializer_list<int> all) {
        const uint32_t list = g.send(g.send(g.r.getClass("NSMutableArray"), "alloc"), "init");
        for (const int v : all) g.send(list, "addObject:", {g.number(v)});
        return list;
    };
    const auto at = [&](uint32_t list, uint32_t i) { return g.intOf(g.send(list, "objectAtIndex:", {i})); };
    const auto insert = [&](uint32_t list, int v) { g.send(list, "insertObject:atIndex:", {g.number(v), 0}); };
    const auto find = [&](double v) { g.p.numbers().startOver(); return g.find(v); };
    const auto hold = [&](int id) { g.paused([&] { return g.p.numbers().hold(id, true); }); };

    const uint32_t held = listOf({7, 6350, 9});
    find(6350);
    const int one = g.change(5000).id;
    hold(one);
    g.send(held, "addObject:", {g.number(11)});   // behind it: it stays where it was
    g.picture();
    g.send(held, "replaceObjectAtIndex:withObject:", {1, g.number(4990)});
    g.picture();
    const bool stays = at(held, 1) == 5000 && g.list().at(0).held;
    insert(held, 3);
    g.picture();
    check(stays && at(held, 1) == 7 && at(held, 2) == 5000 && g.list().at(0).lost && !g.list().at(0).held, "numbers: a held one isn't written over what takes its position in a list");
    g.p.numbers().forget(one);

    const uint32_t list = listOf({4990, 6351});
    find(6351);
    const int two = g.change(5000).id;
    insert(list, 3);
    const Result back = g.paused([&] { return g.p.numbers().putBack(two); });
    check(back.answer == Answer::None && at(list, 0) == 3 && at(list, 1) == 4990 && at(list, 2) == 5000, "numbers: nor is the old one");
    g.p.numbers().forget(two);
    // Something behind it, right after the change or once the game has used some: it's still that one.
    const auto grows = [&](bool isUsed) {
        const uint32_t grown = listOf({4990, 6354});
        find(6354);
        const int id = g.change(5000).id;
        if (isUsed) g.send(grown, "replaceObjectAtIndex:withObject:", {1, g.number(4985)}), g.list();
        g.send(grown, "addObject:", {g.number(3)});
        const Result back = g.paused([&] { return g.p.numbers().putBack(id); });
        g.p.numbers().forget(id);
        const bool isBack = back.answer == Answer::Done && at(grown, 1) == 6354;
        g.send(grown, "removeAllObjects");
        return isBack;
    };
    const bool rightAfter = grows(false), later = grows(true);
    check(rightAfter && later, "numbers: a list may grow behind it");
    const uint32_t before = listOf({6355, 6352});
    find(6352);
    insert(before, 3);
    check(g.change(5000).answer == Answer::None && at(before, 1) == 6355, "numbers: nor the new one, when the game goes on before the player types it");

    // What isn't there any more doesn't come back when the list is as long as before. The number is somewhere else, too.
    const uint32_t shifted = listOf({6351, 900}), alsoThere = g.block();
    g.put<int32_t>(alsoThere, 6351);
    find(6351);
    const int both = g.change(5000).id;
    hold(both);
    g.send(shifted, "removeObjectAtIndex:", {0});
    g.picture();
    g.send(shifted, "addObject:", {g.number(1)});
    g.put<int32_t>(alsoThere, 4990);
    g.picture();
    check(at(shifted, 0) == 900 && g.get<int32_t>(alsoThere) == 5000 && g.list().at(0).held, "numbers: nor when the list is as long as before again");
    g.p.numbers().forget(both);

    // The game saves such a list with its settings, inside of another one.
    const uint32_t defaults = g.send(g.r.getClass("NSUserDefaults"), "standardUserDefaults"), key = g.string("Runs of Someone");
    const auto save = [&](std::initializer_list<int> all) {
        g.send(defaults, "setObject:forKey:", {g.send(g.r.getClass("NSArray"), "arrayWithObject:", {listOf(all)}), key});
    };
    const auto saved = [&](uint32_t i) { return at(g.send(g.send(defaults, "arrayForKey:", {key}), "objectAtIndex:", {0}), i); };
    save({7, 6353});
    find(6353);
    const int three = g.change(5000).id;
    hold(three);
    save({7, 4980});
    g.picture();
    const bool isKept = saved(1) == 5000;
    save({3, 7, 5000});
    g.picture();
    check(three && isKept && saved(1) == 7 && saved(2) == 5000, "numbers: nor in a list of the settings");
    g.p.numbers().forget(three);
    // 1 list with 2 in it, then 4100 lists with 1 in the first.
    save({6356, 7});
    find(6356);
    const int nested = g.change(5000).id;
    hold(nested);
    const uint32_t many = g.send(g.send(g.r.getClass("NSMutableArray"), "alloc"), "init");
    const uint32_t single = listOf({4990}), none = listOf({});
    for (int i = 0; i < 4100; ++i) g.send(many, "addObject:", {i ? none : single});
    g.send(defaults, "setObject:forKey:", {many, key});
    g.picture();
    check(nested && saved(0) == 4990, "numbers: nor when both of the lists have another length");
    // The log goes out with a report. A game may name its settings as it likes, by the player for one.
    check(!log.empty() && std::none_of(log.begin(), log.end(), [](const std::string& line) { return line.find("Someone") != std::string::npos; }), "numbers: the log doesn't say what the game calls its places");
}

void onlyWhilePaused(const Check& check) {
    Game g("paused");
    g.put<int32_t>(g.block(), 1234);
    std::vector<Answer> answers;
    std::thread player([&] { answers.push_back(g.p.numbers().find({1234}).answer); });
    player.join();
    check(answers[0] == Answer::NotNow && g.find(1234).places == 1, "numbers: not while the game runs");
    // The game is told to pause, but the player goes on before it has come to rest.
    g.p.enterBackground();
    std::thread waits([&] { answers.push_back(g.p.numbers().find({1234}).answer); });
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    g.p.enterForeground();
    waits.join();
    check(answers[1] == Answer::NotNow, "numbers: nor when the game goes on first");
    bool ran = false;
    const bool failed = g.paused([&] { return !g.p.whilePaused([&] { ran = true; throw std::runtime_error("no"); }) && g.p.whilePaused([] {}); });
    check(failed && ran, "numbers: work that fails doesn't take the game with it");

    // Another of the game's threads was in the middle of a function of ours: that comes to an end first.
    static std::atomic<bool> isIn, ends, wasThere;
    isIn = ends = wasThere = false;
    const uint32_t thread = g.inside("numbers_changes_a_list", [](Ctx&) {
        isIn = wasThere = true;
        const auto from = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - from < std::chrono::milliseconds(150)) {}
        isIn = false;
    });
    while (!wasThere) std::this_thread::yield();   // it may be over by now
    bool wasIn = true;
    const bool looked = g.paused([&] { return g.p.whilePaused([&] { wasIn = isIn; }); });
    uint32_t returned = 0;
    g.p.joinThread(thread, &returned);
    check(looked && !wasIn, "numbers: a search waits until every thread of the game stands still");
    // One that never does, one that sleeps in the middle of something, and one that only waits.
    const uint32_t restless = g.inside("numbers_never_rests", [](Ctx&) { isIn = true; while (!ends) {} });
    while (!isIn) std::this_thread::yield();
    const Result none = g.find(1234);
    ends = true;
    g.p.joinThread(restless, &returned);
    isIn = ends = false;
    const uint32_t asleep = g.inside("numbers_sleeps", [](Ctx&) { isIn = true; while (!ends) std::this_thread::sleep_for(std::chrono::milliseconds(20)); });
    while (!isIn) std::this_thread::yield();
    const Result nor = g.find(1234);
    ends = true;
    g.p.joinThread(asleep, &returned);
    isIn = ends = false;
    const uint32_t waiting = g.inside("numbers_waits", [](Ctx&) { isIn = true; while (!ends) restFor(std::chrono::milliseconds(20)); });
    while (!isIn) std::this_thread::yield();
    const Result some = g.find(1234);
    ends = true;
    g.p.joinThread(waiting, &returned);
    check(none.answer == Answer::NotNow && nor.answer == Answer::NotNow && some.answer == Answer::Done,
          "numbers: never next to one that is in the middle of something, but one that only waits is no problem");
    // What it waited for comes while someone looks: it goes on afterwards, and nobody has to wait for its lock.
    static std::atomic<bool> wentOn, began;
    static std::mutex lock;
    static std::condition_variable comes;
    isIn = ends = wentOn = began = false;
    const uint32_t woken = g.inside("numbers_wakes_up", [](Ctx&) {
        std::unique_lock<std::mutex> lk(lock);
        isIn = true;
        while (!ends) restFor(comes, lk, std::chrono::seconds(5));
        wentOn = true;
    });
    while (!isIn) std::this_thread::yield();
    bool early = true, isFree = false;
    uint32_t fresh = 0;
    const bool looks = g.paused([&] {
        return g.p.whilePaused([&] {
            { std::lock_guard<std::mutex> lk(lock); ends = true; }
            comes.notify_all();
            fresh = g.inside("numbers_begins", [](Ctx&) { began = true; });
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            isFree = lock.try_lock();
            if (isFree) lock.unlock();
            early = wentOn || began;
        });
    });
    g.p.joinThread(woken, &returned);
    g.p.joinThread(fresh, &returned);
    check(looks && !early && wentOn && began, "numbers: nobody wakes up or begins in the middle of a search");
    check(isFree, "numbers: and whoever wants to holds no lock meanwhile");
    // The player closes the game at that very moment: a thread that stopped in the game's code stays there too.
    {
        Game closed("closed");
        constexpr uint32_t kCode = 0x0D000000;
        closed.p.mem().map(kCode, 4096);
        closed.put<uint32_t>(kCode, 0xEAFFFFFE);   // here: b here
        isIn = ends = wentOn = false;
        const uint32_t waits = closed.inside("numbers_waits_on", [](Ctx&) { isIn = true; while (!ends) restFor(std::chrono::milliseconds(5)); wentOn = true; });
        const GuestThread* runs = closed.p.findThread(closed.p.startThread(kCode, 0, 64u << 10, false));
        while (!isIn || !runs->cpu.in_guest) std::this_thread::yield();
        bool stays = false;
        closed.p.setBackgrounded(true);
        closed.p.enterBackground();
        std::thread player([&] {
            closed.p.whilePaused([&] {
                ends = true;
                closed.p.requestStop();
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                stays = !wentOn && runs->cpu.parked && !runs->finished;
            });
        });
        closed.p.waitWhileBackgrounded();
        player.join();
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!(wentOn && runs->finished) && std::chrono::steady_clock::now() < until) std::this_thread::yield();
        check(stays && wentOn && runs->finished && closed.p.findThread(waits), "numbers: nor when the game is closed in the middle of one");
    }
    // An Android game's thread that waits by a system call of its own, not by a function of ours.
    {
        Game call("call", true);
        constexpr uint32_t kCode = 0x0D000000, kWord = kCode + 64;
        call.p.mem().map(kCode, 4096);
        uint32_t at = kCode;   // FUTEX_WAIT for as long as that word is 0
        for (const uint32_t op : {0xE3A070F0u, 0xE3A01000u, 0xE3A02000u, 0xE3A03000u, 0xEF000000u, 0xE12FFF1Eu}) { call.put<uint32_t>(at, op); at += 4; }
        call.put<int32_t>(call.block(), 1234);
        const uint32_t waits = call.p.startThread(kCode, kWord, 64u << 10, false);
        const GuestThread* t = call.p.findThread(waits);
        while (!t->blockedIn || t->blockedObject != kWord || !t->cpu.resting) std::this_thread::yield();
        std::atomic<bool> isDone{false};
        std::thread wakes([&] {   // so that this comes to an end in any case
            for (int i = 0; i < 300 && !isDone; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            call.p.mem().write<uint32_t>(kWord, 1);
        });
        const auto from = std::chrono::steady_clock::now();
        const Result found = call.find(1234);
        const auto took = std::chrono::steady_clock::now() - from;
        isDone = true;
        wakes.join();
        call.p.joinThread(waits, &returned);
        check(found.answer == Answer::Done && took < std::chrono::seconds(2) && returned == 0, "numbers: nor is one that waits by a system call");
    }
    // A game that doesn't start leaves nothing behind that a later wait would ask.
    {
        ProcessConfig small = Game::config(g.home / "small", false, nullptr, {}, false);
        small.memoryBudgetBytes = 2u << 20;
        bool failed = false;
        try { Process never(small); } catch (const std::runtime_error&) { failed = true; }
        restFor(std::chrono::milliseconds(1));
        check(failed, "numbers: a wait after a game that didn't start");
    }
    // Only a wait of the game's own thread is the game's. And when the game is closed, that thread waits as any other does.
    std::unique_ptr<Game> other;
    std::atomic<int> turn{0};
    bool its = false;
    std::thread maker([&] {
        other = std::make_unique<Game>("elsewhere");
        { RestScope rest; its = other->cpu.resting; }
        turn = 1;
        while (turn != 2) std::this_thread::yield();
        restFor(std::chrono::milliseconds(1));
    });
    while (turn != 1) std::this_thread::yield();
    bool mine = true;
    { RestScope rest; mine = other->cpu.resting; }
    other.reset();
    turn = 2;
    maker.join();
    check(its && !mine, "numbers: only the thread that a game runs on waits for it");

    Game n("internet", false, nullptr, {}, true);
    n.put<int32_t>(n.block(), 1234);
    check(n.find(1234).answer == Answer::Internet, "numbers: not in a game that may use the internet");
}

void inARecording(const Check& check) {
    const std::string file = (fs::temp_directory_path() / ("hvm-numbers-" + std::to_string(::getpid()) + ".hvmrec")).string();
    {
        Game g("recording", false, nullptr, file);
        const uint32_t a = g.block();
        g.put<int32_t>(a, 4321);
        g.find(4321);
        const int id = g.change(8000).id;
        g.paused([&] { return g.p.numbers().putBack(id); });
    }
    std::ifstream in(file);
    std::string all((std::istreambuf_iterator<char>(in)), {});
    in.close();
    int changed = 0, back = 0;
    {
        Session again;
        again.startReplay(file);
        for (const auto& e : again.events()) if (e.kind == SessionEvent::Kind::Number) ++(e.phase ? back : changed), changed += e.phase == 0 && e.x != 8000;
        check(changed == 1 && back == 1 && again.leftOut() == 2, "numbers: a recording says that a number was changed, and that a replay can't do that");
    }
    check(all.find("number back") != std::string::npos && all.find("4321") == std::string::npos, "numbers: what the game had is in no recording");
    // One from a HydrogenVM that writes down more than this one knows.
    std::ofstream(file, std::ios::app) << "99 1/1 teleport 3 4\n99 1/1 touch 0 1 2 3\n";
    {
        Session newer;
        newer.startReplay(file);
        check(newer.leftOut() == 3 && newer.events().back().kind == SessionEvent::Kind::Touch, "numbers: a step from a newer recording is left out, and the rest is read");
    }
    std::ofstream(file, std::ios::app) << "99 1/1 number many\n";
    bool refused = false;
    try { Session bad; bad.startReplay(file); } catch (const std::runtime_error&) { refused = true; }
    check(refused, "numbers: a broken recording is still refused");
    std::error_code ec;
    fs::remove(file, ec);
}

} // namespace

// Below zero, with a scale, and what can't be put back everywhere.
void signsAndLimits(const Check& check) {
    Game g("signs");
    const uint32_t a = g.block();
    const auto now = [&] { const auto all = g.list(); return all.empty() ? 0.0 : all.back().value; };
    g.put<int32_t>(a + 8, 3500);
    g.find(3500);
    const int debt = g.change(-5).id;
    const bool isBelow = g.get<int32_t>(a + 8) == -5 && now() == -5;
    g.paused([&] { return g.p.numbers().hold(debt, true); });
    g.put<int32_t>(a + 8, -7);
    g.p.noteTick();
    const bool isHeld = g.get<int32_t>(a + 8) == -5;
    g.paused([&] { return g.p.numbers().putBack(debt); });
    check(isBelow && isHeld && now() == 3500 && g.get<int32_t>(a + 8) == 3500, "numbers: below zero, and back");
    g.p.numbers().forget(debt);
    g.put<uint32_t>(a + 40, 0x11223300 | 199);
    g.p.numbers().startOver();
    g.find(199);
    g.put<uint8_t>(a + 40, 200);
    g.find(200);
    const int byte = g.change(-5).id;
    const double below = now();
    g.paused([&] { return g.p.numbers().putBack(byte); });
    check(below == -5 && now() == 200, "numbers: a byte with 200 in it has no sign, until the player gives it one");
    g.p.numbers().forget(byte);

    g.put<int64_t>(a + 16, 50'000'000'000);   // 50, in billionths
    g.p.numbers().startOver();
    const Result nano = g.find(50, 1e-9), over = g.change(10'000'000'000);
    check(nano.places == 1 && over.answer == Answer::TooBig && over.most == 9'000'000'000 && g.get<int64_t>(a + 16) == 50'000'000'000 && g.change(60).answer == Answer::Done &&
              g.get<int64_t>(a + 16) == 60'000'000'000, "numbers: 64 bits have an end, too");
    g.p.numbers().startOver();
    check(g.find(1e14, 1e-9).answer == Answer::None, "numbers: more digits than any number has");

    // A game may lock its memory for a while, as some do to notice their own changes. What it keeps there is not gone.
    Game l("locked");
    const uint32_t open = l.block(), page = 0x00200000;
    l.p.mem().map(page, 4096, Memory::kProtRW);
    uint8_t locked = Memory::kProtRead;
    const auto lock = [&](bool on) { l.p.mem().protect(page, 4096, on ? locked : uint8_t(Memory::kProtRW)); };
    const auto back = [&](int id) { return l.paused([&] { return l.p.numbers().putBack(id); }).answer; };
    l.put<int32_t>(open + 8, 4567);
    l.put<int32_t>(page + 8, 4567);
    l.find(4567);
    const int two = l.change(5000).id;
    lock(true);
    const bool inPart = back(two) == Answer::Partly && l.get<int32_t>(open + 8) == 4567 && l.get<int32_t>(page + 8) == 5000 && !l.list().at(0).lost;
    lock(false);
    check(inPart && back(two) == Answer::Done && l.get<int32_t>(open + 8) == 4567 && l.get<int32_t>(page + 8) == 4567, "numbers: one in locked memory can be put back later");
    l.put<int32_t>(open + 8, 1);
    l.p.numbers().forget(two);
    l.p.numbers().startOver();
    l.find(4567);
    const int only = l.change(5001).id;
    lock(true);
    const bool notGone = back(only) == Answer::Partly;
    lock(false);
    check(notGone && back(only) == Answer::Done && l.get<int32_t>(page + 8) == 4567, "numbers: also when it's the only one");
    l.p.numbers().forget(only);

    // Not even to be read.
    locked = Memory::kProtNone;
    l.put<int32_t>(open + 8, 4567);
    l.p.numbers().startOver();
    l.find(4567);
    const int hidden = l.change(5000).id;
    lock(true);
    const bool hiddenPart = back(hidden) == Answer::Partly && !l.list().at(0).lost;
    lock(false);
    const bool openIsBack = l.get<int32_t>(open + 8) == 4567 && l.get<int32_t>(page + 8) == 5000;
    check(hiddenPart && openIsBack && back(hidden) == Answer::Done && l.get<int32_t>(page + 8) == 4567, "numbers: one that can't even be read for a while isn't back yet");
    l.put<int32_t>(open + 8, 1);
    l.put<int32_t>(page + 8, 4567);
    l.p.numbers().forget(hidden);
    l.p.numbers().startOver();
    l.find(4567);
    const int alone = l.change(5001).id;
    l.paused([&] { return l.p.numbers().hold(alone, true); });
    lock(true);
    l.picture();
    const bool isKept = l.list().at(0).held && !l.list().at(0).lost && l.list().at(0).value == 5001, stillThere = back(alone) == Answer::Partly;
    lock(false);
    check(isKept && stillThere && back(alone) == Answer::Done && l.get<int32_t>(page + 8) == 4567, "numbers: and it isn't gone, when it's the only one");
    l.p.numbers().forget(alone);
    // Nor can what tells whose object it is: the address at its beginning.
    const uint32_t object = l.block(512 * 1024), its = object & ~4095u;
    l.put<uint32_t>(page + 0x100, page);
    l.put<uint32_t>(object, page + 0x100);
    l.put<int32_t>(object + 400, 4577);
    l.p.numbers().startOver();
    l.find(4577);
    const int inObject = l.change(5002).id;
    l.paused([&] { return l.p.numbers().hold(inObject, true); });
    l.p.mem().protect(its, 8192, Memory::kProtNone);
    l.picture();
    const bool objectIsHeld = l.list().at(0).held && !l.list().at(0).lost, objectIsThere = back(inObject) == Answer::Partly;
    l.p.mem().protect(its, 8192, Memory::kProtRW);
    check(objectIsHeld && objectIsThere && back(inObject) == Answer::Done && l.get<int32_t>(object + 400) == 4577, "numbers: nor an object that nobody may read for a while");
    l.p.numbers().forget(inObject);
    // Only that: the number itself could be written, but nobody knows whose it is by now.
    l.put<int32_t>(object + 400, 1);
    l.put<int32_t>(its + 8192 + 400, 4597);
    l.p.numbers().startOver();
    l.find(4597);
    const int farther = l.change(5004).id;
    l.paused([&] { return l.p.numbers().hold(farther, true); });
    l.p.mem().protect(its, 4096, Memory::kProtNone);
    l.put<int32_t>(its + 8192 + 400, 4990);
    l.picture();
    const bool waits = l.list().at(0).held && !l.list().at(0).lost && l.get<int32_t>(its + 8192 + 400) == 4990;
    l.p.mem().protect(its, 4096, Memory::kProtRW);
    l.picture();
    const bool goesOn = l.get<int32_t>(its + 8192 + 400) == 5004;
    l.p.mem().protect(its, 4096, Memory::kProtNone);
    const bool leftAlone = back(farther) == Answer::Partly && l.get<int32_t>(its + 8192 + 400) == 5004;
    l.p.mem().protect(its, 4096, Memory::kProtRW);
    check(waits && goesOn && leftAlone && back(farther) == Answer::Done && l.get<int32_t>(its + 8192 + 400) == 4597, "numbers: nor one whose object can't be told for a while");
    l.p.numbers().forget(farther);
    // Or its class is locked. That one given back: then it can't be such an object any more.
    l.put<int32_t>(its + 8192 + 400, 4617);
    l.p.numbers().startOver();
    l.find(4617);
    const int classLocked = l.change(5006).id;
    lock(true);
    const bool stillIs = !l.list().at(0).lost && back(classLocked) == Answer::Partly;
    lock(false);
    check(stillIs && !l.list().at(0).lost && l.get<int32_t>(its + 8192 + 400) == 5006, "numbers: nor one whose class can't be told for a while");
    // What isn't an object may begin with anything, also with something that looks like the address of a locked page.
    const uint32_t plain = l.block();
    l.put<uint32_t>(plain, page);
    l.put<int32_t>(plain + 8, 4607);
    lock(true);
    l.p.numbers().startOver();
    l.find(4607);
    const int inPlain = l.change(5005).id;
    l.paused([&] { return l.p.numbers().hold(inPlain, true); });
    l.put<int32_t>(plain + 8, 4990);
    l.picture();
    const bool isHeldThere = l.get<int32_t>(plain + 8) == 5005 && !l.list().at(0).lost;
    check(isHeldThere && back(inPlain) == Answer::Done && l.get<int32_t>(plain + 8) == 4607, "numbers: what a piece begins with may point into locked memory");
    lock(false);
    l.p.numbers().forget(inPlain);
    l.put<int32_t>(page + 8, 4587);
    l.p.numbers().startOver();
    l.find(4587);
    const int given = l.change(5003).id;
    l.p.mem().unmap(page, 4096);
    check(l.list().at(0).lost && l.list().at(1).lost && back(given) == Answer::None && back(classLocked) == Answer::None, "numbers: what the game has given back is gone, not locked");

    // A place that takes no number for a moment.
    Game h("partly");
    static double kept[2];
    static bool takes, isThere;
    kept[0] = kept[1] = 4567;
    takes = isThere = true;
    h.p.numbers().add({"test", false,
        [](Ctx&, const NumberStore::Wanted& wanted, std::vector<NumberStore::Spot>& out) { for (int i = 0; i < 2; ++i) if (wanted(kept[i], true)) out.push_back({0, std::to_string(i), kept[i], true, 0, {}}); },
        [](Ctx&, const NumberStore::Spot& spot, NumberStore::Do what, double to) -> std::optional<double> {
            double& at = kept[std::stoi(spot.key)];
            if (!isThere && &at == &kept[1]) return std::nullopt;
            if (what == NumberStore::Do::Read) return at;
            if (!takes && &at == &kept[1]) return std::nullopt;
            return at = to;
        }});
    h.find(4567);
    const int id = h.change(5000).id;
    h.paused([&] { return h.p.numbers().hold(id, true); });
    takes = false;
    const Result half = h.paused([&] { return h.p.numbers().putBack(id); });
    const bool isKnown = half.answer == Answer::Partly && h.list().size() == 1 && !h.list()[0].held && kept[1] == 5000;
    takes = true;
    h.picture();   // it was held until then, and what is back already stays so
    const bool isLeft = kept[0] == 4567 && kept[1] == 5000;
    const Result whole = h.paused([&] { return h.p.numbers().putBack(id); });
    check(isKnown && isLeft && whole.answer == Answer::Done && kept[0] == 4567 && kept[1] == 4567 && !h.list()[0].held, "numbers: put back in part can be tried again");
    h.p.numbers().forget(id);
    const auto begin = [&](bool both, double to = 5000) {
        kept[0] = kept[1] = 4567;
        h.p.numbers().startOver();
        h.find(4567);
        takes = both;
        const int id = h.change(to).id;
        takes = true;
        return id;
    };
    const auto undo = [&](int id) { return h.paused([&] { return h.p.numbers().putBack(id); }).answer; };
    // The game earns 10. Then the first try, and the game spends 7 of what is back.
    const int earned = begin(true);
    kept[0] = kept[1] = 5010;
    takes = false;
    const bool firstTry = undo(earned) == Answer::Partly && kept[0] == 4567 && kept[1] == 5010;
    takes = true;
    kept[0] = 4560;
    check(firstTry && undo(earned) == Answer::Done && kept[0] == 4560 && kept[1] == 4567, "numbers: the next try does what is left, and only that");
    const Result anew = h.paused([&] { return h.p.numbers().putBack(earned); });
    check(anew.answer == Answer::Done && anew.places == 2 && kept[0] == 4567, "numbers: and once it's done, it can be put back anew");
    h.p.numbers().forget(earned);
    // The two are close to each other. Or what is left goes away: then there's nothing left to do.
    const int close = begin(true, 4600);
    takes = false;
    undo(close);
    takes = true;
    kept[0] = 4560;
    const bool isClose = undo(close) == Answer::Done && kept[0] == 4560 && kept[1] == 4567;
    h.p.numbers().forget(close);
    const int goes = begin(true);
    takes = false;
    undo(goes);
    isThere = false;
    const Result rest = h.paused([&] { return h.p.numbers().putBack(goes); });
    takes = isThere = true;
    h.p.numbers().forget(goes);
    check(isClose && rest.answer == Answer::Done && rest.places == 1, "numbers: also when they are close to each other, or what's left goes away");
    // Another number instead of the next try: then all of it is the player's again.
    const int instead = begin(true);
    takes = false;
    undo(instead);
    takes = true;
    h.paused([&] { return h.p.numbers().set(instead, 6000); });
    const bool isAgain = kept[0] == 6000 && kept[1] == 6000;
    check(isAgain && undo(instead) == Answer::Done && kept[0] == 4567 && kept[1] == 4567, "numbers: or it's changed again, and all of it can be put back");
    h.p.numbers().forget(instead);
    // Or it's held at that point, as what is left of it.
    const int less = begin(true, 100);
    kept[0] = kept[1] = 110;
    takes = false;
    undo(less);
    takes = true;
    h.paused([&] { return h.p.numbers().hold(less, true); });
    h.picture();
    const bool isHeldAgain = kept[0] == 110 && kept[1] == 110;
    check(isHeldAgain && undo(less) == Answer::Done && kept[0] == 4567 && kept[1] == 4567, "numbers: or it's held, and all of it can be put back");
    h.p.numbers().forget(less);
    // One that never took the player's number has nothing to be put back. Once it's held, it may have.
    const int one = begin(false);
    kept[0] = kept[1] = 4560;
    const bool isOnlyOne = undo(one) == Answer::Done && kept[0] == 4567 && kept[1] == 4560;
    h.p.numbers().forget(one);
    const int later = begin(false);
    const bool isShown = h.list().at(0).value == 5000;
    h.paused([&] { return h.p.numbers().hold(later, true); });
    h.picture();
    const bool isTaken = kept[0] == 5000 && kept[1] == 5000;
    check(isOnlyOne && isTaken && undo(later) == Answer::Done && kept[0] == 4567 && kept[1] == 4567, "numbers: only what the player's number was in is put back");
    h.p.numbers().forget(later);
    const int again = begin(false);
    h.paused([&] { return h.p.numbers().set(again, 6000); });
    check(isShown && kept[0] == 6000 && kept[1] == 6000, "numbers: and one that didn't take it has no say in what the number is, but gets the next one");
}

int runNumberTests(const Check& check) {
    kindsInMemory(check);
    whatTheScreenShows(check);
    whatIsLeftAlone(check);
    everywhereAndNowhere(check);
    atTheEndOfWhatIsUsed(check);
    signsAndLimits(check);
    objectsAndSettings(check);
    javaGames(check);
    keepsOneThere(check);
    keepsObjects(check);
    keepsPositions(check);
    onlyWhilePaused(check);
    inARecording(check);
    return 0;
}
