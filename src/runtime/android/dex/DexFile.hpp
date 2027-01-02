// A bounds-checked, lazy view of a standalone little-endian DEX image.
#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <unordered_map>
#include <vector>

namespace Hydrogen::Runtime::Android::Dex {

constexpr uint32_t noIndex = 0xffffffffu;

class FormatError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct Prototype {
    uint32_t shorty, returnType;
    std::vector<uint16_t> parameters;
};
struct FieldId { uint16_t owner, type; uint32_t name; };
struct MethodId { uint16_t owner, proto; uint32_t name; };

struct EncodedValue {
    uint8_t type;
    uint64_t bits = 0; // Primitive bits, reference table index, or annotation type.
    std::vector<EncodedValue> values;
    std::vector<uint32_t> names; // Annotation element string indices.
};
struct EncodedField { uint32_t index, flags; };
struct EncodedMethod { uint32_t index, flags, codeOffset; };
struct Class {
    uint32_t type, flags, super, source;
    std::vector<uint16_t> interfaces;
    std::vector<EncodedField> staticFields, instanceFields;
    std::vector<EncodedMethod> directMethods, virtualMethods;
    std::vector<EncodedValue> staticValues;
    std::u16string genericSignature;
    uint32_t annotations = 0;   // where the file tells of them
};
struct Catch { uint32_t type, address; }; // noIndex denotes catch-all.
struct TryBlock {
    uint32_t start;
    uint16_t count;
    std::vector<Catch> catches;
};
struct Code {
    uint16_t registers, incoming, outgoing;
    uint32_t debugOffset;
    std::vector<uint16_t> instructions;
    std::vector<TryBlock> tries;
};

enum class ValueKind : uint8_t { Void, Word, Wide, Reference };
ValueKind kindOf(char16_t descriptor);   // of a type that begins with this

// A table whose entries are made when they are first asked for, by any thread, and then stay where they are.
template <class T> class Lazy {
public:
    Lazy() = default;
    void allocate(size_t size) {   // once, before anything is asked for
        slots_.reset(new std::atomic<const T*>[size]());
        size_ = size;
    }
    Lazy(Lazy&& other) noexcept : size_(std::exchange(other.size_, 0)), slots_(std::move(other.slots_)) {}
    Lazy& operator=(Lazy&&) = delete;
    ~Lazy() { for (size_t i = 0; i < size_; ++i) delete slots_[i].load(std::memory_order_relaxed); }
    template <class Make> const T& get(size_t index, Make&& make) const {
        auto& slot = slots_[index];
        if (const T* there = slot.load(std::memory_order_acquire)) return *there;
        std::unique_ptr<const T> made(new const T(make()));   // made in place: some can't be moved
        const T* there = nullptr;
        return slot.compare_exchange_strong(there, made.get(), std::memory_order_acq_rel) ? *made.release() : *there;
    }

private:
    size_t size_ = 0;
    std::unique_ptr<std::atomic<const T*>[]> slots_;
};

// A prototype as a call needs it: the first letter of each parameter's type.
struct Shape {
    ValueKind returns;
    std::vector<char16_t> letters;
    unsigned words = 0;   // registers that the parameters take
};

class File {
public:
    explicit File(std::vector<uint8_t> bytes);
    static File read(const std::filesystem::path& path);
    // These are read once; the references are good for as long as the file is.
    const std::u16string& string(uint32_t index) const;
    const std::u16string& type(uint32_t index) const;
    const Prototype& proto(uint32_t index) const;
    const Shape& shape(uint32_t protoIndex) const;
    const std::u16string& signature(uint32_t protoIndex) const;
    const Code& body(const EncodedMethod& method) const;
    FieldId field(uint32_t index) const;
    MethodId method(uint32_t index) const;
    std::optional<uint32_t> findClass(std::u16string_view descriptor) const;
    Class classDef(uint32_t index) const;
    // What the compiler kept of List<Level>; empty if the member isn't generic. `annotations` is its class's.
    // The set of annotations of a class (Class::annotations says where they are), and of one of its methods or fields; 0: none.
    uint32_t classAnnotations(uint32_t annotations) const;
    uint32_t memberAnnotations(uint32_t annotations, bool method, uint32_t member) const;
    // Whether this annotation is in a set, one that stays there while the app runs.
    bool annotated(uint32_t set, std::u16string_view with) const;
    std::u16string memberSignature(uint32_t annotations, bool method, uint32_t member) const;
    Code code(uint32_t offset) const;
    uint32_t classCount() const { return tables_[5].count; }
    uint32_t stringCount() const { return tables_[0].count; }
    uint32_t typeCount() const { return tables_[1].count; }
    uint32_t fieldCount() const { return tables_[3].count; }
    uint32_t methodCount() const { return tables_[4].count; }

private:
    struct Table { uint32_t count, offset; };
    class Cursor;
    size_t entry(size_t table, uint32_t index, size_t width) const;
    void range(size_t offset, size_t size) const;
    void dataRange(size_t offset, size_t size, size_t alignment = 1) const;
    std::u16string signatureIn(uint32_t set) const;
    uint16_t u16(size_t offset) const;
    uint32_t u32(size_t offset) const;
    std::vector<uint16_t> typeList(uint32_t offset) const;
    EncodedValue value(Cursor& in, unsigned depth) const;
    std::u16string readString(uint32_t index) const;
    std::vector<uint8_t> bytes_;
    Table tables_[6]{};
    uint32_t dataOffset_ = 0, methodHandles_ = 0;
    struct Body { uint32_t offset; Code code; };
    struct Classes { bool whole = true; std::unordered_map<std::u16string_view, uint32_t> places; };
    Lazy<std::u16string> strings_, signatures_;
    Lazy<Prototype> protos_;
    Lazy<Shape> shapes_;
    Lazy<Body> bodies_;
    Lazy<Classes> classes_;
};

struct ClassLocation {
    std::shared_ptr<const File> file;
    uint32_t index;
    bool platform = false;   // from the phone's own library, not the game's
};

// Reads only the images a lookup reaches, in classes.dex, classes2.dex, … order.
// The caller supplies names present in the bundle and the corresponding reader.
class ClassPath {
public:
    using Reader = std::function<std::vector<uint8_t>(const std::string&)>;
    ClassPath(std::vector<std::string> names, Reader reader);
    std::optional<ClassLocation> find(std::u16string_view descriptor);
    // Another app's classes, after all those that are there. Nothing when it has been added before.
    void add(const std::string& name, const std::function<std::shared_ptr<const File>()>& open);
    // The phone's own classes, asked before the game's: those in `file`, and those that the host answers for.
    // Android's own framework, before both of them ("Boot into Android"), but for the classes that `without` names.
    void setSystem(std::shared_ptr<const File> file, std::function<bool(std::u16string_view)> without = {}) { system_ = std::move(file), systemWithout_ = std::move(without); }
    void setPlatform(std::shared_ptr<const File> file, std::function<bool(std::u16string_view)> has = {}) { platform_ = std::move(file), platformHas_ = std::move(has); }
private:
    struct Image { std::string name; std::shared_ptr<const File> file; };
    std::vector<Image> images_;
    std::shared_ptr<const File> platform_, system_;
    std::function<bool(std::u16string_view)> platformHas_, systemWithout_;
    Reader reader_;
    std::mutex mutex_;
};

} // namespace Hydrogen::Runtime::Android::Dex
