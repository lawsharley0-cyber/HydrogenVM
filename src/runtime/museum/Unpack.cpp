// LZMA and LZ4, written from the descriptions of the formats. See Unpack.hpp.
#include "runtime/museum/Unpack.hpp"

#include <algorithm>
#include <array>

namespace Hydrogen::Museum {
namespace {

// Bits with a chance each, that move with what was read.
class Range {
public:
    explicit Range(std::span<const uint8_t> in) : in_(in) {
        next();   // always 0
        for (int i = 0; i < 4; ++i) code_ = code_ << 8 | next();
    }
    bool isShort() const { return at_ > in_.size(); }   // whoever packed it wrote everything that is read
    int bit(uint16_t& chance) {
        const uint32_t bound = (range_ >> 11) * chance;
        int bit = 0;
        if (code_ < bound) { range_ = bound; chance = uint16_t(chance + ((2048 - chance) >> 5)); }
        else { range_ -= bound; code_ -= bound; chance = uint16_t(chance - (chance >> 5)); bit = 1; }
        refill();
        return bit;
    }
    uint32_t even(int bits) {
        uint32_t v = 0;
        for (int i = 0; i < bits; ++i) {
            range_ >>= 1;
            const bool one = code_ >= range_;
            if (one) code_ -= range_;
            v = v << 1 | uint32_t(one);
            refill();
        }
        return v;
    }
    uint32_t tree(uint16_t* chances, int bits) {
        uint32_t at = 1;
        for (int i = 0; i < bits; ++i) at = at << 1 | uint32_t(bit(chances[at]));
        return at - (1u << bits);
    }
    uint32_t backwards(uint16_t* chances, int bits) {
        uint32_t at = 1, v = 0;
        for (int i = 0; i < bits; ++i) { const int b = bit(chances[at]); at = at << 1 | uint32_t(b); v |= uint32_t(b) << i; }
        return v;
    }
private:
    uint32_t next() { const uint32_t v = at_ < in_.size() ? in_[at_] : 0; ++at_; return v; }
    void refill() { if (range_ < 1u << 24) { range_ <<= 8; code_ = code_ << 8 | next(); } }
    std::span<const uint8_t> in_;
    size_t at_ = 0;
    uint32_t range_ = 0xFFFFFFFF, code_ = 0;
};

struct Lengths {
    uint16_t isLong = 1024, isLongest = 1024;
    std::array<std::array<uint16_t, 8>, 16> low, middle;
    std::array<uint16_t, 256> high;
    Lengths() { for (auto& a : low) a.fill(1024); for (auto& a : middle) a.fill(1024); high.fill(1024); }
    uint32_t read(Range& in, uint32_t place) {
        if (!in.bit(isLong)) return in.tree(low[place].data(), 3);
        if (!in.bit(isLongest)) return 8 + in.tree(middle[place].data(), 3);
        return 16 + in.tree(high.data(), 8);
    }
};

} // namespace

bool unpackLzma(std::span<const uint8_t> properties, std::span<const uint8_t> packed, size_t size, std::vector<uint8_t>& out) {
    out.clear();
    if (properties.size() < 5 || properties[0] >= 9 * 5 * 5) return false;
    const int lc = properties[0] % 9, lp = properties[0] / 9 % 5, pb = properties[0] / 45;
    if (lc + lp > 8) return false;
    out.reserve(size);
    Range in(packed);
    std::vector<uint16_t> letters(size_t(0x300) << (lc + lp), 1024);
    std::array<std::array<uint16_t, 16>, 12> isMatch, isLongAgain;
    std::array<uint16_t, 12> isAgain, isAgain0, isAgain1, isAgain2;
    for (auto& a : isMatch) a.fill(1024);
    for (auto& a : isLongAgain) a.fill(1024);
    for (auto* a : {&isAgain, &isAgain0, &isAgain1, &isAgain2}) a->fill(1024);
    std::array<std::array<uint16_t, 64>, 4> slots;
    for (auto& a : slots) a.fill(1024);
    std::array<uint16_t, 128> farBits;
    farBits.fill(1024);
    std::array<uint16_t, 16> align;
    align.fill(1024);
    Lengths lengths, againLengths;
    uint32_t state = 0, far[4] = {};
    while (out.size() < size) {
        if (in.isShort()) return false;
        const uint32_t place = uint32_t(out.size()) & ((1u << pb) - 1);
        if (!in.bit(isMatch[state][place])) {
            const uint32_t before = out.empty() ? 0 : out.back();
            uint16_t* chances = &letters[size_t(0x300) * (((uint32_t(out.size()) & ((1u << lp) - 1)) << lc) + (before >> (8 - lc)))];
            uint32_t letter = 1;
            if (state >= 7) {
                if (far[0] >= out.size()) return false;
                uint32_t match = out[out.size() - far[0] - 1];
                while (letter < 0x100) {
                    const uint32_t bit = match >> 7 & 1;
                    match <<= 1;
                    const auto got = uint32_t(in.bit(chances[((1 + bit) << 8) + letter]));
                    letter = letter << 1 | got;
                    if (got != bit) break;
                }
            }
            while (letter < 0x100) letter = letter << 1 | uint32_t(in.bit(chances[letter]));
            out.push_back(uint8_t(letter));
            state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
            continue;
        }
        uint32_t length;
        if (in.bit(isAgain[state])) {
            if (out.empty()) return false;
            if (!in.bit(isAgain0[state])) {
                if (!in.bit(isLongAgain[state][place])) {
                    state = state < 7 ? 9 : 11;
                    if (far[0] >= out.size()) return false;
                    out.push_back(out[out.size() - far[0] - 1]);
                    continue;
                }
            } else {
                uint32_t distance;
                if (!in.bit(isAgain1[state])) distance = far[1];
                else {
                    if (!in.bit(isAgain2[state])) distance = far[2];
                    else { distance = far[3]; far[3] = far[2]; }
                    far[2] = far[1];
                }
                far[1] = far[0];
                far[0] = distance;
            }
            length = againLengths.read(in, place);
            state = state < 7 ? 8 : 11;
        } else {
            far[3] = far[2]; far[2] = far[1]; far[1] = far[0];
            length = lengths.read(in, place);
            state = state < 7 ? 7 : 10;
            const uint32_t slot = in.tree(slots[std::min(length, 3u)].data(), 6);
            if (slot < 4) far[0] = slot;
            else {
                const int bits = int(slot >> 1) - 1;
                uint32_t distance = (2 | (slot & 1)) << bits;
                if (slot < 14) {
                    distance += in.backwards(&farBits[distance - slot], bits);   // the chances of all these slots lie in one row
                } else {
                    distance += in.even(bits - 4) << 4;
                    distance += in.backwards(align.data(), 4);
                }
                far[0] = distance;
                if (distance == 0xFFFFFFFF) return false;   // the mark of an end, before all of it was there
            }
        }
        length += 2;
        if (far[0] >= out.size() || length > size - out.size()) return false;
        for (uint32_t i = 0; i < length; ++i) out.push_back(out[out.size() - far[0] - 1]);
    }
    return !in.isShort();
}

bool unpackLz4(std::span<const uint8_t> in, size_t size, std::vector<uint8_t>& out) {
    out.clear();
    out.reserve(size);
    size_t at = 0;
    const auto more = [&](size_t& length) {
        for (uint8_t v = 255; v == 255; length += v) { if (at >= in.size()) return false; v = in[at++]; }
        return true;
    };
    while (at < in.size()) {
        const uint8_t token = in[at++];
        size_t letters = token >> 4, length = token & 15;
        if (letters == 15 && !more(letters)) return false;
        if (letters > in.size() - at || letters > size - out.size()) return false;
        out.insert(out.end(), in.begin() + std::ptrdiff_t(at), in.begin() + std::ptrdiff_t(at + letters));
        at += letters;
        if (at == in.size()) break;   // the last piece is letters only
        if (in.size() - at < 2) return false;
        const size_t far = size_t(in[at]) | size_t(in[at + 1]) << 8;
        at += 2;
        if (length == 15 && !more(length)) return false;
        length += 4;
        if (!far || far > out.size() || length > size - out.size()) return false;
        for (size_t i = 0; i < length; ++i) out.push_back(out[out.size() - far]);
    }
    return out.size() == size;
}

} // namespace Hydrogen::Museum
