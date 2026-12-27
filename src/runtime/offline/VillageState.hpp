// A village of Clash of Clans 1.70: what is kept of it, and the messages that hand it to the game. Nothing here knows the
// game's rules. The game writes its village down in its own words, and gets the same words back.
#pragma once

#include "LocalLink.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>

namespace Hydrogen::Runtime::Offline {

struct Village {
    std::string home;        // the buildings, as the game's level file
    Bytes player;            // the player with resources, troops and stars, as the game sends it
    int64_t savedAt = 0;     // up to when the village has lived. What builds or fills goes on from there.
    int64_t created = 0;
    bool operator==(const Village&) const = default;

    /// The one that everybody begins with, from the game's own files. `res`: its folder "res".
    static Village first(const std::filesystem::path& res, int64_t now);
    /// Throws when it isn't one.
    static Village read(const std::string& text);
    std::string text() const;

    /// How long nobody was there.
    int64_t away(int64_t now) const { return now > savedAt ? now - savedAt : 0; }
};

/// What can be read off a player as the game writes one.
struct PlayerCard {
    std::string name;
    int32_t townHall = 0;   // 0 is the first
    int32_t level = 1, trophies = 0;
    static PlayerCard of(const Bytes& player);
};

/// Someone to fight. The village is one of those that came with the game, one for each town hall: there are no other players.
struct Opponent {
    std::string home;
    Bytes player;
    /// About as strong as the player with this card. The same `dice` give the same opponent.
    static Opponent against(const PlayerCard& card, const std::filesystem::path& res, uint32_t dice);
};

/// The goblins' villages: number and level file.
std::map<int32_t, std::filesystem::path> goblinVillages(const std::filesystem::path& res);

/// The answers.
struct VillageMessage {
    static constexpr uint16_t Login = 10101, KeepAlive = 10108, ChangeName = 10212, GoHome = 14101, EndTurn = 14102, FindMatch = 14123,
        AttackNpc = 14134;
    static constexpr uint16_t LoginOk = 20104, KeepAliveOk = 20108, OwnHome = 24101, EnemyHome = 24107, Command = 24111,
        NpcHome = 24133;

    static Bytes loginOk(const Village& village, int64_t now);
    static Bytes ownHome(const Village& village, int64_t now);
    static Bytes npcHome(const Village& village, int32_t npc, const std::string& level);
    static Bytes enemyHome(const Village& village, const Opponent& opponent);
    static Bytes nameChange(const std::string& name);
};

} // namespace Hydrogen::Runtime::Offline
