// HydrogenVM — "Rule hunter" (see NumberRules.hpp).
#include "NumberRules.hpp"
#include "Process.hpp"
#include "android/Android.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <filesystem>

namespace Hydrogen::Runtime {

namespace {

double decoded(uint64_t bits, uint8_t size, bool fraction, double scale) {
    if (fraction) return size == 8 ? std::bit_cast<double>(bits) : double(std::bit_cast<float>(uint32_t(bits)));
    switch (size) {
        case 1: return double(int8_t(bits)) / scale;
        case 2: return double(int16_t(bits)) / scale;
        case 4: return double(int32_t(bits)) / scale;
        default: return double(int64_t(bits)) / scale;
    }
}
uint64_t encoded(double value, uint8_t size, bool fraction, double scale) {
    if (fraction) return size == 8 ? std::bit_cast<uint64_t>(value) : std::bit_cast<uint32_t>(float(value));
    // As much as there is room for. A number that wraps around would be the opposite of what the player wants.
    const double most = size == 8 ? 9.2e18 : std::ldexp(1.0, size * 8 - 1) - 1;
    const auto v = int64_t(std::clamp(std::round(value * scale), -most, most));
    return size == 8 ? uint64_t(v) : uint64_t(v) & ((uint64_t(1) << size * 8) - 1);
}
uint64_t pieceOf(uint64_t bits, uint8_t skip, uint8_t size) {
    bits >>= skip * 8;
    return size == 8 ? bits : bits & ((uint64_t(1) << size * 8) - 1);
}
bool isNumber(double v) { return std::isfinite(v) && std::abs(v) < 1e15; }

} // namespace

std::vector<NumberRules::Part> NumberRules::parts() const {
    std::vector<Part> all = more_;
    if (p_.isAndroid()) {
        for (const auto& lib : p_.service<Android::Library>().libs) {
            const auto& at = lib->so.image;
            all.push_back({lib->name, at.lowest, at.lowest, at.highest});
        }
        return all;
    }
    const auto add = [&](const Loader::Image& at, const std::string& path) {
        if (at.highAddr > at.lowAddr) all.push_back({std::filesystem::path(path).filename().string(), at.headerAddr, at.lowAddr, at.highAddr});
    };
    add(p_.image(), p_.image().path);
    for (const auto& lib : p_.guestDylibs()) add(lib, lib.path);
    return all;
}

uint64_t NumberRules::codeAt(uint32_t line) const {
    const uint32_t at = line & ~1u;
    // As much of what stands around it as there is: a line may be the first or the last of a program.
    uint32_t from = at, to = at + 2;
    while (from > at - 12 && p_.mem().isMapped(from - 2)) from -= 2;
    while (to < at + 16 && p_.mem().isMapped(to)) to += 2;
    return CPU::hashGuestCode(p_.mem(), from, to);
}

NumberRules::Answer NumberRules::hunt(int id) {
    if (p_.config().internetAccess) return Answer::Internet;
    Answer answer = Answer::NotNow;
    p_.whilePaused([&] {
        auto spots = p_.numbers().spots(id);
        if (spots.at.empty()) { answer = spots.others ? Answer::Everywhere : Answer::None; return; }
        if (spots.at.size() > CPU::Engine::kMostWatched) { answer = Answer::Everywhere; return; }
        std::vector<CPU::Engine::Watched> places;
        for (const auto& at : spots.at) places.push_back({at.addr, at.size});
        {
            std::lock_guard lk(mu_);
            spots_ = std::move(spots.at);
            seen_.clear();
            last_.assign(1, {});
            since_ = std::chrono::steady_clock::now();
        }
        p_.engine().listenToStores(this);
        p_.engine().watchStores(places);
        hunting_ = true;
        answer = Answer::Done;
        p_.logf(LogLevel::Info, "Rules: looking for what changes a number, in %zu places", places.size());
    });
    return answer;
}

void NumberRules::stopHunt() {
    if (!hunting_) return;
    p_.whilePaused([&] {
        p_.engine().watchStores({});
        hunting_ = false;
    });
}

void NumberRules::watchedChanged(CPU::Cpu& c, uint32_t pc, size_t which, uint64_t before, uint64_t after) {
    std::lock_guard lk(mu_);
    if (which >= spots_.size()) return;
    const auto& spot = spots_[which];
    const double from = decoded(before, spot.size, spot.fraction, spot.scale), to = decoded(after, spot.size, spot.fraction, spot.scale);
    if (!isNumber(from) || !isNumber(to) || from == to) return;
    // A game has copies of a number, for the label for example. The one that changes first is the one that counts.
    const auto now = std::chrono::steady_clock::now();
    const bool first = !(last_[0].value == to && now - last_[0].at < std::chrono::milliseconds(700));
    last_[0] = {to, now};
    auto it = std::find_if(seen_.begin(), seen_.end(), [&](const Seen& s) { return s.pc == pc && s.which == which; });
    if (it == seen_.end()) {
        if (seen_.size() >= 200) return;
        seen_.push_back({pc, which});
        it = seen_.end() - 1;
    }
    ++(to < from ? it->down : it->up);
    it->first += first;
    it->before = from;
    it->after = to;
    it->most = std::max(it->most, std::abs(to - from));
    if (it->skip >= 0 || !pc) return;
    // Which part of what the line stores: STRD and the like write two numbers. The register may have moved on already.
    const auto form = p_.engine().storeAt(pc);
    if (!form || form->size < spot.size) return;
    CPU::StoreForm moved = *form;
    moved.post = !form->post;
    if (form->post) moved.minus = !form->minus;
    for (const uint32_t at : {CPU::storeAddress(*form, c.r), CPU::storeAddress(moved, c.r)})
        if (spot.addr - at <= uint32_t(form->size - spot.size)) { it->skip = int(spot.addr - at); break; }
}

std::vector<NumberRules::Clue> NumberRules::clues() {
    std::vector<Clue> all;
    p_.whilePaused([&] {
        const auto parts = this->parts();
        std::lock_guard lk(mu_);
        const double seconds = std::max(1.0, std::chrono::duration<double>(std::chrono::steady_clock::now() - since_).count());
        for (const Seen& s : seen_) {
            Clue clue;
            const auto& spot = spots_[s.which];
            clue.down = s.down; clue.up = s.up; clue.first = s.first; clue.before = s.before; clue.after = s.after;
            NumberRule& rule = clue.rule;
            rule.skip = uint8_t(std::max(s.skip, 0)); rule.size = spot.size; rule.fraction = spot.fraction; rule.scale = spot.scale; rule.most = s.most;
            if (!s.pc) clue.fits = Fits::OurOwn;
            else {
                const uint32_t at = s.pc & ~1u;
                const auto part = std::find_if(parts.begin(), parts.end(), [&](const Part& p) { return at >= p.low && at < p.high; });
                const auto form = p_.engine().storeAt(s.pc);
                if (part == parts.end()) clue.fits = Fits::Nowhere;
                else {
                    rule.program = part->name;
                    rule.line = s.pc - part->base;
                    rule.code = codeAt(s.pc);
                    clue.name = p_.describeAddress(s.pc);
                    // Without a skip it wrote somewhere else: another thread changed the number just then.
                    if (!form || form->size < spot.size || s.skip < 0) clue.fits = Fits::Several;
                    // A script engine has one line for every number of the game. A line of the game's own runs a few times with each picture.
                    else if (double(p_.engine().storeRuns(s.pc)) / seconds > 20'000) clue.fits = Fits::Everyone;
                }
            }
            all.push_back(std::move(clue));
        }
    });
    std::stable_sort(all.begin(), all.end(), [](const Clue& a, const Clue& b) {
        if ((a.fits == Fits::Yes) != (b.fits == Fits::Yes)) return a.fits == Fits::Yes;
        return a.first != b.first ? a.first > b.first : a.down + a.up > b.down + b.up;
    });
    return all;
}

std::vector<int> NumberRules::set(std::vector<NumberRule> rules) {
    std::vector<int> strangers;
    if (!p_.whilePaused([&] { strangers = use(rules); })) for (const auto& rule : rules) strangers.push_back(rule.id);
    return strangers;
}
void NumberRules::begin() {
    if (!p_.config().numberRules.empty()) use(p_.config().numberRules);
}
std::vector<int> NumberRules::use(std::vector<NumberRule> rules) {
    std::vector<int> strangers;
    const auto parts = this->parts();
    std::vector<Active> next;
    for (NumberRule& rule : rules) {
        const auto part = std::find_if(parts.begin(), parts.end(), [&](const Part& p) { return p.name == rule.program; });
        const uint32_t site = part == parts.end() ? 0 : part->base + rule.line;
        const auto form = site ? p_.engine().storeAt(site) : std::nullopt;
        const bool fits = form && rule.skip + rule.size <= form->size && (rule.size == 1 || rule.size == 2 || rule.size == 4 || rule.size == 8) &&
                          rule.scale >= 1 && std::isfinite(rule.amount) && rule.code && codeAt(site) == rule.code;
        // Others play where a game may talk to the internet.
        if (!fits || p_.config().internetAccess) { strangers.push_back(rule.id); continue; }
        next.push_back({std::move(rule), site, 0, {}, 0});
    }
    std::vector<uint32_t> sites;
    for (const Active& one : next) sites.push_back(one.site);
    {
        std::lock_guard lk(mu_);
        for (Active& one : next)
            for (Active& old : active_) if (old.rule.id == one.rule.id) { one.times = old.times; one.places = std::move(old.places); one.gift = old.gift; }
        active_ = std::move(next);
        strangers_ = strangers;
    }
    p_.engine().listenToStores(this);
    p_.engine().setStoreSites(sites);
    p_.logf(LogLevel::Info, "Rules: %zu of the player's rules are in the game, %zu don't fit this version", sites.size(), strangers.size());
    return strangers;
}

void NumberRules::give(int rule, double amount) {
    std::lock_guard lk(mu_);
    for (Active& one : active_) if (one.rule.id == rule && std::isfinite(amount)) one.gift += amount;
}

std::vector<NumberRules::Event> NumberRules::events() {
    std::lock_guard lk(mu_);
    return std::exchange(events_, {});
}

std::vector<NumberRules::Use> NumberRules::uses() {
    std::lock_guard lk(mu_);
    std::vector<Use> all;
    for (const Active& one : active_) all.push_back({one.rule.id, one.times, one.places.size()});
    return all;
}

uint64_t NumberRules::stored(CPU::Cpu&, uint32_t site, uint32_t addr, uint8_t size, uint64_t before, uint64_t after) {
    // Before the first picture nobody plays: the game loads what was saved.
    if (!p_.perf().framesPresented.load(std::memory_order_relaxed)) return after;
    std::lock_guard lk(mu_);
    for (Active& one : active_) {
        const NumberRule& rule = one.rule;
        if (one.site != site || rule.skip + rule.size > size) continue;
        const double from = decoded(pieceOf(before, rule.skip, rule.size), rule.size, rule.fraction, rule.scale);
        const double to = decoded(pieceOf(after, rule.skip, rule.size), rule.size, rule.fraction, rule.scale);
        if (!isNumber(from) || !isNumber(to)) continue;
        const double step = to - from;
        // The same line may also fill in a number for the first time: a saved game's coins when it is loaded. That's no change.
        const bool isStart = (from == 0 && std::abs(step) > rule.most) || std::abs(step) > rule.most * 100;
        if (rule.most > 0 && isStart) continue;
        if (step == 0 && one.gift == 0) continue;
        if (one.places.size() < kMostPlaces) one.places.insert(addr);
        double wanted = to;
        const bool mine = step != 0 && (rule.way == 0 || (rule.way < 0) == (step < 0));
        if (mine && rule.does == NumberRule::Does::Times) wanted = from + step * rule.amount;
        if (mine && rule.does == NumberRule::Does::Exactly) wanted = from + std::copysign(rule.amount, step);
        const double gift = std::exchange(one.gift, 0);
        wanted += gift;
        if (!isNumber(wanted)) continue;
        if (wanted != to) {
            const uint64_t piece = encoded(wanted, rule.size, rule.fraction, rule.scale);
            wanted = decoded(piece, rule.size, rule.fraction, rule.scale);   // as much of it as the game's number can hold
            const uint64_t hole = (rule.size == 8 ? ~uint64_t(0) : (uint64_t(1) << rule.size * 8) - 1) << rule.skip * 8;
            after = (after & ~hole) | piece << rule.skip * 8;
            ++one.times;
        }
        if (mine || gift != 0) {
            // Not the news that a present has arrived: without it the game would get it once more.
            if (events_.size() >= kMostEvents)
                if (const auto old = std::ranges::find(events_, false, &Event::gift); old != events_.end()) events_.erase(old);
            events_.push_back({rule.id, from, wanted, gift != 0});
        }
    }
    return after;
}

} // namespace Hydrogen::Runtime
