// Reading a game's files, and finding ordinary files that lie in them. See Pieces.hpp.
#include "runtime/museum/Pieces.hpp"
#include "runtime/museum/Unpack.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace Hydrogen::Museum {
namespace {

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint32_t be16(const uint8_t* p) { return uint32_t(p[0]) << 8 | p[1]; }
uint64_t be64(const uint8_t* p) { return uint64_t(be32(p)) << 32 | be32(p + 4); }
uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint32_t le16(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8; }
bool is(const uint8_t* p, const char* text, size_t n = 4) { return !std::memcmp(p, text, n); }

class Mapped final : public Contents {
public:
    static std::unique_ptr<Mapped> open(const std::string& path) {
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return nullptr;
        struct stat st{};
        void* at = MAP_FAILED;
        if (!::fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0) at = ::mmap(nullptr, size_t(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
        ::close(fd);
        if (at == MAP_FAILED) return nullptr;
        return std::unique_ptr<Mapped>(new Mapped(static_cast<const uint8_t*>(at), size_t(st.st_size)));
    }
    ~Mapped() override { ::munmap(const_cast<uint8_t*>(at_), size_); }
    Mapped(const Mapped&) = delete;
    Mapped& operator=(const Mapped&) = delete;
    uint64_t size() const override { return size_; }
    bool read(uint64_t at, size_t n, std::vector<uint8_t>& out) override {
        if (at > size_ || n > size_ - at) return false;
        out.assign(at_ + at, at_ + at + n);
        return true;
    }
    std::span<const uint8_t> all() const override { return {at_, size_}; }
private:
    Mapped(const uint8_t* at, size_t size) : at_(at), size_(size) {}
    const uint8_t* at_;
    size_t size_;
};

class Joined final : public Contents {
public:
    explicit Joined(const std::string& first) {
        const std::string stem = first.substr(0, first.size() - 1);   // "x.split"
        for (int i = 0; auto part = Mapped::open(stem + std::to_string(i)); ++i) { starts_.push_back(size_); size_ += part->size(); parts_.push_back(std::move(part)); }
    }
    uint64_t size() const override { return size_; }
    bool read(uint64_t at, size_t n, std::vector<uint8_t>& out) override {
        if (at > size_ || n > size_ - at) return false;
        out.clear();
        out.reserve(n);
        for (size_t i = size_t(std::upper_bound(starts_.begin(), starts_.end(), at) - starts_.begin()) - 1; out.size() < n; ++i) {
            const auto all = parts_[i]->all().subspan(size_t(at - starts_[i]));
            const size_t take = std::min(n - out.size(), all.size());
            out.insert(out.end(), all.begin(), all.begin() + std::ptrdiff_t(take));
            at += take;
        }
        return out.size() == n;
    }
private:
    std::vector<std::unique_ptr<Mapped>> parts_;
    std::vector<uint64_t> starts_;
    uint64_t size_ = 0;
};

class InMemory final : public Contents {
public:
    explicit InMemory(std::vector<uint8_t> bytes) : bytes_(std::move(bytes)) {}
    uint64_t size() const override { return bytes_.size(); }
    bool read(uint64_t at, size_t n, std::vector<uint8_t>& out) override {
        if (at > bytes_.size() || n > bytes_.size() - at) return false;
        out.assign(bytes_.begin() + std::ptrdiff_t(at), bytes_.begin() + std::ptrdiff_t(at + n));
        return true;
    }
    std::span<const uint8_t> all() const override { return bytes_; }
private:
    std::vector<uint8_t> bytes_;
};

// The packed stream in an .sc file: behind "SC" and a check, or, in the first years, alone. Nothing: the game's own cache holds
// them unpacked.
std::optional<std::span<const uint8_t>> streamIn(std::span<const uint8_t> d) {
    if (d.size() > 26 && is(d.data(), "SC", 2) && be32(&d[2]) <= 4 && be32(&d[6]) <= std::min<size_t>(64, d.size() - 10)) d = d.subspan(10 + be32(&d[6]));
    return d.size() < 14 || d[0] != 0x5D || d[1] != 0 ? std::nullopt : std::optional(d);
}
std::unique_ptr<Contents> supercell(std::unique_ptr<Mapped> file) {
    const auto d = streamIn(file->all());
    if (!d) return file;
    const uint32_t size = le32(&(*d)[5]);
    std::vector<uint8_t> out;
    if (!size || size > kMostUnpacked || !unpackLzma(d->first(5), d->subspan(9), size, out)) return nullptr;
    return std::make_unique<InMemory>(std::move(out));
}

// A bundle of Unity's: many files in one, packed in blocks. Only the blocks that are asked for are unpacked.
class Bundle final : public Contents {
public:
    static std::unique_ptr<Bundle> open(std::unique_ptr<Mapped> file) {
        auto it = std::unique_ptr<Bundle>(new Bundle(std::move(file)));
        if (!it->start()) return nullptr;
        uint64_t to = 0;
        for (size_t i = it->blocks_.size(); i--;) {
            Block& b = it->blocks_[i];
            const bool isPlain = b.how == 0 && b.packed == b.size;
            b.plainTo = isPlain ? to ? to : b.from + b.size : 0;
            to = b.plainTo;
        }
        return it;
    }
    uint64_t size() const override { return size_; }
    bool read(uint64_t at, size_t n, std::vector<uint8_t>& out) override {
        if (at > size_ || n > size_ - at) return false;
        out.clear();
        out.reserve(n);
        for (size_t i = blockAt(at); out.size() < n && i < blocks_.size(); ++i) {
            const auto* block = unpacked(i);
            if (!block) return false;
            const size_t skip = size_t(at - blocks_[i].from), take = std::min(n - out.size(), block->size() - skip);
            out.insert(out.end(), block->begin() + std::ptrdiff_t(skip), block->begin() + std::ptrdiff_t(skip + take));
            at += take;
        }
        return out.size() == n;
    }
    std::vector<File> files() override { return files_; }
    std::optional<uint64_t> plainAt(uint64_t at, uint64_t n) const override {
        if (!n || at >= size_ || n > size_ - at) return std::nullopt;
        const Block& b = blocks_[blockAt(at)];   // the plain ones lie one after the other in the file too
        return b.plainTo >= at + n ? std::optional(b.packedAt + (at - b.from)) : std::nullopt;
    }
    uint64_t unpackedSoFar() const override { return unpacked_; }
private:
    // `plainTo`: up to where everything from here on lies in the file as it is.
    struct Block { uint64_t from = 0, size = 0, packedAt = 0, packed = 0; int how = 0; bool sizeFollows = false; uint64_t plainTo = 0; };
    size_t blockAt(uint64_t at) const { return size_t(std::upper_bound(blocks_.begin(), blocks_.end(), at, [](uint64_t v, const Block& b) { return v < b.from; }) - blocks_.begin()) - 1; }
    explicit Bundle(std::unique_ptr<Mapped> file) : file_(std::move(file)) {}

    static bool unpack(std::span<const uint8_t> in, uint64_t size, int how, bool sizeFollows, std::vector<uint8_t>& out) {
        if (size > kMostUnpacked) return false;
        if (how == 0) { if (in.size() != size) return false; out.assign(in.begin(), in.end()); return true; }
        const size_t head = sizeFollows ? 13 : 5;
        if (how == 1) return in.size() > head && unpackLzma(in.first(5), in.subspan(head), size_t(size), out);
        return (how == 2 || how == 3) && unpackLz4(in, size_t(size), out);
    }
    const std::vector<uint8_t>* unpacked(size_t i) {
        for (auto& [index, bytes] : kept_) if (index == i) return &bytes;
        const Block& b = blocks_[i];
        // Room for it first: all of them together are never more than the largest one may be.
        while (!kept_.empty() && (kept_.size() >= 8 || b.size > kMostUnpacked || keptBytes_ > kMostUnpacked - b.size)) { keptBytes_ -= kept_.front().second.size(); kept_.pop_front(); }
        std::vector<uint8_t> out;
        if (!unpack(file_->all().subspan(size_t(b.packedAt), size_t(b.packed)), b.size, b.how, b.sizeFollows, out)) return nullptr;
        keptBytes_ += out.size();
        unpacked_ += out.size();
        kept_.emplace_back(i, std::move(out));
        return &kept_.back().second;
    }
    bool block(uint64_t size, uint64_t packedAt, uint64_t packed, int how, bool sizeFollows) {
        if (!size || packedAt > file_->size() || packed > file_->size() - packedAt) return false;
        blocks_.push_back({size_, size, packedAt, packed, how, sizeFollows});
        size_ += size;
        return true;
    }
    bool start() {
        const auto d = file_->all();
        size_t at = 0;
        const auto text = [&] {
            std::string s;
            while (at < d.size() && d[at] && s.size() < 64) s.push_back(char(d[at++]));
            ++at;
            return s;
        };
        const std::string sign = text();
        if (at + 4 > d.size()) return false;
        const uint32_t version = be32(&d[at]);
        at += 4;
        text(); text();
        if (sign == "UnityFS") {
            if (at + 20 > d.size()) return false;
            const uint32_t packed = be32(&d[at + 8]), size = be32(&d[at + 12]), flags = be32(&d[at + 16]);
            at += 20;
            if (version >= 7) at = (at + 15) / 16 * 16;
            size_t from = at;
            if (flags & 0x80) { if (packed > d.size()) return false; from = d.size() - packed; } else at += packed;
            std::vector<uint8_t> list;
            if (from > d.size() || packed > d.size() - from || size > 16u << 20 || !unpack(d.subspan(from, packed), size, int(flags & 63), false, list) || list.size() < 20) return false;
            if (flags & 0x200) at = (at + 15) / 16 * 16;
            const uint32_t count = be32(&list[16]);
            if (count > (list.size() - 20) / 10) return false;
            uint64_t place = at;
            for (uint32_t i = 0; i < count; ++i) {
                const uint8_t* b = &list[20 + size_t(i) * 10];
                if (!block(be32(b), place, be32(b + 4), int(be16(b + 8) & 63), false)) return false;
                place += be32(b + 4);
            }
            size_t p = 20 + size_t(count) * 10;
            if (p + 4 > list.size()) return false;
            const uint32_t files = be32(&list[p]);
            p += 4;
            for (uint32_t i = 0; i < files && p + 21 <= list.size(); ++i) {
                File one{"", be64(&list[p]), be64(&list[p + 8])};
                for (p += 20; p < list.size() && list[p]; ++p) one.name.push_back(char(list[p]));
                ++p;
                files_.push_back(std::move(one));
            }
            return size_ > 0;
        }
        if (sign != "UnityRaw" && sign != "UnityWeb") return false;
        if (version >= 4) at += 20;   // a checksum
        if (at + 16 > d.size()) return false;
        const uint32_t head = be32(&d[at + 4]), levels = be32(&d[at + 12]);
        at += 16;
        if (!levels || levels > 4096 || at + size_t(levels) * 8 > d.size()) return false;
        // The last level stands for all of it.
        const uint8_t* last = &d[at + size_t(levels - 1) * 8];
        const bool raw = sign == "UnityRaw";
        if (head >= d.size() || !block(be32(last + 4), head, raw ? be32(last + 4) : be32(last), raw ? 0 : 1, true)) return false;
        const auto list = some(0, 1u << 16);
        if (list.size() < 4) return false;
        const uint32_t files = be32(&list[0]);
        size_t p = 4;
        for (uint32_t i = 0; i < files && p < list.size(); ++i) {
            File one;
            for (; p < list.size() && list[p]; ++p) one.name.push_back(char(list[p]));
            if (p + 9 > list.size()) break;
            one.at = be32(&list[p + 1]); one.size = be32(&list[p + 5]);
            p += 9;
            files_.push_back(std::move(one));
        }
        return !files_.empty();
    }

    std::unique_ptr<Mapped> file_;
    std::vector<Block> blocks_;
    std::deque<std::pair<size_t, std::vector<uint8_t>>> kept_;
    uint64_t keptBytes_ = 0, unpacked_ = 0;
    std::vector<File> files_;
    uint64_t size_ = 0;
};

} // namespace

std::unique_ptr<Contents> open(const std::string& path, Wrap wrap) {
    if (wrap == Wrap::Joined) {
        if (path.size() < 7 || path.compare(path.size() - 7, 7, ".split0")) return nullptr;
        auto joined = std::make_unique<Joined>(path);
        return joined->size() ? std::move(joined) : nullptr;
    }
    auto file = Mapped::open(path);
    if (!file || wrap == Wrap::None) return file;
    if (wrap == Wrap::Supercell) return supercell(std::move(file));
    return Bundle::open(std::move(file));
}

uint64_t packedIn(const std::string& path) {
    const auto file = Mapped::open(path);
    const auto d = file ? streamIn(file->all()) : std::nullopt;
    return d ? le32(&(*d)[5]) : 0;
}

std::string Piece::text() const {
    char out[160];
    std::snprintf(out, sizeof out, "%c%c%d.%d.%d.%d@%" PRIu64 "+%" PRIu64, char(wrap), char(how), a, b, c, d, at, size);
    return out;
}
std::optional<Piece> Piece::read(const std::string& text) {
    Piece p;
    char wrap = 0, how = 0;
    int used = 0;
    if (std::sscanf(text.c_str(), "%c%c%d.%d.%d.%d@%" SCNu64 "+%" SCNu64 "%n", &wrap, &how, &p.a, &p.b, &p.c, &p.d, &p.at, &p.size, &used) != 8 || size_t(used) != text.size()) return std::nullopt;
    if (!std::strchr("-jsb", wrap) || !std::strchr("fzpw", how) || !p.size || p.at > uint64_t(1) << 40 || p.size > uint64_t(1) << 32) return std::nullopt;
    if (p.a < 0 || p.b < 0 || p.c < 0 || p.d < 0) return std::nullopt;
    p.wrap = Wrap(wrap);
    p.how = How(how);
    return p;
}

// ---- Ordinary files, by what they say of themselves

namespace {
std::optional<Measured> picture(const char* type, uint64_t bytes, uint32_t width, uint32_t height) {
    if (!width || !height || width > 16384 || height > 16384) return std::nullopt;
    return Measured{Found::Kind::Picture, type, bytes, int(width), int(height), 0};
}
std::optional<Measured> png(std::span<const uint8_t> d, Steps& steps) {
    if (d.size() < 57 || !is(&d[0], "\x89PNG\r\n\x1A\n", 8)) return std::nullopt;
    uint32_t width = 0, height = 0;
    for (size_t at = 8; at + 12 <= d.size() && steps.take();) {
        const uint32_t length = be32(&d[at]);
        if (length > d.size() - at - 12) return std::nullopt;
        if (is(&d[at + 4], "IHDR") && length >= 13) { width = be32(&d[at + 8]); height = be32(&d[at + 12]); }
        const bool last = is(&d[at + 4], "IEND");
        at += 12 + size_t(length);
        if (last) return picture("png", at, width, height);
    }
    return std::nullopt;
}
std::optional<Measured> jpeg(std::span<const uint8_t> d, Steps& steps) {
    if (d.size() < 64 || d[0] != 0xFF || d[1] != 0xD8 || d[2] != 0xFF) return std::nullopt;
    uint32_t width = 0, height = 0;
    for (size_t at = 2; at + 2 <= d.size() && steps.take();) {
        if (d[at] != 0xFF) return std::nullopt;
        const uint8_t kind = d[at + 1];
        if (kind == 0xFF) { ++at; continue; }
        if (kind == 0xD9) return picture("jpg", at + 2, width, height);
        if (kind < 0xC0 || (kind >= 0xD0 && kind <= 0xD8)) return std::nullopt;
        const size_t length = at + 4 <= d.size() ? be16(&d[at + 2]) : 0;
        if (length < 2 || length > d.size() - at - 2) return std::nullopt;
        if (kind >= 0xC0 && kind <= 0xCF && kind != 0xC4 && kind != 0xC8 && kind != 0xCC && length >= 8) { height = be16(&d[at + 5]); width = be16(&d[at + 7]); }
        at += 2 + length;
        if (kind != 0xDA) continue;
        // The picture itself, up to the next mark that is none of its own.
        while (at + 1 < d.size() && !(d[at] == 0xFF && d[at + 1] && !(d[at + 1] >= 0xD0 && d[at + 1] <= 0xD7))) {
            const auto* next = static_cast<const uint8_t*>(std::memchr(&d[at + 1], 0xFF, d.size() - at - 1));
            if (!steps.take((next ? size_t(next - d.data()) : d.size()) - at) || !next) return std::nullopt;
            at = size_t(next - d.data());
        }
    }
    return std::nullopt;
}
std::optional<Measured> gif(std::span<const uint8_t> d, Steps& steps) {
    if (d.size() < 14 || (!is(&d[0], "GIF87a", 6) && !is(&d[0], "GIF89a", 6))) return std::nullopt;
    size_t at = 13 + (d[10] & 0x80 ? size_t(3) << ((d[10] & 7) + 1) : 0);
    const auto blocks = [&] {
        while (at < d.size() && d[at] && steps.take()) at += 1 + size_t(d[at]);
        return !steps.isOver() && ++at <= d.size();
    };
    while (at < d.size() && steps.take()) {
        const uint8_t kind = d[at++];
        if (kind == 0x3B) return picture("gif", at, le16(&d[6]), le16(&d[8]));
        if (kind == 0x21) { ++at; if (!blocks()) return std::nullopt; continue; }
        if (kind != 0x2C || at + 9 > d.size()) return std::nullopt;
        at += 9 + (d[at + 8] & 0x80 ? size_t(3) << ((d[at + 8] & 7) + 1) : 0) + 1;
        if (!blocks()) return std::nullopt;
    }
    return std::nullopt;
}
std::optional<Measured> riff(std::span<const uint8_t> d, Steps& steps) {
    if (d.size() < 44 || !is(&d[0], "RIFF")) return std::nullopt;
    const uint64_t whole = 8 + uint64_t(le32(&d[4])) + (le32(&d[4]) & 1);
    if (is(&d[8], "WEBP")) {
        if (whole > d.size() + 1) return std::nullopt;
        uint32_t w = 0, h = 0;
        if (is(&d[12], "VP8X")) { w = (le32(&d[24]) & 0xFFFFFF) + 1; h = (le32(&d[26]) >> 8) + 1; }
        else if (is(&d[12], "VP8L")) { w = (le32(&d[21]) & 0x3FFF) + 1; h = (le32(&d[21]) >> 14 & 0x3FFF) + 1; }
        else if (is(&d[12], "VP8 ")) { w = le16(&d[26]) & 0x3FFF; h = le16(&d[28]) & 0x3FFF; }
        return picture("webp", std::min<uint64_t>(whole, d.size()), w, h);
    }
    if (!is(&d[8], "WAVE")) return std::nullopt;
    uint32_t rate = 0;
    for (uint64_t at = 12; at + 8 <= d.size() && steps.take();) {
        const uint32_t length = le32(&d[size_t(at) + 4]);
        if (is(&d[size_t(at)], "fmt ") && length >= 16 && at + 24 <= d.size()) rate = le32(&d[size_t(at) + 16]);
        if (is(&d[size_t(at)], "data")) {
            if (!rate) return std::nullopt;
            // Some say nothing, or too much, because they were written as they were made.
            const uint64_t data = std::min<uint64_t>(length, d.size() - at - 8), end = at + 8 + data;
            const uint64_t bytes = whole >= end && whole <= d.size() ? whole : end;
            return Measured{Found::Kind::Sound, "wav", bytes, 0, 0, double(data) / rate};
        }
        at += 8 + uint64_t(length) + (length & 1);
    }
    return std::nullopt;
}
std::optional<Measured> ogg(std::span<const uint8_t> d, Steps& steps) {
    if (d.size() < 58 || !is(&d[0], "OggS") || d[4] || !(d[5] & 2) || !is(&d[28], "\x01vorbis", 7)) return std::nullopt;
    const uint32_t rate = le32(&d[40]), serial = le32(&d[14]);
    uint64_t samples = 0;
    size_t at = 0;
    while (at + 27 <= d.size() && steps.take() && is(&d[at], "OggS") && le32(&d[at + 14]) == serial) {
        size_t length = 27 + size_t(d[at + 26]);
        if (length > d.size() - at) break;
        for (size_t i = 0; i < d[at + 26]; ++i) length += d[at + 27 + i];
        if (length > d.size() - at) break;
        const uint64_t place = uint64_t(le32(&d[at + 10])) << 32 | le32(&d[at + 6]);
        if (place != ~uint64_t(0)) samples = place;
        const bool last = d[at + 5] & 4;
        at += length;
        if (last) break;
    }
    if (!rate || !at) return std::nullopt;
    return Measured{Found::Kind::Sound, "ogg", at, 0, 0, double(samples) / rate};
}
std::optional<Measured> caf(std::span<const uint8_t> d, Steps& steps) {
    if (d.size() < 64 || !is(&d[0], "caff") || be16(&d[4]) != 1 || !is(&d[8], "desc")) return std::nullopt;
    const double rate = std::bit_cast<double>(be64(&d[20]));
    const uint32_t packet = be32(&d[36]), frames = be32(&d[40]);
    uint64_t data = 0, at = 8;
    double count = 0;
    while (at + 12 <= d.size() && steps.take()) {
        const uint8_t* c = &d[size_t(at)];
        if (!std::all_of(c, c + 4, [](uint8_t v) { return v >= 0x20 && v < 0x7F; })) break;
        uint64_t length = be64(c + 4);
        if (length > d.size() - at - 12) {
            if (!is(c, "data")) break;
            length = d.size() - at - 12;   // "up to the end"
        }
        if (is(c, "data")) data = length;
        if (is(c, "pakt") && length >= 24) count = double(be64(c + 20));
        at += 12 + length;
    }
    if (!data || !(rate >= 100) || rate > 400000) return std::nullopt;
    if (packet && frames) count = double(data) / packet * frames;
    return Measured{Found::Kind::Sound, "caf", at, 0, 0, count > 0 ? count / rate : double(data) / 16000};
}
std::optional<Measured> aiff(std::span<const uint8_t> d, Steps& steps) {
    if (d.size() < 54 || !is(&d[0], "FORM") || (!is(&d[8], "AIFF") && !is(&d[8], "AIFC"))) return std::nullopt;
    const uint64_t whole = 8 + uint64_t(be32(&d[4]));
    if (whole < 54 || whole > d.size() + 1) return std::nullopt;
    double seconds = double(whole) / 176400;
    for (uint64_t at = 12; at + 26 <= std::min<uint64_t>(whole, d.size()) && steps.take(); at += 8 + (uint64_t(be32(&d[size_t(at) + 4])) + 1) / 2 * 2) {
        if (!is(&d[size_t(at)], "COMM")) continue;
        const uint8_t* c = &d[size_t(at) + 8];
        const double rate = std::ldexp(double(be64(c + 10)), int(be16(c + 8) & 0x7FFF) - 16383 - 63);
        if (rate > 100 && rate < 400000) seconds = be32(c + 2) / rate;
        break;
    }
    return Measured{Found::Kind::Sound, "aif", std::min<uint64_t>(whole, d.size()), 0, 0, seconds};
}
// The length of one frame of an .mp3, and its length in time.
size_t mp3Frame(const uint8_t* p, double& seconds) {
    if (p[0] != 0xFF || (p[1] & 0xE6) != 0xE2) return 0;
    const int version = p[1] >> 3 & 3, rate = p[2] >> 4, speed = p[2] >> 2 & 3;   // version 3: 1, 2: 2, 0: 2.5
    if (version == 1 || rate == 0 || rate == 15 || speed == 3) return 0;
    static constexpr int kFirst[15] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}, kSecond[15] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
    static constexpr int kSpeeds[3] = {44100, 48000, 32000};
    const int hertz = kSpeeds[speed] >> (version == 3 ? 0 : version == 2 ? 1 : 2), bits = (version == 3 ? kFirst : kSecond)[rate] * 1000;
    const int samples = version == 3 ? 1152 : 576;
    seconds += double(samples) / hertz;
    return size_t(samples / 8 * bits / hertz + (p[2] >> 1 & 1));
}
std::optional<Measured> mp3(std::span<const uint8_t> d, Steps& steps) {
    size_t at = 0;
    if (d.size() > 10 && is(&d[0], "ID3", 3)) {
        if (d[3] > 4 || (d[6] | d[7] | d[8] | d[9]) & 0x80) return std::nullopt;
        at = 10 + (size_t(d[6]) << 21 | size_t(d[7]) << 14 | size_t(d[8]) << 7 | d[9]);
        if (at > d.size()) return std::nullopt;
        while (at < d.size() && !d[at] && steps.take()) ++at;
    }
    double seconds = 0;
    int frames = 0;
    const uint8_t* first = at + 4 <= d.size() ? &d[at] : nullptr;
    while (at + 4 <= d.size() && steps.take()) {
        const uint8_t* p = &d[at];
        // All frames of a sound are of one version and speed.
        if (((p[1] ^ first[1]) & 0xFE) || ((p[2] ^ first[2]) & 0x0C)) break;
        double before = seconds;
        const size_t length = mp3Frame(p, seconds);
        if (length < 24 || length > d.size() - at) { seconds = before; break; }
        at += length;
        ++frames;
    }
    if (frames < 8) return std::nullopt;
    if (d.size() - at >= 128 && is(&d[at], "TAG", 3)) at += 128;
    return Measured{Found::Kind::Sound, "mp3", at, 0, 0, seconds};
}
std::optional<Measured> m4a(std::span<const uint8_t> d, Steps& steps) {
    if (d.size() < 32 || !is(&d[4], "ftypM4A ", 8)) return std::nullopt;
    uint64_t at = 0;
    while (at + 8 <= d.size() && steps.take()) {
        const uint8_t* c = &d[size_t(at)];
        const uint64_t length = be32(c);
        if (length < 8 || length > d.size() - at || !std::all_of(c + 4, c + 8, [](uint8_t v) { return v >= 0x20 && v < 0x7F; })) break;
        at += length;
    }
    if (at < 64) return std::nullopt;
    return Measured{Found::Kind::Sound, "m4a", at, 0, 0, double(at) / 14000};
}
} // namespace

std::vector<uint8_t> mp3Without(std::span<const uint8_t> d, double& seconds) {
    std::vector<uint8_t> out;
    out.reserve(d.size());
    for (size_t at = 0; at + 4 <= d.size();) {
        const size_t length = mp3Frame(&d[at], seconds);
        if (length < 24 || length > d.size() - at) break;
        out.insert(out.end(), d.begin() + std::ptrdiff_t(at), d.begin() + std::ptrdiff_t(at + length));
        at += length;
        for (int i = 0; i < 16 && at < d.size() && !d[at]; ++i) ++at;
    }
    return out;
}

namespace {
std::optional<Measured> byItsStart(std::span<const uint8_t> d, Steps& steps) {
    if (d.size() < 16) return std::nullopt;
    switch (d[0]) {
        case 0x89: return png(d, steps);
        case 0xFF: return d[1] == 0xD8 ? jpeg(d, steps) : mp3(d, steps);
        case 'G': return gif(d, steps);
        case 'R': return riff(d, steps);
        case 'O': return ogg(d, steps);
        case 'c': return caf(d, steps);
        case 'F': return aiff(d, steps);
        case 'I': return mp3(d, steps);
        default: break;
    }
    if (is(&d[4], "ftyp")) return m4a(d, steps);
    if (const auto t = Graphics::textureAt(d.data(), d.size())) {
        const char* type = d[0] == 'D' ? "dds" : d[0] == 0xAB ? "ktx" : d[1] == 'K' ? "pkm" : "pvr";
        return picture(type, t->bytes, uint32_t(t->width), uint32_t(t->height));
    }
    return std::nullopt;
}
} // namespace

std::optional<Measured> measure(std::span<const uint8_t> d, Steps& steps) {
    const auto said = byItsStart(d, steps);
    return steps.isOver() ? std::nullopt : said;   // it wasn't followed to its end
}

} // namespace Hydrogen::Museum
