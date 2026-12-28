// HydrogenVM — minimal zip reader for .ipa files (stored + deflate, zip64).
#pragma once
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace Hydrogen::Loader {

struct ZipError : std::runtime_error { using std::runtime_error::runtime_error; };

struct ZipEntry {
    std::string name;
    uint64_t compressedSize = 0, size = 0, localHeaderOffset = 0;
    uint64_t listedAt = 0;     // where the archive's list says all this
    uint16_t method = 0, flags = 0;
    uint32_t crc32 = 0;
    uint32_t unixMode = 0;     // from external attributes, 0 if not a Unix archive
    bool isLong = false;       // a size or its place is too large for the list, and stands in the extra data
    bool isDirectory() const { return !name.empty() && name.back() == '/'; }
    bool isSymlink() const { return (unixMode & 0170000) == 0120000; }
};

class ZipReader {
public:
    // `mostListed`: a list of its entries that is longer than this many bytes is refused, before memory is taken for it.
    explicit ZipReader(const std::string& path, uint64_t mostListed = UINT64_MAX);
    ~ZipReader();
    ZipReader(const ZipReader&) = delete;
    ZipReader& operator=(const ZipReader&) = delete;

    const std::vector<ZipEntry>& entries() const { return entries_; }
    // Where the first of the records starts that say where the list of the entries is.
    uint64_t endsAt() const { return endsAt_; }
    uint64_t endsUntil() const { return endsUntil_; }   // without the comment
    const ZipEntry* find(const std::string& name) const;
    std::vector<uint8_t> read(const ZipEntry& e) const;

    // Extract entries whose name starts with `prefix` into `destDir`,
    // stripping the prefix. Rejects absolute paths and ".." components.
    // Returns the number of files written. With overwrite false, files that already exist
    // are left as they are (and not counted).
    size_t extract(const std::string& prefix, const std::string& destDir, bool overwrite = true,
                   const std::function<std::string(const std::string&)>& place = {}) const;

private:
    void readRaw(uint64_t off, void* dst, size_t n) const;
    std::FILE* f_ = nullptr;
    uint64_t size_ = 0, endsAt_ = 0, endsUntil_ = 0;
    std::vector<ZipEntry> entries_;
};

} // namespace Hydrogen::Loader
