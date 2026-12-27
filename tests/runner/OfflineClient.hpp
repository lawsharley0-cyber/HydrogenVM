// The other end of an offline service's connection: a game, as far as the messages go.
#pragma once

#include "runtime/libc/HostCrypto.hpp"
#include "runtime/offline/LocalLink.hpp"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <stdexcept>
#include <string>
#include <utility>

namespace Hydrogen::Runtime::Offline {

struct ClientCipher {
    HostCrypto::Cryptor* handle = nullptr;
    ClientCipher() {
        const std::string key = "fhsd6f86f67rt8fw78fw789we78r9789wer6renonce";
        if (HostCrypto::create(0, 4, 0, reinterpret_cast<const uint8_t*>(key.data()), key.size(), nullptr, &handle)) throw std::runtime_error("RC4 unavailable");
        apply(Bytes(key.begin(), key.end()));
    }
    ~ClientCipher() { HostCrypto::release(handle); }
    ClientCipher(const ClientCipher&) = delete;
    ClientCipher& operator=(const ClientCipher&) = delete;
    Bytes apply(const Bytes& in) {
        Bytes out(in.size() + 32);
        size_t n = 0;
        if (HostCrypto::update(handle, in.data(), in.size(), out.data(), out.size(), &n)) throw std::runtime_error("cipher update");
        out.resize(n);
        return out;
    }
};

struct SocketPeer {
    int fd = -1;
    ClientCipher outgoing, incoming;
    explicit SocketPeer(uint16_t port) {
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        timeval timeout{3, 0};
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(port);
#if defined(__APPLE__)
        address.sin_len = sizeof address;
#endif
        if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address)) throw std::runtime_error("client connect failed");
    }
    ~SocketPeer() { if (fd >= 0) ::close(fd); }
    SocketPeer(const SocketPeer&) = delete;
    SocketPeer& operator=(const SocketPeer&) = delete;
    void send(uint16_t kind, const Bytes& body) {
        const auto sealed = outgoing.apply(body);
        Bytes packet{uint8_t(kind >> 8), uint8_t(kind), uint8_t(body.size() >> 16), uint8_t(body.size() >> 8), uint8_t(body.size()), 0, 0};
        packet.insert(packet.end(), sealed.begin(), sealed.end());
        if (::send(fd, packet.data(), packet.size(), 0) != ssize_t(packet.size())) throw std::runtime_error("client send failed");
    }
    std::pair<uint16_t, Bytes> receive() {
        const auto read = [&](uint8_t* data, size_t size) {
            for (size_t n = 0; n < size;) {
                const auto got = ::recv(fd, data + n, size - n, 0);
                if (got <= 0) throw std::runtime_error("client receive failed");
                n += size_t(got);
            }
        };
        uint8_t h[7];
        read(h, 7);
        Bytes body(size_t(h[2]) << 16 | size_t(h[3]) << 8 | h[4]);
        read(body.data(), body.size());
        return {uint16_t(uint16_t(h[0]) << 8 | h[1]), incoming.apply(body)};
    }
};

} // namespace Hydrogen::Runtime::Offline
