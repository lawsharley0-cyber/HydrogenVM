// HydrogenVM — reads resources.arsc and compiled XML (see Resources.hpp). Files come from games: every offset is checked.
#include "runtime/android/Resources.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Hydrogen::Runtime::Android {
namespace {

struct Bytes {
    const std::vector<uint8_t>& data;
    uint32_t u8(size_t at) const { return at < data.size() ? data[at] : 0; }
    uint32_t u16(size_t at) const { return at + 2 <= data.size() ? uint32_t(data[at] | data[at + 1] << 8) : 0; }
    uint32_t u32(size_t at) const { return u16(at) | u16(at + 2) << 16; }
};

void appendUtf8(std::string& out, uint32_t c) {
    if (c < 0x80) out += char(c);
    else if (c < 0x800) { out += char(0xC0 | (c >> 6)); out += char(0x80 | (c & 63)); }
    else if (c < 0x10000) { out += char(0xE0 | (c >> 12)); out += char(0x80 | ((c >> 6) & 63)); out += char(0x80 | (c & 63)); }
    else { out += char(0xF0 | (c >> 18)); out += char(0x80 | ((c >> 12) & 63)); out += char(0x80 | ((c >> 6) & 63)); out += char(0x80 | (c & 63)); }
}

// A ResStringPool.
std::vector<std::string> strings(const Bytes& b, size_t at, size_t size) {
    std::vector<std::string> out;
    const size_t count = b.u32(at + 8), start = b.u32(at + 20);
    if (size < 28 || count > (size - 28) / 4) return out;
    const bool utf8 = b.u32(at + 16) & 0x100;
    out.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        size_t o = at + start + b.u32(at + 28 + i * 4);
        std::string text;
        if (utf8) {
            o += (b.u8(o) & 0x80) ? 2 : 1;   // its length in characters
            size_t n = b.u8(o++);
            if (n & 0x80) n = (n & 0x7F) << 8 | b.u8(o++);
            if (o <= b.data.size() && n <= b.data.size() - o) text.assign(reinterpret_cast<const char*>(b.data.data()) + o, n);
        } else {
            size_t n = b.u16(o);
            o += 2;
            if (n & 0x8000) { n = (n & 0x7FFF) << 16 | b.u16(o); o += 2; }
            if (o > b.data.size() || n > (b.data.size() - o) / 2) n = 0;
            for (size_t k = 0; k < n; ++k) {
                uint32_t c = b.u16(o + k * 2);
                if (c >= 0xD800 && c < 0xDC00 && k + 1 < n) c = 0x10000 + ((c - 0xD800) << 10) + (b.u16(o + ++k * 2) - 0xDC00);
                appendUtf8(text, c);
            }
        }
        out.push_back(std::move(text));
    }
    return out;
}

} // namespace

float dimensionPixels(uint32_t data, float density, float scaledDensity) {
    static constexpr float kRadix[] = {1.0f / (1 << 8), 1.0f / (1 << 15), 1.0f / (1 << 23), 1.0f / (1ll << 31)};
    const float number = float(int32_t(data & 0xFFFFFF00u)) * kRadix[(data >> 4) & 3];
    switch (data & 15) {
        case 1: return number * density;
        case 2: return number * scaledDensity;
        case 3: return number * density * 160 / 72;   // points
        case 4: return number * density * 160;        // inches
        case 5: return number * density * 160 / 25.4f;
        default: return number;
    }
}

float fractionOf(uint32_t data, float base, float parentBase) {
    return dimensionPixels(data & ~15u, 1, 1) * ((data & 15) == 1 ? parentBase : base);
}

ResourceTable::ResourceTable(std::vector<uint8_t> arsc) : data_(std::move(arsc)) {
    if (u16(0) != 0x0002) return;
    const Bytes bytes{data_};
    for (size_t at = u16(2); at + 8 <= data_.size();) {
        const size_t size = u32(at + 4);
        if (size < 8 || size > data_.size() - at) break;
        if (u16(at) == 0x0001 && texts_.empty()) {
            textsAt_ = at;
            for (auto& text : strings(bytes, at, size)) texts_.push_back(std::make_shared<const std::string>(std::move(text)));
        } else if (u16(at) == 0x0200) readPackage(at, size);
        at += size;
    }
}

void ResourceTable::readPackage(size_t at, size_t size) {
    Package package;
    package.id = u32(at + 8);
    for (size_t i = 0; i < 128 && u16(at + 12 + i * 2); ++i) appendUtf8(package.name, u16(at + 12 + i * 2));
    const size_t types = at + u32(at + 268), keys = at + u32(at + 276), end = at + size;
    const Bytes bytes{data_};
    for (size_t c = at + u16(at + 2); c + 8 <= end;) {
        const size_t length = u32(c + 4);
        if (length < 8 || length > end - c) break;
        if (u16(c) == 0x0001 && c == types) package.types = strings(bytes, c, length);
        else if (u16(c) == 0x0001 && c == keys) package.keys = strings(bytes, c, length);
        else if (u16(c) == 0x0201 && length >= 20 + 28) {
            const size_t k = c + 20, known = u32(k);   // older tools wrote a shorter ResTable_config
            Config config;
            config.mcc = uint16_t(u16(k + 4)), config.mnc = uint16_t(u16(k + 6));
            config.language = {uint8_t(u8(k + 8)), uint8_t(u8(k + 9))}, config.region = {uint8_t(u8(k + 10)), uint8_t(u8(k + 11))};
            config.orientation = uint8_t(u8(k + 12)), config.touchscreen = uint8_t(u8(k + 13)), config.density = uint16_t(u16(k + 14));
            config.keyboard = uint8_t(u8(k + 16)), config.navigation = uint8_t(u8(k + 17)), config.input = uint8_t(u8(k + 18));
            config.screenWidth = uint16_t(u16(k + 20)), config.screenHeight = uint16_t(u16(k + 22)), config.sdk = uint16_t(u16(k + 24));
            if (known >= 32) {
                config.layout = uint8_t(u8(k + 28)), config.uiMode = uint8_t(u8(k + 29)), config.smallestWidthDp = uint16_t(u16(k + 30));
            }
            if (known >= 36) config.widthDp = uint16_t(u16(k + 32)), config.heightDp = uint16_t(u16(k + 34));
            package.chunks[u8(c + 8)].push_back({c, config});
        }
        c += length;
    }
    packages_.push_back(std::move(package));
}

std::vector<uint32_t> ResourceTable::spans(uint32_t number) const {
    std::vector<uint32_t> out;
    if (texts_.empty() || number >= u32(textsAt_ + 12)) return out;
    for (size_t at = textsAt_ + u32(textsAt_ + 24) + u32(textsAt_ + 28 + size_t(u32(textsAt_ + 8)) * 4 + size_t(number) * 4);
         at + 12 <= data_.size() && u32(at) != 0xFFFFFFFFu; at += 12)
        out.insert(out.end(), {u32(at), u32(at + 4), u32(at + 8)});
    return out;
}

void ResourceTable::setDevice(const ResDevice& device) {
    std::lock_guard lock(mutex_);
    if (device == device_) return;
    device_ = device;
    bags_.clear();
}

bool ResourceTable::Config::fits(const ResDevice& d) const {
    if (mcc || mnc) return false;   // for one phone company: this phone has no SIM
    if (language[0]) {
        if (language[0] & 0x80 || d.language.size() != 2 || language[0] != d.language[0] || language[1] != d.language[1]) return false;
        if (region[0] && (region[0] & 0x80 || d.region.size() != 2 || region[0] != d.region[0] || region[1] != d.region[1])) return false;
    }
    if (orientation && orientation != (d.portrait ? 1 : 2)) return false;
    if (touchscreen && touchscreen != 3) return false;
    if (keyboard && keyboard != 1) return false;
    if (navigation && navigation != 1) return false;
    const uint16_t smallest = std::min(d.widthDp, d.heightDp), longest = std::max(d.widthDp, d.heightDp);
    if (smallestWidthDp > smallest || widthDp > d.widthDp || heightDp > d.heightDp || sdk > d.sdk) return false;
    const uint8_t size = smallest >= 720 && longest >= 960 ? 4 : smallest >= 480 && longest >= 640 ? 3 : 2;
    if ((layout & 15) > size) return false;
    if (layout & 0x30 && ((layout & 0x30) == 0x20) != (longest * 3 / 5 >= smallest - 1)) return false;
    if (layout & 0xC0 && (layout & 0xC0) != 0x40) return false;   // right to left
    if ((uiMode & 15) > 1) return false;                          // a desk, a car, a television
    if ((uiMode & 0x30) == 0x20) return false;                    // night
    const float density = float(d.densityDpi) / 160;
    return float(screenWidth) <= d.widthDp * density && float(screenHeight) <= d.heightDp * density;
}

// ResTable_config::isBetterThan, in its order.
bool ResourceTable::Config::betterThan(const Config& o, const ResDevice& d) const {
    if (bool(language[0]) != bool(o.language[0])) return language[0];
    if (bool(region[0]) != bool(o.region[0])) return region[0];
    if (bool(layout & 0xC0) != bool(o.layout & 0xC0)) return layout & 0xC0;
    if (smallestWidthDp != o.smallestWidthDp) return smallestWidthDp > o.smallestWidthDp;
    if (widthDp != o.widthDp || heightDp != o.heightDp) return int(widthDp) + heightDp > int(o.widthDp) + o.heightDp;
    if ((layout & 15) != (o.layout & 15)) return (layout & 15) > (o.layout & 15);
    if (bool(layout & 0x30) != bool(o.layout & 0x30)) return layout & 0x30;
    if (bool(orientation) != bool(o.orientation)) return orientation;
    if (bool(uiMode & 15) != bool(o.uiMode & 15)) return uiMode & 15;
    if (bool(uiMode & 0x30) != bool(o.uiMode & 0x30)) return uiMode & 0x30;
    if (density != o.density) {
        if (density == 0xFFFE || o.density == 0xFFFE) return density == 0xFFFE;   // for any: drawn from lines
        const auto real = [](uint16_t value) { return value == 0 || value == 0xFFFF ? 160 : int(value); };
        const int mine = real(density), theirs = real(o.density), wanted = d.densityDpi;
        const int high = std::max(mine, theirs), low = std::min(mine, theirs);
        if (high != low) {
            const bool bigger = mine > theirs;
            if (wanted >= high) return bigger;
            if (low >= wanted) return !bigger;
            return (2 * low - wanted) * high > wanted * wanted ? !bigger : bigger;   // making smaller looks better than larger
        }
    }
    if (bool(touchscreen) != bool(o.touchscreen)) return touchscreen;
    if (bool(input) != bool(o.input)) return input;
    if (bool(keyboard) != bool(o.keyboard)) return keyboard;
    if (bool(navigation) != bool(o.navigation)) return navigation;
    if (screenWidth != o.screenWidth || screenHeight != o.screenHeight) return int(screenWidth) + screenHeight > int(o.screenWidth) + o.screenHeight;
    return sdk > o.sdk;
}

std::optional<size_t> ResourceTable::entryIn(const Chunk& chunk, uint32_t index) const {
    const size_t c = chunk.at, count = u32(c + 12), start = c + u32(c + 16), offsets = c + u16(c + 2);
    const uint32_t flags = u8(c + 9);
    if (flags & 1) {   // sparse: pairs of an index and a place, in order
        size_t low = 0, high = std::min(count, data_.size() / 4);
        while (low < high) {
            const size_t middle = (low + high) / 2;
            const uint32_t at = u16(offsets + middle * 4);
            if (at == index) return start + size_t(u16(offsets + middle * 4 + 2)) * 4;
            if (at < index) low = middle + 1;
            else high = middle;
        }
        return {};
    }
    if (index >= count) return {};
    if (flags & 2) {
        const uint32_t at = u16(offsets + size_t(index) * 2);
        return at == 0xFFFF ? std::nullopt : std::optional(start + size_t(at) * 4);
    }
    const uint32_t at = u32(offsets + size_t(index) * 4);
    return at == 0xFFFFFFFFu ? std::nullopt : std::optional(start + at);
}

std::optional<ResourceTable::Entry> ResourceTable::find(uint32_t id) const {
    for (const auto& package : packages_) {
        if (package.id != id >> 24) continue;
        const auto type = package.chunks.find((id >> 16) & 255);
        if (type == package.chunks.end()) continue;
        const Config* best = nullptr;
        size_t place = 0;
        for (const auto& chunk : type->second) {
            if (!chunk.config.fits(device_) || (best && !chunk.config.betterThan(*best, device_))) continue;
            if (const auto at = entryIn(chunk, id & 0xFFFF)) best = &chunk.config, place = *at;
        }
        if (!best) continue;
        const auto flags = uint16_t(u16(place + 2));
        return Entry{place, flags, flags & 8 ? u16(place) : u32(place + 4), best->density};
    }
    return {};
}

ResValue ResourceTable::valueAt(size_t at) const {
    ResValue value{uint8_t(u8(at + 3)), u32(at + 4)};
    if (value.type == ResValue::String) {
        if (value.data < texts_.size()) value.text = texts_[value.data];
        else value.type = ResValue::Null;
    }
    return value;
}

std::optional<ResValue> ResourceTable::value(uint32_t id, bool follow) const {
    for (int hops = 0; hops < 20; ++hops) {
        const auto entry = find(id);
        if (!entry || entry->flags & 1) return {};
        ResValue found;
        if (entry->flags & 8) {   // all in the entry itself
            found.type = uint8_t(entry->flags >> 8), found.data = u32(entry->at + 4);
            if (found.type == ResValue::String && found.data < texts_.size()) found.text = texts_[found.data];
        } else {
            found = valueAt(entry->at + u16(entry->at));
        }
        found.id = id, found.density = entry->density;
        if (!follow || found.type != ResValue::Reference || !found.data) return found;
        if (!find(found.data)) return found;   // Android's own, or nothing
        id = found.data;
    }
    return {};
}

const ResourceTable::Bag* ResourceTable::bag(uint32_t id) const {
    std::lock_guard lock(mutex_);
    if (const auto kept = bags_.find(id); kept != bags_.end()) return kept->second.get();
    // The style and its parents, the farthest first.
    std::vector<size_t> line;
    uint32_t above = 0;
    for (uint32_t next = id; next && line.size() < 64;) {
        const auto entry = find(next);
        if (!entry) {
            above = next;
            break;
        }
        if (!(entry->flags & 1)) {   // @style/Main that only names another
            const auto named = valueAt(entry->at + u16(entry->at));
            if (named.type != ResValue::Reference) break;
            next = named.data;
            continue;
        }
        line.push_back(entry->at);
        next = u32(entry->at + 8);
    }
    if (line.empty()) return nullptr;
    std::map<uint32_t, ResValue> merged;
    if (above >> 24 == 1) merged[0] = {ResValue::Reference, above, {}, 0};   // one of Android's own styles, which isn't here
    for (auto at = line.rbegin(); at != line.rend(); ++at) {
        const size_t count = u32(*at + 12), start = *at + u16(*at);
        for (size_t i = 0; i < count && start + i * 12 + 12 <= data_.size(); ++i) merged[u32(start + i * 12)] = valueAt(start + i * 12 + 4);
    }
    return (bags_[id] = std::make_unique<Bag>(merged.begin(), merged.end())).get();
}

std::string ResourceTable::name(uint32_t id) const {
    for (const auto& package : packages_) {
        const size_t type = ((id >> 16) & 255) - 1;
        if (package.id != id >> 24 || type >= package.types.size()) continue;
        const auto chunks = package.chunks.find(uint32_t(type + 1));
        if (chunks == package.chunks.end()) continue;
        for (const auto& chunk : chunks->second)
            if (const auto at = entryIn(chunk, id & 0xFFFF)) {
                const uint32_t key = u16(*at + 2) & 8 ? u16(*at) : u32(*at + 4);
                if (key < package.keys.size()) return package.name + ":" + package.types[type] + "/" + package.keys[key];
            }
    }
    return {};
}

uint32_t ResourceTable::identifier(std::string_view wanted, std::string_view type, std::string_view name) const {
    for (const auto& package : packages_) {
        if (!wanted.empty() && wanted != package.name && packages_.size() > 1) continue;
        const auto key = std::find(package.keys.begin(), package.keys.end(), name);
        if (key == package.keys.end()) continue;
        for (const auto& [number, chunks] : package.chunks) {
            if (number == 0 || number > package.types.size() || package.types[number - 1] != type) continue;
            for (const auto& chunk : chunks) {
                const size_t count = std::min<size_t>(u32(chunk.at + 12), 0x10000);
                const bool sparse = u8(chunk.at + 9) & 1;
                for (size_t i = 0; i < count; ++i) {
                    const uint32_t index = sparse ? u16(chunk.at + u16(chunk.at + 2) + i * 4) : uint32_t(i);
                    const auto at = entryIn(chunk, index);
                    if (at && (u16(*at + 2) & 8 ? u16(*at) : u32(*at + 4)) == size_t(key - package.keys.begin())) return package.id << 24 | number << 16 | index;
                }
            }
        }
    }
    return 0;
}

const XmlAttribute* XmlEvent::attribute(uint32_t id) const {
    for (const auto& one : attributes) if (one.id == id) return &one;
    return nullptr;
}
const XmlAttribute* XmlEvent::attribute(std::string_view wanted) const {
    for (const auto& one : attributes) if (one.space.empty() && one.name == wanted) return &one;
    return nullptr;
}

std::vector<XmlEvent> readBinaryXml(const std::vector<uint8_t>& data) {
    std::vector<XmlEvent> out;
    const Bytes b{data};
    if (b.u16(0) != 0x0003) return out;
    std::vector<std::string> texts;
    std::vector<uint32_t> ids;
    const auto text = [&](uint32_t index) { return index < texts.size() ? texts[index] : std::string(); };
    for (size_t at = 8; at + 8 <= data.size();) {
        const uint32_t type = b.u16(at);
        const size_t size = b.u32(at + 4);
        if (size < 8 || size > data.size() - at) break;
        if (type == 0x0001) texts = strings(b, at, size);
        else if (type == 0x0180) for (size_t i = 8; i + 4 <= size; i += 4) ids.push_back(b.u32(at + i));
        else if (type == 0x0102 && size >= 36) {
            XmlEvent event{XmlEvent::StartTag, text(b.u32(at + 16)), text(b.u32(at + 20)), b.u32(at + 8)};
            const size_t start = 16 + b.u16(at + 24), each = b.u16(at + 26), count = b.u16(at + 28);
            if (each < 20 || start + each * count > size) break;
            for (size_t i = 0; i < count; ++i) {
                const size_t a = at + start + i * each;
                const uint32_t name = b.u32(a + 4), raw = b.u32(a + 8);
                XmlAttribute attribute{text(b.u32(a)), text(name), name < ids.size() ? ids[name] : 0, {uint8_t(b.u8(a + 15)), b.u32(a + 16)}, text(raw)};
                if (attribute.value.type == ResValue::String) attribute.value.text = std::make_shared<const std::string>(text(attribute.value.data));
                event.attributes.push_back(std::move(attribute));
            }
            out.push_back(std::move(event));
        } else if (type == 0x0103 && size >= 24) {
            out.push_back({XmlEvent::EndTag, text(b.u32(at + 16)), text(b.u32(at + 20)), b.u32(at + 8)});
        } else if (type == 0x0104 && size >= 20) {
            out.push_back({XmlEvent::Text, {}, text(b.u32(at + 16)), b.u32(at + 8)});
        }
        at += size;
    }
    return out;
}

} // namespace Hydrogen::Runtime::Android
