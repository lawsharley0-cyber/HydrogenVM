// HydrogenVM — one rule of the player's for a line of a game's program (see NumberRules.hpp).
#pragma once
#include <cstdint>
#include <string>

namespace Hydrogen::Runtime {

struct NumberRule {
    enum class Does { Nothing, Times, Exactly };   // Nothing: only tells what happens there
    int id = 0;                    // the app's own
    std::string program;           // the file that the line is in, and where: from its beginning, | 1 for Thumb
    uint32_t line = 0;
    uint64_t code = 0;             // what stands around it: another version has something else there
    uint8_t skip = 0, size = 4;    // the number's place in what the line stores
    bool fraction = false;
    double scale = 1;              // 100 where the game keeps cents
    double most = 0;               // the biggest change that was seen when the rule was made
    int way = 0;                   // -1: only what takes away, 1: only what adds, 0: both
    Does does = Does::Nothing;
    double amount = 1;
};

} // namespace Hydrogen::Runtime
