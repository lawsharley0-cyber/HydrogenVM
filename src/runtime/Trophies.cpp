#include "Trophies.hpp"
#include "loader/Plist.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>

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

Trophies::Trophies(std::string file, std::string bundleId) : file_(std::move(file)), bundleId_(std::move(bundleId)) {
    std::error_code ec;
    if (!fs::exists(file_, ec)) return;
    try {
        const Plist::ValuePtr root = Plist::parseFile(file_);
        const auto each = [&](const char* key, auto&& take) {
            const Plist::Value* list = root->get(key);
            if (list && list->type == Plist::Value::Type::Array)
                for (const auto& v : list->array) if (v && v->type == Plist::Value::Type::Dict) take(*v);
        };
        each("achievements", [&](const Plist::Value& v) {
            achievements_.push_back({v.getString("id"), std::clamp(real(v, "percent"), 0.0, 100.0), real(v, "changed"), real(v, "earned")});
        });
        each("scores", [&](const Plist::Value& v) {
            boards_.push_back({v.getString("id"), whole(v, "highest"), whole(v, "lowest"), whole(v, "latest"), real(v, "highestAt"), real(v, "latestAt"),
                               uint64_t(whole(v, "context")), whole(v, "count")});
        });
    } catch (const std::exception&) {
        // Not ours, or damaged. The next save would replace it, so it goes aside.
        fs::rename(file_, file_ + ".unreadable", ec);
    }
}

bool Trophies::achieve(const std::string& id, double percent) {
    if (id.empty()) return false;
    percent = std::clamp(std::isfinite(percent) ? percent : 0.0, 0.0, 100.0);
    std::lock_guard lock(mu_);
    auto it = named(achievements_, id);
    if (it == achievements_.end()) it = achievements_.insert(it, {id});
    else if (percent <= it->percent) return false;
    it->percent = percent;
    it->changed = today();
    const bool first = percent >= 100 && !it->earned;
    if (first) it->earned = it->changed;
    save();
    return first;
}

void Trophies::score(const std::string& board, int64_t value, uint64_t context) {
    std::lock_guard lock(mu_);
    const double now = today();
    auto it = named(boards_, board);
    Board b = it == boards_.end() ? Board{board, value, value, value, now, now, context, 0} : *it;
    if (it != boards_.end()) boards_.erase(it);
    if (value > b.highest) { b.highest = value; b.highestAt = now; b.context = context; }
    b.lowest = std::min(b.lowest, value);
    b.latest = value;
    b.latestAt = now;
    ++b.count;
    boards_.insert(boards_.begin(), b);
    save();
}

void Trophies::startOver() {
    std::lock_guard lock(mu_);
    std::erase_if(achievements_, [](const Achievement& a) { return !a.earned; });
    for (Achievement& a : achievements_) a.percent = 0;
    save();
}

std::vector<Trophies::Achievement> Trophies::achievements() const { std::lock_guard lock(mu_); return achievements_; }
std::vector<Trophies::Board> Trophies::boards() const { std::lock_guard lock(mu_); return boards_; }

void Trophies::save() const {
    using Plist::Value;
    auto achievements = Value::makeArray(), scores = Value::makeArray();
    for (const Achievement& a : achievements_) {
        auto v = Value::makeDict();
        v->set("id", Value::makeString(a.id));
        v->set("name", Value::makeString(achievementName(a.id)));
        v->set("percent", Value::makeReal(a.percent));
        v->set("changed", Value::makeDate(a.changed));
        if (a.earned) v->set("earned", Value::makeDate(a.earned));
        achievements->array.push_back(v);
    }
    for (const Board& b : boards_) {
        auto v = Value::makeDict();
        v->set("id", Value::makeString(b.id));
        v->set("name", Value::makeString(boardName(b.id)));
        for (const auto& [key, value] : {std::pair{"highest", b.highest}, {"lowest", b.lowest}, {"latest", b.latest}, {"context", int64_t(b.context)}, {"count", b.count}})
            v->set(key, Value::makeInt(value));
        v->set("highestAt", Value::makeDate(b.highestAt));
        v->set("latestAt", Value::makeDate(b.latestAt));
        scores->array.push_back(v);
    }
    auto root = Value::makeDict();
    root->set("achievements", achievements);
    root->set("scores", scores);
    // Whole or not at all: the app may be reading it, and iOS may end the game at any moment.
    std::error_code ec;
    fs::create_directories(fs::path(file_).parent_path(), ec);
    const std::string fresh = file_ + ".new";
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        out << Plist::toXml(*root);
        if (!out.flush()) { out.close(); fs::remove(fresh, ec); return; }
    }
    fs::rename(fresh, file_, ec);
}

std::string Trophies::words(const std::string& id, const std::string& bundleId, const std::string& otherwise) {
    // What comes before the name itself: "grp.", the game's bundle id, or a maker's address ("com.maker.game.").
    std::string rest = id;
    if (lower(rest).starts_with("grp.")) rest.erase(0, 4);
    if (!bundleId.empty() && rest.size() > bundleId.size() && lower(rest).starts_with(lower(bundleId))) rest.erase(0, bundleId.size());
    else if (std::vector<size_t> dots; true) {
        for (size_t i = 0; i < rest.size(); ++i) if (rest[i] == '.') dots.push_back(i);
        const std::string top = dots.empty() ? "" : lower(rest.substr(0, dots[0]));
        if ((top == "com" || top == "net" || top == "org" || top == "de" || top == "co") && dots.size() >= 2)
            rest.erase(0, dots[std::min<size_t>(dots.size() - 1, 2)] + 1);
    }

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
