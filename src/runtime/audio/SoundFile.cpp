// Writing sounds that take the place of a game's own. See SoundFile.hpp.
#include "runtime/audio/SoundFile.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace Hydrogen::Runtime::Audio {
namespace {

enum class Kind { Unknown, Wave, Caf, Aiff, Mp3, Mp4, Ogg };
Kind kindOf(const uint8_t* d, size_t n) {
    const auto at = [&](size_t from, const char* text) { return n >= from + 4 && !std::memcmp(d + from, text, 4); };
    if (at(0, "RIFF")) return Kind::Wave;
    if (at(0, "caff")) return Kind::Caf;
    if (at(0, "FORM")) return Kind::Aiff;
    if (at(0, "OggS")) return Kind::Ogg;
    if (at(4, "ftyp")) return Kind::Mp4;
    if (n >= 3 && (!std::memcmp(d, "ID3", 3) || (d[0] == 0xFF && (d[1] & 0xE6) == 0xE2))) return Kind::Mp3;   // layer III
    return Kind::Unknown;
}

// `from` and `rate`: samples a second, of the sound and of its file.
int rateOf(int from, int rate) { return rate > 0 ? std::clamp(rate, 4000, 96000) : from; }
size_t countOf(size_t frames, int from, int rate, int channels) {
    return std::min<size_t>(size_t(std::ceil(double(frames) / (double(from) / rate))), 0x7FFFFF00u / size_t(channels * 2));
}

std::vector<uint8_t> plainFile(Kind kind, const DecodedAudio& sound, int rate, int channels) {
    const size_t frames = sound.stereoPcm.size() / 2;
    if (!frames || sound.silent || sound.sampleRate <= 0) return {};
    rate = rateOf(sound.sampleRate, rate);
    channels = std::clamp(channels > 0 ? channels : sound.channels, 1, 2);
    const double step = double(sound.sampleRate) / rate;
    const size_t count = countOf(frames, sound.sampleRate, rate, channels), bytes = count * size_t(channels) * 2;
    std::vector<uint8_t> out;
    out.reserve(96 + bytes);
    const bool bigFirst = kind != Kind::Wave;   // the header's numbers
    const auto put = [&](uint64_t v, int size) { for (int i = 0; i < size; ++i) out.push_back(uint8_t(v >> (8 * (bigFirst ? size - 1 - i : i)))); };
    const auto name = [&](const char* text) { out.insert(out.end(), text, text + 4); };
    if (kind == Kind::Caf) {
        name("caff"); put(1, 2); put(0, 2);
        name("desc"); put(32, 8); put(std::bit_cast<uint64_t>(double(rate)), 8); name("lpcm"); put(2 /* samples with the small byte first */, 4);
        put(uint64_t(channels * 2), 4); put(1, 4); put(uint64_t(channels), 4); put(16, 4);
        name("data"); put(4 + bytes, 8); put(0, 4);
    } else if (kind == Kind::Aiff) {
        int e = 0;
        const auto digits = uint64_t(std::ldexp(std::frexp(double(rate), &e), 64));   // the rate as a number of 80 bits
        name("FORM"); put(46 + bytes, 4); name("AIFF");
        name("COMM"); put(18, 4); put(uint64_t(channels), 2); put(count, 4); put(16, 2); put(uint64_t(e + 16382), 2); put(digits, 8);
        name("SSND"); put(8 + bytes, 4); put(0, 4); put(0, 4);
    } else {
        name("RIFF"); put(36 + bytes, 4); name("WAVE"); name("fmt "); put(16, 4); put(1, 2); put(uint64_t(channels), 2);
        put(uint64_t(rate), 4); put(uint64_t(rate * channels * 2), 4); put(uint64_t(channels * 2), 2); put(16, 2); name("data"); put(bytes, 4);
    }
    const double reach = std::max(step, 1.0);
    for (size_t i = 0; i < count; ++i) {
        // At another rate: between the two nearest, or, for a lower one, the mean of all around, so that nothing whistles.
        double sum[2] = {}, weights = 0;
        const double middle = double(i) * step;
        const auto first = int64_t(std::ceil(middle - reach)), last = int64_t(std::floor(middle + reach));
        for (int64_t p = std::max<int64_t>(first, 0); p <= std::min<int64_t>(last, int64_t(frames) - 1); ++p) {
            const double w = 1 - std::fabs(double(p) - middle) / reach;
            if (w <= 0) continue;
            for (int c = 0; c < 2; ++c) sum[c] += sound.stereoPcm[size_t(p) * 2 + size_t(c)] * w;
            weights += w;
        }
        if (weights <= 0) weights = 1;
        const auto sample = [&](double v) {
            const auto s = uint16_t(int16_t(std::lround(std::clamp(v / weights, -32768.0, 32767.0))));
            const uint8_t low = uint8_t(s), high = uint8_t(s >> 8);
            out.push_back(kind == Kind::Aiff ? high : low);
            out.push_back(kind == Kind::Aiff ? low : high);
        };
        if (channels == 1) sample((sum[0] + sum[1]) / 2);
        else { sample(sum[0]); sample(sum[1]); }
    }
    return out;
}

} // namespace

std::vector<uint8_t> waveFile(const DecodedAudio& sound, int rate, int channels) { return plainFile(Kind::Wave, sound, rate, channels); }
size_t waveFileSize(size_t frames, int from, int rate, int channels) {
    channels = std::clamp(channels, 1, 2);
    return frames && from > 0 ? 44 + countOf(frames, from, rateOf(from, rate), channels) * size_t(channels) * 2 : 0;
}

std::vector<uint8_t> soundLike(const uint8_t* original, size_t n, const uint8_t* made, size_t m) {
    if (!original || !made) return {};
    const Kind kind = kindOf(original, n);
    const DecodedAudio sound = decode(made, m);
    if (sound.stereoPcm.empty()) return {};
    switch (kind) {
    case Kind::Wave: case Kind::Caf: case Kind::Aiff: {
        const DecodedAudio before = decode(original, n);
        const bool known = !before.stereoPcm.empty();
        return plainFile(kind, sound, known ? before.sampleRate : 0, known ? before.channels : 0);
    }
    case Kind::Mp3: case Kind::Mp4: case Kind::Ogg: if (kindOf(made, m) == kind) return {made, made + m}; [[fallthrough]];
    case Kind::Unknown: return {};
    }
    return {};
}

} // namespace Hydrogen::Runtime::Audio
