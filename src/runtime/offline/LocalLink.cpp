#include "LocalLink.hpp"

#include "runtime/Process.hpp"
#include "runtime/libc/HostCrypto.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace Hydrogen::Runtime::Offline {

// ----------------------------------------------------------------- messages ---

uint8_t MessageReader::byte() {
    if (at_ >= bytes_.size()) throw std::runtime_error("offline service: a message ends too early");
    return bytes_[at_++];
}
int32_t MessageReader::integer() {
    uint32_t n = 0;
    for (int i = 0; i < 4; ++i) n = n << 8 | byte();
    return int32_t(n);
}
int64_t MessageReader::longInteger() {
    const uint32_t high = uint32_t(integer());
    return int64_t(uint64_t(high) << 32 | uint32_t(integer()));
}
std::string MessageReader::text() {
    const int32_t size = integer();
    if (size == -1) return {};
    if (size < 0 || size_t(size) > bytes_.size() - at_) throw std::runtime_error("offline service: a text in a message is longer than the message");
    const auto from = bytes_.begin() + ptrdiff_t(at_);
    at_ += size_t(size);
    return std::string(from, from + size);
}

MessageWriter& MessageWriter::integer(int64_t n) {
    for (int i = 24; i >= 0; i -= 8) bytes.push_back(uint8_t(uint64_t(n) >> i));
    return *this;
}
MessageWriter& MessageWriter::longInteger(int64_t n) { return integer(n >> 32).integer(n); }
MessageWriter& MessageWriter::text(const std::string& s) {
    integer(int64_t(s.size()));
    bytes.insert(bytes.end(), s.begin(), s.end());
    return *this;
}

// ---------------------------------------------------------------- connection ---

namespace {

constexpr size_t kLimit = 4u << 20;   // no message of these games is anywhere near this

/// One direction of the connection.
class Cipher {
public:
    Cipher() {
        static constexpr char key[] = "fhsd6f86f67rt8fw78fw789we78r9789wer6renonce";
        if (HostCrypto::create(HostCrypto::kEncrypt, HostCrypto::kRC4, 0, reinterpret_cast<const uint8_t*>(key), sizeof key - 1, nullptr, &handle_) != 0)
            throw std::runtime_error("offline service: this device has no RC4");
        try { apply(Bytes(key, key + sizeof key - 1)); } catch (...) { HostCrypto::release(handle_); throw; }
    }
    ~Cipher() { HostCrypto::release(handle_); }
    Cipher(const Cipher&) = delete;
    Cipher& operator=(const Cipher&) = delete;
    Bytes apply(const Bytes& in) {
        Bytes out(in.size() + 32);
        size_t moved = 0;
        if (HostCrypto::update(handle_, in.data(), in.size(), out.data(), out.size(), &moved) != 0 || moved != in.size())
            throw std::runtime_error("offline service: the cipher failed");
        out.resize(moved);
        return out;
    }

private:
    HostCrypto::Cryptor* handle_ = nullptr;
};

class SocketLink final : public LocalServer::Link {
public:
    SocketLink(int fd, const std::atomic<bool>& stopping) : fd_(fd), stopping_(stopping) {
        // It waits in ready() only. A game that doesn't listen any more must not keep the service from ending.
        if (::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK) < 0) throw std::runtime_error("offline service: no connection that can be ended");
    }
    std::optional<Message> receive() override {
        std::array<uint8_t, 7> head{};
        if (!read(head.data(), head.size())) return std::nullopt;
        const size_t size = size_t(head[2]) << 16 | size_t(head[3]) << 8 | head[4];
        if (size > kLimit) throw std::runtime_error("offline service: a message is too long");
        Message m{uint16_t(head[0] << 8 | head[1]), Bytes(size)};
        if (size && !read(m.body.data(), size)) return std::nullopt;
        m.body = incoming_.apply(m.body);
        return m;
    }
    void send(uint16_t kind, uint16_t version, const Bytes& body) override {
        const Bytes sealed = outgoing_.apply(body);
        Bytes all{uint8_t(kind >> 8), uint8_t(kind), uint8_t(body.size() >> 16), uint8_t(body.size() >> 8), uint8_t(body.size()), uint8_t(version >> 8), uint8_t(version)};
        all.insert(all.end(), sealed.begin(), sealed.end());
        for (size_t at = 0; at < all.size();) {
            if (!ready(POLLOUT)) throw std::runtime_error("offline service: the game went away in the middle of an answer");
#if defined(__APPLE__)
            constexpr int flags = 0;   // SO_NOSIGPIPE is set
#else
            constexpr int flags = MSG_NOSIGNAL;
#endif
            const ssize_t n = ::send(fd_, all.data() + at, all.size() - at, flags);
            if (n < 0 && again()) continue;
            if (n <= 0) throw std::runtime_error("offline service: the game went away in the middle of an answer");
            at += size_t(n);
        }
    }

private:
    static bool again() { return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK; }
    /// Waits, but never past the end of the service.
    bool ready(short what) const {
        while (!stopping_) {
            pollfd wait{fd_, what, 0};
            const int n = ::poll(&wait, 1, 100);
            if (n > 0) return true;
            if (n < 0 && errno != EINTR) return false;
        }
        return false;
    }
    bool read(uint8_t* to, size_t size) {
        for (size_t at = 0; at < size;) {
            if (!ready(POLLIN)) return false;
            const ssize_t n = ::recv(fd_, to + at, size - at, 0);
            if (n < 0 && again()) continue;
            if (n <= 0) return false;
            at += size_t(n);
        }
        return true;
    }
    int fd_;
    const std::atomic<bool>& stopping_;
    Cipher incoming_, outgoing_;
};

/// `port` 0: any that is free. Then it is the one it got.
int listenHere(uint16_t& port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    const int on = 1;
    if (port) ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
#if defined(__APPLE__)
    address.sin_len = sizeof address;
#endif
    socklen_t length = sizeof address;
    if (::bind(fd, reinterpret_cast<sockaddr*>(&address), length) != 0 || ::listen(fd, 1) != 0 ||
        ::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
        ::close(fd);
        return -1;
    }
    port = ntohs(address.sin_port);
    return fd;
}

} // namespace

struct LocalServer::Impl {
    Process& process;
    const std::string name;
    const std::function<void(Link&)> serve;
    std::atomic<bool> stopping{false};
    uint16_t port = 0;
    int listener = -1;
    std::thread thread;

    Impl(Process& p, std::string n, std::function<void(Link&)> s) : process(p), name(std::move(n)), serve(std::move(s)) {
        Cipher check;   // better now than when the game connects
        listener = listenHere(port);
        if (listener < 0) throw std::runtime_error(name + ": this device gives no local connection");
        thread = std::thread([this] { run(); });
    }
    void stop() {
        stopping = true;
        if (thread.joinable()) thread.join();
        if (listener >= 0) ::close(std::exchange(listener, -1));
    }
    void run() noexcept {
        while (!stopping) {
            pollfd wait{listener, POLLIN, 0};
            if (listener >= 0 && ::poll(&wait, 1, 100) == 0) continue;
            const int fd = listener >= 0 ? ::accept(listener, nullptr, nullptr) : -1;
            if (fd < 0) {
                // iOS takes the sockets of an app that it had put to sleep. The game asks at the same port again.
                if (listener >= 0) ::close(std::exchange(listener, -1));
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                if (!stopping) listener = listenHere(port);
                continue;
            }
#if defined(__APPLE__)
            const int on = 1;
            if (::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on) != 0) { ::close(fd); continue; }
#endif
            try {
                SocketLink link(fd, stopping);
                serve(link);
            } catch (const std::exception& e) {
                if (!stopping) process.log(LogLevel::Error, name + ": " + e.what());
            }
            ::close(fd);
        }
    }
};

LocalServer::LocalServer(Process& process, std::string name, std::function<void(Link&)> serve)
    : impl_(std::make_unique<Impl>(process, std::move(name), std::move(serve))) {}
LocalServer::~LocalServer() { stop(); }
uint16_t LocalServer::port() const { return impl_->port; }
void LocalServer::stop() { impl_->stop(); }
bool LocalServer::stopping() const { return impl_->stopping; }

// ---------------------------------------------------------------------- save ---

LocalSave::LocalSave(Process& process, const std::string& file)
    : process_(process), path_(std::filesystem::path(process.config().homePath) / "Library/Application Support/HydrogenVM" / file) {
    ownFolder();
    lock_ = ::open((path_.string() + ".lock").c_str(), O_RDWR | O_CREAT, 0600);
    if (lock_ < 0 || ::flock(lock_, LOCK_EX | LOCK_NB) != 0) {
        if (lock_ >= 0) ::close(lock_);
        throw std::runtime_error("Another session of this game has its save");
    }
    // What was being written when the last session ended is of no use, and nobody else can be writing it now.
    ::unlink((path_.string() + ".tmp").c_str());
}
LocalSave::~LocalSave() { ::close(lock_); }

void LocalSave::ownFolder() const {
    const std::string file = path_.string();
    if (!process_.makeFolder(path_.parent_path().string())) throw std::runtime_error("There is no folder for the save");
    for (const char* end : {"", ".tmp", ".lock"})
        if (process_.fenced(file + end) != file + end) throw std::runtime_error("The save is a link to another folder");
}

void LocalSave::write(const std::string& text) const {
    ownFolder();
    const std::string to = path_.string(), next = to + ".tmp";
    const int fd = ::open(next.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) throw std::runtime_error("The save can't be written");
    bool ok = true;
    for (size_t at = 0; ok && at < text.size();) {
        const ssize_t n = ::write(fd, text.data() + at, text.size() - at);
        if (n < 0 && errno == EINTR) continue;
        ok = n > 0;
        if (ok) at += size_t(n);
    }
    ok = ok && ::fsync(fd) == 0;
    ok = ::close(fd) == 0 && ok;
    if (!ok || ::rename(next.c_str(), to.c_str()) != 0) {
        ::unlink(next.c_str());
        throw std::runtime_error("The save can't be written. Is there room on this device?");
    }
}

} // namespace Hydrogen::Runtime::Offline
