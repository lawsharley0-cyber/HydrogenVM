// HydrogenVM — "Rule hunter": which line of a game's program changes a number, and a rule of the player's for that line.
//
// The player finds a number first ("Change a number"). While they play on, every store of the game is followed by a look at
// that number, and so the instruction that changes it is known: "you were hit: 12 less". From then on the player's rule acts
// on what that instruction does, wherever the number is next time: hits count double, or not at all, every coin counts ten.
// The rule is a place in the program and an amount. It holds nothing of the game, and only fits the version it was made with.
#pragma once
#include "NumberFinder.hpp"
#include "NumberRule.hpp"
#include "../core/cpu/Engine.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace Hydrogen::Runtime {

class NumberRules final : public CPU::Engine::StoreListener {
public:
    explicit NumberRules(Process& p) : p_(p) {}

    using Answer = NumberFinder::Answer;
    // From any host thread, while the game is paused. `id` is a number of NumberFinder's, 0 for what a search is left with.
    Answer hunt(int id);
    void stopHunt();
    bool hunting() const { return hunting_.load(); }
    enum class Fits { Yes, OurOwn, Several, Nowhere, Everyone };
    // OurOwn: no line of the game did it, but a function of the system. Several: that line writes more than one number at once.
    // Nowhere: it's in no file of the game. Everyone: it runs all the time for everything, as in a game made of scripts.
    struct Clue {
        Fits fits = Fits::Yes;
        NumberRule rule;            // ready to use, but for id, way, does and amount
        std::string name;           // of the function, where the program has names
        int down = 0, up = 0, first = 0;   // how often, and how often it was the first to have the new number
        double before = 0, after = 0;      // the last change
    };
    std::vector<Clue> clues();      // the best one first

    // All of the player's rules, at the start of a game or while it is paused. Returns those that don't fit this version.
    std::vector<int> set(std::vector<NumberRule> rules);
    void begin();                   // Process::run(): the rules of ProcessConfig
    std::vector<int> strangers() const { std::lock_guard lk(mu_); return strangers_; }   // of the last set() or begin()
    // The next time that this rule's line stores a number, it gets this much more. From any thread.
    void give(int rule, double amount);
    struct Event { int rule = 0; double before = 0, after = 0; bool gift = false; };
    std::vector<Event> events();    // since the last call, from any thread. No more than kMostEvents: the oldest go, but for gifts
    struct Use { int rule = 0; uint32_t times = 0; size_t places = 0; };
    std::vector<Use> uses();        // how often a rule acted, and on how many numbers: enemies may share a line with the player
    static constexpr size_t kMostEvents = 256, kMostPlaces = 1000;

    void watchedChanged(CPU::Cpu& c, uint32_t pc, size_t which, uint64_t before, uint64_t after) override;
    uint64_t stored(CPU::Cpu& c, uint32_t site, uint32_t addr, uint8_t size, uint64_t before, uint64_t after) override;

    struct Part { std::string name; uint32_t base = 0, low = 0, high = 0; };
    void addPart(Part part) { more_.push_back(std::move(part)); }   // code that no loader brought (tests)

private:
    std::vector<Part> parts() const;
    std::vector<int> use(std::vector<NumberRule> rules);   // on the parked main thread, or before the game starts
    uint64_t codeAt(uint32_t line) const;
    struct Active { NumberRule rule; uint32_t site = 0; uint32_t times = 0; std::set<uint32_t> places; double gift = 0; };
    struct Seen { uint32_t pc = 0; size_t which = 0; int down = 0, up = 0, first = 0; double before = 0, after = 0, most = 0; int skip = -1; };

    Process& p_;
    std::vector<Part> more_;
    std::atomic<bool> hunting_{false};
    mutable std::mutex mu_;         // held for moments only, also from the game's threads
    std::vector<NumberFinder::Spot> spots_;
    std::vector<Seen> seen_;
    struct Last { double value = 0; std::chrono::steady_clock::time_point at{}; };
    std::vector<Last> last_;        // new numbers of late
    std::chrono::steady_clock::time_point since_{};
    std::vector<Active> active_;
    std::vector<Event> events_;
    std::vector<int> strangers_;
};

} // namespace Hydrogen::Runtime
