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
    struct Score { int64_t value = 0; double at = 0; uint64_t context = 0; };   // context: the game's own note to it
    struct Board {
        std::string id;
        Score highest;                      // which one is the best only the game knows
        int64_t lowest = 0, latest = 0;
        double latestAt = 0;
        int64_t count = 0;
        // Those of the last week that no later one has reached: the first one since any moment is the highest since then.
        std::vector<Score> recent;
        const Score* highestSince(double moment) const;
    };

    // `bundleId`: for the names, which often repeat it.
    Trophies(std::string file, std::string bundleId);

    // What the game hands over in one go. All of it is in the file when these answer true. Else (no storage left, or the file
    // can't be opened at the moment) nothing has changed, and the game can hand it over again.
    struct Progress { std::string id; double percent = 0; };
    // `complete` gets the ones that are complete for the first time.
    bool achieve(const std::vector<Progress>& reported, std::vector<std::string>* complete = nullptr);
    // Without a name it is for the default board. `makeDefault`: scores without a name go to this board from now on.
    struct Result { std::string board; int64_t value = 0; uint64_t context = 0; bool makeDefault = false; };
    bool score(const std::vector<Result>& reported);
    bool setDefaultBoard(const std::string& id);
    bool startOver();

    std::vector<Achievement> achievements() const;
    std::vector<Board> boards() const;   // the one played last comes first
    std::string defaultBoard() const;    // the one the game chose, else the one played last

    // The game's short name in words: "com.maker.game.level10_done" is "Level 10 done". `otherwise` names one that has
    // no words, such as "0042": "Achievement 42".
    static std::string words(const std::string& id, const std::string& bundleId, const std::string& otherwise);
    std::string achievementName(const std::string& id) const { return words(id, bundleId_, "Achievement"); }
    std::string boardName(const std::string& id) const { return id.empty() ? "High score" : words(id, bundleId_, "Score"); }

private:
    struct Kept { std::vector<Achievement> achievements; std::vector<Board> boards; std::string defaultBoard; };
    template <class Change> bool change(const Change& make);
    bool load();
    bool save() const;
    const std::string file_, bundleId_;
    mutable std::mutex mu_;
    Kept kept_;
    bool loaded_ = false;
};

} // namespace Hydrogen::Runtime
