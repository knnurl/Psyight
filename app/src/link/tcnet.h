// TCNet packets of AlphaTheta's PRO DJ LINK Bridge (docs/PLAN_FOLLOW_MODE.md), from the TCNet
// specification V3.5.1B (Event Imagineering Group, "open and free to be used"; our own code) and
// three captures on the Bridge (2026-11-29: "Bridge capture" passive, "Opting in to the Bridge"
// after an opt-in). Little-endian unless stated.
//
// Every packet starts with a 24-byte management header: node ID at 0 (2 bytes), protocol version
// at 2 (major) and 3 (minor; the Bridge sends 3.5), "TCN" at 4, message type at 7, node name at 8
// (8 bytes; "BRIDGE24"), sequence at 16, node type at 17 (the Bridge 2, master; Psyight 4,
// slave), node options at 18 (2 bytes), timestamp in microseconds at 20.
//
// Measured on the Bridge (the layouts every decoder below reads):
// - Opt-in (type 2, 68 bytes, once a second, broadcast on 60000 and unicast to an opted-in
//   node's listener): node count at 24 (2 bytes), the node's listener port at 26 (2 bytes; the
//   Bridge's changes per run: 65225, 65294), uptime in s at 28 (2 bytes), vendor at 32 and device
//   at 48 (16 bytes each: "PIONEER DJ CORP", "PRODJLINK BRIDGE"), version at 64 to 66 (1.1.4).
// - Status (type 5, 300 bytes, median every 107 ms, broadcast on 60000, no opt-in needed): node
//   count at 24, listener port at 26 (as the opt-in's); per layer 1 to 8 the source player at 34
//   (layers 2 and 4 carried players 2 and 4; at the Bridge's start every layer named player 2
//   with no name, no state and no track, so a layer counts only with one of those), the state at
//   42, a track ID at 50 (4 bytes each; changed on every load, 0 while unloaded; likely the
//   rekordbox database ID [Verify]) and the device name at 172 (16 bytes each: "CDJ-3000").
//   States seen: 0, 3 playing, 4 looping, 5 paused, 6 stopped, 7 cue down, 17 before an unload,
//   perhaps the track's end [Verify 17].
// - Time (type 254, 154 bytes, about 62 a second on 60001, only to a node that opted in): per
//   layer the playhead in ms at 24 (in track time: at -0.75% pitch it advanced at 0.9925 of the
//   arrival clock; arrival jitter p5 to p95 about -9 to +7 ms), the totals at 56 (read 0 on every
//   layer: no track length from the Bridge), the beat marker at 88 (1 to 4, stepping with the
//   beat on playing layers) and the state at 96 (as the status packet's).
// - Data (type 200), unicast to the listener port, the data type at 24 and the layer (1 to 8) at
//   25:
//   - metrics (2, 122 bytes): sent unasked about every 455 ms per loaded layer once opted in;
//     the state at 27, the beat marker at 31, a signed pitch in % x 100 at 116 (2 bytes; -75 on
//     the layer the CDJ showed at -0.75%) [Verify the sign on a positive pitch], the track ID at
//     118 (as the status packet's). Its track length (32), position (36) and BPM fields read 0.
//   - metadata (4, 548 bytes): answered within 30 ms of a request: the artist at 28 and the
//     title at 284, 256 bytes each, UTF-16 big-endian (ASCII names only so far, which a
//     little-endian reading from 29 would decode the same) [Verify with a non-ASCII name].
//   - mixer data (150, 270 bytes): sent unasked about every 224 ms, nearly all zeros; not used.
//   Beat grid (8), cues (12), small waveform (16) and big waveform (32): about 90 requests each
//   got no answer and no error (licence-gated, or asked differently [Verify]).
// - Request (type 20, 26 bytes, from a node to the Bridge's listener port): the data type at 24
//   and the layer at 25.
// - Error (type 13): never received; per the specification the data type at 24, the layer at 25
//   and a code at 26 (2 bytes) [Verify].
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace psyight::tcnet {

inline constexpr int kManagementPort = 60000;
inline constexpr int kTimePort = 60001;
inline constexpr int kDataPort = 60002;
inline constexpr int kLayers = 8;
inline constexpr std::uint8_t kTypeOptIn = 2;
inline constexpr std::uint8_t kTypeOptOut = 3;
inline constexpr std::uint8_t kTypeStatus = 5;
inline constexpr std::uint8_t kTypeError = 13;
inline constexpr std::uint8_t kTypeRequest = 20;
inline constexpr std::uint8_t kTypeData = 200;
inline constexpr std::uint8_t kTypeTime = 254;
inline constexpr int kNodeTypeMaster = 2;
inline constexpr int kNodeTypeSlave = 4;

// Data types (a request's and a data packet's byte 24).
inline constexpr std::uint8_t kDataMetrics = 2;
inline constexpr std::uint8_t kDataMetadata = 4;
inline constexpr std::uint8_t kDataBeatGrid = 8;
inline constexpr std::uint8_t kDataCues = 12;
inline constexpr std::uint8_t kDataSmallWaveform = 16;
inline constexpr std::uint8_t kDataBigWaveform = 32;
inline constexpr std::uint8_t kDataMixer = 150;
const char *data_type_name(std::uint8_t data_type); // "metrics", ...; "other" otherwise.

// Layer states (the specification's values, and 17 as the Bridge sends it).
enum class LayerState : std::uint8_t {
    idle = 0,
    playing = 3,
    looping = 4,
    paused = 5,
    stopped = 6,
    cue_down = 7,
    platter_down = 8,
    fast_forward = 9,
    fast_reverse = 10,
    hold = 11,
    ended = 17, // Seen before an unload, perhaps the track's end [Verify].
};
bool advancing(LayerState state);               // Playing, looping or a platter moving forward.
const char *layer_state_name(LayerState state); // "playing", ...; "other" otherwise.

struct Header {
    int node_id = 0;
    int version_major = 3;
    int version_minor = 5;
    std::uint8_t type = 0;
    std::string node_name;
    int sequence = 0;
    int node_type = 0;
    int node_options = 0;
    std::uint32_t timestamp_us = 0;
};

struct OptIn {
    Header header;
    int node_count = 0;
    int listener_port = 0;
    int uptime_s = 0;
    std::string vendor;
    std::string device;
    std::array<std::uint8_t, 3> version{};
};

struct Status {
    Header header;
    int node_count = 0;
    int listener_port = 0;
    std::array<int, kLayers> source{}; // The player on each layer; 0: none.
    std::array<LayerState, kLayers> state{};
    std::array<std::uint32_t, kLayers> track_id{};
    std::array<std::string, kLayers> layer_name{};
};
// Whether a status layer (0 to 7) carries a player: a source 1 to 6 with a name, a state or a
// track (at the Bridge's start every layer names player 2 with none of them).
bool layer_used(const Status &status, int layer_index);

struct Time {
    Header header;
    std::array<std::uint32_t, kLayers> playhead_ms{};
    std::array<std::uint32_t, kLayers> total_ms{}; // 0 when the packet is too short to say.
    std::array<std::uint8_t, kLayers> beat_marker{};
    std::array<LayerState, kLayers> state{};
    bool has_totals = false;
    bool has_states = false;
};

struct Metrics {
    Header header;
    int layer = 0; // 1 to 8.
    LayerState state = LayerState::idle;
    int beat_marker = 0;
    double pitch = 0.0; // Fraction: -0.0075 is -0.75%.
    std::uint32_t track_id = 0;
};

struct Metadata {
    Header header;
    int layer = 0;      // 1 to 8.
    std::string artist; // UTF-8.
    std::string title;
};

// A data packet of another type (mixer data, or a type never answered so far).
struct OtherData {
    Header header;
    std::uint8_t data_type = 0;
    int layer = 0;
};

struct Request {
    Header header;
    std::uint8_t data_type = 0;
    int layer = 0; // 1 to 8.
};

struct ErrorReply {
    Header header;
    std::uint8_t data_type = 0;
    int layer = 0;
    int code = 0;
};

using Message =
    std::variant<OptIn, Status, Time, Metrics, Metadata, OtherData, Request, ErrorReply>;

std::optional<Header> decode_header(std::span<const std::uint8_t> bytes);
// Any of the messages above, by the header's type and a data packet's data type; nullopt for
// anything else (not TCNet, too short, another type).
std::optional<Message> decode(std::span<const std::uint8_t> bytes);
// A time packet, or nullopt for anything else.
std::optional<Time> decode_time(std::span<const std::uint8_t> bytes);

// Encoders build the measured layouts (each sets the header's type).
std::vector<std::uint8_t> encode_time(const Time &t);
std::vector<std::uint8_t> encode(const OptIn &m);
std::vector<std::uint8_t> encode(const Status &m);
std::vector<std::uint8_t> encode(const Metrics &m);
std::vector<std::uint8_t> encode(const Metadata &m);
std::vector<std::uint8_t> encode(const Request &m);
std::vector<std::uint8_t> encode(const ErrorReply &m);

} // namespace psyight::tcnet
