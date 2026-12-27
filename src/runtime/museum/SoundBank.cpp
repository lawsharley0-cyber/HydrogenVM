// FMOD's sound banks, versions 3 to 5: many sounds one after the other, with a list in front. Unity 5 keeps each of its
// sounds in one too. Written from what is known of the format. See Pieces.hpp.
#include "runtime/museum/Pieces.hpp"

#include <algorithm>
#include <cstring>

namespace Hydrogen::Museum {
namespace {
uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint32_t le16(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8; }

enum class Codec { Pcm8, Pcm16, Ima, Mp3, Other };

// One sound of `bytes` bytes at `from` in the bank, which starts at `at` in the file.
void add(Bank& bank, std::span<const uint8_t> d, uint64_t at, uint64_t from, uint64_t bytes, Codec codec, uint32_t samples, uint32_t rate, uint32_t channels, std::string name,
         const std::string& file, Wrap wrap, Steps& steps) {
    if (!bytes || from > d.size() || bytes > d.size() - from) return;
    if (bytes > kMostUnpacked) { ++bank.unread; return; }
    Found one;
    one.kind = Found::Kind::Sound;
    one.file = file;
    one.name = std::move(name);
    Piece piece{wrap, Piece::How::Samples, 0, int(std::min(rate, 400000u)), int(channels), 0, at + from, bytes};
    if (codec == Codec::Mp3) {
        if (!steps.take(bytes)) return;   // the sounds of a bank needn't lie one after the other
        // The frames may stand at round places, with nothing between them: then it is no .mp3 for others.
        const auto part = d.subspan(size_t(from), size_t(bytes));
        const auto whole = measure(part);
        if (whole && !std::strcmp(whole->type, "mp3") && whole->bytes * 10 >= bytes * 9) {
            piece.how = Piece::How::File;
            piece.b = piece.c = 0;
            one.seconds = whole->seconds;
        } else {
            if (mp3Without(part, one.seconds).size() * 10 < bytes * 7) { ++bank.unread; return; }
            piece.a = int(Samples::PaddedMp3);
            one.isFixed = true;
        }
        one.type = "mp3";
    } else {
        if (codec == Codec::Other || !rate || !channels || channels > 2) { ++bank.unread; return; }
        piece.a = int(codec == Codec::Pcm16 ? Samples::Pcm16 : codec == Codec::Pcm8 ? Samples::Pcm8 : Samples::Ima);
        const uint64_t most = codec == Codec::Pcm16 ? bytes / 2 / channels : codec == Codec::Pcm8 ? bytes / channels : bytes / 36 * 64 / channels;
        // What fills it up to a round number is no sound.
        const uint64_t count = samples ? std::min<uint64_t>(samples, most) : most;
        if (codec == Codec::Pcm16) piece.size = count * 2 * channels;
        else if (codec == Codec::Pcm8) piece.size = count * channels;
        if (!piece.size) return;
        one.type = "wav";
        one.seconds = double(count) / rate;
        one.isFixed = codec != Codec::Pcm16;
    }
    one.bytes = piece.size;
    one.piece = piece.text();
    bank.found.push_back(std::move(one));
}
} // namespace

std::optional<Bank> soundBank(std::span<const uint8_t> d, uint64_t at, const std::string& file, Wrap wrap, Steps& steps) {
    if (d.size() < 64 || std::memcmp(d.data(), "FSB", 3)) return std::nullopt;
    Bank bank;
    if (d[3] == '5') {
        const uint32_t version = le32(&d[4]), count = le32(&d[8]), heads = le32(&d[12]), names = le32(&d[16]), data = le32(&d[20]), mode = le32(&d[24]);
        const uint64_t head = version ? 60 : 64, sounds = head + uint64_t(heads) + names;
        if (version > 1 || !count || count > 65536 || sounds > d.size() || data > d.size() - sounds || uint64_t(count) * 8 > heads) return std::nullopt;
        const Codec codec = mode == 1 ? Codec::Pcm8 : mode == 2 ? Codec::Pcm16 : mode == 7 ? Codec::Ima : mode == 11 ? Codec::Mp3 : Codec::Other;
        struct Sound { uint64_t from; uint32_t samples, rate, channels; };
        std::vector<Sound> list;
        uint64_t place = head;
        for (uint32_t i = 0; i < count; ++i) {
            if (place + 8 > head + heads || !steps.take()) return std::nullopt;
            const uint64_t v = uint64_t(le32(&d[size_t(place) + 4])) << 32 | le32(&d[size_t(place)]);
            place += 8;
            static constexpr uint32_t kRates[16] = {4000, 8000, 11000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 96000};
            Sound one{(v >> 6 & 0xFFFFFFF) * 16, uint32_t(v >> 34), kRates[v >> 1 & 15], uint32_t(v >> 5 & 1) + 1};
            for (bool more = v & 1; more;) {
                if (place + 4 > head + heads || !steps.take()) return std::nullopt;
                const uint32_t w = le32(&d[size_t(place)]), size = w >> 1 & 0xFFFFFF, kind = w >> 25;
                place += 4;
                if (place + size > head + heads) return std::nullopt;
                if (kind == 1 && size >= 1) one.channels = d[size_t(place)];
                if (kind == 2 && size >= 4) one.rate = le32(&d[size_t(place)]);
                place += size;
                more = w & 1;
            }
            list.push_back(one);
        }
        for (size_t i = 0; i < list.size(); ++i) {
            const uint64_t end = i + 1 < list.size() ? list[i + 1].from : data;
            if (end < list[i].from || end > data) continue;
            std::string name;
            if (uint64_t(names) >= uint64_t(count) * 4) {
                const uint64_t from = head + heads, text = from + le32(&d[size_t(from + i * 4)]);
                for (uint64_t c = text; c < from + names && d[size_t(c)] && name.size() < 120; ++c) name.push_back(char(d[size_t(c)]));
            }
            add(bank, d, at, sounds + list[i].from, end - list[i].from, codec, list[i].samples, list[i].rate, list[i].channels, name, file, wrap, steps);
        }
        bank.bytes = sounds + data;
        return bank;
    }
    if (d[3] != '3' && d[3] != '4') return std::nullopt;
    const uint32_t count = le32(&d[4]), heads = le32(&d[8]), data = le32(&d[12]), mode = le32(&d[20]);
    const uint64_t head = d[3] == '4' ? 48 : 24, sounds = head + heads;
    if (!count || count > 65536 || sounds > d.size() || data > d.size() - sounds) return std::nullopt;
    struct Sound { std::string name; uint32_t samples, bytes, mode, rate, channels; };
    std::vector<Sound> list;
    uint64_t place = head;
    for (uint32_t i = 0; i < count; ++i) {
        if (!steps.take()) return std::nullopt;
        // "Short heads": the first is whole, the others say only how long theirs is.
        if (i && mode & 2) {
            if (place + 8 > sounds) return std::nullopt;
            Sound next = list.front();
            next.name.clear();
            next.samples = le32(&d[size_t(place)]); next.bytes = le32(&d[size_t(place) + 4]);
            list.push_back(next);
            place += 8;
            continue;
        }
        if (place + 64 > sounds) return std::nullopt;
        const uint8_t* h = &d[size_t(place)];
        const uint32_t size = le16(h);
        if (size < 64 || place + size > sounds) return std::nullopt;
        const auto* text = reinterpret_cast<const char*>(h + 2);
        list.push_back({std::string(text, ::strnlen(text, 30)), le32(h + 32), le32(h + 36), le32(h + 48), le32(h + 52), le16(h + 62)});
        place += size;
    }
    // Each starts at a round place in most banks. What fits the size of all of them is right.
    uint64_t round = 1;
    for (const uint64_t r : {uint64_t(1), uint64_t(16), uint64_t(32), uint64_t(2048)}) {
        uint64_t all = 0;
        for (const Sound& s : list) all += (uint64_t(s.bytes) + r - 1) / r * r;
        if (all == data) { round = r; break; }
    }
    uint64_t from = sounds;
    for (const Sound& s : list) {
        const Codec codec = s.mode & 0x200 ? Codec::Mp3 : s.mode & 0x400000 ? Codec::Ima : s.mode & 0x1F802C00 ? Codec::Other : s.mode & 0x10 ? Codec::Pcm16 : s.mode & 8 ? Codec::Pcm8 : Codec::Other;
        if (from + s.bytes > sounds + data) break;
        add(bank, d, at, from, s.bytes, codec, s.samples, s.rate, s.channels, s.name, file, wrap, steps);
        from += (uint64_t(s.bytes) + round - 1) / round * round;
    }
    bank.bytes = sounds + data;
    return bank;
}

} // namespace Hydrogen::Museum
