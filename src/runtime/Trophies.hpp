// HydrogenVM — the trophy room: the achievements and scores a game hands over, kept in a file on this phone
// (ProcessConfig::trophyFile). They belong to a player who exists only here: nothing is ever sent anywhere.
#pragma once
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace Hydrogen::Runtime {

class Trophies {
public:
    // Dates are the real ones, whatever the game's clock says: seconds since 2001-01-01.
    struct Achievement {
        std::string id;
        double percent = 0;    // what the game gets back. It only grows, until the game starts over.
        double changed = 0;    // when it last grew
        double earned = 0;     // when it was complete for the first time; 0: not yet. Stays when the game starts over.
    };
    struct Board {
        std::string id;
        int64_t highest = 0, lowest = 0, latest = 0;   // which one is the best only the game knows
        double highestAt = 0, latestAt = 0;
        uint64_t context = 0;                          // the game's own note to the highest
        int64_t count = 0;
    };

    // `bundleId`: for the names, which often repeat it.
    Trophies(std::string file, std::string bundleId);
    // Whether this is the first time that it is complete.
    bool achieve(const std::string& id, double percent);
    void score(const std::string& board, int64_t value, uint64_t context);
    void startOver();
    std::vector<Achievement> achievements() const;
    std::vector<Board> boards() const;   // the one played last comes first

    // The game's short name in words: "com.maker.game.level10_done" is "Level 10 done". `otherwise` names one that has
    // no words, such as "0042": "Achievement 42".
    static std::string words(const std::string& id, const std::string& bundleId, const std::string& otherwise);
    std::string achievementName(const std::string& id) const { return words(id, bundleId_, "Achievement"); }
    std::string boardName(const std::string& id) const { return id.empty() ? "High score" : words(id, bundleId_, "Score"); }

private:
    void save() const;
    const std::string file_, bundleId_;
    mutable std::mutex mu_;
    std::vector<Achievement> achievements_;
    std::vector<Board> boards_;
};

} // namespace Hydrogen::Runtime
