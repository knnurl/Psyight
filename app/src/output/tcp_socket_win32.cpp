#include "output/tcp_socket.h"

#include <winsock2.h> // Before the other Windows networking headers.

#include <ws2tcpip.h>

#include <algorithm>
#include <cstring>
#include <string>

namespace psyight {

namespace {

bool start_winsock() {
    static const bool started = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0; // Counted: harmless beside the UDP side's.
    }();
    return started;
}

Error socket_error(const char *what) {
    return Error{std::string(what) + " failed (Winsock error " + std::to_string(WSAGetLastError()) +
                 ")"};
}

// Waits until the socket can be read (write = false) or written; false on timeout or error.
bool wait_for(SOCKET s, bool write, int timeout_ms) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    const int n =
        write ? select(0, nullptr, &set, nullptr, &tv) : select(0, &set, nullptr, nullptr, &tv);
    return n == 1;
}

class Win32TcpConnection final : public TcpConnection {
  public:
    explicit Win32TcpConnection(SOCKET s) : socket_(s) {}
    ~Win32TcpConnection() override { closesocket(socket_); }

    Result<void> send_all(std::span<const std::uint8_t> data, int timeout_ms) override {
        size_t at = 0;
        while (at < data.size()) {
            if (!wait_for(socket_, true, timeout_ms)) {
                return Error{"the connection stalled while sending"};
            }
            const int chunk = static_cast<int>(std::min<size_t>(data.size() - at, 65536));
            const int n =
                ::send(socket_, reinterpret_cast<const char *>(data.data() + at), chunk, 0);
            if (n == SOCKET_ERROR) {
                return socket_error("send");
            }
            at += static_cast<size_t>(n);
        }
        return {};
    }

    Result<size_t> receive(std::span<std::uint8_t> buffer, int timeout_ms) override {
        if (!wait_for(socket_, false, timeout_ms)) {
            return Error{"no answer in time"};
        }
        const int n = recv(socket_, reinterpret_cast<char *>(buffer.data()),
                           static_cast<int>(buffer.size()), 0);
        if (n == 0) {
            return Error{"the connection was closed"};
        }
        if (n == SOCKET_ERROR) {
            return socket_error("recv");
        }
        return static_cast<size_t>(n);
    }

  private:
    SOCKET socket_;
};

class Win32TcpListener final : public TcpListener {
  public:
    Win32TcpListener(SOCKET s, std::uint16_t port) : socket_(s), port_(port) {}
    ~Win32TcpListener() override { closesocket(socket_); }
    std::uint16_t port() const override { return port_; }

    Result<std::unique_ptr<TcpConnection>> accept(int timeout_ms) override {
        if (!wait_for(socket_, false, timeout_ms)) {
            return Error{"no connection in time"};
        }
        const SOCKET s = ::accept(socket_, nullptr, nullptr);
        if (s == INVALID_SOCKET) {
            return socket_error("accept");
        }
        return std::unique_ptr<TcpConnection>(new Win32TcpConnection(s));
    }

  private:
    SOCKET socket_;
    std::uint16_t port_;
};

} // namespace

Result<std::unique_ptr<TcpConnection>> tcp_connect(const Ipv4Endpoint &to, int timeout_ms) {
    if (!start_winsock()) {
        return Error{"WSAStartup failed"};
    }
    const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        return socket_error("socket");
    }
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(to.port);
    std::memcpy(&a.sin_addr, to.address.data(), 4);
    u_long non_blocking = 1;
    ioctlsocket(s, FIONBIO, &non_blocking);
    if (connect(s, reinterpret_cast<const sockaddr *>(&a), sizeof(a)) == SOCKET_ERROR &&
        WSAGetLastError() != WSAEWOULDBLOCK) {
        const Error e = socket_error("connect");
        closesocket(s);
        return e;
    }
    // Writable once connected; a refusal shows in the exception set (Winsock) or SO_ERROR.
    fd_set writable;
    fd_set failed;
    FD_ZERO(&writable);
    FD_ZERO(&failed);
    FD_SET(s, &writable);
    FD_SET(s, &failed);
    timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    const int n = select(0, nullptr, &writable, &failed, &tv);
    int error = 0;
    int length = sizeof(error);
    getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error), &length);
    if (n != 1 || FD_ISSET(s, &failed) || error != 0) {
        closesocket(s);
        return Error{n == 0
                         ? "no answer from " + ipv4_text(to.address) + ":" + std::to_string(to.port)
                         : ipv4_text(to.address) + ":" + std::to_string(to.port) +
                               " refused the connection"};
    }
    non_blocking = 0;
    ioctlsocket(s, FIONBIO, &non_blocking);
    return std::unique_ptr<TcpConnection>(new Win32TcpConnection(s));
}

Result<std::unique_ptr<TcpListener>> tcp_listen(std::array<std::uint8_t, 4> bind_address,
                                                std::uint16_t port) {
    if (!start_winsock()) {
        return Error{"WSAStartup failed"};
    }
    const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        return socket_error("socket");
    }
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    std::memcpy(&a.sin_addr, bind_address.data(), 4);
    if (bind(s, reinterpret_cast<const sockaddr *>(&a), sizeof(a)) == SOCKET_ERROR ||
        listen(s, 1) == SOCKET_ERROR) {
        const Error e = socket_error("listen");
        closesocket(s);
        return e;
    }
    int length = sizeof(a);
    getsockname(s, reinterpret_cast<sockaddr *>(&a), &length);
    return std::unique_ptr<TcpListener>(new Win32TcpListener(s, ntohs(a.sin_port)));
}

Result<std::string> tcp_read_line(TcpConnection &connection, int timeout_ms, size_t limit) {
    std::string line;
    for (;;) {
        std::uint8_t c = 0;
        Result<size_t> n = connection.receive(std::span(&c, 1), timeout_ms);
        if (!n) {
            return n.error();
        }
        if (c == '\n') {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            return line;
        }
        line += static_cast<char>(c);
        if (line.size() > limit) {
            return Error{"too long a line"};
        }
    }
}

} // namespace psyight
