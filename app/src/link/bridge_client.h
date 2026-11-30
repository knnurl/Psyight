// The Bridge client (docs/PLAN_FOLLOW_MODE.md "Opting in to the Bridge"): what Psyight sends to
// AlphaTheta's PRO DJ LINK Bridge on this laptop, and when. A pure state machine over the
// packets received and the steady clock, separate from the sockets (link/listener.h), so its
// cadence is tested and a log replays through it.
//
// The owner's rule (2026-11-29): Psyight sends only to the Bridge on this laptop, never to the
// booth network. The client knows a Bridge only from a TCNet master (node type 2) whose packets
// come from one of this machine's own addresses (given to prepare()), and addresses nothing
// else; the sockets refuse any other address again before sending (tcnet_probe.py's rule).
//
// Behaviour, from the probe capture:
// - Opt-in: once a Bridge is heard, an opt-in to its address, port 60000, every opt_in_every_s,
//   as slave node "PSYIGHT" with the client's listener port. The Bridge answers by sending time
//   packets (60001), metrics and mixer data (to the listener) unasked: the first one received
//   marks the client opted in.
// - Requests go to the Bridge's listener port (its opt-in's or status packet's byte 26, which
//   changes per run), for each layer the status shows with a track loaded:
//   - metadata (title, artist) once per (layer, track ID), asked again after ask_after_s, then
//     each wait ask_backoff times longer, at most ask_max_s, until it arrives;
//   - metrics only when none arrived for the layer within metrics_stale_s (they come unasked);
//   - beat grid, cues and waveforms (probe types, not used yet): asked like metadata, but a type
//     no layer has ever answered is given up after probe_asks requests in all, so a Bridge that
//     never answers them (the capture: about 90 requests each, no answer, no error) is not
//     asked again; an error reply counts as an answer to stop asking that (layer, track).
// - A Bridge silent for offline_after_s is offline: everything restarts when it is heard again.
#pragma once

#include "link/packet.h"
#include "link/tcnet.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace psyight {

struct BridgeClientParams {
    double opt_in_every_s = 1.0;
    double offline_after_s = 5.0;
    double ask_after_s = 2.0;
    double ask_backoff = 2.0;
    double ask_max_s = 30.0;
    double metrics_stale_s = 2.0;
    int probe_asks = 3;
    bool probe = true;    // Ask for the probe types at all.
    int node_id = 0x5359; // Psyight's TCNet node ID.
};

// A datagram the client wants sent: to address:port, from its own socket.
struct BridgeSend {
    std::string address;
    int port = 0;
    std::vector<std::uint8_t> bytes;
};

// The data types the client tracks, in this order.
inline constexpr std::array<std::uint8_t, 6> kBridgeDataTypes = {
    tcnet::kDataMetrics, tcnet::kDataMetadata,      tcnet::kDataBeatGrid,
    tcnet::kDataCues,    tcnet::kDataSmallWaveform, tcnet::kDataBigWaveform};

struct BridgeDataStatus {
    std::uint8_t data_type = 0;
    long long asked = 0;    // Requests sent.
    long long answered = 0; // Answers received (unasked ones too).
    bool given_up = false;  // Never answered after probe_asks requests.
};

struct BridgeStatus {
    bool online = false; // A Bridge on this machine heard within offline_after_s.
    std::string address;
    std::string node_name;
    int listener_port = 0; // The Bridge's; 0 until known.
    bool opted_in = false; // The Bridge sends to the client.
    long long opt_ins_sent = 0;
    long long requests_sent = 0;
    long long errors = 0; // Error replies received.
    std::array<BridgeDataStatus, kBridgeDataTypes.size()> data{};
    std::int64_t heard_ns = 0;
};

class BridgeClient {
  public:
    // local_addresses: this machine's IPv4 addresses (dotted); listener_port: the client's own
    // socket's port, announced in the opt-in.
    void prepare(const std::vector<std::string> &local_addresses, int listener_port,
                 const BridgeClientParams &params = {});
    void reset();
    // A packet received (any TCNet port or the client's socket); others are ignored.
    void on_packet(const LinkPacket &packet);
    // Once a tick (every 50 ms or so): what to send now, appended to `out`.
    void tick(std::int64_t now_ns, std::vector<BridgeSend> &out);
    const BridgeStatus &status() const { return status_; }

  private:
    struct Ask {
        std::uint32_t track_id = 0; // The track the asks are for.
        bool answered = false;
        int asks = 0;
        std::int64_t next_ns = 0;
        std::int64_t answered_ns = 0; // Metrics: the last arrival.
    };
    int type_index(std::uint8_t data_type) const;
    BridgeSend packet_to(int port, std::vector<std::uint8_t> bytes) const;
    tcnet::Header header(std::int64_t now_ns);
    void go_offline();

    BridgeClientParams params_;
    std::vector<std::string> local_;
    int listener_port_ = 0;
    BridgeStatus status_;
    std::int64_t started_ns_ = -1;
    std::int64_t next_opt_in_ns_ = 0;
    int sequence_ = 0;
    std::array<std::uint32_t, tcnet::kLayers> layer_track_{}; // From the status; 0: none.
    std::array<std::array<Ask, kBridgeDataTypes.size()>, tcnet::kLayers> asks_{};
};

} // namespace psyight
