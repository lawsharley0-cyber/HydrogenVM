// The trophy room: what an iOS game hands to Game Center is kept in a file on this phone and answered from there. Without
// the setting nobody is signed in, exactly as before. The screens a game opens always have a way back.
#include "loader/Plist.hpp"
#include "runtime/Session.hpp"
#include "runtime/Trophies.hpp"
#include "runtime/foundation/Foundation.hpp"
#include "runtime/uikit/UIKit.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <unistd.h>

using namespace Hydrogen;
using namespace Hydrogen::Runtime;
namespace fs = std::filesystem;

namespace {

using Check = std::function<void(bool, const char*)>;
using ObjC::id;

struct Folder {
    fs::path path;
    explicit Folder(const char* name) : path(fs::temp_directory_path() / (std::string("hvm-trophies-") + name)) {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~Folder() { std::error_code ec; fs::remove_all(path, ec); }
    std::string file(const char* name) const { return (path / name).string(); }
};

std::string contents(const std::string& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// A game that is running, for as long as this lives.
struct Game {
    std::vector<TrophyNews> news;
    Process p;
    CPU::Cpu& cpu;
    Ctx x;
    ObjC::Runtime& r;
    explicit Game(const std::string& trophyFile, const std::string& name = "", int64_t shift = 0)
        : p(config(trophyFile, name, shift)), cpu(p.mainThread().cpu), x{p, cpu, p.mem()}, r(ObjC::rt(p)) {
        cpu.r[CPU::kSP] = p.heap().allocZeroed(65536) + 65536 - 256;
    }
    ProcessConfig config(const std::string& trophyFile, const std::string& name, int64_t shift) {
        ProcessConfig cfg;
        cfg.homePath = (fs::temp_directory_path() / "hvm-trophies-home").string();
        cfg.log = [](LogLevel, const std::string&) {};
        cfg.trophyFile = trophyFile;
        cfg.playerName = name;
        cfg.clockShiftSeconds = shift;
        cfg.trophyNews = [this](const TrophyNews& n) { news.push_back(n); };
        return cfg;
    }
    uint64_t send(id obj, const char* sel, std::initializer_list<uint32_t> args = {}) { return r.send(cpu, obj, sel, args); }
    id object(id obj, const char* sel, std::initializer_list<uint32_t> args = {}) { return id(send(obj, sel, args)); }
    bool yes(id obj, const char* sel) { return (send(obj, sel) & 0xFF) != 0; }
    id cls(const char* name) { return r.getClass(name); }
    id make(const char* name) { return object(object(cls(name), "alloc"), "init"); }
    id text(const std::string& s) { return Foundation::makeString(x, s); }
    std::string str(id s) { return s ? Foundation::utf8(x, s) : "(nil)"; }
    std::vector<id> items(id array) { return array ? Foundation::arrayItems(x, array) : std::vector<id>{}; }
    double real(id obj, const char* sel) { const uint64_t bits = send(obj, sel); double d; std::memcpy(&d, &bits, 8); return d; }

    // What a request answered through its block, once the main queue has run. Never: the block wasn't called.
    struct Answer { int calls = 0; std::vector<uint32_t> args; };
    Answer ask(id obj, const char* sel, std::vector<uint32_t> args) {
        auto got = std::make_shared<Answer>();
        const uint32_t invoke = p.registerHostFunction("trophy-test-block", [got](Ctx& y) {
            ++got->calls;
            got->args = {y.cpu.r[1], y.cpu.r[2], y.cpu.r[3]};
        });
        const uint32_t block = p.heap().allocZeroed(32);
        p.mem().write<uint32_t>(block + 4, 1u << 28);   // a global block
        p.mem().write<uint32_t>(block + 12, invoke);
        std::vector<uint32_t> all{obj, r.sel(sel)};
        all.insert(all.end(), args.begin(), args.end());
        all.push_back(block);
        const ObjC::IMP imp = r.lookupForSend(r.classOf(obj), r.sel(sel));
        if (!imp) return *got;
        p.callGuest(cpu, imp, all);
        early = got->calls != 0;
        pump();
        return *got;
    }
    bool early = false;   // the last block was called before the request returned, which no phone does
    void pump() { for (int i = 0; i < 4; ++i) Foundation::mainRunLoop(p).runOnce(cpu, 0.0); }

    id player() { return object(cls("GKLocalPlayer"), "localPlayer"); }
    Answer signIn() { return ask(player(), "authenticateWithCompletionHandler:", {}); }
    int32_t errorCode(uint32_t error) { return error ? int32_t(send(error, "code")) : 0; }
    id achievement(const char* name, double percent) {
        const id a = object(object(cls("GKAchievement"), "alloc"), "initWithIdentifier:", {text(name)});
        uint64_t bits; std::memcpy(&bits, &percent, 8);
        send(a, "setPercentComplete:", {uint32_t(bits), uint32_t(bits >> 32)});
        return a;
    }
    Answer report(const char* name, double percent) { return ask(achievement(name, percent), "reportAchievementWithCompletionHandler:", {}); }
    id score(const char* board, int64_t value, uint32_t context = 0) {
        const id s = object(object(cls("GKScore"), "alloc"), "initWithCategory:", {board ? text(board) : 0});
        send(s, "setValue:", {uint32_t(value), uint32_t(uint64_t(value) >> 32)});
        send(s, "setContext:", {context, 0});
        return s;
    }
    Answer reportScore(const char* board, int64_t value, uint32_t context = 0) {
        return ask(score(board, value, context), "reportScoreWithCompletionHandler:", {});
    }
};

// ------------------------------------------------------------------------ the file ---

// One achievement on its own, as most games report them: whether it is complete for the first time.
bool complete(Trophies& t, const std::string& id, double percent) {
    std::vector<std::string> first;
    return t.achieve({{id, percent}}, &first) && first == std::vector<std::string>{id};
}

void store(const Check& check) {
    Folder dir("store");
    const std::string file = dir.file("deeper/trophies.plist");
    {
        Trophies t(file, "com.maker.game");
        check(t.achievements().empty() && t.boards().empty() && !fs::exists(file), "trophies: nothing is written before the game reports something");
        check(!complete(t, "first", 40) && !complete(t, "first", 10) && complete(t, "first", 250) && !complete(t, "first", 100) && !complete(t, "", 100) && !complete(t, "nan", NAN),
              "trophies: progress only grows, and an achievement is complete for the first time only once");
        const double full = t.achievements()[0].percent;
        t.achieve({{"slow", 40}, {"slow", 10}});
        check(full == 100 && t.achievements().size() == 3 && t.achievements()[2].percent == 40, "trophies: 250% counts as 100%, and 10% after 40% changes nothing");
        t.score({{"stars", 500, 7}, {"time", -3, 0}, {"stars", 9'000'000'000, 8}});
        t.score({{"stars", 20, 9}});
        t.score({{"stars", 30, 9}});
    }
    Trophies again(file, "com.maker.game");
    const auto a = again.achievements();
    const auto b = again.boards();
    check(a.size() == 3 && a[0].id == "first" && a[0].percent == 100 && a[0].earned > 0 && a[1].percent == 0 && a[1].earned == 0 &&
          b.size() == 2 && b[0].id == "stars" && b[0].highest.value == 9'000'000'000 && b[0].lowest == 20 && b[0].latest == 30 && b[0].highest.context == 8 && b[0].count == 4 &&
          b[1].highest.value == -3 && b[1].lowest == -3,
          "trophies: the next start of the game finds them all, with 64-bit scores and the board played last first");
    check(!fs::exists(file + ".new"), "trophies: no half-written file is left behind");

    again.startOver();
    Trophies fresh(file, "");
    check(fresh.achievements().size() == 1 && fresh.achievements()[0].percent == 0 && fresh.achievements()[0].earned == a[0].earned && fresh.boards().size() == 2 &&
          !complete(fresh, "first", 100) && fresh.achievements()[0].earned == a[0].earned,
          "trophies: a game that starts over keeps what the player has earned, and it isn't news a second time");

    std::ofstream(file, std::ios::binary) << "not a property list";
    Trophies damaged(file, "");
    damaged.achieve({{"new", 100}});
    check(damaged.achievements().size() == 1 && contents(file + ".unreadable") == "not a property list" && Trophies(file, "").achievements().size() == 1,
          "trophies: an unreadable file is put aside instead of being overwritten");

    // It can't be put aside: something else is there under that name. Or it can't be opened, which may be over in a moment.
    fs::remove(file + ".unreadable");
    fs::create_directories(file + ".unreadable/x");
    std::ofstream(file, std::ios::binary) << "still not one";
    Trophies stuck(file, "");
    check(!stuck.achieve({{"new", 100}}) && stuck.achievements().empty() && contents(file) == "still not one",
          "trophies: a file that can't be put aside isn't overwritten either");
    fs::remove_all(file + ".unreadable");
    fs::remove(file);
    Trophies(file, "").score({{"stars", 70}});
    // Root can open every file. There, a folder in its place stands for one that doesn't open.
    const bool root = geteuid() == 0;
    const std::string away = file + ".away", before = contents(file);
    if (root) { fs::rename(file, away); fs::create_directories(file + "/x"); }
    else fs::permissions(file, fs::perms::none);
    Trophies later(file, "");
    const bool refused = !later.score({{"stars", 5}}) && !fs::exists(file + ".unreadable") && (!root || fs::is_directory(file + "/x"));
    if (root) { fs::remove_all(file); fs::rename(away, file); }
    else fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write);
    const bool same = contents(file) == before;
    check(refused && same && later.score({{"stars", 5}}) && later.boards().size() == 1 && later.boards()[0].highest.value == 70 && later.boards()[0].count == 2,
          "trophies: one that can't be opened right now stays as it is, and counts again once it can");

    // Whatever stands in the file, it is only data.
    std::ofstream(file, std::ios::binary) << "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>achievements</key><array><string>x</string><dict><key>id</key>"
        "<string>a</string><key>percent</key><integer>900</integer></dict></array><key>scores</key><string>none</string></dict></plist>";
    const auto odd = Trophies(file, "").achievements();
    check(odd.size() == 1 && odd[0].id == "a" && odd[0].percent == 100, "trophies: odd entries in the file are left out or brought into range");
}

// What the best score of the last day and of the last week is, when the best of all is older.
void weeks(const Check& check) {
    Folder dir("weeks");
    const std::string file = dir.file("t.plist");
    const double now = Foundation::now();
    using Plist::Value;
    const auto score = [&](int64_t value, double daysAgo) {
        auto v = Value::makeDict();
        v->set("value", Value::makeInt(value));
        v->set("at", Value::makeDate(now - daysAgo * 86400));
        return v;
    };
    auto board = Value::makeDict(), root = Value::makeDict();
    board->set("id", Value::makeString("stars"));
    for (const char* key : {"highest", "lowest", "latest"}) board->set(key, Value::makeInt(900));
    board->set("highestAt", Value::makeDate(now - 30 * 86400));
    board->set("latestAt", Value::makeDate(now - 0.5 * 86400));
    auto recent = Value::makeArray(), scores = Value::makeArray();
    recent->array = {score(700, 9), score(500, 3), score(200, 0.5)};
    board->set("recent", recent);
    scores->array = {board};
    root->set("scores", scores);
    std::ofstream(file, std::ios::binary) << Plist::toXml(*root);

    Game g(file);
    g.signIn();
    const id asked = g.make("GKLeaderboard");
    g.send(asked, "setCategory:", {g.text("stars")});
    const auto best = [&](uint32_t scope) {
        g.send(asked, "setTimeScope:", {scope});
        const auto own = g.items(g.ask(asked, "loadScoresWithCompletionHandler:", {}).args[0]);
        return own.empty() ? -1 : int64_t(g.send(own[0], "value"));
    };
    check(best(0) == 200 && best(1) == 500 && best(2) == 900, "trophies: today's best and this week's best are there when the best of all is older");
    g.reportScore("stars", 100);
    check(best(0) == 200 && best(1) == 500, "trophies: a lower score doesn't replace today's best");
    g.reportScore("stars", 600);
    const auto kept = Trophies(file, "").boards();
    check(best(0) == 600 && best(1) == 600 && best(2) == 900 && kept[0].recent.size() == 1 && kept[0].recent[0].value == 600,
          "trophies: a new best of the week is today's too, and what it makes useless isn't kept");

    // A game that counts down: every score is lower than the one before, and only so many are kept.
    recent->array = {score(1000, 1.2), score(999, 0.9)};
    for (int i = 0; i < 98; ++i) recent->array.push_back(score(998 - i, 0.8 - i * 0.008));
    std::ofstream(file, std::ios::binary | std::ios::trunc) << Plist::toXml(*root);
    Trophies down(file, "");
    for (int i = 0; i < 50; ++i) down.score({{"stars", 800 - i}});
    const auto left = down.boards()[0];
    const auto *day = left.highestSince(now - 86400), *week = left.highestSince(now - 7 * 86400);
    check(left.recent.size() == 100 && left.recent.back().value == 751 && day && day->value == 999 && week && week->value == 1000,
          "trophies: when a game's scores only fall, the best of the day and of the week are still there");
}

// No storage left, or another reason why the file can't be written: a file stands where its folder should be.
void full(const Check& check) {
    Folder dir("full");
    const std::string inTheWay = dir.file("folder"), file = inTheWay + "/t.plist";
    std::ofstream(inTheWay) << "x";
    {
        Trophies t(file, "");
        std::vector<std::string> first;
        check(!t.achieve({{"first", 100}}, &first) && first.empty() && t.achievements().empty(), "trophies: nothing is complete that couldn't be written down");
    }
    Game g(file);
    g.signIn();
    const auto done = g.report("first", 100), scored = g.reportScore("stars", 5), all = g.ask(g.cls("GKAchievement"), "loadAchievementsWithCompletionHandler:", {});
    check(g.errorCode(done.args[0]) == 3 && g.errorCode(scored.args[0]) == 3 && g.items(all.args[0]).empty() && g.news.empty(),
          "trophies: what can't be written is no trophy yet, and the game hears that it didn't work");
    fs::remove(inTheWay);
    const auto again = g.report("first", 100), scoredAgain = g.reportScore("stars", 5);
    const Trophies kept(file, "");
    check(again.args[0] == 0 && scoredAgain.args[0] == 0 && g.news.size() == 1 && kept.achievements().size() == 1 && kept.boards().size() == 1 && kept.boards()[0].count == 1,
          "trophies: when the game reports it again, it counts, once");
    const auto reset = g.ask(g.cls("GKAchievement"), "resetAchievementsWithCompletionHandler:", {});
    fs::remove_all(inTheWay);
    std::ofstream(inTheWay) << "x";
    const auto lost = g.report("first", 100);
    check(reset.args[0] == 0 && g.errorCode(lost.args[0]) == 3 && g.items(g.ask(g.cls("GKAchievement"), "loadAchievementsWithCompletionHandler:", {}).args[0]).empty(),
          "trophies: also later, the game never sees more than what the file has");
}

// The board for scores that don't name one.
void defaultBoard(const Check& check) {
    Folder dir("default");
    const std::string file = dir.file("t.plist");
    const auto current = [](Game& g) {
        const auto a = g.ask(g.player(), "loadDefaultLeaderboardCategoryIDWithCompletionHandler:", {});
        return a.calls == 1 && a.args[1] == 0 ? g.str(a.args[0]) : "error";
    };
    {
        Game g(file);
        g.signIn();
        const bool none = current(g) == "(nil)";
        g.reportScore("stars", 5);
        g.reportScore("time", 7);
        check(none && current(g) == "time", "trophies: until the game chooses a default leaderboard, it is the one played last");
        const auto set = g.ask(g.player(), "setDefaultLeaderboardCategoryID:completionHandler:", {g.text("stars")});
        g.reportScore("time", 8);
        check(set.calls == 1 && set.args[0] == 0 && current(g) == "stars", "trophies: the default leaderboard that the game chooses stays");
        g.reportScore(nullptr, 50);
        const auto own = g.items(g.ask(g.make("GKLeaderboard"), "loadScoresWithCompletionHandler:", {}).args[0]);
        const auto boards = Trophies(file, "").boards();
        check(boards.size() == 2 && boards[0].id == "stars" && boards[0].highest.value == 50 && own.size() == 1 && g.send(own[0], "value") == 50,
              "trophies: scores and questions without a name are about it");
        g.reportScore("time", 9);
    }
    Game g(file);
    g.signIn();
    const bool kept = current(g) == "stars";
    const id s = g.score("time", 9);
    g.send(s, "setShouldSetDefaultLeaderboard:", {1});
    g.ask(s, "reportScoreWithCompletionHandler:", {});
    check(kept && current(g) == "time", "trophies: the next start knows it, and a score can choose another one along with it");
    const auto newer = g.ask(g.cls("GKLeaderboard"), "setDefaultLeaderboard:withCompletionHandler:", {g.text("stars")});
    check(newer.args[0] == 0 && current(g) == "stars", "trophies: the newer way to choose it works too");
}

// A phone where Game Center works has all of this. The game would stop at the first one that is missing.
void everything(const Check& check) {
    Folder dir("everything");
    Game g(dir.file("t.plist"));
    g.signIn();
    g.reportScore("com.maker.game.time", 7);
    g.reportScore("stars", 5);
    const struct { const char* cls; std::vector<const char*> has; } all[] = {
        {"GKLocalPlayer", {"registerListener:", "unregisterListener:", "unregisterAllListeners", "loadFriendsWithCompletionHandler:", "fetchSavedGamesWithCompletionHandler:", "saveGameData:withName:completionHandler:",
                           "deleteSavedGamesWithName:completionHandler:", "resolveConflictingSavedGames:withData:completionHandler:"}},
        {"GKScore", {"issueChallengeToPlayers:message:"}},
        {"GKAchievement", {"initWithIdentifier:forPlayer:", "issueChallengeToPlayers:message:", "selectChallengeablePlayerIDs:withCompletionHandler:"}},
        {"GKAchievementDescription", {"groupIdentifier", "image"}},
        {"GKLeaderboard", {"initWithPlayers:", "groupIdentifier", "setGroupIdentifier:", "loadImageWithCompletionHandler:"}},
        {"GKMatchmaker", {"inviteHandler", "setInviteHandler:", "matchForInvite:completionHandler:", "startBrowsingForNearbyPlayersWithReachableHandler:", "stopBrowsingForNearbyPlayers",
                          "cancelPendingInviteToPlayer:", "finishMatchmakingForMatch:"}},
        {"GKLeaderboardViewController", {"category", "setCategory:", "timeScope", "setTimeScope:"}},
        {"GKGameCenterViewController", {"viewState", "setViewState:", "leaderboardCategory", "setLeaderboardCategory:", "leaderboardIdentifier", "setLeaderboardIdentifier:", "leaderboardTimeScope", "setLeaderboardTimeScope:"}},
        {"GKFriendRequestComposeViewController", {"setMessage:", "addRecipientsWithPlayerIDs:", "addRecipientsWithEmailAddresses:"}},
        {"GKMatchmakerViewController", {"matchRequest", "isHosted", "setHosted:", "defaultInvitationMessage", "setDefaultInvitationMessage:", "addPlayersToMatch:", "setHostedPlayerReady:", "setHostedPlayer:connected:"}},
        {"GKTurnBasedMatchmakerViewController", {"showExistingMatches", "setShowExistingMatches:"}}};
    bool complete = true;
    for (const auto& [cls, has] : all)
        for (const char* sel : has) if (!g.r.lookupForSend(g.cls(cls), g.r.sel(sel))) { complete = false; std::printf("    no -[%s %s]\n", cls, sel); }
    check(complete, "trophies: with Game Center there, everything that a game can set on it is there too");

    const id screen = g.make("GKGameCenterViewController");
    const auto rows = [&] {
        g.send(screen, "loadView");
        const uint32_t n = uint32_t(g.send(screen, "tableView:numberOfRowsInSection:", {0, 0}));
        const id cell = g.object(screen, "tableView:cellForRowAtIndexPath:", {0, g.object(g.cls("NSIndexPath"), "indexPathForRow:inSection:", {0, 0})});
        return std::to_string(n) + " " + g.str(g.object(g.object(cell, "textLabel"), "text"));
    };
    g.report("boss_down", 100);
    const bool both = rows() == "3 Stars" && int32_t(g.send(screen, "viewState")) == -1;
    g.send(screen, "setLeaderboardIdentifier:", {g.text("com.maker.game.time")});
    g.send(screen, "setViewState:", {0});
    const bool board = rows() == "2 Time" && g.str(g.object(screen, "leaderboardCategory")) == "com.maker.game.time";
    g.send(screen, "setViewState:", {1});
    check(both && board && rows() == "1 Boss down", "trophies: a screen opens with what the game asked for");
    const id request = g.make("GKMatchRequest"), match = g.object(g.object(g.cls("GKMatchmakerViewController"), "alloc"), "initWithMatchRequest:", {request});
    g.send(match, "setDefaultInvitationMessage:", {g.text("Join me")});
    check(g.object(match, "matchRequest") == request && g.str(g.object(match, "defaultInvitationMessage")) == "Join me" && !g.yes(match, "isHosted"),
          "trophies: what a game sets on a screen can be read back");
    g.send(match, "release");
}

void names(const Check& check) {
    const struct { const char *id, *words; } cases[] = {
        {"level10_done", "Level 10 done"}, {"com.maker.game.level10_done", "Level 10 done"}, {"COM.Maker.Game.FirstWin", "First win"},
        {"com.other.thing.boss_down", "Boss down"}, {"com.other.boss", "Boss"}, {"game.ten_laps", "Ten laps"}, {"grp.Game.best_lap", "Best lap"},
        {"game_over", "Game over"}, {"games.ten", "Games ten"}, {"game.", "Game"},
        {"com.maker.gameplay_bonus", "Gameplay bonus"}, {"com.maker.gameLevel2", "Level 2"}, {"com.maker.game", "Game"}, {"grp.com.maker.game.highscore", "Highscore"},
        {"BossDown", "Boss down"}, {"ACH_FIRST_BLOOD", "First blood"}, {"achievement-3-stars", "3 stars"}, {"combo_x2", "Combo x2"},
        {"3rd_place", "3rd place"}, {"run_50m", "Run 50m"}, {"kill100Zombies", "Kill 100 zombies"}, {"VIPLounge", "VIP lounge"},
        {"0042", "Achievement 42"}, {"com.maker.game.7", "Achievement 7"}, {"000", "Achievement 0"}, {"achievement", "Achievement"}, {"...", "Achievement"}, {"", "Achievement"},
        {"don't_stop", "Don't stop"}, {"\xE9\x87\x91\xE7\x89\x8C", "\xE9\x87\x91\xE7\x89\x8C"}};
    bool ok = true;
    for (const auto& c : cases) {
        const std::string got = Trophies::words(c.id, "com.maker.game", "Achievement");
        if (got != c.words) { ok = false; std::printf("    \"%s\" reads \"%s\", not \"%s\"\n", c.id, got.c_str(), c.words); }
    }
    check(ok, "trophies: a game's short names are turned into words a player can read");
}

// ------------------------------------------------------------------------- a game ---

void switchedOff(const Check& check) {
    Game g("");
    const auto in = g.signIn();
    check(in.calls == 1 && !g.early && g.errorCode(in.args[0]) == 2 && !g.yes(g.player(), "isAuthenticated"),
          "trophies off: signing in is cancelled, as it always was");
    const auto done = g.report("first", 100), scored = g.reportScore("stars", 5), list = g.ask(g.cls("GKAchievement"), "loadAchievementsWithCompletionHandler:", {});
    check(g.errorCode(done.args[0]) == 6 && g.errorCode(scored.args[0]) == 6 && list.args[0] == 0 && g.errorCode(list.args[1]) == 6 && g.news.empty(),
          "trophies off: reports and requests answer that nobody is signed in");
    const uint32_t byName = uint32_t(g.p.callGuest(g.cpu, g.p.lookupSymbol("_NSClassFromString").value(), {g.text("GKLocalPlayer")}));
    Folder dir("on");
    Game on(dir.file("t.plist"));
    const uint32_t withTrophies = uint32_t(on.p.callGuest(on.cpu, on.p.lookupSymbol("_NSClassFromString").value(), {on.text("GKLocalPlayer")}));
    check(byName == 0 && withTrophies != 0 && !on.yes(on.player(), "isAuthenticated"),
          "trophies: a game that looks for Game Center finds it only when they are on");
}

void playing(const Check& check) {
    Folder dir("playing");
    const std::string file = dir.file("t.plist");
    {
        Game g(file, "Kim");
        const auto before = g.report("too_early", 100);
        check(g.errorCode(before.args[0]) == 6 && !fs::exists(file), "trophies: nothing counts before the game has signed in");

        int notices = 0;
        ObjC::ClassBuilder watcher = g.r.defineClass("HVMTrophyWatcher", "NSObject");
        watcher.method("changed:", [&](Ctx&) { ++notices; }, "v@:@");
        const id w = g.make("HVMTrophyWatcher");
        g.send(g.object(g.cls("NSNotificationCenter"), "defaultCenter"), "addObserver:selector:name:object:",
               {w, g.r.sel("changed:"), g.text("GKPlayerAuthenticationDidChangeNotificationName"), 0});
        const auto in = g.signIn();
        g.signIn();
        check(in.calls == 1 && !g.early && in.args[0] == 0 && g.yes(g.player(), "isAuthenticated") && notices == 1 &&
              g.str(g.object(g.player(), "alias")) == "Kim" && g.str(g.object(g.player(), "playerID")).starts_with("G:"),
              "trophies: the game signs the player in, hears about it once, and learns the name");

        const auto half = g.report("com.maker.game.level10_done", 50), whole = g.report("com.maker.game.level10_done", 100), twice = g.report("com.maker.game.level10_done", 100);
        check(half.calls == 1 && half.args[0] == 0 && whole.args[0] == 0 && twice.args[0] == 0 && g.news.size() == 1 && g.news[0].achievement &&
              g.news[0].title == "Level 10 done",
              "trophies: the player hears about an achievement when it is complete, and only then");
        g.report("second", 30);
        const auto loaded = g.ask(g.cls("GKAchievement"), "loadAchievementsWithCompletionHandler:", {});
        const auto all = g.items(loaded.args[0]);
        check(loaded.args[1] == 0 && all.size() == 2 && g.str(g.object(all[0], "identifier")) == "com.maker.game.level10_done" && g.real(all[0], "percentComplete") == 100 &&
              g.yes(all[0], "isCompleted") && g.real(all[1], "percentComplete") == 30 && !g.yes(all[1], "isCompleted") && g.object(all[0], "lastReportedDate"),
              "trophies: the game gets its achievements back");
        const auto described = g.items(g.ask(g.cls("GKAchievementDescription"), "loadAchievementDescriptionsWithCompletionHandler:", {}).args[0]);
        check(described.size() == 2 && g.str(g.object(described[1], "title")) == "Second" && g.str(g.object(described[1], "identifier")) == "second",
              "trophies: achievements describe themselves by the game's own name for them");

        const id several = Foundation::makeArray(g.x, {g.achievement("third", 100), g.achievement("fourth", 100)});
        const auto lists = g.ask(g.cls("GKAchievement"), "reportAchievements:withCompletionHandler:", {several});
        const id more = Foundation::makeArray(g.x, {g.achievement("fifth", 100)});
        const auto challenged = g.ask(g.cls("GKAchievement"), "reportAchievements:withEligibleChallenges:withCompletionHandler:", {more, 0});
        check(lists.calls == 1 && lists.args[0] == 0 && challenged.calls == 1 && challenged.args[0] == 0 && g.news.size() == 4,
              "trophies: a list of achievements counts too, also with challenges, whose block is on the stack");

        g.reportScore("stars", 12300, 5);
        g.reportScore("stars", 80);
        g.reportScore("com.maker.game.time", 4'000'000'000);
        const id board = g.make("GKLeaderboard");
        g.send(board, "setCategory:", {g.text("stars")});
        const auto scores = g.ask(board, "loadScoresWithCompletionHandler:", {});
        const auto own = g.items(scores.args[0]);
        check(own.size() == 1 && scores.args[1] == 0 && g.send(own[0], "value") == 12300 && g.send(own[0], "context") == 5 && uint32_t(g.send(own[0], "rank")) == 1 &&
              g.str(g.object(own[0], "formattedValue")) == "12,300" && g.str(g.object(own[0], "category")) == "stars" &&
              g.object(board, "localPlayerScore") == own[0] && g.str(g.object(board, "title")) == "Stars" &&
              g.str(g.object(own[0], "playerID")) == g.str(g.object(g.player(), "playerID")),
              "trophies: a leaderboard answers with the player's best score, in first place");
        g.send(board, "setCategory:", {g.text("nobody_played")});
        const auto none = g.ask(board, "loadScoresWithCompletionHandler:", {});
        const id theirs = g.object(g.object(g.cls("GKLeaderboard"), "alloc"), "initWithPlayerIDs:", {Foundation::makeArray(g.x, {g.text("G:7")})});
        g.send(theirs, "setCategory:", {g.text("stars")});
        const auto friends = g.ask(theirs, "loadScoresWithCompletionHandler:", {});
        check(none.calls == 1 && none.args[0] && g.items(none.args[0]).empty() && g.object(board, "localPlayerScore") == 0 && g.items(friends.args[0]).empty(),
              "trophies: a leaderboard nobody has played, or of other players, is empty");
        const auto categories = g.ask(g.cls("GKLeaderboard"), "loadCategoriesWithCompletionHandler:", {});
        check(g.items(categories.args[0]).size() == 2 && g.str(g.items(categories.args[0])[0]) == "com.maker.game.time" && g.items(categories.args[1]).size() == 2 &&
              g.str(g.items(categories.args[1])[1]) == "Stars" && categories.args[2] == 0,
              "trophies: leaderboards are listed with readable titles");

        const auto match = g.ask(g.object(g.cls("GKMatchmaker"), "sharedMatchmaker"), "findMatchForRequest:withCompletionHandler:", {0});
        const auto noFriends = g.ask(g.player(), "loadFriendsWithCompletionHandler:", {});
        check(match.calls == 1 && match.args[0] == 0 && g.errorCode(match.args[1]) == 3 && noFriends.args[0] && g.items(noFriends.args[0]).empty(),
              "trophies: looking for other players ends with an answer");

        const auto banner = g.ask(g.cls("GKNotificationBanner"), "showBannerWithTitle:message:completionHandler:", {g.text("Well done"), g.text("Go on")});
        check(banner.calls == 1 && g.news.size() == 5 && g.news[4].title == "Well done" && g.news[4].message == "Go on" && !g.news[4].achievement,
              "trophies: a notice that the game words itself is shown");
    }
    {
        // A day in 2011, for the game. The file keeps the real dates.
        Game g(file, "", -int64_t(15) * 365 * 86400);
        g.signIn();
        const auto all = g.items(g.ask(g.cls("GKAchievement"), "loadAchievementsWithCompletionHandler:", {}).args[0]);
        const double now = g.real(g.object(g.cls("NSDate"), "date"), "timeIntervalSinceReferenceDate");
        const double shown = all.empty() ? 0 : g.real(g.object(all[0], "lastReportedDate"), "timeIntervalSinceReferenceDate");
        const id board = g.make("GKLeaderboard");
        g.send(board, "setCategory:", {g.text("stars")});
        g.send(board, "setTimeScope:", {0});
        const auto today = g.items(g.ask(board, "loadScoresWithCompletionHandler:", {}).args[0]);
        check(all.size() == 5 && std::abs(now - shown) < 600 && today.size() == 1 && Trophies(file, "").achievements()[0].earned - shown > 14 * 365 * 86400.0 &&
              g.str(g.object(g.player(), "alias")) == "Player",
              "trophies: the next start knows them all, and with another date they fit the game's calendar");
        g.ask(g.cls("GKAchievement"), "resetAchievementsWithCompletionHandler:", {});
        const auto reset = g.ask(g.cls("GKAchievement"), "loadAchievementsWithCompletionHandler:", {});
        const auto again = g.report("third", 100);
        Game later(file, "", int64_t(3) * 365 * 86400);
        later.signIn();
        const id then = later.make("GKLeaderboard");
        later.send(then, "setCategory:", {later.text("stars")});
        later.send(then, "setTimeScope:", {0});
        check(later.items(later.ask(then, "loadScoresWithCompletionHandler:", {}).args[0]).size() == 1, "trophies: a score of today is one of today, whatever date the game sees");
        check(reset.args[0] && g.items(reset.args[0]).empty() && again.args[0] == 0 && g.news.empty() && Trophies(file, "").achievements().size() == 4,
              "trophies: after a reset the game starts at zero, and the player's room keeps what was earned");
    }
}

void modernSignIn(const Check& check) {
    Folder dir("modern");
    Game g(dir.file("t.plist"));
    const auto in = g.ask(g.player(), "setAuthenticateHandler:", {});
    check(in.calls == 1 && !g.early && in.args[0] == 0 && in.args[1] == 0 && g.yes(g.player(), "isAuthenticated") && g.object(g.player(), "authenticateHandler"),
          "trophies: the newer way to sign in works too, without a sign-in screen");
}

// ------------------------------------------------------------------------- screens ---

void screens(const Check& check, const std::string& file, bool landscape) {
    Game g(file);
    if (!file.empty()) { g.signIn(); g.report("boss_down", 100); g.report("all_stars", 40); g.reportScore("stars", 12300); }
    auto& u = UIKit::ui(g.x);
    ObjC::ClassBuilder sideways = g.r.defineClass("HVMTrophySidewaysGame", "UIViewController");   // only ever landscape
    sideways.method("shouldAutorotateToInterfaceOrientation:", [](Ctx& y) { y.cpu.r[0] = y.cpu.r[2] >= 3; }, "c@:i");
    if (landscape) { u.initialOrientation = u.statusBarOrientation = 3; u.orientationSetByApp = false; }
    u.app = g.make("UIApplication");
    int finished = 0;
    ObjC::ClassBuilder d = g.r.defineClass("HVMTrophyScreens", "NSObject");
    for (const char* sel : {"leaderboardViewControllerDidFinish:", "achievementViewControllerDidFinish:", "gameCenterViewControllerDidFinish:",
                            "friendRequestComposeViewControllerDidFinish:", "matchmakerViewControllerWasCancelled:", "turnBasedMatchmakerViewControllerWasCancelled:"})
        d.method(sel, [&](Ctx& y) { ++finished; g.r.send(y.cpu, y.cpu.r[2], "dismissModalViewControllerAnimated:", {0}); }, "v@:@");
    const id delegate = g.make("HVMTrophyScreens");
    const id window = UIKit::sendRect(g.x, g.object(g.cls("UIWindow"), "alloc"), g.r.sel("initWithFrame:"), {0, 0, u.screenW, u.screenH});
    g.send(window, "makeKeyAndVisible");
    const id root = g.make(landscape ? "HVMTrophySidewaysGame" : "UIViewController");
    g.send(window, "setRootViewController:", {root});

    // What the player sees, and a finger on the "Done" button.
    const auto texts = [&] {
        std::vector<std::string> all;
        std::function<void(id)> look = [&](id view) {
            if (g.r.respondsTo(view, g.r.sel("text"))) if (const id t = g.object(view, "text")) all.push_back(g.str(t));
            if (g.r.respondsTo(view, g.r.sel("topItem"))) all.push_back(g.str(g.object(g.object(view, "topItem"), "title")));
            for (id sub : g.items(g.object(view, "subviews"))) look(sub);
        };
        look(window);
        return all;
    };
    const auto tapDone = [&] {
        // The right end of the bar at the top: on a phone lying on its side, the bottom of the portrait window's right edge.
        const Graphics::Point at = landscape ? Graphics::Point{u.screenW - 42, u.screenH - 25} : Graphics::Point{u.screenW - 25, 42};
        const id before = g.object(root, "presentedViewController");
        for (const TouchPhase phase : {TouchPhase::Began, TouchPhase::Ended}) { g.p.injectTouch(phase, at.x, at.y, 1); g.pump(); }
        return before && !g.object(root, "presentedViewController");
    };

    // Where the list's texts end: a number at the right edge, and a sentence with the whole row to itself.
    const auto measure = [&] {
        float width = 0;
        bool right = true;
        std::function<void(id)> look = [&](id view) {
            if (g.r.isKindOf(view, g.cls("UITableViewCell"))) {
                width = UIKit::layerData(g.x, UIKit::viewLayer(g.x, g.object(view, "textLabel"))).bounds.w;
                right = right && uint32_t(g.send(g.object(view, "detailTextLabel"), "textAlignment")) == 2;
                return;
            }
            for (id sub : g.items(g.object(view, "subviews"))) look(sub);
        };
        look(window);
        return std::pair{width, right};
    };

    bool everyWayOut = true, everyWayOutAlone = true, numbersRight = true, turns = true;
    float widest = 0;
    std::vector<std::string> seen[3];
    const std::pair<const char*, const char*> kinds[] = {
        {"GKLeaderboardViewController", "setLeaderboardDelegate:"}, {"GKAchievementViewController", "setAchievementDelegate:"}, {"GKGameCenterViewController", "setGameCenterDelegate:"},
        {"GKFriendRequestComposeViewController", "setComposeViewDelegate:"}, {"GKMatchmakerViewController", "setMatchmakerDelegate:"},
        {"GKTurnBasedMatchmakerViewController", "setTurnBasedMatchmakerDelegate:"}};
    int at = 0;
    for (const auto& [cls, setDelegate] : kinds) {
        const id screen = g.make(cls);
        for (uint32_t way = 1; way <= 4; ++way) turns = turns && (g.send(screen, "shouldAutorotateToInterfaceOrientation:", {way}) & 0xFF);
        g.send(screen, setDelegate, {delegate});
        g.send(root, "presentModalViewController:animated:", {screen, 0});
        UIKit::runFrame(g.x, 0);
        if (at < 3) seen[at] = texts();
        const auto [width, right] = measure();
        widest = std::max(widest, width);
        numbersRight = numbersRight && right;
        const int before = finished;
        if (!tapDone() || finished != before + 1) { everyWayOut = false; std::printf("    no way out of %s\n", cls); }
        // A game that set no delegate can't close it itself.
        const id alone = g.make(cls);
        g.send(root, "presentModalViewController:animated:", {alone, 0});
        UIKit::runFrame(g.x, 0);
        if (!tapDone()) { everyWayOutAlone = false; std::printf("    no way out of %s without a delegate\n", cls); }
        ++at;
    }
    const auto has = [](const std::vector<std::string>& all, const char* what) { return std::find(all.begin(), all.end(), what) != all.end(); };
    if (file.empty()) {
        check(everyWayOut && everyWayOutAlone && has(seen[0], "Trophies are off for this game") && widest == 290, "trophies off: a screen that the game opens says so and has a way back");
        return;
    }
    check(everyWayOut && everyWayOutAlone && u.statusBarOrientation == (landscape ? 3 : 1), landscape ? "trophies: \"Done\" leads back to the game when the phone lies on its side" : "trophies: \"Done\" leads back to the game, with and without its help");
    check(turns, "trophies: the screens can be read whichever way the game is held");
    check(has(seen[0], "High scores") && has(seen[0], "Stars") && has(seen[0], "12,300") && !has(seen[0], "Boss down") &&
          has(seen[1], "Boss down") && has(seen[1], "Done") && has(seen[1], "40%") && !has(seen[1], "Stars") && has(seen[2], "Stars") && has(seen[2], "Boss down") && numbersRight,
          landscape ? "trophies: the lists are complete on a phone on its side" : "trophies: the screens list what the player has achieved");
}

} // namespace

int runTrophyTests(const std::function<void(bool, const char*)>& check) {
    store(check);
    names(check);
    switchedOff(check);
    playing(check);
    modernSignIn(check);
    weeks(check);
    full(check);
    defaultBoard(check);
    everything(check);
    screens(check, "", false);
    Folder dir("screens");
    screens(check, dir.file("a.plist"), false);
    screens(check, dir.file("b.plist"), true);
    return 0;
}
