#include "link/tcnet.h"

#include <algorithm>
#include <cmath>

namespace psyight::tcnet {

namespace {

constexpr size_t kHeaderSize = 24;
// Time.
constexpr size_t kTimes = 24;
constexpr size_t kTotals = 56;
constexpr size_t kMarkers = 88;
constexpr size_t kStates = 96;
constexpr size_t kTimeSize = 104; // The Bridge sends 154 (timecodes after the states).
// Opt-in.
constexpr size_t kNodeCount = 24;
constexpr size_t kListenerPort = 26;
constexpr size_t kUptime = 28;
constexpr size_t kVendor = 32;
constexpr size_t kDevice = 48;
constexpr size_t kVersion = 64;
constexpr size_t kOptInSize = 68;
// Status.
constexpr size_t kSource = 34;
constexpr size_t kLayerState = 42;
constexpr size_t kTrackId = 50;
constexpr size_t kLayerName = 172;
constexpr size_t kLayerNameBytes = 16;
constexpr size_t kStatusSize = 300;
// Data.
constexpr size_t kDataType = 24;
constexpr size_t kDataLayer = 25;
constexpr size_t kMetricsState = 27;
constexpr size_t kMetricsBeat = 31;
constexpr size_t kMetricsPitch = 116;
constexpr size_t kMetricsTrackId = 118;
constexpr size_t kMetricsSize = 122;
constexpr size_t kArtist = 28;
constexpr size_t kTitle = 284;
constexpr size_t kTextBytes = 256;
constexpr size_t kMetadataSize = 548;
constexpr size_t kRequestSize = 26;
constexpr size_t kErrorCode = 26;
constexpr size_t kErrorSize = 30;

std::uint32_t le32(std::span<const std::uint8_t> b, size_t at) {
    return std::uint32_t{b[at]} | (std::uint32_t{b[at + 1]} << 8) |
           (std::uint32_t{b[at + 2]} << 16) | (std::uint32_t{b[at + 3]} << 24);
}

int le16(std::span<const std::uint8_t> b, size_t at) { return b[at] | (b[at + 1] << 8); }

void put32(std::vector<std::uint8_t> &b, size_t at, std::uint32_t v) {
    for (size_t i = 0; i < 4; ++i) {
        b[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
    }
}

void put16(std::vector<std::uint8_t> &b, size_t at, int v) {
    b[at] = static_cast<std::uint8_t>(v);
    b[at + 1] = static_cast<std::uint8_t>(v >> 8);
}

std::string ascii(std::span<const std::uint8_t> b, size_t at, size_t bytes) {
    std::string s;
    for (size_t i = at; i < at + bytes && i < b.size() && b[i] != 0; ++i) {
        s.push_back(static_cast<char>(b[i]));
    }
    return s;
}

void put_ascii(std::vector<std::uint8_t> &b, size_t at, size_t bytes, const std::string &s) {
    for (size_t i = 0; i < bytes && i < s.size(); ++i) {
        b[at + i] = static_cast<std::uint8_t>(s[i]);
    }
}

void append_utf8(std::string &out, std::uint32_t c) {
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out.push_back(static_cast<char>(0xc0 | (c >> 6)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xe0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (c >> 18)));
        out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    }
}

// UTF-16 big-endian, ended by a 0 unit, as UTF-8 (an unpaired surrogate becomes U+FFFD).
std::string utf16be(std::span<const std::uint8_t> b, size_t at, size_t bytes) {
    std::string out;
    for (size_t i = at; i + 1 < at + bytes && i + 1 < b.size(); i += 2) {
        std::uint32_t c = (std::uint32_t{b[i]} << 8) | b[i + 1];
        if (c == 0) {
            break;
        }
        if (c >= 0xd800 && c < 0xdc00 && i + 3 < at + bytes && i + 3 < b.size()) {
            const std::uint32_t low = (std::uint32_t{b[i + 2]} << 8) | b[i + 3];
            if (low >= 0xdc00 && low < 0xe000) {
                c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                i += 2;
            } else {
                c = 0xfffd;
            }
        } else if (c >= 0xd800 && c < 0xe000) {
            c = 0xfffd;
        }
        append_utf8(out, c);
    }
    return out;
}

// UTF-8 into UTF-16 big-endian, at most `bytes` bytes with a 0 unit kept at the end.
void put_utf16be(std::vector<std::uint8_t> &b, size_t at, size_t bytes, const std::string &s) {
    std::vector<std::uint16_t> units;
    for (size_t i = 0; i < s.size();) {
        const auto c0 = static_cast<std::uint8_t>(s[i]);
        std::uint32_t c = 0xfffd;
        size_t n = 1;
        if (c0 < 0x80) {
            c = c0;
        } else if ((c0 >> 5) == 6 && i + 1 < s.size()) {
            c = ((c0 & 0x1fu) << 6) | (static_cast<std::uint8_t>(s[i + 1]) & 0x3fu);
            n = 2;
        } else if ((c0 >> 4) == 14 && i + 2 < s.size()) {
            c = ((c0 & 0x0fu) << 12) | ((static_cast<std::uint8_t>(s[i + 1]) & 0x3fu) << 6) |
                (static_cast<std::uint8_t>(s[i + 2]) & 0x3fu);
            n = 3;
        } else if ((c0 >> 3) == 30 && i + 3 < s.size()) {
            c = ((c0 & 0x07u) << 18) | ((static_cast<std::uint8_t>(s[i + 1]) & 0x3fu) << 12) |
                ((static_cast<std::uint8_t>(s[i + 2]) & 0x3fu) << 6) |
                (static_cast<std::uint8_t>(s[i + 3]) & 0x3fu);
            n = 4;
        }
        i += n;
        if (c >= 0x10000) {
            c -= 0x10000;
            units.push_back(static_cast<std::uint16_t>(0xd800 + (c >> 10)));
            units.push_back(static_cast<std::uint16_t>(0xdc00 + (c & 0x3ff)));
        } else {
            units.push_back(static_cast<std::uint16_t>(c));
        }
    }
    for (size_t k = 0; k < units.size() && 2 * k + 2 < bytes; ++k) {
        b[at + 2 * k] = static_cast<std::uint8_t>(units[k] >> 8);
        b[at + 2 * k + 1] = static_cast<std::uint8_t>(units[k]);
    }
}

std::vector<std::uint8_t> with_header(const Header &h, std::uint8_t type, size_t size) {
    std::vector<std::uint8_t> b(size, 0);
    put16(b, 0, h.node_id);
    b[2] = static_cast<std::uint8_t>(h.version_major);
    b[3] = static_cast<std::uint8_t>(h.version_minor);
    b[4] = 'T';
    b[5] = 'C';
    b[6] = 'N';
    b[7] = type;
    put_ascii(b, 8, 8, h.node_name);
    b[16] = static_cast<std::uint8_t>(h.sequence);
    b[17] = static_cast<std::uint8_t>(h.node_type);
    put16(b, 18, h.node_options);
    put32(b, 20, h.timestamp_us);
    return b;
}

} // namespace

const char *data_type_name(std::uint8_t data_type) {
    switch (data_type) {
    case kDataMetrics:
        return "metrics";
    case kDataMetadata:
        return "metadata";
    case kDataBeatGrid:
        return "beat grid";
    case kDataCues:
        return "cues";
    case kDataSmallWaveform:
        return "small waveform";
    case kDataBigWaveform:
        return "big waveform";
    case kDataMixer:
        return "mixer data";
    default:
        return "other";
    }
}

bool advancing(LayerState state) {
    return state == LayerState::playing || state == LayerState::looping ||
           state == LayerState::fast_forward;
}

const char *layer_state_name(LayerState state) {
    switch (state) {
    case LayerState::idle:
        return "idle";
    case LayerState::playing:
        return "playing";
    case LayerState::looping:
        return "looping";
    case LayerState::paused:
        return "paused";
    case LayerState::stopped:
        return "stopped";
    case LayerState::cue_down:
        return "cue";
    case LayerState::platter_down:
        return "platter down";
    case LayerState::fast_forward:
        return "fast forward";
    case LayerState::fast_reverse:
        return "fast reverse";
    case LayerState::hold:
        return "hold";
    case LayerState::ended:
        return "ended";
    }
    return "other";
}

bool layer_used(const Status &s, int l) {
    const auto i = static_cast<size_t>(l);
    return s.source[i] >= 1 && s.source[i] <= 6 &&
           (!s.layer_name[i].empty() || s.state[i] != LayerState::idle || s.track_id[i] != 0);
}

std::optional<Header> decode_header(std::span<const std::uint8_t> b) {
    if (b.size() < kHeaderSize || b[4] != 'T' || b[5] != 'C' || b[6] != 'N') {
        return std::nullopt;
    }
    Header h;
    h.node_id = le16(b, 0);
    h.version_major = b[2];
    h.version_minor = b[3];
    h.type = b[7];
    h.node_name = ascii(b, 8, 8);
    h.sequence = b[16];
    h.node_type = b[17];
    h.node_options = le16(b, 18);
    h.timestamp_us = le32(b, 20);
    return h;
}

std::optional<Time> decode_time(std::span<const std::uint8_t> b) {
    const std::optional<Header> h = decode_header(b);
    if (!h || h->type != kTypeTime || b.size() < kTotals) {
        return std::nullopt;
    }
    Time t;
    t.header = *h;
    for (size_t l = 0; l < kLayers; ++l) {
        t.playhead_ms[l] = le32(b, kTimes + 4 * l);
    }
    if (b.size() >= kMarkers) {
        t.has_totals = true;
        for (size_t l = 0; l < kLayers; ++l) {
            t.total_ms[l] = le32(b, kTotals + 4 * l);
        }
    }
    if (b.size() >= kTimeSize) {
        t.has_states = true;
        for (size_t l = 0; l < kLayers; ++l) {
            t.beat_marker[l] = b[kMarkers + l];
            t.state[l] = static_cast<LayerState>(b[kStates + l]);
        }
    }
    return t;
}

std::optional<Message> decode(std::span<const std::uint8_t> b) {
    const std::optional<Header> h = decode_header(b);
    if (!h) {
        return std::nullopt;
    }
    switch (h->type) {
    case kTypeTime:
        if (std::optional<Time> t = decode_time(b)) {
            return *t;
        }
        return std::nullopt;
    case kTypeOptIn: {
        if (b.size() < kOptInSize) {
            return std::nullopt;
        }
        OptIn m;
        m.header = *h;
        m.node_count = le16(b, kNodeCount);
        m.listener_port = le16(b, kListenerPort);
        m.uptime_s = le16(b, kUptime);
        m.vendor = ascii(b, kVendor, 16);
        m.device = ascii(b, kDevice, 16);
        m.version = {b[kVersion], b[kVersion + 1], b[kVersion + 2]};
        return m;
    }
    case kTypeStatus: {
        if (b.size() < kStatusSize) {
            return std::nullopt;
        }
        Status m;
        m.header = *h;
        m.node_count = le16(b, kNodeCount);
        m.listener_port = le16(b, kListenerPort);
        for (size_t l = 0; l < kLayers; ++l) {
            m.source[l] = b[kSource + l];
            m.state[l] = static_cast<LayerState>(b[kLayerState + l]);
            m.track_id[l] = le32(b, kTrackId + 4 * l);
            m.layer_name[l] = ascii(b, kLayerName + kLayerNameBytes * l, kLayerNameBytes);
        }
        return m;
    }
    case kTypeRequest: {
        if (b.size() < kRequestSize) {
            return std::nullopt;
        }
        return Request{*h, b[kDataType], b[kDataLayer]};
    }
    case kTypeError: {
        if (b.size() < kErrorSize) {
            return std::nullopt;
        }
        return ErrorReply{*h, b[kDataType], b[kDataLayer], le16(b, kErrorCode)};
    }
    case kTypeData: {
        if (b.size() < kDataLayer + 1) {
            return std::nullopt;
        }
        const std::uint8_t type = b[kDataType];
        const int layer = b[kDataLayer];
        if (type == kDataMetrics && b.size() >= kMetricsSize) {
            Metrics m;
            m.header = *h;
            m.layer = layer;
            m.state = static_cast<LayerState>(b[kMetricsState]);
            m.beat_marker = b[kMetricsBeat];
            m.pitch = static_cast<std::int16_t>(le16(b, kMetricsPitch)) / 10000.0;
            m.track_id = le32(b, kMetricsTrackId);
            return m;
        }
        if (type == kDataMetadata && b.size() >= kMetadataSize) {
            Metadata m;
            m.header = *h;
            m.layer = layer;
            m.artist = utf16be(b, kArtist, kTextBytes);
            m.title = utf16be(b, kTitle, kTextBytes);
            return m;
        }
        return OtherData{*h, type, layer};
    }
    default:
        return std::nullopt;
    }
}

std::vector<std::uint8_t> encode_time(const Time &t) {
    std::vector<std::uint8_t> b = with_header(t.header, kTypeTime, kTimeSize);
    for (size_t l = 0; l < kLayers; ++l) {
        put32(b, kTimes + 4 * l, t.playhead_ms[l]);
        put32(b, kTotals + 4 * l, t.total_ms[l]);
        b[kMarkers + l] = t.beat_marker[l];
        b[kStates + l] = static_cast<std::uint8_t>(t.state[l]);
    }
    return b;
}

std::vector<std::uint8_t> encode(const OptIn &m) {
    std::vector<std::uint8_t> b = with_header(m.header, kTypeOptIn, kOptInSize);
    put16(b, kNodeCount, m.node_count);
    put16(b, kListenerPort, m.listener_port);
    put16(b, kUptime, m.uptime_s);
    put_ascii(b, kVendor, 16, m.vendor);
    put_ascii(b, kDevice, 16, m.device);
    for (size_t i = 0; i < 3; ++i) {
        b[kVersion + i] = m.version[i];
    }
    return b;
}

std::vector<std::uint8_t> encode(const Status &m) {
    std::vector<std::uint8_t> b = with_header(m.header, kTypeStatus, kStatusSize);
    put16(b, kNodeCount, m.node_count);
    put16(b, kListenerPort, m.listener_port);
    for (size_t l = 0; l < kLayers; ++l) {
        b[kSource + l] = static_cast<std::uint8_t>(m.source[l]);
        b[kLayerState + l] = static_cast<std::uint8_t>(m.state[l]);
        put32(b, kTrackId + 4 * l, m.track_id[l]);
        put_ascii(b, kLayerName + kLayerNameBytes * l, kLayerNameBytes, m.layer_name[l]);
    }
    return b;
}

std::vector<std::uint8_t> encode(const Metrics &m) {
    std::vector<std::uint8_t> b = with_header(m.header, kTypeData, kMetricsSize);
    b[kDataType] = kDataMetrics;
    b[kDataLayer] = static_cast<std::uint8_t>(m.layer);
    b[kMetricsState] = static_cast<std::uint8_t>(m.state);
    b[kMetricsBeat] = static_cast<std::uint8_t>(m.beat_marker);
    put16(b, kMetricsPitch, static_cast<std::int16_t>(std::lround(m.pitch * 10000.0)));
    put32(b, kMetricsTrackId, m.track_id);
    return b;
}

std::vector<std::uint8_t> encode(const Metadata &m) {
    std::vector<std::uint8_t> b = with_header(m.header, kTypeData, kMetadataSize);
    b[kDataType] = kDataMetadata;
    b[kDataLayer] = static_cast<std::uint8_t>(m.layer);
    put_utf16be(b, kArtist, kTextBytes, m.artist);
    put_utf16be(b, kTitle, kTextBytes, m.title);
    return b;
}

std::vector<std::uint8_t> encode(const Request &m) {
    std::vector<std::uint8_t> b = with_header(m.header, kTypeRequest, kRequestSize);
    b[kDataType] = m.data_type;
    b[kDataLayer] = static_cast<std::uint8_t>(m.layer);
    return b;
}

std::vector<std::uint8_t> encode(const ErrorReply &m) {
    std::vector<std::uint8_t> b = with_header(m.header, kTypeError, kErrorSize);
    b[kDataType] = m.data_type;
    b[kDataLayer] = static_cast<std::uint8_t>(m.layer);
    put16(b, kErrorCode, m.code);
    return b;
}

} // namespace psyight::tcnet
