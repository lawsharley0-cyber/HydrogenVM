// What the offline services share: the connection that these games make to their server, which here never leaves the device,
// and a save that belongs to one session at a time and is either whole or not written at all.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Hydrogen::Runtime { class Process; }

namespace Hydrogen::Runtime::Offline {

using Bytes = std::vector<uint8_t>;

struct Message {
    uint16_t kind = 0;
    Bytes body;
};

/// Reads what a message holds, most significant byte first. Throws where it ends too early.
class MessageReader {
public:
    explicit MessageReader(const Bytes& bytes) : bytes_(bytes) {}
    explicit MessageReader(const Bytes&& gone) = delete;
    uint8_t byte();
    int32_t integer();
    int64_t longInteger();
    /// The games leave the other bits as they happen to be.
    bool boolean() { return byte() & 1; }
    /// Without a text (-1) it is an empty one.
    std::string text();
    bool atEnd() const { return at_ == bytes_.size(); }

private:
    const Bytes& bytes_;
    size_t at_ = 0;
};

class MessageWriter {
public:
    Bytes bytes;
    MessageWriter& byte(uint8_t b) { bytes.push_back(b); return *this; }
    MessageWriter& boolean(bool b) { return byte(b ? 1 : 0); }
    MessageWriter& integer(int64_t n);
    MessageWriter& longInteger(int64_t n);
    MessageWriter& text(const std::string& s);
    MessageWriter& noText() { return integer(-1); }
    MessageWriter& raw(const Bytes& b) { bytes.insert(bytes.end(), b.begin(), b.end()); return *this; }
};

/// Listens on this device alone, for one game at a time.
class LocalServer {
public:
    class Link {
    public:
        virtual ~Link() = default;
        /// The next message. None when the game has ended the connection, or the service is to stop.
        virtual std::optional<Message> receive() = 0;
        virtual void send(uint16_t kind, uint16_t version, const Bytes& body) = 0;
    };
    /// `serve` is called for each connection, on a thread of its own, and one after the other. What it throws ends that one.
    /// `name` is for the log.
    LocalServer(Process& process, std::string name, std::function<void(Link&)> serve);
    ~LocalServer();
    uint16_t port() const;
    void stop();
    bool stopping() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// A file in the folder of the runtime's own in the game's home. Asked for its place before each use: the game can put a link
/// to another game's folder there while it runs.
class LocalSave {
public:
    /// Throws when another session has it.
    LocalSave(Process& process, const std::string& file);
    ~LocalSave();
    LocalSave(const LocalSave&) = delete;
    LocalSave& operator=(const LocalSave&) = delete;
    const std::filesystem::path& path() const { return path_; }
    void write(const std::string& text) const;

private:
    void ownFolder() const;
    Process& process_;
    std::filesystem::path path_;
    int lock_ = -1;
};

} // namespace Hydrogen::Runtime::Offline
