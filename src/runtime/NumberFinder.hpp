// HydrogenVM — "Change a number": finds where a running game keeps a number that the player sees, and changes it there.
//
// The player types what stands on the screen, 350 coins. Thousands of places in a game hold a 350. Then they spend a few,
// and type what it says now: only the places that went along are left, and those can be changed.
//
// A game under HydrogenVM keeps numbers in more places than its memory. The number objects, lists and settings of iOS and
// all that a Java game has live on the host's side. Each of those is a NumberStore, and is searched with the memory.
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace Hydrogen::Runtime {

class Process;
struct Ctx;

// Numbers that aren't in the game's memory. What it does runs on one of the game's threads, while the others stand still.
struct NumberStore {
    struct Spot {
        uint32_t holder = 0;   // the object that has it, or 0
        std::string key;       // its name or position there
        double value = 0;
        bool whole = false;    // no fraction, ever
    };
    using Wanted = std::function<bool(double value, bool whole)>;
    std::string name;          // for the log
    bool byKey = false;        // a new holder with the same key is the same place: games copy their lists when they save
    std::function<void(Ctx&, const Wanted&, std::vector<Spot>&)> find;                              // adds the wanted ones
    std::function<std::optional<double>(Ctx&, const Spot&, std::optional<double> to)> at;           // reads one, or writes it. Nothing if it's gone
};

// Number objects (NSNumber). The memory has their addresses, and a game puts another object there when the number changes.
struct NumberObjects {
    std::function<std::vector<uint32_t>(Ctx&, const NumberStore::Wanted&)> find;                    // in ascending order
    std::function<std::optional<double>(Ctx&, uint32_t object, bool& whole)> value;                 // nothing if it's no number object
    std::function<uint32_t(Ctx&, uint32_t like, double value)> another;                             // stays alive for good
};

class NumberFinder {
public:
    explicit NumberFinder(Process& p) : p_(p) {}
    void add(NumberStore store);
    void setObjects(NumberObjects objects) { objects_ = std::move(objects); }   // before the game starts

    // A number as the screen shows it: 1,440 is {1440, 1}, 2.50 is {2.5, 0.01}, and 12.5K is {12500, 100}. A game may have
    // more digits than it shows, and rounds them in its own way, so a place may be off by less than `step`.
    struct Shown { double value = 0, step = 1; };

    enum class Answer {
        Done,
        None,         // no place has that number, or no longer has it. A search goes on with the places it had
        Everywhere,   // too many places: 0, for one. The player should come back with another number
        TooBig,       // for the place that the game has for it: see Result::most
        Internet,     // the game may talk to the internet: others play there too
        NotNow,       // only while the game is paused
    };
    struct Result { Answer answer = Answer::NotNow; size_t places = 0; double most = 0; int id = 0; };

    // From any host thread, while the game is paused (Process::enterBackground).
    Result find(Shown shown);          // everywhere at first, and after that in the places that are left
    void startOver();
    Result change(double to);          // in all places that are left. They get an `id` and stay in list()
    struct Number {
        int id = 0;
        double value = 0, before = 0;  // now, and what it was when the player found it
        bool held = false;
        bool lost = false;             // the game threw away what the number was in
        size_t places = 0;
    };
    std::vector<Number> list();
    Result set(int id, double to);
    Result putBack(int id);            // what was there before the first change
    Result hold(int id, bool on);      // whenever the game changes it, it gets its value back
    void forget(int id);               // the number stays as it is

    // From the game's own threads with each picture, while Process::numbersHeld says so: gives the held ones their value.
    void keep();
    bool used() const { return used_.load(); }   // the player changed something in this run

    // The largest number of addresses that a search keeps. They take 36 MB.
    static constexpr size_t kMostHits = 6'000'000;
    static constexpr size_t kFewPlaces = 1000;   // change() does no more at once

private:
    // The order is the order of trust: where two kinds have the same address, the first one counts.
    enum Kind : uint8_t { kInt64, kDouble, kInt32, kFloat, kObject, kHiddenInt, kHiddenFloat, kInt16, kInt8, kKinds, kStore = kKinds };
    static const char* kindName(Kind k);
    struct Range {      // what a place may hold: in its own digits for whole numbers (see scale_)
        bool ints = false;
        int64_t lo = 0, hi = 0;
        double from = 0, to = 0;   // for numbers with a fraction. Both count
        float fromF = 0, toF = 0;
        bool has(double value, bool whole) const { return whole ? ints && value >= double(lo) && value <= double(hi) : value >= from && value <= to; }
    };
    struct Block { uint32_t start = 0, size = 0, head = 0; bool operator==(const Block&) const = default; };
    struct Place {
        Kind kind = kInt32;
        uint32_t addr = 0;
        Block block;               // the piece of memory that it is in
        size_t store = 0;
        NumberStore::Spot spot;
        double before = 0;
    };
    struct Found {
        int id = 0;
        double scale = 1, value = 0, before = 0;
        bool held = false;
        std::vector<Place> places;
    };

    struct Hits {              // addresses in ascending order, and what was there, in short
        std::vector<uint32_t> at;
        std::vector<uint16_t> mark;
        template <class Stays> void keep(const Stays& stays) {
            size_t n = 0;
            for (size_t i = 0; i < at.size(); ++i) {
                if (!stays(at[i], mark[i])) continue;
                at[n] = at[i];
                mark[n++] = mark[i];
            }
            at.resize(n);
            mark.resize(n);
            at.shrink_to_fit();
            mark.shrink_to_fit();
        }
    };

    Range rangeOf(Shown shown) const;
    bool everywhere(Ctx& x, const Range& range);
    void narrow(Ctx& x, const Range& range, bool moved);
    void leaveOutDeadStacks();
    void searchStores(Ctx& x, const Range& range, bool first, bool moved);
    std::vector<uint32_t> own(Kind k) const;      // its addresses, without those that another kind has already
    size_t count() const;
    std::vector<Place> places(Ctx& x) const;
    Block blockOf(uint32_t addr) const;
    std::optional<double> read(Ctx& x, const Place& place, double scale) const;
    bool write(Ctx& x, const Place& place, double scale, double value) const;
    static double most(const Place& place, double scale);
    static double most(const std::vector<Place>& places, double scale);
    double valueOf(Ctx& x, const Found& f, bool& lost) const;
    enum class Put { First, Again, Back };
    Result put(Ctx& x, Found& f, double to, Put how);
    Result paused(const std::function<Result(Ctx&)>& work);
    void countHeld();
    Found* byId(int id);

    Process& p_;
    std::vector<NumberStore> stores_;
    NumberObjects objects_;
    std::mutex mu_;                               // all of the following
    std::array<Hits, kKinds> hits_;
    std::vector<std::vector<NumberStore::Spot>> spots_;   // for each store
    bool searching_ = false;
    double scale_ = 1;                            // 2.50 may be 250 cents
    double seen_ = 0;                             // what the player typed last
    bool moved_ = false;                          // it was another number before that
    std::vector<Found> found_;
    int lastId_ = 0;
    std::atomic<bool> used_{false};
};

} // namespace Hydrogen::Runtime
