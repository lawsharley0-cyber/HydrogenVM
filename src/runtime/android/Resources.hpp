// HydrogenVM — an Android game's own resources: resources.arsc (texts, colours, sizes, styles, which picture for which
// screen) and compiled XML (layouts, menus, the manifest). The rules are those of Android's ResourceTypes.cpp.
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Hydrogen::Runtime::Android {

// What a resource or an attribute holds.
struct ResValue {
    enum Type : uint8_t { Null = 0, Reference = 1, Attribute = 2, String = 3, Float = 4, Dimension = 5, Fraction = 6,
                          IntDec = 0x10, IntHex = 0x11, IntBoolean = 0x12, FirstColor = 0x1c, LastInt = 0x1f };
    uint8_t type = Null;
    uint32_t data = 0;
    std::shared_ptr<const std::string> text{};   // of a String
    uint32_t id = 0;                             // the resource that it was found in, if any
    uint16_t density = 0;                        // of the folder it is from (drawable-hdpi: 240); 0 for none
    bool isInt() const { return type >= IntDec && type <= LastInt; }
};
// A size in pixels ("16dp"), from the packed form.
float dimensionPixels(uint32_t data, float density, float scaledDensity);
float fractionOf(uint32_t data, float base, float parentBase);

// The phone, as far as resources differ by it.
struct ResDevice {
    std::string language = "en", region = "US";
    uint16_t densityDpi = 320, widthDp = 568, heightDp = 320, sdk = 19;
    bool portrait = false;
    bool operator==(const ResDevice&) const = default;
};

class ResourceTable {
public:
    explicit ResourceTable(std::vector<uint8_t> arsc);   // one that can't be read is empty
    using Bag = std::vector<std::pair<uint32_t, ResValue>>;

    void setDevice(const ResDevice& device);
    // The value that fits the phone best. `follow`: a reference leads to what it names.
    std::optional<ResValue> value(uint32_t id, bool follow = true) const;
    // Of a style (with those of its parents), an array (keys 0x02000000 and up) or a plural.
    // Key 0: the style of Android's own that it comes from.
    const Bag* bag(uint32_t id) const;
    std::string name(uint32_t id) const;                 // "com.game:string/title"; empty if it isn't there
    uint32_t identifier(std::string_view package, std::string_view type, std::string_view name) const;
    bool empty() const { return packages_.empty(); }
    // Its texts by their number in the file, which is what ResValue::data of a String is, and how parts of one look:
    // the number of the tag's name ("b"), the first and the last letter, for each.
    size_t texts() const { return texts_.size(); }
    std::shared_ptr<const std::string> text(uint32_t number) const { return number < texts_.size() ? texts_[number] : nullptr; }
    std::vector<uint32_t> spans(uint32_t number) const;

private:
    struct Config {
        std::array<uint8_t, 2> language{}, region{};
        uint16_t mcc = 0, mnc = 0, density = 0, screenWidth = 0, screenHeight = 0, sdk = 0, smallestWidthDp = 0, widthDp = 0, heightDp = 0;
        uint8_t orientation = 0, touchscreen = 0, keyboard = 0, navigation = 0, input = 0, layout = 0, uiMode = 0;
        bool fits(const ResDevice& device) const;
        bool betterThan(const Config& other, const ResDevice& device) const;   // both fit
    };
    struct Chunk { size_t at; Config config; };   // the entries of one type for one configuration
    struct Package {
        uint32_t id = 0;
        std::string name;
        std::vector<std::string> types, keys;
        std::map<uint32_t, std::vector<Chunk>> chunks;   // by the type's number
    };
    struct Entry { size_t at = 0; uint16_t flags = 0; uint32_t key = 0; uint16_t density = 0; };

    uint32_t u8(size_t at) const { return at < data_.size() ? data_[at] : 0; }
    uint32_t u16(size_t at) const { return at + 2 <= data_.size() ? uint32_t(data_[at] | data_[at + 1] << 8) : 0; }
    uint32_t u32(size_t at) const { return u16(at) | u16(at + 2) << 16; }
    void readPackage(size_t at, size_t size);
    std::optional<size_t> entryIn(const Chunk& chunk, uint32_t index) const;
    std::optional<Entry> find(uint32_t id) const;
    ResValue valueAt(size_t at) const;

    std::vector<uint8_t> data_;
    size_t textsAt_ = 0;
    std::vector<std::shared_ptr<const std::string>> texts_;
    std::vector<Package> packages_;
    ResDevice device_;
    mutable std::mutex mutex_;
    mutable std::unordered_map<uint32_t, std::unique_ptr<Bag>> bags_;
};

// Compiled XML as a list of what a reader comes by.
struct XmlAttribute {
    std::string space, name;
    uint32_t id = 0;              // android:text is 0x0101014f
    ResValue value;
    std::string raw;              // as it was written, if the compiler kept it
};
struct XmlEvent {
    enum Kind : uint8_t { StartTag = 2, EndTag = 3, Text = 4 } kind;   // XmlPullParser's numbers
    std::string space, name;      // or the text, in `name`
    uint32_t line = 0;
    std::vector<XmlAttribute> attributes{};
    const XmlAttribute* attribute(uint32_t id) const;
    const XmlAttribute* attribute(std::string_view name) const;   // one without a namespace
};
std::vector<XmlEvent> readBinaryXml(const std::vector<uint8_t>& data);   // empty if it isn't one

} // namespace Hydrogen::Runtime::Android
