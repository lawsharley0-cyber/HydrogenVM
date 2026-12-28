// "Rule hunter" (runtime/NumberRules.hpp): a small game in ARM and Thumb code changes its numbers in the ways that compilers
// write, and the line that did it is found, gets a rule of the player's and keeps it in the next start.
#include "core/cpu/StoreForms.hpp"
#include "runtime/NumberRules.hpp"
#include "runtime/Process.hpp"

#include <bit>
#include <cstring>
#include <filesystem>
#include <functional>
#include <thread>
#include <unistd.h>

using namespace Hydrogen;
using namespace Hydrogen::Runtime;
namespace fs = std::filesystem;

namespace {

using Check = std::function<void(bool, const char*)>;
using Fits = NumberRules::Fits;
using Does = NumberRule::Does;
constexpr uint32_t kCode = 0x60000;

// r0: where the number is, r1: how much.
constexpr uint32_t kArm[] = {
    0xE5902000, 0xE0422001, 0xE5802000, 0xE12FFF1E,   // 0x00 hit:   ldr r2,[r0]; sub r2,r2,r1; str r2,[r0]; bx lr
    0xE5902000, 0xE0822001, 0xE5802000, 0xE12FFF1E,   // 0x10 heal:  ldr; add; str; bx lr
    0xED900A00, 0xEE001A90, 0xEE300A60, 0xED800A00,   // 0x20 float: vldr s0,[r0]; vmov s1,r1; vsub.f32 s0,s0,s1; vstr s0,[r0]
    0xE12FFF1E, 0xE1A00000, 0xE1A00000, 0xE1A00000,   //             bx lr
    0xE1C020D0, 0xE0433001, 0xE1C020F0, 0xE12FFF1E,   // 0x40 pair:  ldrd r2,r3,[r0]; sub r3,r3,r1; strd r2,r3,[r0]; bx lr
    0xE1A00000, 0xE1A00000, 0xE1A00000, 0xE1A00000,
    0xE5902000, 0xE0422001, 0xE880000C, 0xE12FFF1E,   // 0x60 many:  ldr r2,[r0]; sub r2,r2,r1; stm r0,{r2,r3}; bx lr
    0xE5902004, 0xE5802000, 0xE12FFF1E, 0xE1A00000,   // 0x70 label: ldr r2,[r0,#4]; str r2,[r0]; bx lr
    0xE5902000, 0xE1520001, 0xC0422001, 0xC5802000,   // 0x80 cond:  ldr r2,[r0]; cmp r2,r1; subgt r2,r2,r1; strgt r2,[r0]
    0xE12FFF1E, 0xE1A00000, 0xE1A00000, 0xE1A00000,   //             bx lr
    0xE4902000, 0xE0422001, 0xE5202000, 0xE12FFF1E,   // 0xA0 (writeback forms are checked by storeForm alone)
    0xE5902000, 0xE0422001, 0xE4802004, 0xE12FFF1E,   // 0xB0 step:  ldr r2,[r0]; sub r2,r2,r1; str r2,[r0],#4; bx lr
};
constexpr uint32_t kThumb = 0x200;
constexpr uint16_t kThumbCode[] = {
    0x6802, 0x1A52, 0x6002, 0x4770,                   // 0x200 hit:  ldr r2,[r0]; subs r2,r2,r1; str r2,[r0]; bx lr
    0xF9B0, 0x2002, 0x1A52, 0xF8A0, 0x2002, 0x4770,   // 0x208 wide: ldrsh.w r2,[r0,#2]; subs; strh.w r2,[r0,#2]; bx lr
};

struct Game {
    fs::path home;
    Process p;
    CPU::Cpu& cpu;
    uint32_t mine, enemy, label;
    explicit Game(const char* name, std::vector<NumberRule> rules = {}, bool internet = false, uint32_t changedWord = 0)
        : home(fs::temp_directory_path() / ("hvm-rules-" + std::to_string(::getpid()) + "-" + name)), p(config(home, internet)), cpu(p.mainThread().cpu) {
        p.mainThread().stackBase = p.heap().allocZeroed(65536);
        p.mainThread().stackSize = 65536;
        cpu.r[CPU::kSP] = p.mainThread().stackBase + 65536 - 1024;
        p.mem().map(kCode, 0x1000, Memory::kProtRW);
        p.mem().copyIn(kCode, kArm, sizeof kArm);
        p.mem().copyIn(kCode + kThumb, kThumbCode, sizeof kThumbCode);
        if (changedWord) p.mem().copyIn(kCode, &changedWord, 4);
        p.mem().protect(kCode, 0x1000, Memory::kProtRX);
        p.rules().addPart({"Game", kCode, kCode, kCode + 0x1000});
        mine = p.heap().allocZeroed(64);
        enemy = p.heap().allocZeroed(64);
        label = p.heap().allocZeroed(64);
        p.perf().notePresented();   // it is on the screen
        if (!rules.empty()) set(std::move(rules));
    }
    ~Game() { std::error_code ec; fs::remove_all(home, ec); }
    static ProcessConfig config(const fs::path& home, bool internet) {
        fs::remove_all(home);
        fs::create_directories(home);
        ProcessConfig cfg;
        cfg.homePath = home.string();
        cfg.internetAccess = internet;
        cfg.log = [](LogLevel, const std::string&) {};
        return cfg;
    }
    template <class Work> auto paused(Work work) {
        decltype(work()) result{};
        p.setBackgrounded(true);
        p.enterBackground();
        std::thread player([&] { result = work(); p.enterForeground(); });
        p.waitWhileBackgrounded();
        player.join();
        return result;
    }
    void call(uint32_t at, uint32_t where, uint32_t amount) { p.engine().callGuest(cpu, kCode + at, {where, amount}); }
    template <class T> void put(uint32_t at, T v) { p.mem().write<T>(at, v); }
    template <class T> T get(uint32_t at) { return p.mem().read<T>(at); }
    std::vector<int> set(std::vector<NumberRule> rules) { return paused([&] { return p.rules().set(rules); }); }
    // The player types what is there, is hit, types again, and then asks for the line.
    bool huntAt(double value) {
        return paused([&] {
            p.numbers().startOver();
            const auto r = p.numbers().find({value, 1});
            return r.answer == NumberFinder::Answer::Done && p.rules().hunt(0) == NumberFinder::Answer::Done;
        });
    }
    std::vector<NumberRules::Clue> clues() { return paused([&] { auto all = p.rules().clues(); p.rules().stopHunt(); return all; }); }
};

NumberRule ruleOf(const NumberRules::Clue& clue, int id, Does does, double amount, int way = 0) {
    NumberRule rule = clue.rule;
    rule.id = id; rule.does = does; rule.amount = amount; rule.way = way;
    return rule;
}

void forms(const Check& check) {
    using CPU::storeForm; using CPU::mayStore; using CPU::storeAddress;
    uint32_t r[16] = {};
    r[1] = 0x1000; r[2] = 3;
    const auto at = [&](bool thumb, uint32_t insn) { const auto f = storeForm(thumb, insn); return f ? storeAddress(*f, r) : 0; };
    check(at(false, 0xE5810010) == 0x1010 && at(false, 0xE5010010) == 0xFF0 && at(false, 0xE7810102) == 0x100C && at(false, 0xE4810004) == 0x1000 &&
              at(false, 0xE1C100B6) == 0x1006 && at(false, 0xE18100F2) == 0x1003 && at(false, 0xED810B02) == 0x1008,
          "rules: where an ARM store goes: plus, minus, a shifted register, moving on afterwards, halves, pairs, doubles");
    check(at(true, 0x60480000) == 0x1004 && at(true, 0x70480000) == 0x1001 && at(true, 0x80480000) == 0x1002 && at(true, 0x50880000) == 0x1003 &&
              at(true, 0xF8C10010) == 0x1010 && at(true, 0xF8410022) == 0x100C && at(true, 0xF8410C04) == 0xFFC && at(true, 0xE9C10202) == 0x1008,
          "rules: where a Thumb store goes, short and long ones");
    check(mayStore(false, 0xE92D4010) && mayStore(false, 0xE8810006) && mayStore(false, 0xF401078F) && mayStore(false, 0xE1810F92) &&
              mayStore(true, 0xB5100000) && mayStore(true, 0xC1060000) && mayStore(true, 0xE8810006) && mayStore(true, 0xED810A00) && mayStore(true, 0xE8412300),
          "rules: whatever may store several numbers is looked at too");
    check(!mayStore(false, 0xE5910010) && !mayStore(false, 0xE8BD8010) && !mayStore(false, 0xE0810002) && !mayStore(false, 0xE0010291) && !mayStore(true, 0x68480000) &&
              !mayStore(true, 0xF8D10010) && !mayStore(true, 0xBD100000) && !mayStore(true, 0x47700000) && !mayStore(true, 0xF0014000),
          "rules: and what loads or calculates is not");
    check(!storeForm(false, 0xE8810006) && !storeForm(true, 0xC1060000) && !storeForm(false, 0xE58F0010), "rules: a line that stores several at once can't have a rule");
}

void hits(const Check& check) {
    Game g("hits");
    g.put<int32_t>(g.mine, 1440); g.put<int32_t>(g.enemy, 700);
    check(g.huntAt(1440), "rules: a number that was found can be watched");
    g.call(0x00, g.mine, 12); g.call(0x00, g.mine, 20); g.call(0x10, g.mine, 5); g.call(0x00, g.enemy, 3);
    auto clues = g.clues();
    check(g.get<int32_t>(g.mine) == 1413 && g.get<int32_t>(g.enemy) == 697, "rules: watching changes nothing");
    check(clues.size() == 2 && clues[0].fits == Fits::Yes && clues[0].rule.line == 0x08 && clues[0].down == 2 && !clues[0].up && clues[0].rule.most == 20 &&
              clues[1].rule.line == 0x18 && clues[1].up == 1 && clues[1].before == 1408 && clues[1].after == 1413,
          "rules: the line that takes away and the line that adds are found, with how much");
    if (clues.size() < 2) return;
    check(g.set({ruleOf(clues[0], 7, Does::Times, 0, -1), ruleOf(clues[1], 8, Does::Times, 10)}).empty(), "rules: both take a rule");
    g.call(0x00, g.mine, 12); g.call(0x10, g.mine, 5); g.call(0x00, g.enemy, 100);
    check(g.get<int32_t>(g.mine) == 1463, "rules: hits do nothing, and what is found counts ten times");
    const auto events = g.p.rules().events();
    check(events.size() == 3 && events[0].rule == 7 && events[0].before == 1413 && events[0].after == 1413 && events[1].rule == 8 && events[1].after == 1463,
          "rules: the app is told what happened");
    const auto uses = g.p.rules().uses();
    check(uses.size() == 2 && uses[0].places == 2 && uses[1].places == 1, "rules: an enemy that has the same line is counted, so that the player can be told");
    check(g.set({ruleOf(clues[0], 7, Does::Exactly, 1)}).empty(), "rules: a rule can be another one");
    g.call(0x00, g.mine, 500); g.call(0x10, g.mine, 5);
    check(g.get<int32_t>(g.mine) == 1467, "rules: every hit takes exactly one, and the line without a rule is as before");
    g.p.rules().give(7, 250);
    g.call(0x00, g.mine, 5);
    check(g.get<int32_t>(g.mine) == 1716, "rules: a gift comes with the next change");
    g.call(0x00, g.mine, 5);
    check(g.get<int32_t>(g.mine) == 1715, "rules: and only once");
    check(g.set({}).empty() && (g.call(0x00, g.mine, 15), g.get<int32_t>(g.mine) == 1700), "rules: without rules the game is as it was made");

    // The next start: the number is somewhere else, the line isn't.
    const auto rule = ruleOf(clues[0], 3, Does::Times, 2);
    Game next("next", {rule});
    next.p.heap().allocZeroed(4096);
    const uint32_t other = next.p.heap().allocZeroed(64);
    next.put<int32_t>(other, 90);
    next.call(0x00, other, 4);
    check(next.get<int32_t>(other) == 82 && next.p.rules().strangers().empty(), "rules: a rule works in the next start, before the number was found again");
    Game version("version", {rule}, false, 0xE5902004);
    check(version.p.rules().strangers() == std::vector<int>{3}, "rules: another version of the game doesn't take it");
    version.put<int32_t>(version.mine + 4, 50);
    version.call(0x00, version.mine, 4);
    check(version.get<int32_t>(version.mine) == 46, "rules: and plays as it was made");
    Game online("online", {rule}, true);
    check(online.p.rules().strangers() == std::vector<int>{3}, "rules: none where the game may talk to the internet");
}

void kinds(const Check& check) {
    {
        Game g("float");
        g.put<float>(g.mine, 77.f);
        check(g.huntAt(77), "rules: a number with a fraction is watched");
        g.call(0x20, g.mine, std::bit_cast<uint32_t>(1.5f));
        const auto clues = g.clues();
        const bool found = clues.size() == 1 && clues[0].fits == Fits::Yes && clues[0].rule.line == 0x2C && clues[0].rule.fraction && clues[0].rule.most == 1.5;
        check(found, "rules: its line is found");
        if (found) {
            g.set({ruleOf(clues[0], 1, Does::Times, 0.5)});
            g.call(0x20, g.mine, std::bit_cast<uint32_t>(3.f));
            check(g.get<float>(g.mine) == 74.f, "rules: half of a hit");
        }
    }
    {
        Game g("pair");
        const uint32_t both = g.p.heap().allocZeroed(64);
        g.put<int32_t>(both, 9); g.put<int32_t>(both + 4, 3210);
        check(g.huntAt(3210), "rules: a number that is stored in a pair is watched");
        g.call(0x40, both, 10);
        const auto clues = g.clues();
        const bool found = clues.size() == 1 && clues[0].fits == Fits::Yes && clues[0].rule.skip == 4;
        check(found, "rules: and it's known which of the two it is");
        if (found) {
            g.set({ruleOf(clues[0], 1, Does::Times, 3)});
            g.call(0x40, both, 10);
            check(g.get<int32_t>(both + 4) == 3170 && g.get<int32_t>(both) == 9, "rules: the other one stays what it is");
        }
    }
    {
        Game g("many");
        g.put<int32_t>(g.mine, 5150);
        g.huntAt(5150);
        g.call(0x60, g.mine, 10);
        const auto clues = g.clues();
        check(clues.size() == 1 && clues[0].fits == Fits::Several, "rules: a line that stores several numbers at once is told as such");
    }
    {
        Game g("thumb");
        g.put<int32_t>(g.mine, 1234); g.put<int16_t>(g.enemy + 2, 4321);
        g.huntAt(1234);
        g.call(kThumb | 1, g.mine, 34);
        auto clues = g.clues();
        bool found = clues.size() == 1 && clues[0].fits == Fits::Yes && clues[0].rule.line == (kThumb + 4 | 1);
        check(found, "rules: a line in Thumb code is found");
        if (found) {
            g.set({ruleOf(clues[0], 1, Does::Times, 0)});
            g.call(kThumb | 1, g.mine, 34);
            check(g.get<int32_t>(g.mine) == 1200, "rules: and takes a rule");
        }
        g.huntAt(4321);
        g.call(kThumb + 8 | 1, g.enemy, 21);
        clues = g.clues();
        found = clues.size() == 1 && clues[0].fits == Fits::Yes && clues[0].rule.line == (kThumb + 14 | 1) && clues[0].rule.size == 2;
        check(found, "rules: a small number with a long store is found by a second search, too");
        if (found) {
            g.set({ruleOf(clues[0], 1, Does::Exactly, 32000, 0)});
            g.call(kThumb + 8 | 1, g.enemy, 21);
            g.call(kThumb + 8 | 1, g.enemy, 21);
            check(g.get<int16_t>(g.enemy + 2) == -32767, "rules: a number that has no room for more stops there, and never turns around");
        }
    }
    {
        Game g("condition");
        g.put<int32_t>(g.mine, 2000);
        g.huntAt(2000);
        g.call(0x80, g.mine, 100);
        const auto clues = g.clues();
        const bool found = clues.size() == 1 && clues[0].rule.line == 0x8C;
        check(found, "rules: a store with a condition is found");
        if (found) {
            g.set({ruleOf(clues[0], 1, Does::Times, 2)});
            g.call(0x80, g.mine, 5000);
            check(g.get<int32_t>(g.mine) == 1900 && g.p.rules().events().empty(), "rules: where the condition isn't met nothing happens");
            g.call(0x80, g.mine, 100);
            check(g.get<int32_t>(g.mine) == 1700, "rules: where it is, the rule counts");
        }
    }
}

void copies(const Check& check) {
    Game g("copies");
    // The number is in the game's own place and in a label's. The label takes it over afterwards, and more often.
    g.put<int32_t>(g.mine + 4, 6060); g.put<int32_t>(g.mine, 6060);
    g.huntAt(6060);
    for (int i = 0; i < 3; ++i) { g.call(0x00, g.mine + 4, 10); g.call(0x70, g.mine, 0); }
    auto clues = g.clues();
    check(clues.size() == 2 && clues[0].rule.line == 0x08 && clues[0].first == 3 && clues[1].rule.line == 0x74 && clues[1].first == 0,
          "rules: the line that calculates comes before the line that only copies it to the screen");

    // One of our functions changes it: memcpy, a list, a string.
    Game host("host");
    host.put<int32_t>(host.mine, 6161);
    const uint32_t ours = host.p.registerHostFunction("test_setsNumber", [](Ctx& x) { x.mem.write<int32_t>(x.cpu.r[0], 6000); });
    host.huntAt(6161);
    host.p.callGuest(host.cpu, ours, {host.mine});
    host.call(0x10, host.enemy, 1);
    clues = host.clues();
    check(clues.size() == 1 && clues[0].fits == Fits::OurOwn, "rules: what a function of the system changes is told as such");

    // A saved game is loaded with the same line that adds coins.
    Game load("load");
    NumberRule coins;
    {
        Game first("first");
        first.put<int32_t>(first.mine, 300);
        first.huntAt(300);
        first.call(0x10, first.mine, 5);
        const auto found = first.clues();
        if (!found.empty()) coins = ruleOf(found[0], 1, Does::Times, 2);
    }
    load.set({coins});
    load.call(0x10, load.mine, 1440);
    check(load.get<int32_t>(load.mine) == 1440, "rules: a saved number that is loaded isn't doubled");
    load.call(0x10, load.mine, 5);
    check(load.get<int32_t>(load.mine) == 1450, "rules: and what is earned is");

    Game few("few");
    few.p.perf().framesPresented = 0;
    few.set({coins});
    few.call(0x10, few.mine, 3);
    check(few.get<int32_t>(few.mine) == 3, "rules: nor is a small one, which a game loads before it shows anything");
    few.p.perf().framesPresented = 1;
    few.call(0x10, few.mine, 3);
    check(few.get<int32_t>(few.mine) == 9, "rules: from then on the rule counts");

    // Everything after a present, before anybody asks.
    few.p.rules().events();
    few.p.rules().give(1, 50);
    for (int i = 0; i < 400; ++i) few.call(0x10, few.mine, 1);
    const auto events = few.p.rules().events();
    check(events.size() <= NumberRules::kMostEvents && std::ranges::count_if(events, [](const auto& e) { return e.gift; }) == 1, "rules: that a present has arrived isn't lost among many changes");

    // Half of one: there is no 99.5 in a whole number.
    NumberRule half = coins;
    half.does = Does::Times; half.amount = 0.5; half.way = 0;
    few.set({half});
    few.put<int32_t>(few.mine, 99);
    few.p.rules().events();
    few.call(0x10, few.mine, 1);
    const auto last = few.p.rules().events();
    check(last.size() == 1 && last[0].after == few.get<int32_t>(few.mine), "rules: what is told is what the game has");

    // Another thread's line ran just when the number changed.
    Game two("two");
    two.put<int32_t>(two.mine, 8080);
    two.huntAt(8080);
    two.cpu.r[0] = two.enemy;
    two.p.rules().watchedChanged(two.cpu, kCode + 0x08, 0, 8080, 8070);
    clues = two.clues();
    check(clues.size() == 1 && clues[0].fits != Fits::Yes, "rules: a line that writes somewhere else gets no rule");
    // str r2,[r0],#4 has moved its register on already.
    two.put<int32_t>(two.mine, 8181);
    two.huntAt(8181);
    two.call(0xB0, two.mine, 1);
    clues = two.clues();
    check(clues.size() == 1 && clues[0].fits == Fits::Yes && clues[0].rule.line == 0xB8, "rules: one that steps on afterwards does");

    // A script engine: one line for all of a game's numbers.
    Game script("script");
    script.put<int32_t>(script.mine, 7007);
    script.huntAt(7007);
    script.call(0x00, script.mine, 1);
    for (int i = 0; i < 25'000; ++i) script.call(0x00, script.enemy, 1);
    clues = script.clues();
    check(!clues.empty() && clues[0].fits == Fits::Everyone, "rules: a line that runs for everything all the time gets no rule");
}

} // namespace

int runNumberRuleTests(const std::function<void(bool, const char*)>& check) {
    forms(check);
    hits(check);
    kinds(check);
    copies(check);
    return 0;
}
