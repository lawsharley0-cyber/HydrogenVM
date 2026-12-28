#include "VillageOffline.hpp"

#include "VillageState.hpp"
#include "runtime/Process.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <fstream>
#include <iterator>
#include <mutex>
#include <random>
#include <stdexcept>
#include <thread>

namespace Hydrogen::Runtime {
std::vector<uint8_t> hvmDigest(int alg, const std::string& s);   // Process.cpp
}

namespace Hydrogen::Runtime::Offline {
namespace {

using Clock = std::chrono::steady_clock;

// Clash of Clans 1.70 still has the names of all its functions and classes. The addresses are only used when the code is
// the one that they were read from: see knows().
constexpr char kCode[] = "4e8267ee07d28349cdaf019d9fff0616d7f433d9b41e801d294c0f389bd0aa6b";   // SHA-256 of __text

/// Where to look, at the start of these functions.
enum : uint32_t {
    kSubTick = 0xab530,           // LogicGameMode::updateOneSubTick(): sixty times a second, between two steps of the game
    kLoadHome = 0xaba6c,          // LogicGameMode::loadHomeState(LogicClientHome*, LogicAvatar*, int)
    kEnds = 0xab4d0,              // LogicGameMode::destruct()
    kCommandDone = 0x171b8,       // CommandStorage::commandExecuted(LogicCommand*): the player did something
    // The constructors of the messages with which the player leaves for somewhere else.
    kGoHomeMessage = 0xa7ce4,     // GoHomeMessage::GoHomeMessage()
    kFindMatchMessage = 0xa71a8,  // AttackMatchedHomeMessage::AttackMatchedHomeMessage()
    kAttackNpcMessage = 0xa7208,  // AttackNpcMessage::AttackNpcMessage()
};
/// What to call, all in Thumb.
enum : uint32_t {
    kNewJson = 0xcfac4 | 1,       // LogicJSONObject::LogicJSONObject()
    kSaveToJson = 0xaba60 | 1,    // LogicGameMode::saveToJSON(LogicJSONObject*)
    kNewText = 0xcb99c | 1,       // StringBuilder::StringBuilder()
    kDeleteText = 0xcbaac | 1,    // StringBuilder::~StringBuilder()
    kNewStream = 0xce58c | 1,     // ByteStream::ByteStream()
    kStreamLength = 0xce5cc | 1,  // ByteStream::getLength() const
    kEmptyStream = 0xceae8 | 1,   // ByteStream::destruct()
    kWritePlayer = 0x6fee0 | 1,   // LogicClientAvatar::encode(ChecksumEncoder*)
};
/// LogicGameMode and LogicLevel.
enum : uint32_t { kState = 0x4, kBattleOver = 0x8, kLevel = 0xc, kHomeOwner = 0x1c, kVisitor = 0x20, kTime = 0x28 };
enum State : int32_t { Home = 1, Attack = 2 };

constexpr size_t kLargest = 4u << 20;

} // namespace

struct VillageOffline::Impl {
    Process& process;
    const std::filesystem::path res;
    const std::map<int32_t, std::filesystem::path> goblins;
    LocalSave save;

    std::mutex mutex;               // for what is below: the game's thread, the connection's and the writer's use it
    Village village, written;
    int64_t sentAt = 0;             // when the village that is on its way to the game was packed
    std::condition_variable changed;
    bool ending = false;

    // Only on the game's own thread.
    uint32_t homeMode = 0;          // the LogicGameMode in which the village is
    int64_t homeSince = 0;          // and since when it goes on there
    uint32_t lastMode = 0;
    bool did = false;               // the player did something since it was last written down
    bool overSeen = false;          // the battle is over, and that is written down
    Clock::time_point lastTaken{};
    CPU::Cpu cpu;
    uint32_t stack = 0, scratch = 0;

    std::thread writer;
    std::unique_ptr<LocalServer> server;

    static int64_t now() { return int64_t(std::time(nullptr)); }

    explicit Impl(Process& p)
        : process(p), res(std::filesystem::path(p.config().bundlePath) / "res"), goblins(goblinVillages(res)), save(p, "ClashOfClans.plist") {
        if (std::filesystem::exists(save.path())) {
            if (std::filesystem::file_size(save.path()) > 2 * kLargest) throw std::runtime_error("The saved village is too large to be one");
            std::ifstream in(save.path(), std::ios::binary);
            village = Village::read({std::istreambuf_iterator<char>(in), {}});
            written = village;
            process.logf(LogLevel::Info, "Private village: %lld seconds since the last visit", static_cast<long long>(village.away(now())));
        } else {
            village = Village::first(res, now());
            process.log(LogLevel::Info, "Private village: a new one");
        }
        auto& engine = process.engine();
        engine.observeEntry(kLoadHome, [this](uint32_t, const CPU::Cpu& c) {
            std::lock_guard lock(mutex);
            homeMode = c.r[0];
            homeSince = sentAt;
        });
        // What is left of it in the game's memory is no village any more.
        engine.observeEntry(kEnds, [this](uint32_t, const CPU::Cpu& c) {
            if (lastMode == c.r[0]) lastMode = 0;
            if (homeMode == c.r[0]) homeMode = 0;
        });
        engine.observeEntry(kCommandDone, [this](uint32_t, const CPU::Cpu&) { did = true; });
        engine.observeEntry(kSubTick, [this](uint32_t, const CPU::Cpu& c) { look(c.r[0]); });
        // The answer holds the player, who must have all that they have now.
        for (const uint32_t leaves : {kGoHomeMessage, kFindMatchMessage, kAttackNpcMessage})
            engine.observeEntry(leaves, [this](uint32_t, const CPU::Cpu&) { if (lastMode) take(lastMode); });
        writer = std::thread([this] { write(); });
        try {
            server = std::make_unique<LocalServer>(process, "Private village", [this](LocalServer::Link& link) { talk(link); });
        } catch (...) { endWriter(); throw; }
    }
    ~Impl() { stop(); }

    void stop() {
        if (server) server->stop();
        endWriter();
    }
    void endWriter() {
        {
            std::lock_guard lock(mutex);
            ending = true;
        }
        changed.notify_all();
        if (writer.joinable()) writer.join();
    }

    // ------------------------------------------------- the game writes it down ---

    void look(uint32_t mode) {
        lastMode = mode;
        const auto& mem = process.mem();
        const bool attacks = mem.read<int32_t>(mode + kState) == Attack, over = attacks && (mem.read<uint8_t>(mode + kBattleOver) & 1);
        if (!attacks) overSeen = false;
        const auto since = Clock::now() - lastTaken;
        if ((over && !overSeen) || (did && since >= std::chrono::milliseconds(500)) || since >= std::chrono::seconds(15)) {
            overSeen = over;
            take(mode);
        }
    }

    /// What it doesn't get now, it gets the next time. The game goes on in any case.
    void take(uint32_t mode) {
        lastTaken = Clock::now();
        did = false;
        try {
            const auto& mem = process.mem();
            const int32_t state = mem.read<int32_t>(mode + kState);
            const uint32_t level = mem.read<uint32_t>(mode + kLevel);
            // Not while goblins attack at home, nor on a visit.
            if (!level || (state != Home && state != Attack) || (state == Home && mode != homeMode)) return;
            const uint32_t player = mem.read<uint32_t>(level + (state == Home ? kHomeOwner : kVisitor));
            if (!player) return;
            makeRoom();
            Bytes who = playerOf(player);
            std::string home;
            int64_t until = 0;
            if (state == Home) {
                home = homeOf(mode);
                until = homeSince + mem.read<int32_t>(mem.read<uint32_t>(level + kTime) + 4) / 60;
            }
            {
                std::lock_guard lock(mutex);
                village.player = std::move(who);
                // In fast forward the village can be ahead of the clock.
                if (state == Home) { village.home = std::move(home); village.savedAt = std::min(until, now()); }
            }
            changed.notify_all();
        } catch (const std::exception& e) {
            process.log(LogLevel::Error, std::string("Private village: it couldn't be written down: ") + e.what());
        }
    }

    void makeRoom() {
        if (!stack) stack = process.heap().allocZeroed(kStack);
        if (!scratch) scratch = process.heap().allocZeroed(256);
        if (!stack || !scratch) throw std::runtime_error("no memory is left in the game");
    }
    uint32_t call(uint32_t function, std::initializer_list<uint32_t> args) {
        cpu.r[CPU::kSP] = stack + kStack - 64;
        return uint32_t(process.callGuest(cpu, function, args));
    }
    static constexpr uint32_t kStack = 256u << 10;

    Bytes playerOf(uint32_t player) {
        const uint32_t stream = scratch;
        call(kNewStream, {stream});
        call(kWritePlayer, {player, stream});
        const uint32_t size = call(kStreamLength, {stream});
        Bytes out(size <= kLargest ? size : 0);
        if (!out.empty()) process.mem().copyOut(out.data(), process.mem().read<uint32_t>(stream + 0x1c), out.size());
        call(kEmptyStream, {stream});
        if (out.empty()) throw std::runtime_error("the player has no sensible size");
        return out;
    }

    std::string homeOf(uint32_t mode) {
        const uint32_t json = scratch, text = scratch + 64;
        const auto& mem = process.mem();
        call(kNewJson, {json});
        const auto method = [&](uint32_t n) { return mem.read<uint32_t>(mem.read<uint32_t>(json) + n * 4); };
        call(kSaveToJson, {mode, json});
        call(kNewText, {text});
        call(method(4), {json, text});   // writes itself as text
        std::string out;
        for (uint32_t at = mem.read<uint32_t>(text + 8);; ++at) {
            const char c = char(mem.read<uint8_t>(at));
            if (!c || out.size() > kLargest) break;
            out += c;
        }
        call(kDeleteText, {text});
        call(method(2), {json});         // lets go of all that is in it
        call(method(0), {json});
        if (out.empty() || out.front() != '{' || out.size() > kLargest) throw std::runtime_error("the village has no sensible size");
        return out;
    }

    // -------------------------------------------------------------- it is kept ---

    void write() noexcept {
        std::unique_lock lock(mutex);
        for (bool last = false; !last;) {
            changed.wait(lock, [this] { return ending || village != written; });
            last = ending;
            if (village == written) continue;
            const Village next = village;
            lock.unlock();
            bool ok = true;
            try { save.write(next.text()); } catch (const std::exception& e) {
                ok = false;
                process.log(LogLevel::Error, std::string("Private village: ") + e.what());
            }
            lock.lock();
            if (ok) written = next;
            // Building a wall is many small steps. They needn't all go to the disk.
            if (!last) changed.wait_for(lock, std::chrono::seconds(ok ? 2 : 10), [this] { return ending; });
        }
    }

    // ----------------------------------------------------- and it is given back ---

    void talk(LocalServer::Link& link) {
        using M = VillageMessage;
        const auto home = [&] {
            Bytes all;
            {
                std::lock_guard lock(mutex);
                sentAt = std::max(now(), village.savedAt);
                all = M::ownHome(village, sentAt);
            }
            link.send(M::OwnHome, 0, all);
        };
        bool isIn = false;
        while (const auto m = link.receive()) {
            MessageReader in(m->body);
            if (m->kind == M::Login) {
                Bytes hello;
                {
                    std::lock_guard lock(mutex);
                    hello = M::loginOk(village, now());
                }
                link.send(M::LoginOk, 1, hello);
                home();
                isIn = true;
            } else if (m->kind == M::KeepAlive) link.send(M::KeepAliveOk, 0, {});
            else if (!isIn) throw std::runtime_error("the game asks before it says who it is");
            else if (m->kind == M::GoHome) home();
            else if (m->kind == M::AttackNpc) {
                const int32_t npc = in.integer();
                const auto it = goblins.find(npc);
                if (it == goblins.end()) throw std::runtime_error("the game attacks goblins that it doesn't have");
                std::ifstream file(it->second, std::ios::binary);
                const std::string level{std::istreambuf_iterator<char>(file), {}};
                if (level.empty()) throw std::runtime_error("the goblins' village " + it->second.filename().string() + " is missing");
                Bytes all;
                {
                    std::lock_guard lock(mutex);
                    all = M::npcHome(village, npc, level);
                }
                link.send(M::NpcHome, 0, all);
                process.logf(LogLevel::Info, "Private village: off to %s", it->second.filename().string().c_str());
            } else if (m->kind == M::FindMatch) {
                Bytes all;
                {
                    std::lock_guard lock(mutex);
                    const auto opponent = Opponent::against(PlayerCard::of(village.player), res, std::random_device{}());
                    all = M::enemyHome(village, opponent);
                    process.logf(LogLevel::Info, "Private village: off to %s", PlayerCard::of(opponent.player).name.c_str());
                }
                link.send(M::EnemyHome, 0, all);
            } else if (m->kind == M::ChangeName) {
                const std::string name = in.text();
                if (name.empty() || name.size() > 60 || std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; }))
                    throw std::runtime_error("that is no name");
                link.send(M::Command, 0, M::nameChange(name));
            } else if (m->kind != M::EndTurn) process.logf(LogLevel::Info, "Private village: message %d is for a server and has no answer", m->kind);
        }
    }
};

bool VillageOffline::knows(Process& process) {
    const auto* text = process.image().findSection("__TEXT", "__text");
    if (!text || text->size != 0x16a8b4) return false;
    std::string code(text->size, 0);
    process.mem().copyOut(code.data(), text->addr, code.size());
    std::string hex;
    for (const uint8_t b : hvmDigest(2, code)) { hex += "0123456789abcdef"[b >> 4]; hex += "0123456789abcdef"[b & 15]; }
    return hex == kCode;
}

VillageOffline::VillageOffline(Process& process) : impl_(std::make_unique<Impl>(process)) {}
VillageOffline::~VillageOffline() = default;
uint16_t VillageOffline::port() const { return impl_->server->port(); }
void VillageOffline::stop() { impl_->stop(); }

} // namespace Hydrogen::Runtime::Offline
