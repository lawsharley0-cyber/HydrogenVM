// HydrogenVM — GameKit. Apple's Game Center is never asked. Without the "Trophies" setting the local player never
// authenticates, and every request completes (asynchronously, on the main queue) with a GKErrorDomain error, which is what
// games see when the user cancels the Game Center sign-in. Games that weak-link GameKit and test
// NSClassFromString(@"GKLocalPlayer") see no Game Center at all. With it (ProcessConfig::trophyFile) there is a player who
// exists only on this phone: what the game reports is kept in a file (runtime/Trophies.hpp) and answered from there.
#include "UIKit.hpp"
#include "runtime/Support.hpp"
#include "runtime/Trophies.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <optional>
#include <utility>

namespace Hydrogen::Runtime::UIKit {
namespace {

using Foundation::makeString;
using Foundation::utf8;
using ObjC::id;

constexpr int32_t GKErrorUnknown = 1, GKErrorCancelled = 2, GKErrorCommunicationsFailure = 3, GKErrorNotAuthenticated = 6, GKErrorUbiquityContainerUnavailable = 27;
constexpr const char* kPlayerId = "G:1000000001";   // of the one player there is
constexpr const char* kNobody = "There is no other player, so there is nobody to hear from or to send it to";

id gkError(Ctx& x, int32_t code) {
    auto& r = ObjC::rt(x);
    const Class err = r.getClass("NSError");
    if (!err) return 0;
    return id(r.send(x.cpu, err, "errorWithDomain:code:userInfo:", {Foundation::constString(x.proc, "GKErrorDomain"), uint32_t(code), 0}));
}

// Later, on the main queue: calls `block` with what `with` answers there. Without a block `with` runs all the same.
using Words = std::vector<uint32_t>;
void answer(Ctx& x, uint32_t block, std::function<Words(Ctx&)> with) {
    const uint32_t b = block ? ObjC::blockCopy(x, block) : 0;
    Process* p = &x.proc;
    Foundation::mainRunLoop(x.proc).post([p, b, with = std::move(with)](CPU::Cpu& c) {
        Ctx y{*p, c, p->mem()};
        Words args = with(y);
        if (!b) return;
        args.insert(args.begin(), b);
        p->callGuest(c, p->mem().read<uint32_t>(b + 12), args);
        ObjC::blockRelease(y, b);
    });
}
// The same with an error. `before` = number of nil arguments that precede it.
void completeLater(Ctx& x, uint32_t block, int before, int32_t code) {
    if (!block) return;
    answer(x, block, [before, code](Ctx& y) {
        Words args(size_t(before), 0);
        args.push_back(gkError(y, code));
        return args;
    });
}

uint32_t arg(Ctx& x, int i) { return x.cpu.r[2 + i]; }
void ret(Ctx& x, uint32_t v) { x.cpu.r[0] = v; }

struct GameKitState {
    explicit GameKitState(Process& p) {
        if (p.config().trophyFile.empty()) return;
        const Plist::Value* info = p.infoPlist();
        trophies = std::make_unique<Trophies>(p.config().trophyFile, info ? info->getString("CFBundleIdentifier") : "");
    }
    id localPlayer = 0, matchmaker = 0;
    std::unique_ptr<Trophies> trophies;     // null: there is no player
    std::atomic<bool> signedIn{false};      // the game has asked for the player, as it has to on a phone
    uint32_t signInHandler = 0, inviteHandler = 0;   // blocks, kept for the game that asks for them again
};
GameKitState& state(Ctx& x) { return x.proc.service<GameKitState>(); }
// Where what the game reports goes, or null: nobody is signed in.
Trophies* kept(Ctx& x) { auto& st = state(x); return st.signedIn ? st.trophies.get() : nullptr; }

void lenient(Process& p, ObjC::Runtime& r, Class c, bool partOfTrophies = false) {
    // Unimplemented methods return nil instead of stopping the app, and
    // NSClassFromString() reports the class as absent.
    if (partOfTrophies && !p.config().trophyFile.empty()) return;
    if (auto* ci = r.info(c)) ci->stub = true;
    if (auto* mi = r.info(r.classOf(c))) mi->stub = true;
}

id localPlayer(Ctx& x) {
    auto& st = state(x);
    if (!st.localPlayer) {
        auto& r = ObjC::rt(x);
        st.localPlayer = id(r.send(x.cpu, id(r.send(x.cpu, r.getClass("GKLocalPlayer"), r.selAlloc)), r.selInit));
    }
    return st.localPlayer;
}
id playerName(Ctx& x) {
    const std::string& name = x.proc.config().playerName;
    return makeString(x, name.empty() ? "Player" : name);
}
// The answer to a request to sign in: `before` nils and no error.
void signIn(Ctx& x, uint32_t block, int before) {
    if (!state(x).trophies) return completeLater(x, block, before, GKErrorCancelled);
    answer(x, block, [before](Ctx& y) {
        if (!state(y).signedIn.exchange(true)) Foundation::postNotification(y, "GKPlayerAuthenticationDidChangeNotificationName", localPlayer(y));
        return Words(size_t(before) + 1, 0);
    });
}

// The game's clock may show another date ("Time machine"), or be ahead or behind (slow motion, fast forward).
id gameDate(Ctx& x, double real) { return real ? Foundation::makeDate(x, real + double(guestWallShiftNs()) / 1e9) : 0; }
std::string grouped(int64_t value) {   // 12,300, as the US phone that games see writes it
    std::string s = std::to_string(value);
    const size_t first = value < 0 ? 1 : 0;
    for (size_t at = s.size(); at > first + 3; ) s.insert(at -= 3, ",");
    return s;
}
id newObject(Ctx& x, const char* cls, const char* init, uint32_t a) {   // autoreleased
    auto& r = ObjC::rt(x);
    return Foundation::autoreleased(x, id(r.send(x.cpu, id(r.send(x.cpu, r.getClass(cls), r.selAlloc)), init, {a})));
}

// Scores remain useful local NSCoding objects when Game Center is unavailable:
// games cache them for a future authenticated report instead of losing progress.
struct ScoreData : ObjC::HostObject {
    id category = 0, date = 0;
    int64_t value = 0;
    uint64_t context = 0;
    bool defaultBoard = false;
    int32_t rank = 0;   // 1: of the one player there is
};
ScoreData& SD(Ctx& x, id self) { return ObjC::rt(x).host<ScoreData>(self); }
void score_setCategory(Ctx& x, id self, uint32_t, id category) {
    auto& d = SD(x, self); auto& r = ObjC::rt(x);
    const id copy = category ? id(r.send(x.cpu, category, "copy")) : 0;
    if (d.category) r.release(x.cpu, d.category);
    d.category = copy;
}
id score_init(Ctx& x, id self, uint32_t s, id category) {
    score_setCategory(x, self, s, category);
    auto& d = SD(x, self); auto& r = ObjC::rt(x);
    if (!d.date) d.date = r.retain(x.cpu, id(r.send(x.cpu, r.getClass("NSDate"), "date")));
    return self;
}
id score_category(Ctx& x, id self, uint32_t) { return SD(x, self).category; }
id score_date(Ctx& x, id self, uint32_t) { return SD(x, self).date; }
int64_t score_value(Ctx& x, id self, uint32_t) { return SD(x, self).value; }
uint64_t score_context(Ctx& x, id self, uint32_t) { return SD(x, self).context; }
void score_setValue(Ctx& x, id self, uint32_t, int64_t value) { SD(x, self).value = value; }
void score_setContext(Ctx& x, id self, uint32_t, uint64_t value) { SD(x, self).context = value; }
bool score_default(Ctx& x, id self, uint32_t) { return SD(x, self).defaultBoard; }
void score_setDefault(Ctx& x, id self, uint32_t, bool value) { SD(x, self).defaultBoard = value; }
void score_encode(Ctx& x, id self, uint32_t, id coder) {
    auto& r = ObjC::rt(x); auto& d = SD(x, self);
    auto key = [&](const char* name) { return Foundation::constString(x.proc, name); };
    r.send(x.cpu, coder, "encodeObject:forKey:", {d.category, key("category")});
    r.send(x.cpu, coder, "encodeObject:forKey:", {d.date, key("date")});
    r.send(x.cpu, coder, "encodeInt64:forKey:", {uint32_t(d.value), uint32_t(uint64_t(d.value) >> 32), key("value")});
    r.send(x.cpu, coder, "encodeInt64:forKey:", {uint32_t(d.context), uint32_t(d.context >> 32), key("context")});
    r.send(x.cpu, coder, "encodeBool:forKey:", {d.defaultBoard ? 1u : 0u, key("defaultBoard")});
}
id score_decode(Ctx& x, id self, uint32_t s, id coder) {
    auto& r = ObjC::rt(x); auto& d = SD(x, self);
    auto key = [&](const char* name) { return Foundation::constString(x.proc, name); };
    score_setCategory(x, self, s, id(r.send(x.cpu, coder, "decodeObjectForKey:", {key("category")})));
    if (d.date) r.release(x.cpu, d.date);
    d.date = r.retain(x.cpu, id(r.send(x.cpu, coder, "decodeObjectForKey:", {key("date")})));
    d.value = int64_t(r.send(x.cpu, coder, "decodeInt64ForKey:", {key("value")}));
    d.context = r.send(x.cpu, coder, "decodeInt64ForKey:", {key("context")});
    d.defaultBoard = (r.send(x.cpu, coder, "decodeBoolForKey:", {key("defaultBoard")}) & 0xff) != 0;
    return self;
}
void score_dealloc(Ctx& x, id self, uint32_t) {
    auto& r = ObjC::rt(x); auto& d = SD(x, self);
    if (d.category) r.release(x.cpu, d.category);
    if (d.date) r.release(x.cpu, d.date);
    r.disposeInstance(x.cpu, self);
}

id scoreObject(Ctx& x, const std::string& board, const Trophies::Score& kept) {
    const id s = newObject(x, "GKScore", "initWithCategory:", board.empty() ? 0 : makeString(x, board));
    auto& d = SD(x, s); auto& r = ObjC::rt(x);
    d.value = kept.value;
    d.context = kept.context;
    d.rank = 1;
    if (d.date) r.release(x.cpu, d.date);
    d.date = r.retain(x.cpu, gameDate(x, kept.at));
    return s;
}
// Has `keep` put what the game reports into the trophies, and tells the game that it has worked, or why not.
void report(Ctx& x, uint32_t block, const std::function<bool(Trophies&)>& keep) {
    Trophies* to = kept(x);
    if (!to) return completeLater(x, block, 0, GKErrorNotAuthenticated);
    // No storage left. The game can try again later, as it does after a lost connection.
    if (!keep(*to)) return completeLater(x, block, 0, GKErrorCommunicationsFailure);
    if (block) answer(x, block, [](Ctx&) { return Words{0}; });
}
void reportScores(Ctx& x, const std::vector<id>& scores, uint32_t block) {
    std::vector<Trophies::Result> all;
    for (id score : scores) {
        if (!score) continue;
        const auto& d = SD(x, score);
        all.push_back({d.category ? utf8(x, d.category) : "", d.value, d.context, d.defaultBoard});
    }
    report(x, block, [&](Trophies& to) { return to.score(all); });
}
// The board for scores without a name.
void setDefaultBoard(Ctx& x, id name, uint32_t block) {
    report(x, block, [&](Trophies& to) { return to.setDefaultBoard(name ? utf8(x, name) : ""); });
}

// What the game sets on an achievement, and what Game Center would know about it.
struct AchievementData : ObjC::HostObject {
    id identifier = 0;
    double percent = 0;
    bool banner = false;
    double reported = 0;   // the real date
};
AchievementData& AD(Ctx& x, id self) { return ObjC::rt(x).host<AchievementData>(self); }
id achievement_init(Ctx& x, id self, uint32_t, id identifier) {
    auto& d = AD(x, self); auto& r = ObjC::rt(x);
    const id copy = identifier ? id(r.send(x.cpu, identifier, "copy")) : 0;
    if (d.identifier) r.release(x.cpu, d.identifier);
    d.identifier = copy;
    return self;
}
void reportAchievements(Ctx& x, const std::vector<id>& achievements, uint32_t block) {
    std::vector<Trophies::Progress> all;
    for (id one : achievements)
        if (one && AD(x, one).identifier) all.push_back({utf8(x, AD(x, one).identifier), AD(x, one).percent});
    report(x, block, [&](Trophies& to) {
        std::vector<std::string> complete;
        if (!to.achieve(all, &complete)) return false;
        if (const auto& tell = x.proc.config().trophyNews) for (const auto& name : complete) tell({to.achievementName(name), "", true});
        return true;
    });
}

struct DescriptionData : ObjC::HostObject { std::string identifier, title; };

struct BoardData : ObjC::HostObject {
    id category = 0, scores = 0, own = 0, group = 0;
    int32_t playerScope = 0, timeScope = 2;   // everyone, of all time
    Foundation::Range range{1, 25};
    bool withPlayer = true;                   // false: only the scores of others were asked for
};
BoardData& BD(Ctx& x, id self) { return ObjC::rt(x).host<BoardData>(self); }
void setObject(Ctx& x, id& slot, id value, bool copy = false) {
    auto& r = ObjC::rt(x);
    const id next = !value ? 0 : copy ? id(r.send(x.cpu, value, "copy")) : r.retain(x.cpu, value);
    if (slot) r.release(x.cpu, slot);
    slot = next;
}
id board_initWithIds(Ctx& x, id self, uint32_t, id ids) {
    auto& d = BD(x, self);
    d.withPlayer = false;
    if (ids) for (id one : Foundation::arrayItems(x, ids)) d.withPlayer = d.withPlayer || utf8(x, one) == kPlayerId;
    return self;
}
std::optional<Trophies::Board> boardNamed(const Trophies& of, const std::string& id) {
    for (const auto& b : of.boards()) if (b.id == id) return b;
    return {};
}
void board_load(Ctx& x, id self, uint32_t, uint32_t block) {
    if (!kept(x)) return completeLater(x, block, 1, GKErrorNotAuthenticated);
    ObjC::rt(x).retain(x.cpu, self);
    answer(x, block, [self](Ctx& y) {
        auto& d = BD(y, self);
        const Trophies& from = *state(y).trophies;
        const auto b = boardNamed(from, d.category ? utf8(y, d.category) : from.defaultBoard());
        // "Today" and "this week": the best of those made since then.
        const double now = Foundation::now() - double(guestWallShiftNs()) / 1e9;
        const Trophies::Score* best = !b ? nullptr : d.timeScope == 0 ? b->highestSince(now - 86400) : d.timeScope == 1 ? b->highestSince(now - 7 * 86400) : &b->highest;
        const id own = best ? scoreObject(y, b->id, *best) : 0;
        setObject(y, d.own, own);
        setObject(y, d.scores, Foundation::makeArray(y, own && d.withPlayer && d.range.location <= 1 && d.range.length ? std::vector<id>{own} : std::vector<id>{}));
        const id scores = d.scores;
        Foundation::autoreleased(y, self);
        return Words{scores, 0};
    });
}
void board_dealloc(Ctx& x, id self, uint32_t) {
    auto& d = BD(x, self);
    for (id* o : {&d.category, &d.scores, &d.own, &d.group}) setObject(x, *o, 0);
    ObjC::rt(x).disposeInstance(x.cpu, self);
}

// ------------------------------------------------- screens a game opens ---
// A list of what this phone has kept, and always a way back: "Done" tells the game, as on a phone.
enum class Shows { Achievements, Scores, Both, Nobody };
struct ScreenData : ObjC::HostObject {
    id delegate = 0;   // unretained
    id request = 0;    // retained
    std::vector<std::pair<std::string, std::string>> rows;
    // What the game asked the screen for before it opened it.
    std::string board, message;
    int32_t state = -1, timeScope = 2;   // GKGameCenterViewControllerState: 0 leaderboards, 1 achievements
    bool hosted = false, running = true;
};
ScreenData& SC(Ctx& x, id self) { return ObjC::rt(x).host<ScreenData>(self); }
std::vector<std::pair<std::string, std::string>> rowsFor(Ctx& x, Shows what, const std::string& board) {
    if (what == Shows::Nobody) return {{"Other players can't be reached", ""}};
    const Trophies* from = state(x).trophies.get();
    if (!from) return {{"Trophies are off for this game", ""}};
    std::vector<std::pair<std::string, std::string>> rows;
    if (what != Shows::Achievements) {
        auto boards = from->boards();
        std::stable_partition(boards.begin(), boards.end(), [&](const auto& b) { return b.id == board; });   // the one the game asked for first
        for (const auto& b : boards) rows.emplace_back(from->boardName(b.id), grouped(b.highest.value));
    }
    if (what != Shows::Scores)
        for (const auto& a : from->achievements())
            rows.emplace_back(from->achievementName(a.id), a.percent >= 100 ? "Done" : std::to_string(int(a.percent)) + "%");
    if (rows.empty()) rows.emplace_back("Nothing yet", "");
    return rows;
}
void showList(Ctx& x, id self, const char* title) {
    auto& r = ObjC::rt(x);
    const auto make = [&](const char* cls) { return id(r.send(x.cpu, r.getClass(cls), r.selAlloc)); };
    const auto framed = [&](const char* cls, const G::Rect& f) { return id(sendRect(x, make(cls), r.sel("initWithFrame:"), f)); };
    const float w = ui(x).screenW, h = ui(x).screenH, bar = 44;
    const id view = framed("UIView", {0, 0, w, h});
    r.send(x.cpu, view, "setBackgroundColor:", {makeUIColor(x, {1, 1, 1, 1})});
    r.send(x.cpu, view, "setAutoresizingMask:", {2 | 16});
    const id top = framed("UINavigationBar", {0, 0, w, bar});
    r.send(x.cpu, top, "setAutoresizingMask:", {2});
    const id item = id(r.send(x.cpu, make("UINavigationItem"), "initWithTitle:", {makeString(x, title)}));
    const id done = id(r.send(x.cpu, make("UIBarButtonItem"), "initWithBarButtonSystemItem:target:action:", {0, self, r.sel("hvm_done:")}));
    r.send(x.cpu, item, "setRightBarButtonItem:", {done});
    r.send(x.cpu, top, "pushNavigationItem:animated:", {item, 0});
    const id list = framed("UITableView", {0, bar, w, h - bar});
    r.send(x.cpu, list, "setAutoresizingMask:", {2 | 16});
    r.send(x.cpu, list, "setAllowsSelection:", {0});
    r.send(x.cpu, list, "setDataSource:", {self});
    r.send(x.cpu, view, "addSubview:", {list});
    r.send(x.cpu, view, "addSubview:", {top});
    r.send(x.cpu, self, "setView:", {view});
    for (id o : {view, top, item, done, list}) r.release(x.cpu, o);
}
id screen_cell(Ctx& x, id self, uint32_t, id, id indexPath) {
    auto& r = ObjC::rt(x);
    const auto& rows = SC(x, self).rows;
    const uint32_t at = uint32_t(r.send(x.cpu, indexPath, "row"));
    const auto row = at < rows.size() ? rows[at] : std::pair<std::string, std::string>{};
    const id cell = Foundation::autoreleased(x, id(r.send(x.cpu, id(r.send(x.cpu, r.getClass("UITableViewCell"), r.selAlloc)), "initWithStyle:reuseIdentifier:", {1, 0})));
    r.send(x.cpu, id(r.send(x.cpu, cell, "textLabel")), "setText:", {makeString(x, row.first)});
    if (!row.second.empty()) r.send(x.cpu, id(r.send(x.cpu, cell, "detailTextLabel")), "setText:", {makeString(x, row.second)});
    return cell;
}

} // namespace

void registerGameKit(Process& p, ObjC::Runtime& r) {
    for (const auto& [sym, value] : std::initializer_list<std::pair<const char*, const char*>>{
             {"_GKPlayerAuthenticationDidChangeNotificationName", "GKPlayerAuthenticationDidChangeNotificationName"},
             {"_GKPlayerDidChangeNotificationName", "GKPlayerDidChangeNotificationName"},
             {"_GKErrorDomain", "GKErrorDomain"}}) {
        const uint32_t cell = p.defineDataBlock(sym, 4);
        p.mem().write<uint32_t>(cell, Foundation::constString(p, value));
    }

    ObjC::ClassBuilder player = r.defineClass("GKPlayer", "NSObject");
    lenient(p, r, player.cls(), true);
    for (const char* name : {"playerID", "gamePlayerID", "teamPlayerID"})
        player.method(name, [](Ctx& x) { ret(x, state(x).signedIn ? makeString(x, kPlayerId) : 0); });
    for (const char* name : {"alias", "displayName"})
        player.method(name, [](Ctx& x) { ret(x, state(x).signedIn ? playerName(x) : 0); });
    player.method("isFriend", [](Ctx& x) { ret(x, 0); }, "c@:");
    player.method("loadPhotoForSize:withCompletionHandler:", [](Ctx& x) { completeLater(x, arg(x, 1), 1, GKErrorUnknown); }, "v@:i@?");
    player.classMethod("loadPlayersForIdentifiers:withCompletionHandler:", [](Ctx& x) {
        if (!kept(x)) return completeLater(x, arg(x, 1), 1, GKErrorNotAuthenticated);
        bool own = false;
        if (arg(x, 0)) for (id one : Foundation::arrayItems(x, arg(x, 0))) own = own || utf8(x, one) == kPlayerId;
        answer(x, arg(x, 1), [own](Ctx& y) { return Words{Foundation::makeArray(y, own ? std::vector<id>{localPlayer(y)} : std::vector<id>{}), 0}; });
    }, "v@:@@?");

    ObjC::ClassBuilder local = r.defineClass("GKLocalPlayer", "GKPlayer");
    lenient(p, r, local.cls(), true);
    for (const char* name : {"localPlayer", "local"}) local.classMethod(name, [](Ctx& x) { ret(x, localPlayer(x)); });
    for (const char* name : {"isAuthenticated", "authenticated"}) local.method(name, [](Ctx& x) { ret(x, state(x).signedIn); }, "c@:");
    local.method("isUnderage", [](Ctx& x) { ret(x, 0); }, "c@:");
    local.method("friends", [](Ctx& x) { ret(x, state(x).signedIn ? Foundation::makeArray(x, {}) : 0); });
    local.method("authenticateWithCompletionHandler:", [](Ctx& x) { signIn(x, arg(x, 0), 0); }, "v@:@?");
    local.method("setAuthenticateHandler:", [](Ctx& x) {   // (viewController, error)
        auto& st = state(x);
        const uint32_t block = arg(x, 0);
        if (st.trophies) {
            const uint32_t old = st.signInHandler;
            st.signInHandler = block ? ObjC::blockCopy(x, block) : 0;
            if (old) ObjC::blockRelease(x, old);
        }
        if (block) signIn(x, block, 1);
    }, "v@:@?");
    local.method("authenticateHandler", [](Ctx& x) { ret(x, state(x).signInHandler); });
    for (const char* name : {"loadFriendsWithCompletionHandler:", "loadFriendPlayersWithCompletionHandler:"})
        local.method(name, [](Ctx& x) {
            if (!kept(x)) return completeLater(x, arg(x, 0), 1, GKErrorNotAuthenticated);
            answer(x, arg(x, 0), [](Ctx& y) { return Words{Foundation::makeArray(y, {}), 0}; });
        }, "v@:@?");
    // The board that scores without a name go to: the one the game chose, else the one played last.
    for (const char* name : {"loadDefaultLeaderboardCategoryIDWithCompletionHandler:", "loadDefaultLeaderboardIdentifierWithCompletionHandler:"})
        local.method(name, [](Ctx& x) {
            const Trophies* from = kept(x);
            if (!from) return completeLater(x, arg(x, 0), 1, GKErrorNotAuthenticated);
            answer(x, arg(x, 0), [name = from->defaultBoard()](Ctx& y) { return Words{name.empty() ? 0 : makeString(y, name), 0}; });
        }, "v@:@?");
    for (const char* name : {"setDefaultLeaderboardCategoryID:completionHandler:", "setDefaultLeaderboardIdentifier:completionHandler:"})
        local.method(name, [](Ctx& x) { setDefaultBoard(x, arg(x, 0), arg(x, 1)); }, "v@:@@?");
    // Invitations, turns and challenges come from other players, saved games from iCloud. Neither is there.
    for (const char* sel : {"registerListener:", "unregisterListener:"})
        supportMethod(p, local, "GKLocalPlayer", sel, [](Ctx&) {}, SupportStatus::Real, kNobody, "v@:@");
    supportMethod(p, local, "GKLocalPlayer", "unregisterAllListeners", [](Ctx&) {}, SupportStatus::Real, kNobody, "v@:");
    local.method("fetchSavedGamesWithCompletionHandler:", [](Ctx& x) { completeLater(x, arg(x, 0), 1, GKErrorUbiquityContainerUnavailable); }, "v@:@?");
    local.method("deleteSavedGamesWithName:completionHandler:", [](Ctx& x) { completeLater(x, arg(x, 1), 0, GKErrorUbiquityContainerUnavailable); }, "v@:@@?");
    for (const char* sel : {"saveGameData:withName:completionHandler:", "resolveConflictingSavedGames:withData:completionHandler:"})   // the block is on the stack
        local.method(sel, [](Ctx& x) { completeLater(x, x.mem.read<uint32_t>(x.cpu.r[CPU::kSP]), 1, GKErrorUbiquityContainerUnavailable); }, "v@:@@@?");
    local.method("generateIdentityVerificationSignatureWithCompletionHandler:", [](Ctx& x) {   // (url, signature, salt, uint64 time, error)
        completeLater(x, arg(x, 0), 5, GKErrorCommunicationsFailure);
    }, "v@:@?");

    ObjC::ClassBuilder score = r.defineClass("GKScore", "NSObject");
    lenient(p, r, score.cls(), true);
    score.m<&score_init>("initWithCategory:", "@@:@").m<&score_init>("initWithLeaderboardIdentifier:", "@@:@")
        .m<&score_category>("category", "@@:").m<&score_category>("leaderboardIdentifier", "@@:")
        .m<&score_setCategory>("setCategory:", "v@:@").m<&score_setCategory>("setLeaderboardIdentifier:", "v@:@")
        .m<&score_value>("value", "q@:").m<&score_setValue>("setValue:", "v@:q")
        .m<&score_context>("context", "Q@:").m<&score_setContext>("setContext:", "v@:Q")
        .m<&score_date>("date", "@@:")
        .m<&score_default>("shouldSetDefaultLeaderboard", "c@:").m<&score_setDefault>("setShouldSetDefaultLeaderboard:", "v@:c")
        .m<&score_encode>("encodeWithCoder:", "v@:@").m<&score_decode>("initWithCoder:", "@@:@")
        .m<&score_dealloc>("dealloc", "v@:");
    score.method("rank", [](Ctx& x) { ret(x, uint32_t(SD(x, x.cpu.r[0]).rank)); }, "i@:");
    score.method("formattedValue", [](Ctx& x) { ret(x, makeString(x, grouped(SD(x, x.cpu.r[0]).value))); });
    score.method("playerID", [](Ctx& x) { ret(x, state(x).signedIn ? makeString(x, kPlayerId) : 0); });
    score.method("player", [](Ctx& x) { ret(x, state(x).signedIn ? localPlayer(x) : 0); });
    score.method("reportScoreWithCompletionHandler:", [](Ctx& x) { reportScores(x, {x.cpu.r[0]}, arg(x, 0)); }, "v@:@?");
    supportMethod(p, score, "GKScore", "issueChallengeToPlayers:message:", [](Ctx&) {}, SupportStatus::Real, kNobody, "v@:@@");
    const auto items = [](Ctx& x) { return arg(x, 0) ? Foundation::arrayItems(x, arg(x, 0)) : std::vector<id>{}; };
    score.classMethod("reportScores:withCompletionHandler:", [items](Ctx& x) { reportScores(x, items(x), arg(x, 1)); }, "v@:@@?");
    // With challenges to friends, of whom there are none. The block is on the stack.
    for (const char* name : {"reportScores:withEligibleChallenges:withCompletionHandler:", "reportLeaderboardScores:withEligibleChallenges:withCompletionHandler:"})
        score.classMethod(name, [items](Ctx& x) { reportScores(x, items(x), x.mem.read<uint32_t>(x.cpu.r[CPU::kSP])); }, "v@:@@@?");

    ObjC::ClassBuilder ach = r.defineClass("GKAchievement", "NSObject");
    lenient(p, r, ach.cls(), true);
    // A local object holding what the game sets, as on a device that isn't signed in.
    ach.m<&achievement_init>("initWithIdentifier:", "@@:@");
    ach.m<&achievement_init>("initWithIdentifier:forPlayer:", "@@:@@");   // there is only the one player
    supportMethod(p, ach, "GKAchievement", "issueChallengeToPlayers:message:", [](Ctx&) {}, SupportStatus::Real, kNobody, "v@:@@");
    for (const char* sel : {"selectChallengeablePlayerIDs:withCompletionHandler:", "selectChallengeablePlayers:withCompletionHandler:"})
        ach.method(sel, [](Ctx& x) { answer(x, arg(x, 1), [](Ctx& y) { return Words{Foundation::makeArray(y, {}), 0}; }); }, "v@:@@?");
    ach.method("identifier", [](Ctx& x) { ret(x, AD(x, x.cpu.r[0]).identifier); }, "@@:");
    ach.method("setIdentifier:", [](Ctx& x) { achievement_init(x, x.cpu.r[0], 0, x.cpu.r[2]); }, "v@:@");
    ach.method("percentComplete", [](Ctx& x) {   // double, returned in r0:r1 (softfp)
        uint64_t bits; const double v = AD(x, x.cpu.r[0]).percent; std::memcpy(&bits, &v, 8);
        x.cpu.r[0] = uint32_t(bits); x.cpu.r[1] = uint32_t(bits >> 32);
    }, "d@:");
    ach.method("setPercentComplete:", [](Ctx& x) {
        const uint64_t bits = (uint64_t(x.cpu.r[3]) << 32) | x.cpu.r[2];
        double v; std::memcpy(&v, &bits, 8);
        AD(x, x.cpu.r[0]).percent = std::clamp(std::isfinite(v) ? v : 0.0, 0.0, 100.0);
    }, "v@:d");
    for (const char* name : {"isCompleted", "completed"}) ach.method(name, [](Ctx& x) { ret(x, AD(x, x.cpu.r[0]).percent >= 100.0); }, "c@:");
    ach.method("isHidden", [](Ctx& x) { ret(x, 0); }, "c@:");
    ach.method("showsCompletionBanner", [](Ctx& x) { ret(x, AD(x, x.cpu.r[0]).banner); }, "c@:");
    ach.method("setShowsCompletionBanner:", [](Ctx& x) { AD(x, x.cpu.r[0]).banner = (x.cpu.r[2] & 0xFF) != 0; }, "v@:c");
    ach.method("lastReportedDate", [](Ctx& x) { ret(x, gameDate(x, AD(x, x.cpu.r[0]).reported)); }, "@@:");
    ach.method("playerID", [](Ctx& x) { ret(x, state(x).signedIn ? makeString(x, kPlayerId) : 0); });
    ach.method("player", [](Ctx& x) { ret(x, state(x).signedIn ? localPlayer(x) : 0); });
    ach.method("dealloc", [](Ctx& x) {
        const id self = x.cpu.r[0];
        setObject(x, AD(x, self).identifier, 0);
        ObjC::rt(x).disposeInstance(x.cpu, self);
    }, "v@:");
    ach.method("reportAchievementWithCompletionHandler:", [](Ctx& x) { reportAchievements(x, {x.cpu.r[0]}, arg(x, 0)); }, "v@:@?");
    ach.classMethod("loadAchievementsWithCompletionHandler:", [](Ctx& x) {
        if (!kept(x)) return completeLater(x, arg(x, 0), 1, GKErrorNotAuthenticated);
        answer(x, arg(x, 0), [](Ctx& y) {
            std::vector<id> all;
            for (const auto& a : state(y).trophies->achievements()) {
                if (a.percent <= 0) continue;   // the game has started over
                const id one = newObject(y, "GKAchievement", "initWithIdentifier:", makeString(y, a.id));
                AD(y, one).percent = a.percent;
                AD(y, one).reported = a.changed;
                all.push_back(one);
            }
            return Words{Foundation::makeArray(y, all), 0};
        });
    }, "v@:@?");
    ach.classMethod("resetAchievementsWithCompletionHandler:", [](Ctx& x) {
        report(x, arg(x, 0), [](Trophies& of) { return of.startOver(); });
    }, "v@:@?");
    ach.classMethod("reportAchievements:withCompletionHandler:", [items](Ctx& x) { reportAchievements(x, items(x), arg(x, 1)); }, "v@:@@?");
    ach.classMethod("reportAchievements:withEligibleChallenges:withCompletionHandler:", [items](Ctx& x) {
        reportAchievements(x, items(x), x.mem.read<uint32_t>(x.cpu.r[CPU::kSP]));
    }, "v@:@@@?");

    // Apple's servers had the titles, pictures and points of all achievements. Here only the ones the game has reported are
    // known, by the name it uses itself.
    ObjC::ClassBuilder desc = r.defineClass("GKAchievementDescription", "NSObject");
    lenient(p, r, desc.cls(), true);
    desc.classMethod("loadAchievementDescriptionsWithCompletionHandler:", [](Ctx& x) {
        if (!kept(x)) return completeLater(x, arg(x, 0), 1, GKErrorNotAuthenticated);
        answer(x, arg(x, 0), [](Ctx& y) {
            const Trophies& from = *state(y).trophies;
            std::vector<id> all;
            for (const auto& a : from.achievements()) {
                const id one = newObject(y, "GKAchievementDescription", "init", 0);
                auto& d = ObjC::rt(y).host<DescriptionData>(one);
                d.identifier = a.id;
                d.title = from.achievementName(a.id);
                all.push_back(one);
            }
            return Words{Foundation::makeArray(y, all), 0};
        });
    }, "v@:@?");
    desc.method("identifier", [](Ctx& x) { ret(x, makeString(x, ObjC::rt(x).host<DescriptionData>(x.cpu.r[0]).identifier)); });
    for (const char* name : {"title", "achievedDescription", "unachievedDescription"})
        desc.method(name, [](Ctx& x) { ret(x, makeString(x, ObjC::rt(x).host<DescriptionData>(x.cpu.r[0]).title)); });
    for (const char* name : {"maximumPoints", "isHidden", "isReplayable"}) desc.method(name, [](Ctx& x) { ret(x, 0); }, "i@:");
    for (const char* name : {"image", "groupIdentifier"}) desc.method(name, [](Ctx& x) { ret(x, 0); });
    for (const char* name : {"incompleteAchievementImage", "placeholderCompletedAchievementImage"}) desc.classMethod(name, [](Ctx& x) { ret(x, 0); });
    desc.method("loadImageWithCompletionHandler:", [](Ctx& x) { completeLater(x, arg(x, 0), 1, GKErrorUnknown); }, "v@:@?");

    ObjC::ClassBuilder board = r.defineClass("GKLeaderboard", "NSObject");
    lenient(p, r, board.cls(), true);
    board.m<&board_initWithIds>("initWithPlayerIDs:", "@@:@").m<&board_load>("loadScoresWithCompletionHandler:", "v@:@?").m<&board_dealloc>("dealloc", "v@:");
    for (const char* name : {"category", "identifier"}) board.method(name, [](Ctx& x) { ret(x, BD(x, x.cpu.r[0]).category); });
    for (const char* name : {"setCategory:", "setIdentifier:"}) board.method(name, [](Ctx& x) { setObject(x, BD(x, x.cpu.r[0]).category, arg(x, 0), true); }, "v@:@");
    board.method("title", [](Ctx& x) {
        const auto& d = BD(x, x.cpu.r[0]);
        ret(x, d.category && state(x).trophies ? makeString(x, state(x).trophies->boardName(utf8(x, d.category))) : 0);
    });
    board.method("initWithPlayers:", [](Ctx& x) { BD(x, x.cpu.r[0]).withPlayer = arg(x, 0) && !Foundation::arrayItems(x, arg(x, 0)).empty(); }, "@@:@");   // the only one a game can have
    board.method("groupIdentifier", [](Ctx& x) { ret(x, BD(x, x.cpu.r[0]).group); });
    board.method("setGroupIdentifier:", [](Ctx& x) { setObject(x, BD(x, x.cpu.r[0]).group, arg(x, 0), true); }, "v@:@");
    board.method("loadImageWithCompletionHandler:", [](Ctx& x) { completeLater(x, arg(x, 0), 1, GKErrorUnknown); }, "v@:@?");
    board.method("scores", [](Ctx& x) { ret(x, BD(x, x.cpu.r[0]).scores); });
    board.method("localPlayerScore", [](Ctx& x) { ret(x, BD(x, x.cpu.r[0]).own); });
    board.method("maxRange", [](Ctx& x) { const id own = BD(x, x.cpu.r[0]).own; ret(x, own ? 1 : 0); }, "I@:");
    for (const char* name : {"isLoading", "loading"}) board.method(name, [](Ctx& x) { ret(x, 0); }, "c@:");
    board.method("playerScope", [](Ctx& x) { ret(x, uint32_t(BD(x, x.cpu.r[0]).playerScope)); }, "i@:");
    board.method("setPlayerScope:", [](Ctx& x) { BD(x, x.cpu.r[0]).playerScope = int32_t(arg(x, 0)); }, "v@:i");
    board.method("timeScope", [](Ctx& x) { ret(x, uint32_t(BD(x, x.cpu.r[0]).timeScope)); }, "i@:");
    board.method("setTimeScope:", [](Ctx& x) { BD(x, x.cpu.r[0]).timeScope = int32_t(arg(x, 0)); }, "v@:i");
    board.method("range", [](Ctx& x) {   // a structure: r0 says where to
        const auto range = BD(x, x.cpu.r[1]).range;
        x.mem.write<uint32_t>(x.cpu.r[0], range.location);
        x.mem.write<uint32_t>(x.cpu.r[0] + 4, range.length);
    }, "{_NSRange=II}@:");
    board.method("setRange:", [](Ctx& x) { BD(x, x.cpu.r[0]).range = {arg(x, 0), arg(x, 1)}; }, "v@:{_NSRange=II}");
    board.classMethod("loadCategoriesWithCompletionHandler:", [](Ctx& x) {
        if (!kept(x)) return completeLater(x, arg(x, 0), 2, GKErrorNotAuthenticated);
        answer(x, arg(x, 0), [](Ctx& y) {
            const Trophies& from = *state(y).trophies;
            std::vector<id> ids, titles;
            for (const auto& b : from.boards()) if (!b.id.empty()) { ids.push_back(makeString(y, b.id)); titles.push_back(makeString(y, from.boardName(b.id))); }
            return Words{Foundation::makeArray(y, ids), Foundation::makeArray(y, titles), 0};
        });
    }, "v@:@?");
    board.classMethod("loadLeaderboardsWithCompletionHandler:", [](Ctx& x) {
        if (!kept(x)) return completeLater(x, arg(x, 0), 1, GKErrorNotAuthenticated);
        answer(x, arg(x, 0), [](Ctx& y) {
            std::vector<id> all;
            for (const auto& b : state(y).trophies->boards()) if (!b.id.empty()) {
                all.push_back(newObject(y, "GKLeaderboard", "init", 0));
                setObject(y, BD(y, all.back()).category, makeString(y, b.id), true);
            }
            return Words{Foundation::makeArray(y, all), 0};
        });
    }, "v@:@?");
    board.classMethod("setDefaultLeaderboard:withCompletionHandler:", [](Ctx& x) { setDefaultBoard(x, arg(x, 0), arg(x, 1)); }, "v@:@@?");

    // A notice in the style of Game Center, which the game words itself.
    ObjC::ClassBuilder banner = r.defineClass("GKNotificationBanner", "NSObject");
    lenient(p, r, banner.cls(), true);
    const auto notice = [](Ctx& x, uint32_t block) {
        const id title = arg(x, 0), message = arg(x, 1);
        if (state(x).trophies && x.proc.config().trophyNews) x.proc.config().trophyNews({title ? utf8(x, title) : "", message ? utf8(x, message) : "", false});
        if (block) answer(x, block, [](Ctx&) { return Words{}; });
    };
    banner.classMethod("showBannerWithTitle:message:completionHandler:", [notice](Ctx& x) { notice(x, x.mem.read<uint32_t>(x.cpu.r[CPU::kSP])); }, "v@:@@@?");
    banner.classMethod("showBannerWithTitle:message:duration:completionHandler:", [notice](Ctx& x) { notice(x, x.mem.read<uint32_t>(x.cpu.r[CPU::kSP] + 8)); }, "v@:@@d@?");

    // Other players can't be reached: every search ends at once, as it does without a connection.
    ObjC::ClassBuilder matchmaker = r.defineClass("GKMatchmaker", "NSObject");
    lenient(p, r, matchmaker.cls(), true);
    matchmaker.classMethod("sharedMatchmaker", [](Ctx& x) {
        auto& st = state(x);
        if (st.trophies && !st.matchmaker) st.matchmaker = ObjC::rt(x).retain(x.cpu, newObject(x, "GKMatchmaker", "init", 0));
        ret(x, st.matchmaker);
    });
    // `at`: which argument the block is. After the second one they are on the stack.
    const auto nobodyThere = [](int at, int before) -> Process::HostFn {
        return [at, before](Ctx& x) {
            completeLater(x, at < 2 ? arg(x, at) : x.mem.read<uint32_t>(x.cpu.r[CPU::kSP] + 4 * uint32_t(at - 2)), before, GKErrorCommunicationsFailure);
        };
    };
    for (const char* sel : {"findMatchForRequest:withCompletionHandler:", "findPlayersForHostedMatchRequest:withCompletionHandler:",
                            "findPlayersForHostedRequest:withCompletionHandler:", "queryPlayerGroupActivity:withCompletionHandler:"})
        matchmaker.method(sel, nobodyThere(1, 1), "v@:@@?");
    matchmaker.method("queryActivityWithCompletionHandler:", nobodyThere(0, 1), "v@:@?");
    matchmaker.method("addPlayersToMatch:matchRequest:completionHandler:", nobodyThere(2, 0), "v@:@@@?");
    supportMethod(p, matchmaker, "GKMatchmaker", "cancel", [](Ctx&) {}, SupportStatus::Real, "Every search was already answered with \"nobody is there\"", "v@:");
    for (const char* sel : {"stopBrowsingForNearbyPlayers", "cancelPendingInviteToPlayer:", "finishMatchmakingForMatch:"})
        supportMethod(p, matchmaker, "GKMatchmaker", sel, [](Ctx&) {}, SupportStatus::Real, kNobody, "v@:@");
    for (const char* sel : {"startBrowsingForNearbyPlayersWithReachableHandler:", "startBrowsingForNearbyPlayersWithHandler:"})
        supportMethod(p, matchmaker, "GKMatchmaker", sel, [](Ctx&) {}, SupportStatus::Real, kNobody, "v@:@?");
    matchmaker.method("matchForInvite:completionHandler:", nobodyThere(1, 1), "v@:@@?");
    matchmaker.method("inviteHandler", [](Ctx& x) { ret(x, state(x).inviteHandler); });
    matchmaker.method("setInviteHandler:", [](Ctx& x) {
        const uint32_t old = std::exchange(state(x).inviteHandler, arg(x, 0) ? ObjC::blockCopy(x, arg(x, 0)) : 0);
        if (old) ObjC::blockRelease(x, old);
    }, "v@:@?");
    ObjC::ClassBuilder turns = r.defineClass("GKTurnBasedMatch", "NSObject");
    lenient(p, r, turns.cls(), true);
    turns.classMethod("loadMatchesWithCompletionHandler:", nobodyThere(0, 1), "v@:@?");
    turns.classMethod("loadMatchWithID:withCompletionHandler:", nobodyThere(1, 1), "v@:@@?");
    turns.classMethod("findMatchForRequest:withCompletionHandler:", nobodyThere(1, 1), "v@:@@?");

    // What a game can set on a screen before it opens it, and read back.
    const auto text = [](ObjC::ClassBuilder& c, const std::string& name, const std::string& setter, std::string ScreenData::*what) {
        c.method(name, [what](Ctx& x) { const std::string& s = SC(x, x.cpu.r[0]).*what; ret(x, s.empty() ? 0 : makeString(x, s)); });
        c.method(setter, [what](Ctx& x) { SC(x, x.cpu.r[0]).*what = arg(x, 0) ? utf8(x, arg(x, 0)) : ""; }, "v@:@");
    };
    const auto number = [](ObjC::ClassBuilder& c, const std::string& name, const std::string& setter, int32_t ScreenData::*what) {
        c.method(name, [what](Ctx& x) { ret(x, uint32_t(SC(x, x.cpu.r[0]).*what)); }, "i@:");
        c.method(setter, [what](Ctx& x) { SC(x, x.cpu.r[0]).*what = int32_t(arg(x, 0)); }, "v@:i");
    };
    const auto yesNo = [](ObjC::ClassBuilder& c, const std::string& name, const std::string& setter, bool ScreenData::*what) {
        c.method(name, [what](Ctx& x) { ret(x, SC(x, x.cpu.r[0]).*what); }, "c@:");
        c.method(setter, [what](Ctx& x) { SC(x, x.cpu.r[0]).*what = (arg(x, 0) & 0xFF) != 0; }, "v@:c");
    };
    struct Screen { const char *cls, *delegate, *setDelegate, *finish, *title; Shows shows; };
    for (const Screen& s : {
             Screen{"GKLeaderboardViewController", "leaderboardDelegate", "setLeaderboardDelegate:", "leaderboardViewControllerDidFinish:", "High scores", Shows::Scores},
             Screen{"GKAchievementViewController", "achievementDelegate", "setAchievementDelegate:", "achievementViewControllerDidFinish:", "Achievements", Shows::Achievements},
             Screen{"GKGameCenterViewController", "gameCenterDelegate", "setGameCenterDelegate:", "gameCenterViewControllerDidFinish:", "Trophies", Shows::Both},
             Screen{"GKFriendRequestComposeViewController", "composeViewDelegate", "setComposeViewDelegate:", "friendRequestComposeViewControllerDidFinish:", "Friends", Shows::Nobody},
             Screen{"GKMatchmakerViewController", "matchmakerDelegate", "setMatchmakerDelegate:", "matchmakerViewControllerWasCancelled:", "Other players", Shows::Nobody},
             Screen{"GKTurnBasedMatchmakerViewController", "turnBasedMatchmakerDelegate", "setTurnBasedMatchmakerDelegate:", "turnBasedMatchmakerViewControllerWasCancelled:", "Other players", Shows::Nobody}}) {
        ObjC::ClassBuilder c = r.defineClass(s.cls, "UIViewController");
        lenient(p, r, c.cls(), true);
        c.method(s.delegate, [](Ctx& x) { ret(x, SC(x, x.cpu.r[0]).delegate); });
        c.method(s.setDelegate, [](Ctx& x) { SC(x, x.cpu.r[0]).delegate = arg(x, 0); }, "v@:@");
        c.method("loadView", [title = s.title, shows = s.shows](Ctx& x) {
            const id self = x.cpu.r[0];
            const auto& asked = SC(x, self);
            const Shows now = shows != Shows::Both ? shows : asked.state == 0 ? Shows::Scores : asked.state == 1 ? Shows::Achievements : Shows::Both;
            SC(x, self).rows = rowsFor(x, now, asked.board);
            showList(x, self, title);
        }, "v@:");
        c.method("shouldAutorotateToInterfaceOrientation:", [](Ctx& x) { ret(x, 1); }, "c@:i");   // whichever way the game is held
        c.method("tableView:numberOfRowsInSection:", [](Ctx& x) { ret(x, uint32_t(SC(x, x.cpu.r[0]).rows.size())); }, "i@:@i");
        c.m<&screen_cell>("tableView:cellForRowAtIndexPath:", "@@:@@");
        c.method("hvm_done:", [finish = std::string(s.finish)](Ctx& x) {
            auto& r = ObjC::rt(x);
            const id self = x.cpu.r[0], delegate = SC(x, self).delegate;
            if (delegate && r.respondsTo(delegate, r.sel(finish))) r.send(x.cpu, delegate, r.sel(finish), {self});
            else r.send(x.cpu, self, "dismissModalViewControllerAnimated:", {1});   // nobody else would close it
        }, "v@:@");
        const std::string cls = s.cls;
        if (cls == "GKLeaderboardViewController") {
            text(c, "category", "setCategory:", &ScreenData::board);
            number(c, "timeScope", "setTimeScope:", &ScreenData::timeScope);
        } else if (cls == "GKGameCenterViewController") {
            text(c, "leaderboardCategory", "setLeaderboardCategory:", &ScreenData::board);
            text(c, "leaderboardIdentifier", "setLeaderboardIdentifier:", &ScreenData::board);
            number(c, "leaderboardTimeScope", "setLeaderboardTimeScope:", &ScreenData::timeScope);
            number(c, "viewState", "setViewState:", &ScreenData::state);
        } else if (cls == "GKFriendRequestComposeViewController") {
            c.classMethod("maxNumberOfRecipients", [](Ctx& x) { ret(x, 0); }, "I@:");
            text(c, "message", "setMessage:", &ScreenData::message);
            for (const char* sel : {"addRecipientsWithPlayerIDs:", "addRecipientsWithEmailAddresses:", "addRecipientPlayers:"})
                supportMethod(p, c, cls, sel, [](Ctx&) {}, SupportStatus::Real, kNobody, "v@:@");
        } else if (s.shows == Shows::Nobody) {   // both kinds of match
            text(c, "defaultInvitationMessage", "setDefaultInvitationMessage:", &ScreenData::message);
            yesNo(c, "isHosted", "setHosted:", &ScreenData::hosted);
            yesNo(c, "showExistingMatches", "setShowExistingMatches:", &ScreenData::running);
            for (const char* sel : {"addPlayersToMatch:", "setHostedPlayerReady:"})
                supportMethod(p, c, cls, sel, [](Ctx&) {}, SupportStatus::Real, kNobody, "v@:@");
            for (const char* sel : {"setHostedPlayer:connected:", "setHostedPlayer:didConnect:"})
                supportMethod(p, c, cls, sel, [](Ctx&) {}, SupportStatus::Real, kNobody, "v@:@c");
            for (const std::string init : {"initWithMatchRequest:", "initWithInvite:"})
                c.method(init, [isRequest = init == "initWithMatchRequest:"](Ctx& x) {
                    const id given = arg(x, 0), self = id(ObjC::rt(x).send(x.cpu, x.cpu.r[0], ObjC::rt(x).selInit));
                    if (self && isRequest) setObject(x, SC(x, self).request, given);
                    ret(x, self);
                }, "@@:@");
            c.method("matchRequest", [](Ctx& x) { ret(x, SC(x, x.cpu.r[0]).request); });
            c.method("dealloc", [](Ctx& x) {
                const id self = x.cpu.r[0];
                setObject(x, SC(x, self).request, 0);
                ObjC::rt(x).sendSuper(x.cpu, self, ObjC::rt(x).getClass("UIViewController"), ObjC::rt(x).sel("dealloc"));
            }, "v@:");
        }
    }
    for (const char* name : {"GKMatchRequest", "GKMatch", "GKInvite", "GKSession", "GKPeerPickerController"})
        lenient(p, r, r.defineClass(name, "NSObject").cls());
}

} // namespace Hydrogen::Runtime::UIKit
