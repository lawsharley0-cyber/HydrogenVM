#include "VillageState.hpp"

#include "loader/Plist.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>

namespace Hydrogen::Runtime::Offline {
namespace {

// What the client of 1.70 says of itself, and wants to hear back.
constexpr int32_t kServerVersion = 5, kBuild = 1, kContent = 1;
constexpr int64_t kPlayer = 1, kOpponent = 2;   // there are only these
constexpr int32_t kGold = 3000001, kElixir = 3000002, kFirstNpc = 17000000, kFirstBuilding = 1000000, kChangeNameCommand = 3, kMatched = 3;
constexpr const char* kProgram = "clash-of-clans-1.70";
constexpr size_t kLargest = 8u << 20;

std::string fileText(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("The game's file " + file.filename().string() + " is missing");
    return {std::istreambuf_iterator<char>(in), {}};
}

/// The game's tables: one row for each line, with texts in quotation marks.
std::vector<std::vector<std::string>> table(const std::filesystem::path& file) {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row(1);
    bool quoted = false, any = false;
    const std::string text = fileText(file);
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c != '"') row.back() += c;
            else if (i + 1 < text.size() && text[i + 1] == '"') { row.back() += '"'; ++i; }
            else quoted = false;
        } else if (c == '"') quoted = any = true;
        else if (c == ',') { row.emplace_back(); any = true; }
        else if (c == '\n') { if (any) rows.push_back(std::move(row)); row.assign(1, ""); any = false; }
        else if (c != '\r') { row.back() += c; any = true; }
    }
    if (any) rows.push_back(std::move(row));
    if (rows.size() < 3) throw std::runtime_error("The game's table " + file.filename().string() + " is empty");
    return rows;
}

size_t column(const std::vector<std::vector<std::string>>& rows, const char* name) {
    for (size_t i = 0; i < rows[0].size(); ++i)
        if (rows[0][i] == name) return i;
    throw std::runtime_error(std::string("A table of the game has no ") + name);
}

const std::string& cell(const std::vector<std::string>& row, size_t at) {
    static const std::string none;
    return at < row.size() ? row[at] : none;
}

/// An empty cell is 0.
int32_t number(const std::string& s) {
    int64_t n = 0;
    for (const char c : s) {
        if (c < '0' || c > '9' || n > INT32_MAX / 10) throw std::runtime_error("A number in a table of the game is none");
        n = n * 10 + (c - '0');
    }
    return int32_t(std::min<int64_t>(n, INT32_MAX));
}

struct NewPlayer {
    int64_t id = kPlayer;
    std::string name;
    int32_t townHall = 0, level = 1, diamonds = 0, trophies = 0, gold = 0, elixir = 0;
    Bytes bytes() const {
        MessageWriter w;
        w.integer(0).longInteger(id).longInteger(id).boolean(false);     // itself, its home, and no clan
        w.integer(-1).integer(0).integer(0).integer(townHall);           // no clan castle
        w.text(name).noText().integer(level).integer(0).integer(diamonds).integer(diamonds);
        w.integer(1200).integer(60).integer(trophies).boolean(false);    // as in the game's own first player. The name isn't chosen yet.
        w.integer(0);                                                    // room for resources: the game counts that itself
        w.integer(2).integer(kGold).integer(gold).integer(kElixir).integer(elixir);
        for (int i = 0; i < 7; ++i) w.integer(0);                        // troops, their levels, troops of a clan, missions, stars, loot
        return std::move(w.bytes);
    }
};

/// How much gold and elixir there is room for in a village.
std::pair<int64_t, int64_t> room(const std::string& home, const std::filesystem::path& res) {
    const auto rows = table(res / "csv/buildings.csv");
    const size_t named = column(rows, "Name"), gold = column(rows, "MaxStoredGold"), elixir = column(rows, "MaxStoredElixir");
    std::vector<size_t> first;   // a building's line. Those of its higher levels come after it, without a name.
    for (size_t i = 2; i < rows.size(); ++i)
        if (!cell(rows[i], named).empty()) first.push_back(i);
    std::pair<int64_t, int64_t> sum{0, 0};
    const auto value = [&](size_t& at, const char* key) {
        at = home.find(key, at);
        if (at == std::string::npos) return int64_t(-1);
        at += std::char_traits<char>::length(key);
        int64_t n = 0;
        for (; at < home.size() && home[at] >= '0' && home[at] <= '9' && n < INT32_MAX; ++at) n = n * 10 + (home[at] - '0');
        return n;
    };
    for (size_t at = 0;;) {
        const int64_t data = value(at, "\"data\":");
        if (data < 0 || data - kFirstBuilding < 0 || size_t(data - kFirstBuilding) >= first.size()) break;   // buildings come first
        const int64_t level = value(at, "\"lvl\":");
        const size_t line = first[size_t(data - kFirstBuilding)] + size_t(std::max<int64_t>(level, 0));
        if (line >= rows.size()) break;
        sum.first += number(cell(rows[line], gold));
        sum.second += number(cell(rows[line], elixir));
    }
    return sum;
}

} // namespace

Village Village::first(const std::filesystem::path& res, int64_t now) {
    const auto globals = table(res / "csv/globals.csv");
    const size_t named = column(globals, "Name"), valued = column(globals, "NumberValue");
    const auto global = [&](const char* name) {
        for (size_t i = 2; i < globals.size(); ++i)
            if (cell(globals[i], named) == name) return number(cell(globals[i], valued));
        throw std::runtime_error(std::string("The game's table of settings has no ") + name);
    };
    const int32_t diamonds = global("STARTING_DIAMONDS"), gold = global("STARTING_GOLD"), elixir = global("STARTING_ELIXIR");

    Village v;
    v.home = fileText(res / "level/starting_home.json");
    v.savedAt = v.created = now;
    v.player = NewPlayer{.name = "Chief", .diamonds = diamonds, .gold = gold, .elixir = elixir}.bytes();
    return v;
}

std::string Village::text() const {
    auto all = Plist::Value::makeDict();
    all->set("program", Plist::Value::makeString(kProgram));
    all->set("format", Plist::Value::makeInt(1));
    all->set("created", Plist::Value::makeInt(created));
    all->set("savedAt", Plist::Value::makeInt(savedAt));
    all->set("home", Plist::Value::makeString(home));
    all->set("player", Plist::Value::makeData(std::string(player.begin(), player.end())));
    return Plist::toXml(*all);
}

Village Village::read(const std::string& text) {
    using Type = Plist::Value::Type;
    if (text.size() > kLargest) throw std::runtime_error("The saved village is too large to be one");
    const auto all = Plist::parse(std::vector<uint8_t>(text.begin(), text.end()));
    const auto part = [&](const char* name, Type type) -> const Plist::Value& {
        const Plist::Value* v = all && all->type == Type::Dict ? all->get(name) : nullptr;
        if (!v || v->type != type) throw std::runtime_error(std::string("The saved village is damaged: ") + name);
        return *v;
    };
    if (part("program", Type::String).s != kProgram || part("format", Type::Integer).i != 1) throw std::runtime_error("The saved village is of another version of the game");
    Village v;
    v.created = part("created", Type::Integer).i;
    v.savedAt = part("savedAt", Type::Integer).i;
    v.home = part("home", Type::String).s;
    const std::string& player = part("player", Type::Data).s;
    v.player.assign(player.begin(), player.end());
    if (v.savedAt < 0 || v.created < 0 || v.home.empty() || v.home.front() != '{' || v.player.size() < 60) throw std::runtime_error("The saved village is damaged");
    return v;
}

PlayerCard PlayerCard::of(const Bytes& player) {
    MessageReader in(player);
    const auto skip = [&](int numbers) { while (numbers-- > 0) in.integer(); };
    PlayerCard card;
    skip(5);
    if (in.boolean()) { skip(2); in.text(); skip(2); }   // the clan
    skip(3);
    card.townHall = in.integer();
    card.name = in.text();
    in.text();
    card.level = in.integer();
    skip(5);
    card.trophies = in.integer();
    return card;
}

Opponent Opponent::against(const PlayerCard& card, const std::filesystem::path& res, uint32_t dice) {
    std::mt19937 random(dice);
    // Not std::uniform_int_distribution: that one differs from system to system.
    const auto between = [&](int32_t low, int32_t high) { return low + int32_t(random() % uint32_t(high - low + 1)); };
    static constexpr const char* names[] = {"Old Oak", "Red Ridge", "Stonepaw", "Moss Hollow", "Thunder Hill", "Iron Acorn", "Foxglove", "Windy Moor",
        "Copper Cove", "Frost Fen", "Sunny Slope", "Wolf Creek", "Amber Gate", "Raven Rock", "Honey Hill", "Silent Mill"};
    // Mostly one's equal, now and then one above or below.
    const int32_t luck = between(0, 5), townHall = std::clamp(card.townHall + (luck == 0) - (luck == 1), 0, 7);

    Opponent o;
    o.home = fileText(res / ("level/townhall" + std::to_string(townHall + 1) + ".json"));
    const auto [gold, elixir] = room(o.home, res);
    if (between(0, 1)) {
        // The same village seen in a mirror. All that can stand in one is as long as it is wide.
        for (size_t i = 0; i + 3 < o.home.size(); ++i)
            if (o.home[i] == '"' && o.home[i + 2] == '"' && o.home[i + 3] == ':') {
                char& c = o.home[i + 1];
                if (c == 'x') c = 'y'; else if (c == 'y') c = 'x';
            }
    }
    const auto filled = [&](int64_t all) { return int32_t(all * between(25, 85) / 100); };
    NewPlayer p;
    p.id = kOpponent;
    p.name = names[size_t(between(0, int32_t(std::size(names)) - 1))];
    p.townHall = townHall;
    p.level = std::max(1, card.level + between(-3, 3));
    p.trophies = std::max(0, card.trophies + between(-60, 60));
    p.gold = filled(gold);
    p.elixir = filled(elixir);
    o.player = p.bytes();
    return o;
}

std::map<int32_t, std::filesystem::path> goblinVillages(const std::filesystem::path& res) {
    const auto rows = table(res / "csv/npcs.csv");
    const size_t named = column(rows, "Name"), level = column(rows, "LevelFile");
    std::map<int32_t, std::filesystem::path> out;
    int32_t id = kFirstNpc;
    // A line without a name goes on with the one before it.
    for (size_t i = 2; i < rows.size(); ++i)
        if (!cell(rows[i], named).empty()) out[id++] = res / cell(rows[i], level);
    return out;
}

Bytes VillageMessage::loginOk(const Village& village, int64_t now) {
    MessageWriter w;
    w.longInteger(kPlayer).longInteger(kPlayer).text("local").noText().noText();
    w.integer(kServerVersion).integer(kBuild).integer(kContent).text("prod");
    w.integer(1).integer(0).integer(std::max<int64_t>(0, now - village.created) / 86400);
    return std::move(w.bytes);
}

namespace {
void home(MessageWriter& w, const std::string& level, int64_t owner = kPlayer) { w.integer(0).longInteger(owner).text(level).integer(0).integer(0).integer(0); }
}

Bytes VillageMessage::ownHome(const Village& village, int64_t now) {
    MessageWriter w;
    w.integer(std::min<int64_t>(village.away(now), INT32_MAX));
    home(w, village.home);
    return std::move(w.raw(village.player).bytes);
}

Bytes VillageMessage::npcHome(const Village& village, int32_t npc, const std::string& level) {
    MessageWriter w;
    w.integer(0).text(level).raw(village.player).integer(0).integer(npc);
    return std::move(w.bytes);
}

Bytes VillageMessage::enemyHome(const Village& village, const Opponent& opponent) {
    MessageWriter w;
    w.integer(0);
    home(w, opponent.home, kOpponent);
    w.raw(opponent.player).raw(village.player).integer(kMatched).integer(0);
    return std::move(w.bytes);
}

Bytes VillageMessage::nameChange(const std::string& name) {
    MessageWriter w;
    w.integer(kChangeNameCommand).text(name).integer(1).integer(-1);
    return std::move(w.bytes);
}

} // namespace Hydrogen::Runtime::Offline
