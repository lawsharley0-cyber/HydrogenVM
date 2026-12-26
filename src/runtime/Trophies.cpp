#include "Trophies.hpp"
#include "loader/Plist.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <utility>

namespace fs = std::filesystem;

namespace Hydrogen::Runtime {
namespace {

double today() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count() - 978307200.0;
}
double real(const Plist::Value& of, const char* key) {
    const Plist::Value* v = of.get(key);
    if (!v) return 0;
    const double d = v->type == Plist::Value::Type::Integer ? double(v->i) : v->r;
    return std::isfinite(d) ? d : 0;
}
int64_t whole(const Plist::Value& of, const char* key) {
    const Plist::Value* v = of.get(key);
    return v && v->type == Plist::Value::Type::Integer ? v->i : 0;
}
template <class T> auto named(std::vector<T>& all, const std::string& id) {
    return std::find_if(all.begin(), all.end(), [&](const T& t) { return t.id == id; });
}
std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
bool isLetter(char c) { return std::isalpha(static_cast<unsigned char>(c)) || (c & 0x80); }
bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isUpper(char c) { return c >= 'A' && c <= 'Z'; }

} // namespace

Trophies::Trophies(std::string file, std::string bundleId) : file_(std::move(file)), bundleId_(std::move(bundleId)) { loaded_ = load(); }

// False: a file is there, but it can't be read right now, or not be put aside. Then nothing may take its place.
bool Trophies::load() {
    std::error_code ec;
    if (fs::status(file_, ec).type() == fs::file_type::not_found) return true;
    const uintmax_t size = fs::file_size(file_, ec);
    if (ec) return false;
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    std::ifstream in(file_, std::ios::binary);
    if (!in || !in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(size))) return false;
    try {
        const Plist::ValuePtr root = Plist::parse(bytes);
        const auto each = [&](const char* key, auto&& take) {
            const Plist::Value* list = root->get(key);
            if (list && list->type == Plist::Value::Type::Array)
                for (const auto& v : list->array) if (v && v->type == Plist::Value::Type::Dict) take(*v);
        };
        each("achievements", [&](const Plist::Value& v) {
            kept_.achievements.push_back({v.getString("id"), std::clamp(real(v, "percent"), 0.0, 100.0), real(v, "changed"), real(v, "earned")});
        });
        each("scores", [&](const Plist::Value& v) {
            Board b{v.getString("id"), {whole(v, "highest"), real(v, "highestAt"), uint64_t(whole(v, "context"))}, whole(v, "lowest"), whole(v, "latest"), real(v, "latestAt"), whole(v, "count"), {}};
            if (const Plist::Value* recent = v.get("recent"); recent && recent->type == Plist::Value::Type::Array)
                for (const auto& r : recent->array)
                    if (r && r->type == Plist::Value::Type::Dict) b.recent.push_back({whole(*r, "value"), real(*r, "at"), uint64_t(whole(*r, "context"))});
            kept_.boards.push_back(std::move(b));
        });
        kept_.defaultBoard = root->getString("defaultBoard");
    } catch (const std::exception&) {
        // Not ours, or damaged. The next save would replace it, so it goes aside.
        kept_ = {};
        fs::rename(file_, file_ + ".unreadable", ec);
        return !ec;
    }
    return true;
}

// `make` answers whether it has changed something. What can't be written isn't kept in memory either: the game would be told
// later that it has it already, and the next start would know nothing of it.
template <class Change> bool Trophies::change(const Change& make) {
    std::lock_guard lock(mu_);
    if (!loaded_ && !(loaded_ = load())) return false;
    Kept before = kept_;
    if (!make() || save()) return true;
    kept_ = std::move(before);
    return false;
}

bool Trophies::achieve(const std::vector<Progress>& reported, std::vector<std::string>* complete) {
    std::vector<std::string> first;
    const bool done = change([&] {
        bool any = false;
        for (const Progress& p : reported) {
            if (p.id.empty()) continue;
            const double percent = std::clamp(std::isfinite(p.percent) ? p.percent : 0.0, 0.0, 100.0);
            auto it = named(kept_.achievements, p.id);
            if (it == kept_.achievements.end()) it = kept_.achievements.insert(it, {p.id});
            else if (percent <= it->percent) continue;
            it->percent = percent;
            it->changed = today();
            if (percent >= 100 && !it->earned) { it->earned = it->changed; first.push_back(p.id); }
            any = true;
        }
        return any;
    });
    if (done && complete) *complete = std::move(first);
    return done;
}

bool Trophies::score(const std::vector<Result>& reported) {
    constexpr double kWeek = 7 * 86400;
    return change([&] {
        for (const Result& r : reported) {
            const Score s{r.value, today(), r.context};
            const std::string id = r.board.empty() ? kept_.defaultBoard : r.board;
            auto it = named(kept_.boards, id);
            Board b = it == kept_.boards.end() ? Board{id, s, r.value, r.value, s.at, 0, {}} : std::move(*it);
            if (it != kept_.boards.end()) kept_.boards.erase(it);
            if (r.value > b.highest.value) b.highest = s;
            b.lowest = std::min(b.lowest, r.value);
            b.latest = r.value;
            b.latestAt = s.at;
            ++b.count;
            std::erase_if(b.recent, [&](const Score& old) { return old.at < s.at - kWeek; });
            while (!b.recent.empty() && b.recent.back().value <= s.value) b.recent.pop_back();
            b.recent.push_back(s);
            if (b.recent.size() > 100) {
                // A game that counts down. The one that goes came soonest after a higher one: it would be the best only for
                // that short time, once the higher one is too old. The first and the last stay.
                auto least = b.recent.begin() + 1;
                for (auto i = least + 1; i + 1 != b.recent.end(); ++i)
                    if (i->at - (i - 1)->at < least->at - (least - 1)->at) least = i;
                b.recent.erase(least);
            }
            kept_.boards.insert(kept_.boards.begin(), std::move(b));
            if (r.makeDefault) kept_.defaultBoard = id;
        }
        return !reported.empty();
    });
}
const Trophies::Score* Trophies::Board::highestSince(double moment) const {
    const auto it = std::find_if(recent.begin(), recent.end(), [&](const Score& s) { return s.at >= moment; });
    return it == recent.end() ? nullptr : &*it;
}

bool Trophies::setDefaultBoard(const std::string& id) {
    return change([&] { return std::exchange(kept_.defaultBoard, id) != id; });
}

bool Trophies::startOver() {
    return change([&] {
        bool any = std::erase_if(kept_.achievements, [](const Achievement& a) { return !a.earned; }) > 0;
        for (Achievement& a : kept_.achievements) any = std::exchange(a.percent, 0.0) > 0 || any;
        return any;
    });
}

std::vector<Trophies::Achievement> Trophies::achievements() const { std::lock_guard lock(mu_); return kept_.achievements; }
std::vector<Trophies::Board> Trophies::boards() const { std::lock_guard lock(mu_); return kept_.boards; }
std::string Trophies::defaultBoard() const {
    std::lock_guard lock(mu_);
    return !kept_.defaultBoard.empty() ? kept_.defaultBoard : kept_.boards.empty() ? "" : kept_.boards.front().id;
}

bool Trophies::save() const {
    using Plist::Value;
    auto achievements = Value::makeArray(), scores = Value::makeArray();
    for (const Achievement& a : kept_.achievements) {
        auto v = Value::makeDict();
        v->set("id", Value::makeString(a.id));
        v->set("name", Value::makeString(achievementName(a.id)));
        v->set("percent", Value::makeReal(a.percent));
        v->set("changed", Value::makeDate(a.changed));
        if (a.earned) v->set("earned", Value::makeDate(a.earned));
        achievements->array.push_back(v);
    }
    for (const Board& b : kept_.boards) {
        auto v = Value::makeDict();
        v->set("id", Value::makeString(b.id));
        v->set("name", Value::makeString(boardName(b.id)));
        for (const auto& [key, value] : {std::pair{"highest", b.highest.value}, {"lowest", b.lowest}, {"latest", b.latest}, {"context", int64_t(b.highest.context)}, {"count", b.count}})
            v->set(key, Value::makeInt(value));
        v->set("highestAt", Value::makeDate(b.highest.at));
        v->set("latestAt", Value::makeDate(b.latestAt));
        auto recent = Value::makeArray();
        for (const Score& s : b.recent) {
            auto r = Value::makeDict();
            r->set("value", Value::makeInt(s.value));
            r->set("at", Value::makeDate(s.at));
            r->set("context", Value::makeInt(int64_t(s.context)));
            recent->array.push_back(r);
        }
        v->set("recent", recent);
        scores->array.push_back(v);
    }
    auto root = Value::makeDict();
    root->set("achievements", achievements);
    root->set("scores", scores);
    if (!kept_.defaultBoard.empty()) root->set("defaultBoard", Value::makeString(kept_.defaultBoard));
    // Whole or not at all: the app may be reading it, and iOS may end the game at any moment.
    std::error_code ec;
    fs::create_directories(fs::path(file_).parent_path(), ec);
    const std::string fresh = file_ + ".new";
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        out << Plist::toXml(*root);
        out.close();
        ec = out ? std::error_code() : std::make_error_code(std::errc::io_error);
    }
    if (!ec) fs::rename(fresh, file_, ec);
    if (!ec) return true;
    fs::remove(fresh, ec);
    return false;
}

std::string Trophies::words(const std::string& id, const std::string& bundleId, const std::string& otherwise) {
    // What comes before the name itself: "grp.", the game's bundle id, or a maker's address ("com.maker.game.").
    std::string rest = id;
    if (lower(rest).starts_with("grp.")) rest.erase(0, 4);
    // The bundle id ends where a new word begins: "com.maker.gameplay" is not "play" of com.maker.game.
    const size_t end = bundleId.size();
    if (end && rest.size() > end && lower(rest).starts_with(lower(bundleId)) &&
        ((!isLetter(rest[end]) && !isDigit(rest[end])) || (isUpper(rest[end]) && !isUpper(rest[end - 1])))) rest.erase(0, end);
    else if (std::vector<size_t> dots; true) {
        for (size_t i = 0; i < rest.size(); ++i) if (rest[i] == '.') dots.push_back(i);
        const std::string top = dots.empty() ? "" : lower(rest.substr(0, dots[0]));
        if ((top == "com" || top == "net" || top == "org" || top == "de" || top == "co") && dots.size() >= 2)
            rest.erase(0, dots[std::min<size_t>(dots.size() - 1, 2)] + 1);
    }
    // The game's own name, as its bundle id has it at the end, before a dot: "skyracer.ten_laps". With another sign it can be
    // part of the name: "jump_100" in a game called Jump.
    const std::string game = lower(bundleId.substr(bundleId.rfind('.') + 1)) + ".";
    if (game.size() > 1 && rest.size() > game.size() && lower(rest).starts_with(game)) rest.erase(0, game.size());

    // Into words: at signs, before a capital ("BossDown"), and between letters and numbers ("level10"), except for a short
    // ending or beginning that belongs to its number ("x2", "3rd", "50m").
    std::vector<std::string> all(1);
    for (size_t i = 0; i < rest.size(); ++i) {
        const char c = rest[i], before = i ? rest[i - 1] : 0, after = i + 1 < rest.size() ? rest[i + 1] : 0;
        if (!isLetter(c) && !isDigit(c) && c != '\'' && c != '%' && c != '+') { all.emplace_back(); continue; }
        const std::string& word = all.back();
        size_t letters = 0;   // of the run that starts here
        while (i + letters < rest.size() && isLetter(rest[i + letters])) ++letters;
        const bool capital = isUpper(c) && ((before >= 'a' && before <= 'z') || (isUpper(before) && after >= 'a' && after <= 'z'));
        const bool number = isDigit(c) && isLetter(before) && word.size() > 1;
        const bool name = isLetter(c) && isDigit(before) && letters > 2;
        if (!word.empty() && (capital || number || name)) all.emplace_back();
        all.back() += c;
    }
    std::erase(all, "");

    // Words that only say what it is anyway.
    std::vector<std::string> kept;
    for (const std::string& w : all) {
        static const char* const kPlain[] = {"achievement", "achievements", "ach", "achv", "achieve", "leaderboard", "leaderboards", "lb", "gc", "gamecenter", "gk"};
        if (std::none_of(std::begin(kPlain), std::end(kPlain), [&](const char* p) { return lower(w) == p; })) kept.push_back(w);
    }
    if (std::none_of(kept.begin(), kept.end(), [](const std::string& w) { return std::any_of(w.begin(), w.end(), isLetter); })) {
        std::string number = kept.empty() ? "" : kept.back();
        number.erase(0, std::min(number.find_first_not_of('0'), number.size() - !number.empty()));
        return number.empty() ? otherwise : otherwise + " " + number;
    }

    std::string out;
    for (const std::string& w : kept) {
        const bool shouted = w.size() > 3 && std::none_of(w.begin(), w.end(), [](char c) { return c >= 'a' && c <= 'z'; });
        const bool title = isUpper(w[0]) && std::none_of(w.begin() + 1, w.end(), isUpper);   // "Down", from "BossDown"
        out += (out.empty() ? "" : " ") + (shouted || title ? lower(w) : w);
    }
    out[0] = char(std::toupper(static_cast<unsigned char>(out[0])));
    return out;
}

} // namespace Hydrogen::Runtime
