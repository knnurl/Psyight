#include "link/listener.h"

#include <winsock2.h> // Before the other Windows networking headers.

#include <iphlpapi.h>
#include <windows.h>
#include <ws2tcpip.h>

#include "core/paths.h"
#include "link/link_grid.h"
#include "output/udp_socket.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>
#include <thread>

namespace psyight {

namespace {

constexpr std::int64_t kTickNs = 50'000'000;
constexpr std::int64_t kPairEveryNs = 1'000'000'000;
constexpr int kWaitMs = 10;

bool start_winsock() {
    static const bool started = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return started;
}

std::string winsock_error(const char *what) {
    return std::string(what) + " failed (Winsock error " + std::to_string(WSAGetLastError()) + ")";
}

// The programs other than this one bound to a UDP port (GetExtendedUdpTable).
std::vector<std::string> port_holders(int port) {
    std::vector<std::string> out;
    ULONG size = 0;
    GetExtendedUdpTable(nullptr, &size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0);
    std::vector<unsigned char> buffer(size + 1024);
    size = static_cast<ULONG>(buffer.size());
    if (GetExtendedUdpTable(buffer.data(), &size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0) !=
        NO_ERROR) {
        return out;
    }
    const auto *table = reinterpret_cast<const MIB_UDPTABLE_OWNER_PID *>(buffer.data());
    const DWORD self = GetCurrentProcessId();
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        const MIB_UDPROW_OWNER_PID &row = table->table[i];
        if (ntohs(static_cast<u_short>(row.dwLocalPort)) != port || row.dwOwningPid == self) {
            continue;
        }
        std::string name = "process " + std::to_string(row.dwOwningPid);
        if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, row.dwOwningPid)) {
            wchar_t path[MAX_PATH];
            DWORD length = MAX_PATH;
            if (QueryFullProcessImageNameW(h, 0, path, &length)) {
                name = path_to_utf8(std::filesystem::path(path).filename()) + " (" +
                       std::to_string(row.dwOwningPid) + ")";
            }
            CloseHandle(h);
        }
        if (std::find(out.begin(), out.end(), name) == out.end()) {
            out.push_back(name);
        }
    }
    return out;
}

SOCKET open_port(int port, bool reuse, std::string &error) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        error = winsock_error("socket");
        return s;
    }
    const BOOL on = TRUE;
    if (reuse) {
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&on), sizeof(on));
    }
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char *>(&on), sizeof(on));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons(static_cast<u_short>(port));
    if (bind(s, reinterpret_cast<const sockaddr *>(&a), sizeof(a)) != 0) {
        error = winsock_error("bind");
        closesocket(s);
        return INVALID_SOCKET;
    }
    u_long nonblocking = 1;
    ioctlsocket(s, FIONBIO, &nonblocking);
    return s;
}

// Whether `address` is this machine's: binding a socket to it succeeds.
bool binds_locally(const std::string &address) {
    in_addr in{};
    if (inet_pton(AF_INET, address.c_str(), &in) != 1) {
        return false;
    }
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        return false;
    }
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr = in;
    const bool ok = bind(s, reinterpret_cast<const sockaddr *>(&a), sizeof(a)) == 0;
    closesocket(s);
    return ok;
}

std::string utc_now() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    gmtime_s(&tm, &t);
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
    char text[40];
    std::snprintf(text, sizeof(text), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", tm.tm_year + 1900,
                  tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec,
                  static_cast<int>(ms.count()));
    return text;
}

} // namespace

const char *follow_source_name(FollowSource source) {
    switch (source) {
    case FollowSource::off:
        return "Off";
    case FollowSource::pro_dj_link:
        return "Pro DJ Link only (passive)";
    case FollowSource::bridge:
        return "PRO DJ LINK Bridge on this laptop";
    case FollowSource::replay:
        return "Replay a log";
    }
    return "Off";
}

double deck_clock_s(const DeckClock &c, std::int64_t t_ns) {
    if (!c.has_position) {
        return 0.0;
    }
    if (!c.playing) {
        return c.playhead_ms / 1e3;
    }
    return c.playhead_ms / 1e3 + static_cast<double>(t_ns - c.position_ns) / 1e9 * (1.0 + c.pitch);
}

struct FollowListener::Impl {
    struct Port {
        SOCKET socket = INVALID_SOCKET;
        int port = 0; // The protocol port, or kListenerPort for the client's own.
    };
    FollowCore core;
    std::vector<Port> ports;
    ListenerStatus status;
    std::ofstream log;
    std::vector<LinkPacket> replay;
    size_t replay_next = 0;
    std::int64_t replay_offset_ns = 0;
    std::map<std::string, bool> verified; // Address: this machine's (bind test).
    // Live input: the clock bridge, the kicks seen, the link grid.
    std::shared_ptr<const LiveInput> live;
    ClockBridge bridge;
    LinkGridTracker tracker;
    long long kicks_seen = 0;
    std::int64_t next_pair_ns = 0;

    ~Impl() {
        for (const Port &p : ports) {
            closesocket(p.socket);
        }
    }

    void write(const LinkPacket &p) {
        if (log.is_open()) {
            log << link_packet_line(p);
            ++status.logged;
        }
    }

    void receive(const Port &port) {
        std::array<std::uint8_t, 2048> buffer{};
        for (;;) {
            sockaddr_in from{};
            int from_size = sizeof(from);
            const int n = recvfrom(port.socket, reinterpret_cast<char *>(buffer.data()),
                                   static_cast<int>(buffer.size()), 0,
                                   reinterpret_cast<sockaddr *>(&from), &from_size);
            if (n <= 0) {
                return; // WSAEWOULDBLOCK: nothing more; other errors (ICMP resets): skip.
            }
            LinkPacket p;
            p.t_ns = steady_now_ns();
            p.port = port.port;
            char text[INET_ADDRSTRLEN] = {};
            inet_ntop(AF_INET, &from.sin_addr, text, sizeof(text));
            p.src = text;
            p.bytes.assign(buffer.begin(), buffer.begin() + n);
            if (log.is_open()) {
                p.utc = utc_now();
            }
            write(p);
            core.on_packet(p);
        }
    }

    bool local(const std::string &address) {
        if (std::find(status.local_addresses.begin(), status.local_addresses.end(), address) ==
            status.local_addresses.end()) {
            return false;
        }
        auto it = verified.find(address);
        if (it == verified.end()) {
            it = verified.emplace(address, binds_locally(address)).first;
        }
        return it->second;
    }

    void send(const BridgeSend &s, SOCKET client) {
        if (!local(s.address)) {
            ++status.refused;
            status.last_refused = s.address;
            return; // Never to the booth network.
        }
        sockaddr_in to{};
        to.sin_family = AF_INET;
        inet_pton(AF_INET, s.address.c_str(), &to.sin_addr);
        to.sin_port = htons(static_cast<u_short>(s.port));
        sendto(client, reinterpret_cast<const char *>(s.bytes.data()),
               static_cast<int>(s.bytes.size()), 0, reinterpret_cast<const sockaddr *>(&to),
               sizeof(to));
        ++status.sent;
        LinkPacket p;
        p.t_ns = steady_now_ns();
        p.port = s.port;
        p.src = s.address;
        p.bytes = s.bytes;
        p.sent = true;
        write(p);
    }
};

FollowListener::FollowListener() = default;

FollowListener::~FollowListener() { stop(); }

Result<void> FollowListener::start(const ListenerOptions &options) {
    stop();
    options_ = options;
    if (options.source == FollowSource::off) {
        return {};
    }
    auto impl = std::make_unique<Impl>();
    impl->status.source = options.source;
    for (const NetworkInterface &i : list_ipv4_interfaces()) {
        impl->status.local_addresses.push_back(ipv4_text(i.address));
    }
    impl->status.local_addresses.push_back("127.0.0.1");
    if (options.source == FollowSource::replay) {
        Result<std::vector<LinkPacket>> log = read_link_log(options.replay_log);
        if (!log) {
            return log.error();
        }
        for (LinkPacket &p : log.value()) {
            if (!p.sent) {
                impl->replay.push_back(std::move(p));
            }
        }
        if (impl->replay.empty()) {
            return Error{"the log holds no packets received"};
        }
        impl->replay_offset_ns = steady_now_ns() - impl->replay.front().t_ns;
    } else {
        if (!start_winsock()) {
            return Error{"Winsock did not start"};
        }
        std::vector<int> wanted = {prodjlink::kAnnouncePort, prodjlink::kBeatPort};
        if (options.source == FollowSource::bridge) {
            wanted.insert(wanted.end(),
                          {tcnet::kManagementPort, tcnet::kTimePort, tcnet::kDataPort});
        }
        for (const int port : wanted) {
            PortStatus st;
            st.port = port;
            std::string error;
            const SOCKET s = open_port(port, true, error);
            st.open = s != INVALID_SOCKET;
            st.error = error;
            st.holders = port_holders(port);
            impl->status.ports.push_back(st);
            if (st.open) {
                impl->ports.push_back({s, port});
            }
        }
        if (options.source == FollowSource::bridge) {
            std::string error;
            const SOCKET s = open_port(0, false, error);
            if (s == INVALID_SOCKET) {
                return Error{"the Bridge client's socket: " + error};
            }
            sockaddr_in a{};
            int size = sizeof(a);
            getsockname(s, reinterpret_cast<sockaddr *>(&a), &size);
            impl->status.client_port = ntohs(a.sin_port);
            impl->ports.push_back({s, kListenerPort});
        }
        if (impl->ports.empty()) {
            return Error{"no port could be opened"};
        }
    }
    if (!options.record_log.empty()) {
        std::error_code e;
        std::filesystem::create_directories(options.record_log.parent_path(), e);
        impl->log.open(options.record_log, std::ios::binary);
        impl->status.log_path = path_to_utf8(options.record_log);
        if (!impl->log.is_open()) {
            impl->status.error = "cannot write the log " + impl->status.log_path;
        }
    }
    FollowCoreParams core = options.core;
    core.bridge = options.source == FollowSource::bridge;
    impl->core.prepare(core, options.library.get(), impl->status.local_addresses,
                       impl->status.client_port);
    impl->tracker.prepare();
    status_.store(std::make_shared<const ListenerStatus>(impl->status));
    snapshot_.store(std::make_shared<const FollowSnapshot>(impl->core.snapshot()));
    clocks_.store(DeckClocks{});
    impl_ = std::move(impl);
    stop_ = false;
    thread_ = std::thread([this] { run(); });
    return {};
}

void FollowListener::stop() {
    stop_ = true;
    if (thread_.joinable()) {
        thread_.join();
    }
    impl_.reset();
}

void FollowListener::run() {
    Impl &m = *impl_;
    SOCKET client = INVALID_SOCKET;
    for (const Impl::Port &p : m.ports) {
        client = p.port == kListenerPort ? p.socket : client;
    }
    std::int64_t next_tick = steady_now_ns();
    std::vector<BridgeSend> sends;
    while (!stop_) {
        if (options_.source == FollowSource::replay) {
            const std::int64_t now = steady_now_ns();
            while (m.replay_next < m.replay.size() &&
                   m.replay[m.replay_next].t_ns + m.replay_offset_ns <= now) {
                LinkPacket p = m.replay[m.replay_next++];
                p.t_ns += m.replay_offset_ns;
                m.core.on_packet(p);
            }
            m.status.replay_done = m.replay_next >= m.replay.size();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        } else {
            fd_set set;
            FD_ZERO(&set);
            for (const Impl::Port &p : m.ports) {
                FD_SET(p.socket, &set);
            }
            timeval wait{0, kWaitMs * 1000};
            if (select(0, &set, nullptr, nullptr, &wait) > 0) {
                for (const Impl::Port &p : m.ports) {
                    if (FD_ISSET(p.socket, &set)) {
                        m.receive(p);
                    }
                }
            }
        }
        const std::int64_t now = steady_now_ns();
        if (now < next_tick) {
            continue;
        }
        next_tick = std::max(next_tick + kTickNs, now - kTickNs);

        for (FollowCommand c; commands_.try_pop(c);) {
            switch (c.kind) {
            case FollowCommand::Kind::channel_map:
                m.core.set_channel_player(c.channel_player);
                break;
            case FollowCommand::Kind::forced:
                m.core.set_forced(c.deck);
                break;
            case FollowCommand::Kind::pin:
                m.core.pin(c.deck, c.file);
                break;
            case FollowCommand::Kind::file_kicks:
                if (c.kicks_s != nullptr) {
                    m.core.set_file_kicks(c.file, *c.kicks_s);
                }
                break;
            }
        }
        sends.clear();
        m.core.tick(now, options_.source == FollowSource::bridge ? &sends : nullptr);
        for (const BridgeSend &s : sends) {
            m.send(s, client);
        }

        // Live input: clock pairs, the kicks heard, the lead deck's beats as the grid.
        std::shared_ptr<const LiveInput> live = live_.load();
        if (live != m.live) {
            if (m.live != nullptr) {
                m.live->set_link(LinkGrid{});
            }
            m.live = live;
            m.bridge.prepare(live != nullptr ? live->sample_rate_hz() : 48000);
            m.tracker.reset();
            m.kicks_seen = live != nullptr ? live->state().kicks : 0;
            m.next_pair_ns = 0;
        }
        m.status.live = live != nullptr;
        if (live != nullptr) {
            if (now >= m.next_pair_ns) {
                m.bridge.add(live->now(), steady_now_ns());
                m.next_pair_ns = now + kPairEveryNs;
            }
            const LiveState state = live->state();
            if (state.kicks > m.kicks_seen) {
                m.kicks_seen = state.kicks;
                m.core.add_heard_kick(m.bridge.steady_ns(state.last_kick_s));
            }
            const FollowSnapshot &snap = m.core.snapshot();
            const DeckState *lead =
                snap.follow.lead != 0 ? m.core.decks().deck(snap.follow.lead) : nullptr;
            m.tracker.update(lead != nullptr ? *lead : DeckState{}, now, snap.follow.generation);
            const LinkGrid grid = m.tracker.grid(m.bridge, now);
            live->set_link(grid);
            m.status.grid = grid;
            m.status.clock_residual_ms = m.bridge.residual_rms_ms();
        }

        const FollowSnapshot &snap = m.core.snapshot();
        DeckClocks clocks{};
        for (size_t i = 0; i < clocks.size(); ++i) {
            const DeckState &d = snap.decks[i];
            clocks[i] = {d.present,     d.has_position, d.playing,      d.playhead_ms,
                         d.position_ns, d.pitch,        d.track_changes};
        }
        clocks_.store(clocks);
        snapshot_.store(std::make_shared<const FollowSnapshot>(snap));
        status_.store(std::make_shared<const ListenerStatus>(m.status));
        if (m.log.is_open()) {
            m.log.flush();
        }
    }
    if (m.live != nullptr) {
        m.live->set_link(LinkGrid{}); // Live mode back on its own loop.
    }
}

} // namespace psyight
