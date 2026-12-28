// The private Clash of Clans 1.70: what is kept of a village, what the game gets to hear, and when it is written down.
// The game itself isn't here. Small functions stand at the addresses of those of the game that write a village down.
#include "OfflineClient.hpp"
#include "runtime/Abi.hpp"
#include "runtime/Process.hpp"
#include "runtime/offline/LocalLink.hpp"
#include "runtime/offline/VillageOffline.hpp"
#include "runtime/offline/VillageState.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <set>
#include <thread>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace Hydrogen;
using namespace Hydrogen::Runtime;
using namespace Hydrogen::Runtime::Offline;
namespace fs = std::filesystem;
using M = VillageMessage;

namespace {

int failed = 0;
void check(bool pass, const char* text) {
    std::printf("%s %s\n", pass ? "ok" : "FAIL", text);
    failed += !pass;
}
template <typename F> bool throws(F&& f) {
    try { f(); } catch (const std::exception&) { return true; }
    return false;
}
std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
template <typename F> bool soon(F&& f) {
    for (int i = 0; i < 100; ++i) {
        if (f()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return false;
}

struct OwnHome {
    int32_t away = 0;
    std::string home;
    Bytes player;
    explicit OwnHome(const Bytes& b) {
        MessageReader in(b);
        away = in.integer();
        in.integer(); in.longInteger();
        home = in.text();
        in.integer(); in.integer(); in.integer();
        while (!in.atEnd()) player.push_back(in.byte());
    }
};

/// The parts of the game that write a village down.
struct Game {
    static constexpr uint32_t kSubTick = 0xab530, kEnds = 0xab4d0, kLoadHome = 0xaba6c, kCommandDone = 0x171b8, kGoHome = 0xa7ce4;
    Process& p;
    CPU::Cpu cpu;
    uint32_t mode, level, time, owner, visitor;
    std::string home = R"({"buildings":[{"data":1000001,"lvl":1,"x":7,"y":8}]})";
    Bytes player;
    int made = 0, released = 0;
    bool breaks = false;

    explicit Game(Process& process) : p(process) {
        p.mem().map(0x60000, 0x80000, Memory::kProtRW | Memory::kProtExec);
        const auto room = [&](uint32_t n) { return p.heap().allocZeroed(n); };
        mode = room(64); level = room(64); time = room(16); owner = room(64); visitor = room(64);
        auto& m = p.mem();
        m.write<uint32_t>(mode + 0xc, level);
        m.write<uint32_t>(level + 0x28, time);
        m.write<uint32_t>(level + 0x1c, owner);
        m.write<uint32_t>(level + 0x20, visitor);
        const uint32_t table = room(32);
        const auto method = [&](uint32_t n, const char* name, Process::HostFn f) { m.write<uint32_t>(table + n * 4, p.defineFunction(name, std::move(f))); };
        method(0, "json end", [this](Ctx&) { ++released; });
        method(2, "json empty", [this](Ctx&) { ++released; });
        method(4, "json text", [this](Ctx& x) {
            const uint32_t to = p.heap().allocZeroed(uint32_t(home.size() + 1));
            x.mem.copyIn(to, home.data(), home.size());
            x.mem.write<uint32_t>(x.cpu.r[1] + 8, to);
        });
        at(0xcfac4, "json new", [this, table](Ctx& x) { ++made; x.mem.write<uint32_t>(x.cpu.r[0], table); });
        at(0xaba60, "mode json", [this](Ctx& x) { if (breaks || x.cpu.r[0] != mode) throw std::runtime_error("the game broke"); });
        at(0xcb99c, "text new", [this](Ctx&) { ++made; });
        at(0xcbaac, "text end", [this](Ctx&) { ++released; });
        at(0xce58c, "stream new", [this](Ctx&) { ++made; });
        at(0xceae8, "stream end", [this](Ctx&) { ++released; });
        at(0xce5cc, "stream size", [this](Ctx& x) { x.cpu.r[0] = uint32_t(player.size()); });
        at(0x6fee0, "player write", [this](Ctx& x) {
            const uint32_t to = p.heap().allocZeroed(uint32_t(player.size() + 1));
            x.mem.copyIn(to, player.data(), player.size());
            x.mem.write<uint32_t>(x.cpu.r[1] + 0x1c, to);
            x.mem.write<uint32_t>(x.cpu.r[1], x.cpu.r[0]);
        });
    }
    /// ldr.w pc, [pc, #4]: on to the function of ours.
    void at(uint32_t address, const char* name, Process::HostFn f) {
        const uint32_t to = p.defineFunction(name, std::move(f));
        p.mem().write<uint16_t>(address, 0xf8df);
        p.mem().write<uint16_t>(address + 2, 0xf004);
        p.mem().write<uint32_t>(((address + 4) & ~3u) + 4, to);
    }
    void notify(uint32_t address, uint32_t r0) {
        cpu.r[0] = r0;
        cpu.exit = CPU::Exit::None;
        p.engine().notifyEntry(cpu, address);
    }
    void state(int32_t s, bool over = false) {
        p.mem().write<int32_t>(mode + 4, s);
        p.mem().write<uint8_t>(mode + 8, over);
    }
    void ticks(int32_t n) { p.mem().write<int32_t>(time + 4, n); }
    /// The player did something, and the game goes on until that is due to be written down.
    void act() {
        notify(kCommandDone, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(550));
        notify(kSubTick, mode);
    }
};

} // namespace

int main() {
    if (!HostCrypto::available()) { std::puts("SKIP host crypto unavailable"); return 77; }
    const fs::path root = fs::temp_directory_path() / ("hvm-village-test-" + std::to_string(::getpid()));
    const auto put = [&](const std::string& file, const std::string& text) {
        const fs::path path = root / "app/res" / file;
        fs::create_directories(path.parent_path());
        std::ofstream(path) << text;
    };
    put("csv/globals.csv", "\"Name\",\"NumberValue\",\"BooleanValue\"\r\n\"String\",\"int\",\"boolean\"\r\n\"OTHER\",1,\r\n\"STARTING_DIAMONDS\",50,\r\n\"STARTING_GOLD\",75,\r\n\"STARTING_ELIXIR\",76,\r\n");
    put("csv/npcs.csv", "Name,TID,LevelFile\nString,String,String\nFirst,\"a, b\",level/npc1.json\n,,\nSecond,,level/npc2.json\n");
    put("csv/buildings.csv", "Name,MaxStoredGold,MaxStoredElixir\nString,int,int\nCamp,,\nHall,100,200\n,1000,2000\n,3000,4000\nMine,,\n");
    put("level/starting_home.json", R"({"buildings":[{"data":1000001,"lvl":0,"x":20,"y":16}]})");
    put("level/npc1.json", R"({"buildings":[1]})");
    put("level/npc2.json", R"({"buildings":[2]})");
    for (int i = 1; i <= 8; ++i)
        put("level/townhall" + std::to_string(i) + ".json", R"({"buildings":[{"data":1000001,"lvl":2,"x":11,"y":22},{"data":1000002,"lvl":0,"x":)" + std::to_string(i) + R"(,"y":40}],"obstacles":[{"data":8000001,"x":1,"y":2}]})");
    const fs::path res = root / "app/res";
    ProcessConfig cfg;
    cfg.bundlePath = (root / "app").string();
    cfg.homePath = (root / "home").string();
    const auto saved = [&] { return fs::path(cfg.homePath) / "Library/Application Support/HydrogenVM/ClashOfClans.plist"; };
    const auto kept = [&] { return Village::read(read(saved())); };

    {   // Messages.
        MessageWriter w;
        w.integer(-5).longInteger(-6).text("ab").noText().byte(0x68).byte(0x2f);
        MessageReader in(w.bytes);
        check(in.integer() == -5 && in.longInteger() == -6 && in.text() == "ab" && in.text().empty(), "numbers and texts come back as they were");
        check(!in.boolean() && in.boolean() && in.atEnd(), "a yes or no is one bit, whatever the game left in the others");
        const Bytes tooLong{0, 0, 0, 9, 'a'}, negative{0xff, 0xff, 0xff, 0xfe}, one{0};
        check(throws([&] { MessageReader(tooLong).text(); }) && throws([&] { MessageReader(negative).text(); }) && throws([&] { MessageReader(one).integer(); }),
              "a message that ends too early is refused");
    }
    {   // A village, and what is kept of it.
        const Village v = Village::first(res, 1000);
        const auto card = PlayerCard::of(v.player);
        check(v.home == read(res / "level/starting_home.json") && v.savedAt == 1000 && v.away(1100) == 100 && v.away(900) == 0, "a new village is the game's own first one");
        check(card.name == "Chief" && card.townHall == 0 && card.level == 1 && card.trophies == 0, "its player begins at the beginning");
        MessageWriter wealth;
        wealth.integer(2).integer(3000001).integer(75).integer(3000002).integer(76);
        check(std::search(v.player.begin(), v.player.end(), wealth.bytes.begin(), wealth.bytes.end()) != v.player.end(), "with the gold and elixir of the game's table");
        check(Village::read(v.text()) == v, "a saved village is the same when it is read");
        const auto without = [&](const std::string& what, const std::string& instead) {
            std::string t = v.text();
            const size_t at = t.find(what);
            if (at == std::string::npos) return false;
            t.replace(at, what.size(), instead);
            return throws([&] { Village::read(t); });
        };
        check(without("<integer>1000</integer>", "<string>x</string>") && without("clash-of-clans-1.70", "another") && without("{\"buildings", "buildings") &&
              without("savedAt", "saved") && throws([] { Village::read(""); }) && throws([] { Village::read("<plist>"); }), "a damaged one is refused");
        const auto goblins = goblinVillages(res);
        check(goblins.size() == 2 && goblins.at(17000000) == res / "level/npc1.json" && goblins.at(17000001) == res / "level/npc2.json", "each goblin village has its own number");
    }
    {   // Someone to fight.
        PlayerCard me;
        me.townHall = 3; me.level = 20; me.trophies = 500;
        std::set<int32_t> halls;
        std::set<std::string> homes, names;
        bool fair = true;
        for (uint32_t dice = 0; dice < 300; ++dice) {
            const auto o = Opponent::against(me, res, dice);
            const auto card = PlayerCard::of(o.player);
            halls.insert(card.townHall); homes.insert(o.home); names.insert(card.name);
            const auto file = read(res / ("level/townhall" + std::to_string(card.townHall + 1) + ".json"));
            fair = fair && std::abs(card.level - 20) <= 3 && std::abs(card.trophies - 500) <= 60 && o.home.size() == file.size() &&
                   (o.home == file) == (o.home.find("\"x\":11,\"y\":22") != std::string::npos) && (o.home == file) != (o.home.find("\"y\":11,\"x\":22") != std::string::npos);
            // The hall of level 2 holds 3000 gold and 4000 elixir.
            MessageReader in(o.player);
            for (int i = 0; i < 5; ++i) in.integer();
            in.boolean();
            for (int i = 0; i < 4; ++i) in.integer();
            in.text(); in.text();
            for (int i = 0; i < 7; ++i) in.integer();
            in.boolean();
            in.integer(); in.integer(); in.integer();
            const int32_t gold = in.integer();
            in.integer();
            const int32_t elixir = in.integer();
            fair = fair && gold >= 750 && gold <= 2550 && elixir >= 1000 && elixir <= 3400;
        }
        check(fair, "an opponent is about as strong, and has what fits into the village");
        check(halls == std::set<int32_t>{2, 3, 4} && homes.size() == 6 && names.size() > 10, "there are many of them");
        check(Opponent::against(me, res, 7).player == Opponent::against(me, res, 7).player, "the same dice give the same one");
        me.townHall = 7;
        PlayerCard low;
        bool ok = true;
        for (uint32_t dice = 0; dice < 100; ++dice)
            ok = ok && PlayerCard::of(Opponent::against(me, res, dice).player).townHall <= 7 && PlayerCard::of(Opponent::against(low, res, dice).player).trophies >= 0;
        check(ok, "there is nothing above the highest town hall or below nothing");
    }
    {   // What the game hears.
        Process process(cfg);
        check(!VillageOffline::knows(process), "another program doesn't get a village");
        VillageOffline service(process);
        {
            SocketPeer early(service.port());
            early.send(M::KeepAlive, {});
            check(early.receive() == std::pair<uint16_t, Bytes>{M::KeepAliveOk, {}}, "the connection is alive before anybody logged in");
            early.send(M::GoHome, {});
            check(throws([&] { early.receive(); }), "nobody gets a village without saying who they are");
        }
        SocketPeer game(service.port());
        game.send(M::Login, {1, 2, 3});
        check(game.receive().first == M::LoginOk, "a login is answered, also after a connection that ended badly");
        const auto home = game.receive();
        const OwnHome own(home.second);
        check(home.first == M::OwnHome && own.away <= 1 && own.home == read(res / "level/starting_home.json") && PlayerCard::of(own.player).name == "Chief", "and the village comes with it");
        game.send(M::AttackNpc, MessageWriter().integer(17000001).bytes);
        const auto goblins = game.receive();
        MessageWriter expected;
        expected.integer(0).text(read(res / "level/npc2.json")).raw(own.player).integer(0).integer(17000001);
        check(goblins.first == M::NpcHome && goblins.second == expected.bytes, "an attack on goblins gets their village and the player");
        game.send(M::FindMatch, {});
        const auto enemy = game.receive();
        const Bytes tail = MessageWriter().raw(own.player).integer(3).integer(0).bytes;   // 3: found by searching, which costs gold; 1 would be a friend
        check(enemy.first == M::EnemyHome && enemy.second.size() > tail.size() && std::equal(tail.rbegin(), tail.rend(), enemy.second.rbegin()), "a search brings an enemy, and the player as attacker");
        game.send(M::ChangeName, MessageWriter().text("Mossy").boolean(true).bytes);
        const auto name = game.receive();
        check(name.first == M::Command && name.second == MessageWriter().integer(3).text("Mossy").integer(1).integer(-1).bytes, "a name comes back as the command that sets it");
        game.send(14401, {});   // a list of the best players, for which there is no answer
        game.send(M::EndTurn, MessageWriter().integer(60).integer(1).integer(0).bytes);
        game.send(M::GoHome, {});
        check(game.receive().first == M::OwnHome, "what only a real server knows is left out, and the game goes on");
        game.send(M::AttackNpc, MessageWriter().integer(17000002).bytes);
        check(throws([&] { game.receive(); }), "goblins that don't exist end the connection");
        SocketPeer again(service.port());
        again.send(M::Login, {});
        again.receive(); again.receive();
        again.send(M::ChangeName, MessageWriter().text("a\nb").boolean(true).bytes);
        check(throws([&] { again.receive(); }), "so does a name that isn't one");
        bool second = false;
        try { Process other(cfg); VillageOffline twice(other); } catch (const std::exception& e) { second = std::string(e.what()).find("Another session") != std::string::npos; }
        check(second, "only one session at a time has the village");
        service.stop();
    }
    {   // When it is written down.
        cfg.homePath = (root / "played").string();
        Process process(cfg);
        Game game(process);
        game.player = Village::first(res, 0).player;
        game.player.push_back(1);
        VillageOffline service(process);
        SocketPeer link(service.port());
        link.send(M::Login, {});
        link.receive(); link.receive();
        const int64_t start = std::time(nullptr);
        game.notify(Game::kLoadHome, game.mode);
        game.state(1);
        game.act();
        check(soon([&] { return fs::exists(saved()) && kept().home == game.home && kept().player == game.player; }), "a village is saved after the player did something");
        check(game.made > 0 && game.made + 1 == game.released, "nothing of it stays behind in the game's memory");
        const std::string built = game.home;
        game.home = R"({"buildings":[2]})";
        game.notify(Game::kSubTick, game.mode);
        link.send(M::GoHome, {});
        check(OwnHome(link.receive().second).home == built, "not at every step");
        // The player leaves: there is no later.
        game.notify(Game::kGoHome, 0);
        link.send(M::GoHome, {});
        check(OwnHome(link.receive().second).home == game.home, "whoever leaves has all that they have built until then");

        // In a battle the player changes, and what is on the screen is somebody else's village.
        const std::string mine = game.home;
        game.home = R"({"buildings":["theirs"]})";
        game.player.push_back(2);
        game.state(2);
        game.act();
        link.send(M::GoHome, {});
        OwnHome after(link.receive().second);
        check(after.home == mine && after.player == game.player, "a battle changes the player and leaves the village alone");
        game.player.push_back(3);
        game.state(2, true);
        game.notify(Game::kSubTick, game.mode);
        link.send(M::GoHome, {});
        check(OwnHome(link.receive().second).player == game.player, "the end of a battle is written down at once");
        const Bytes winner = game.player;
        game.player.push_back(4);
        game.state(3);
        game.act();
        link.send(M::GoHome, {});
        after = OwnHome(link.receive().second);
        check(after.home == mine && after.player == winner, "while goblins attack at home nothing is written down");
        game.state(1);
        const uint32_t otherMode = process.heap().allocZeroed(64);
        process.mem().copyIn(otherMode, process.mem().host(game.mode), 64);
        game.notify(Game::kCommandDone, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(550));
        game.notify(Game::kSubTick, otherMode);
        link.send(M::GoHome, {});
        check(OwnHome(link.receive().second).player == winner, "nor in a village that this service didn't hand over");

        game.breaks = true;
        game.act();
        check(game.cpu.exit == CPU::Exit::None, "the game goes on when it couldn't be written down");
        game.breaks = false;

        // Ten game minutes in a second of the clock, and then a clock that has gone on without the game.
        game.home = mine;
        game.ticks(600 * 60);
        game.act();
        check(soon([&] { return kept().player == game.player; }) && kept().savedAt >= start && kept().savedAt <= std::time(nullptr), "a village in fast forward isn't saved in the future");
        // The screen with the village is gone, and what is left of it in the game's memory is something else by now.
        game.notify(Game::kEnds, game.mode);
        game.home = R"({"buildings":["leftovers"]})";
        game.notify(Game::kGoHome, 0);
        link.send(M::GoHome, {});
        check(OwnHome(link.receive().second).home == mine, "a village that the game has let go of isn't written down any more");
        game.home = mine;
        game.notify(Game::kLoadHome, game.mode);
        game.player.push_back(5);
        game.act();
        service.stop();
        check(kept().player == game.player, "all is on the disk when the service has stopped");
    }
    {   // A game that asks, and doesn't listen any more.
        Process process(cfg);
        LocalServer server(process, "test", [](LocalServer::Link& link) { link.send(1, 0, Bytes(15u << 20)); });
        const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        to.sin_port = htons(server.port());
        const bool isIn = ::connect(fd, reinterpret_cast<sockaddr*>(&to), sizeof to) == 0;
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        auto stopped = std::async(std::launch::async, [&] { server.stop(); });
        check(isIn && stopped.wait_for(std::chrono::seconds(3)) == std::future_status::ready, "a game that has stopped listening doesn't keep the service from ending");
        ::close(fd);
        stopped.get();
    }
    {   // The next day.
        auto v = kept();
        v.savedAt = std::time(nullptr) - 86400;
        v.created = v.savedAt - 5;
        std::ofstream(saved()) << v.text();
        {
            Process process(cfg);
            VillageOffline service(process);
            SocketPeer link(service.port());
            link.send(M::Login, {});
            const Bytes ok = link.receive().second;
            MessageReader hello(ok);
            check(hello.longInteger() == 1 && hello.longInteger() == 1, "it is still the same player");
            const OwnHome own(link.receive().second);
            check(own.away >= 86400 && own.away < 86410 && own.home == v.home && own.player == v.player, "the game learns how long nobody was there");
        }
        const std::string broken = v.text().substr(0, 300);
        std::ofstream(saved()) << broken;
        Process process(cfg);
        check(throws([&] { VillageOffline service(process); }) && read(saved()) == broken, "a damaged village is left as it is, and no new one takes its place");
        fs::remove(saved());
    }
    {   // A link to another game's folder.
        ProcessConfig locked = cfg;
        locked.containerPath = root.string();
        const fs::path folder = saved().parent_path(), other = root / "other";
        fs::create_directories(other);
        Process process(locked);
        Game game(process);
        game.player = Village::first(res, 0).player;
        VillageOffline service(process);
        SocketPeer link(service.port());
        link.send(M::Login, {});
        link.receive(); link.receive();
        fs::rename(folder, folder.string() + "-moved");
        fs::create_directory_symlink(other, folder);
        game.notify(Game::kLoadHome, game.mode);
        game.state(1);
        game.act();
        service.stop();
        check(fs::is_empty(other), "a village isn't written through a link to another game's folder");
    }
    fs::remove_all(root);
    return failed ? 1 : 0;
}
