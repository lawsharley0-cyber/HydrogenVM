#pragma once
// Checksums for the engine's own use, piece by piece: what java.security.MessageDigest asks for.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace Hydrogen::Runtime {

class Digest {
public:
    virtual ~Digest() = default;
    virtual size_t size() const = 0;
    virtual void update(const uint8_t* from, size_t count) = 0;
    virtual std::vector<uint8_t> finish() = 0;   // and begins again
    virtual std::unique_ptr<Digest> copy() const = 0;
};

// "MD5", "SHA-1", "SHA-256", "SHA-384" or "SHA-512", or another of Java's names for them. Null if it isn't known.
std::unique_ptr<Digest> makeDigest(std::string_view algorithm);

} // namespace Hydrogen::Runtime
