// TCP behind an interface (CLAUDE.md: platform code behind interfaces), for the node firmware
// update (output/node_update.h). The Windows implementation is tcp_socket_win32.cpp (Winsock).
// Every call waits at most its timeout: blocking, so off the GUI thread.
#pragma once

#include "core/result.h"
#include "output/udp_socket.h"

#include <cstdint>
#include <memory>
#include <span>

namespace psyight {

class TcpConnection {
  public:
    virtual ~TcpConnection() = default;
    virtual Result<void> send_all(std::span<const std::uint8_t> data, int timeout_ms) = 0;
    // Bytes received (at least 1), or an error: the timeout, or the peer closed.
    virtual Result<size_t> receive(std::span<std::uint8_t> buffer, int timeout_ms) = 0;
};

class TcpListener {
  public:
    virtual ~TcpListener() = default;
    virtual std::uint16_t port() const = 0;
    virtual Result<std::unique_ptr<TcpConnection>> accept(int timeout_ms) = 0;
};

Result<std::unique_ptr<TcpConnection>> tcp_connect(const Ipv4Endpoint &to, int timeout_ms);
// Listens on bind_address:port (port 0: any free one); tests stand in for a node with it.
Result<std::unique_ptr<TcpListener>> tcp_listen(std::array<std::uint8_t, 4> bind_address,
                                                std::uint16_t port = 0);

// One line from the connection, up to '\n' (not kept, nor a '\r' before it).
Result<std::string> tcp_read_line(TcpConnection &connection, int timeout_ms, size_t limit = 512);

} // namespace psyight
