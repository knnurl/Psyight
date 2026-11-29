// Follow mode with the PRO DJ LINK Bridge (docs/PLAN_FOLLOW_MODE.md "Opting in to the Bridge"):
// the TCNet decoders at the offsets measured on the Bridge, the decks they fill, and the Bridge
// client's cadence. Packets are built byte by byte at the documented offsets where a layout is
// claimed, not only through the encoders. The last cases replay the private captures in
// data/djlink when they exist (PSYIGHT_DATA_DIR, else the repository's data folder), and pass
// without them.

#include "link/bridge_client.h"
#include "link/decks.h"
#include "link/follow.h"
#include "link/packet.h"
#include "link/prodjlink.h"
#include "link/tcnet.h"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <variant>
#include <vector>

using namespace psyight;

namespace {

constexpr std::int64_t kMs = 1'000'000;
constexpr const char *kBridgeAddress = "169.254.192.157";

std::vector<std::uint8_t> tcn(size_t size, std::uint8_t type, const char *name = "BRIDGE24") {
    std::vector<std::uint8_t> b(size, 0);
    b[0] = 0xf1;
    b[1] = 0xfe;
    b[2] = 3;
    b[3] = 5;
    b[4] = 'T';
    b[5] = 'C';
    b[6] = 'N';
    b[7] = type;
    for (size_t i = 0; name[i] != 0 && i < 8; ++i) {
        b[8 + i] = static_cast<std::uint8_t>(name[i]);
    }
    b[17] = tcnet::kNodeTypeMaster;
    return b;
}

void put_le(std::vector<std::uint8_t> &b, size_t at, std::uint32_t v, size_t bytes) {
    for (size_t i = 0; i < bytes; ++i) {
        b[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
    }
}

void put_text(std::vector<std::uint8_t> &b, size_t at, const char *s) {
    for (size_t i = 0; s[i] != 0; ++i) {
        b[at + i] = static_cast<std::uint8_t>(s[i]);
    }
}

LinkPacket packet(int port, std::vector<std::uint8_t> bytes, std::int64_t t_ns,
                  const char *src = kBridgeAddress) {
    LinkPacket p;
    p.t_ns = t_ns;
    p.port = port;
    p.src = src;
    p.bytes = std::move(bytes);
    return p;
}

// A status as the Bridge sent it: players on layers 2 and 4.
tcnet::Status bridge_status(std::uint32_t track2, std::uint32_t track4,
                            tcnet::LayerState state2 = tcnet::LayerState::playing,
                            tcnet::LayerState state4 = tcnet::LayerState::paused) {
    tcnet::Status s;
    s.header.node_name = "BRIDGE24";
    s.header.node_type = tcnet::kNodeTypeMaster;
    s.node_count = 2;
    s.listener_port = 65294;
    s.source[1] = 2;
    s.source[3] = 4;
    s.state[1] = state2;
    s.state[3] = state4;
    s.track_id[1] = track2;
    s.track_id[3] = track4;
    s.layer_name[1] = "CDJ-3000";
    s.layer_name[3] = "CDJ-3000";
    return s;
}

} // namespace

TEST_CASE("tcnet: status, opt-in and data packets at the offsets measured on the Bridge") {
    using namespace tcnet;
    // Status: layer 2 carries player 2 playing track 468, layer 4 player 4 looping track 272.
    std::vector<std::uint8_t> s = tcn(300, kTypeStatus);
    put_le(s, 24, 2, 2);
    put_le(s, 26, 65294, 2);
    s[35] = 2;
    s[37] = 4;
    s[43] = 3;
    s[45] = 4;
    put_le(s, 54, 468, 4);
    put_le(s, 62, 272, 4);
    put_text(s, 188, "CDJ-3000");
    put_text(s, 220, "CDJ-3000");
    const std::optional<Message> status = decode(s);
    REQUIRE(status.has_value());
    const Status &st = std::get<Status>(*status);
    CHECK(st.header.node_name == "BRIDGE24");
    CHECK(st.header.node_type == kNodeTypeMaster);
    CHECK(st.listener_port == 65294);
    CHECK(st.source[1] == 2);
    CHECK(st.source[3] == 4);
    CHECK(st.state[1] == LayerState::playing);
    CHECK(st.state[3] == LayerState::looping);
    CHECK(st.track_id[1] == 468);
    CHECK(st.track_id[3] == 272);
    CHECK(st.layer_name[3] == "CDJ-3000");
    CHECK(layer_used(st, 1));
    CHECK_FALSE(layer_used(st, 0));
    CHECK(encode(st) == s);

    // At the Bridge's start every layer named player 2, with no name, state or track: unused.
    std::vector<std::uint8_t> start = tcn(300, kTypeStatus);
    for (size_t l = 0; l < 8; ++l) {
        start[34 + l] = 2;
    }
    const Status st0 = std::get<Status>(*decode(start));
    for (int l = 0; l < kLayers; ++l) {
        CHECK_FALSE(layer_used(st0, l));
    }

    // Opt-in: the listener port at 26, vendor and device names.
    std::vector<std::uint8_t> o = tcn(68, kTypeOptIn);
    put_le(o, 24, 2, 2);
    put_le(o, 26, 65225, 2);
    put_le(o, 28, 150, 2);
    put_text(o, 32, "PIONEER DJ CORP");
    put_text(o, 48, "PRODJLINK BRIDGE");
    o[64] = 1;
    o[65] = 1;
    o[66] = 4;
    const OptIn oi = std::get<OptIn>(*decode(o));
    CHECK(oi.listener_port == 65225);
    CHECK(oi.uptime_s == 150);
    CHECK(oi.vendor == "PIONEER DJ CORP");
    CHECK(oi.device == "PRODJLINK BRIDGE");
    CHECK(oi.version == std::array<std::uint8_t, 3>{1, 1, 4});
    CHECK(encode(oi) == o);

    // Metrics for layer 4: looping, beat 3, pitch -0.75% (-75 at 116), track 272 at 118.
    std::vector<std::uint8_t> m = tcn(122, kTypeData);
    m[24] = kDataMetrics;
    m[25] = 4;
    m[27] = 4;
    m[31] = 3;
    put_le(m, 116, static_cast<std::uint16_t>(-75), 2);
    put_le(m, 118, 272, 4);
    const Metrics mx = std::get<Metrics>(*decode(m));
    CHECK(mx.layer == 4);
    CHECK(mx.state == LayerState::looping);
    CHECK(mx.beat_marker == 3);
    CHECK(mx.pitch == doctest::Approx(-0.0075));
    CHECK(mx.track_id == 272);
    CHECK(encode(mx) == m);

    // Metadata: UTF-16 big-endian artist at 28 and title at 284.
    std::vector<std::uint8_t> md = tcn(548, kTypeData);
    md[24] = kDataMetadata;
    md[25] = 2;
    const char *artist = "Drunken Kong";
    const char *title = "Pulse";
    for (size_t i = 0; artist[i] != 0; ++i) {
        md[28 + 2 * i + 1] = static_cast<std::uint8_t>(artist[i]);
    }
    for (size_t i = 0; title[i] != 0; ++i) {
        md[284 + 2 * i + 1] = static_cast<std::uint8_t>(title[i]);
    }
    const Metadata mt = std::get<Metadata>(*decode(md));
    CHECK(mt.layer == 2);
    CHECK(mt.artist == "Drunken Kong");
    CHECK(mt.title == "Pulse");
    CHECK(encode(mt) == md);
    // Non-ASCII names round trip (UTF-8 in, UTF-16 on the wire, a surrogate pair included).
    Metadata accents{
        {}, 1, "Ã„\xc3\xa7id \xe2\x80\x94 \xf0\x9f\x8e\xb5", "Superstition (Azid Mix)"};
    const Metadata back = std::get<Metadata>(*decode(encode(accents)));
    CHECK(back.artist == accents.artist);
    CHECK(back.title == accents.title);

    // Mixer data and unknown data types are recognised, not decoded.
    std::vector<std::uint8_t> mixer = tcn(270, kTypeData);
    mixer[24] = kDataMixer;
    CHECK(std::get<OtherData>(*decode(mixer)).data_type == kDataMixer);

    // Request: data type at 24, layer at 25, 26 bytes (as tcnet_probe.py sends it).
    const Request r{{}, kDataMetadata, 4};
    const std::vector<std::uint8_t> rb = encode(r);
    REQUIRE(rb.size() == 26);
    CHECK(rb[7] == kTypeRequest);
    CHECK(rb[24] == kDataMetadata);
    CHECK(rb[25] == 4);
    CHECK(std::get<Request>(*decode(rb)).layer == 4);
    const ErrorReply e{{}, kDataBeatGrid, 2, 404};
    CHECK(std::get<ErrorReply>(*decode(encode(e))).code == 404);

    // Too short, or not TCNet: nothing.
    CHECK_FALSE(decode(std::vector<std::uint8_t>(s.begin(), s.begin() + 200)).has_value());
    s[5] = 'X';
    CHECK_FALSE(decode(s).has_value());
    // A Bridge-sized (154-byte) time packet: beat markers at 88, states at 96.
    std::vector<std::uint8_t> t = tcn(154, kTypeTime);
    put_le(t, 28, 241314, 4);
    t[89] = 2;
    t[97] = 3;
    const Time tm = std::get<Time>(*decode(t));
    CHECK(tm.playhead_ms[1] == 241314);
    CHECK(tm.beat_marker[1] == 2);
    CHECK(tm.state[1] == LayerState::playing);
    CHECK(tm.total_ms[1] == 0);
}

TEST_CASE("link log: lines Psyight sent and the client's own socket, as tcnet_probe.py logs") {
    const char *out = R"({"t_ns": 8419486156400, "dir": "out", "port": 60000, )"
                      R"("dst": "169.254.192.157", "hex": "c99b030554434e02"})";
    const Result<LinkPacket> p = parse_link_packet_line(out);
    REQUIRE(p.ok());
    CHECK(p.value().sent);
    CHECK(p.value().port == 60000);
    CHECK(p.value().src == "169.254.192.157");
    const char *in = R"({"t_ns": 8419524705900, "dir": "in", "port": "listener", )"
                     R"("src": "169.254.192.157", "hex": "f1fe"})";
    const Result<LinkPacket> q = parse_link_packet_line(in);
    REQUIRE(q.ok());
    CHECK_FALSE(q.value().sent);
    CHECK(q.value().port == kListenerPort);
    for (const LinkPacket &x : {p.value(), q.value()}) {
        const Result<LinkPacket> again = parse_link_packet_line(link_packet_line(x));
        REQUIRE(again.ok());
        CHECK(again.value() == x);
    }
    CHECK_FALSE(parse_link_packet_line(R"({"t_ns":1,"port":"other","hex":""})").ok());
}

TEST_CASE("decks: the Bridge's status names each layer's player; tracks, titles, states") {
    DeckSet decks;
    std::int64_t t = 1000 * kMs;
    // The Bridge starting: every layer names player 2, unused. No deck.
    std::vector<std::uint8_t> start = tcn(300, tcnet::kTypeStatus);
    for (size_t l = 0; l < 8; ++l) {
        start[34 + l] = 2;
    }
    decks.apply(packet(tcnet::kManagementPort, start, t));
    for (const DeckState &d : decks.decks()) {
        CHECK_FALSE(d.present);
    }
    // Layer 2: player 3 (a layer is not a player number); layer 4: player 1.
    tcnet::Status s = bridge_status(468, 305);
    s.source[1] = 3;
    s.source[3] = 1;
    REQUIRE(decks.apply(packet(tcnet::kManagementPort, tcnet::encode(s), t)));
    CHECK(decks.layer_player(2) == 3);
    CHECK(decks.layer_player(4) == 1);
    CHECK(decks.layer_player(1) == 0);
    const DeckState &p3 = *decks.deck(3);
    CHECK(p3.present);
    CHECK(p3.layer == 2);
    CHECK(p3.playing);
    CHECK(p3.state_known);
    CHECK(std::string(deck_state_name(p3)) == "playing");
    CHECK(p3.track_id == 468);
    CHECK(p3.track_changes == 1);
    CHECK_FALSE(decks.deck(1)->playing); // Paused.
    CHECK(std::string(deck_state_name(*decks.deck(1))) == "paused");
    CHECK_FALSE(decks.deck(2)->present);

    // Time: layer 2's playhead lands on player 3; the Bridge's zero totals leave the length
    // unknown.
    tcnet::Time tm;
    tm.header.node_name = "BRIDGE24";
    tm.playhead_ms[1] = 241314;
    tm.state[1] = tcnet::LayerState::playing;
    tm.state[3] = tcnet::LayerState::paused;
    t += 16 * kMs;
    decks.apply(packet(tcnet::kTimePort, tcnet::encode_time(tm), t));
    CHECK(decks.deck(3)->has_position);
    CHECK(decks.deck(3)->playhead_ms == 241314.0);
    CHECK(decks.deck(3)->track_length_s == 0.0);
    CHECK_FALSE(decks.deck(2)->present);

    // Metrics: the pitch; metadata: the title and artist, to the player via the layer.
    tcnet::Metrics mx;
    mx.header.node_name = "BRIDGE24";
    mx.layer = 2;
    mx.pitch = -0.0075;
    mx.track_id = 468;
    decks.apply(packet(kListenerPort, tcnet::encode(mx), t));
    CHECK(decks.deck(3)->pitch == doctest::Approx(-0.0075));
    CHECK(deck_position_ms(*decks.deck(3), t + 1000 * kMs) == doctest::Approx(241314.0 + 992.5));
    tcnet::Metadata md{{}, 2, "Drunken Kong", "Pulse"};
    md.header.node_name = "BRIDGE24";
    decks.apply(packet(kListenerPort, tcnet::encode(md), t));
    CHECK(decks.deck(3)->title == "Pulse");
    CHECK(decks.deck(3)->artist == "Drunken Kong");
    CHECK(decks.deck(3)->metadata_track_id == 468);

    // A new track on layer 2: 0 while unloading (not a track), then 265: one new track, the
    // title cleared until its metadata comes.
    s.track_id[1] = 0;
    decks.apply(packet(tcnet::kManagementPort, tcnet::encode(s), t += 100 * kMs));
    CHECK(decks.deck(3)->track_changes == 1);
    s.track_id[1] = 265;
    s.state[1] = tcnet::LayerState::cue_down;
    decks.apply(packet(tcnet::kManagementPort, tcnet::encode(s), t += 100 * kMs));
    CHECK(decks.deck(3)->track_changes == 2);
    CHECK(decks.deck(3)->track_id == 265);
    CHECK(decks.deck(3)->title.empty());
    CHECK_FALSE(decks.deck(3)->playing);
    CHECK(std::string(deck_state_name(*decks.deck(3))) == "cue");

    // Pro DJ Link beats fill the same deck (player 3), and do not override the TCNet state.
    const prodjlink::Beat beat{"CDJ-3000", 3, 145.0, 0.02, 2, 400, 1200};
    decks.apply(packet(prodjlink::kBeatPort, prodjlink::encode(beat), t += 10 * kMs));
    CHECK(decks.deck(3)->track_bpm == 145.0);
    CHECK(decks.deck(3)->beat_in_bar == 2);
    CHECK_FALSE(decks.deck(3)->playing);
    CHECK(decks.deck(3)->track_id == 265);
    // A keep-alive from "NXS-GW" number 25 is no deck.
    const prodjlink::KeepAlive gw{"NXS-GW", 25, {169, 254, 1, 9}};
    CHECK(decks.apply(packet(prodjlink::kAnnouncePort, prodjlink::encode(gw), t)));
    for (const DeckState &d : decks.decks()) {
        CHECK(d.name != "NXS-GW");
    }
    // Psyight's own packets: neither a sent one nor its opt-in looped back is applied.
    LinkPacket sent = packet(tcnet::kManagementPort, tcnet::encode(s), t);
    sent.sent = true;
    CHECK_FALSE(decks.apply(sent));
    tcnet::Status own = bridge_status(1, 2);
    own.header.node_name = kTcnetNodeName;
    CHECK_FALSE(decks.apply(packet(tcnet::kManagementPort, tcnet::encode(own), t)));
    CHECK(decks.deck(3)->track_id == 265);
}

TEST_CASE("follow: a new track ID on the lead is a new generation, without positions") {
    DeckSet decks;
    FollowEngine follow;
    follow.prepare();
    std::int64_t t = 1000 * kMs;
    const auto step = [&](const tcnet::Status &s) {
        decks.apply(packet(tcnet::kManagementPort, tcnet::encode(s), t));
        FollowInput in;
        in.now_ns = t;
        in.decks = &decks.decks();
        const FollowState st = follow.update(in);
        t += 107 * kMs;
        return st;
    };
    FollowState st =
        step(bridge_status(468, 305, tcnet::LayerState::playing, tcnet::LayerState::stopped));
    CHECK(st.lead == 2);
    const long long generation = st.generation;
    st = step(bridge_status(468, 305, tcnet::LayerState::playing, tcnet::LayerState::stopped));
    CHECK(st.generation == generation);
    st = step(bridge_status(265, 305, tcnet::LayerState::playing, tcnet::LayerState::stopped));
    CHECK(st.lead == 2);
    CHECK(st.generation == generation + 1);
    // A new track on the other deck is not the lead's.
    st = step(bridge_status(265, 272, tcnet::LayerState::playing, tcnet::LayerState::stopped));
    CHECK(st.generation == generation + 1);
}

namespace {

struct ClientRun {
    BridgeClient client;
    std::vector<BridgeSend> sent;
    std::int64_t t = 0;

    explicit ClientRun(const BridgeClientParams &params = {}) {
        client.prepare({kBridgeAddress, "127.0.0.1"}, 50123, params);
    }
    void receive(int port, std::vector<std::uint8_t> bytes, const char *src = kBridgeAddress) {
        client.on_packet(packet(port, std::move(bytes), t, src));
    }
    // Ticks every 50 ms for `ms`; returns what was sent in that time.
    std::vector<BridgeSend> run(int ms) {
        std::vector<BridgeSend> out;
        for (int k = 0; k < ms / 50; ++k) {
            client.tick(t, out);
            t += 50 * kMs;
        }
        sent.insert(sent.end(), out.begin(), out.end());
        return out;
    }
};

int count(const std::vector<BridgeSend> &sent, std::uint8_t type, int data_type = -1,
          int layer = -1) {
    int n = 0;
    for (const BridgeSend &s : sent) {
        if (s.bytes.size() > 25 && s.bytes[7] == type &&
            (data_type < 0 || s.bytes[24] == data_type) && (layer < 0 || s.bytes[25] == layer)) {
            ++n;
        }
    }
    return n;
}

tcnet::OptIn bridge_opt_in(int listener_port = 65294) {
    tcnet::OptIn o;
    o.header.node_name = "BRIDGE24";
    o.header.node_type = tcnet::kNodeTypeMaster;
    o.listener_port = listener_port;
    o.device = "PRODJLINK BRIDGE";
    return o;
}

} // namespace

TEST_CASE("bridge client: sends nothing without a Bridge on this machine") {
    ClientRun r;
    CHECK(r.run(3000).empty());
    // A Bridge on another machine (the booth network): never addressed.
    r.receive(tcnet::kManagementPort, tcnet::encode(bridge_opt_in()), "169.254.7.7");
    r.receive(tcnet::kManagementPort, tcnet::encode(bridge_status(468, 0)), "169.254.7.7");
    CHECK(r.run(3000).empty());
    CHECK_FALSE(r.client.status().online);
    // A slave node on this machine (another program) is not a Bridge either.
    tcnet::OptIn other = bridge_opt_in();
    other.header.node_type = tcnet::kNodeTypeSlave;
    r.receive(tcnet::kManagementPort, tcnet::encode(other));
    CHECK(r.run(3000).empty());
}

TEST_CASE("bridge client: opt-in once a second, requests once opted in, give up on silence") {
    ClientRun r;
    r.receive(tcnet::kManagementPort, tcnet::encode(bridge_opt_in()));
    r.receive(tcnet::kManagementPort, tcnet::encode(bridge_status(468, 272)));
    // Heard, not yet answered: opt-ins only, each to the Bridge's address, port 60000.
    std::vector<BridgeSend> out = r.run(2000);
    CHECK(count(out, tcnet::kTypeOptIn) == 2);
    CHECK(count(out, tcnet::kTypeRequest) == 0);
    for (const BridgeSend &s : out) {
        CHECK(s.address == kBridgeAddress);
        CHECK(s.port == tcnet::kManagementPort);
        const tcnet::OptIn o = std::get<tcnet::OptIn>(*tcnet::decode(s.bytes));
        CHECK(o.header.node_name == kTcnetNodeName);
        CHECK(o.header.node_type == tcnet::kNodeTypeSlave);
        CHECK(o.listener_port == 50123);
    }
    CHECK(r.client.status().online);
    CHECK(r.client.status().listener_port == 65294);
    CHECK_FALSE(r.client.status().opted_in);

    // The Bridge answers the opt-in with time packets: requests begin, to its listener port.
    tcnet::Time tm;
    tm.header.node_name = "BRIDGE24";
    r.receive(tcnet::kTimePort, tcnet::encode_time(tm));
    CHECK(r.client.status().opted_in);
    out = r.run(100);
    CHECK(count(out, tcnet::kTypeRequest, tcnet::kDataMetadata, 2) == 1);
    CHECK(count(out, tcnet::kTypeRequest, tcnet::kDataMetadata, 4) == 1);
    CHECK(count(out, tcnet::kTypeRequest, tcnet::kDataMetrics) == 0); // They come unasked.
    for (const BridgeSend &s : out) {
        if (s.bytes[7] == tcnet::kTypeRequest) {
            CHECK(s.port == 65294);
            CHECK(s.address == kBridgeAddress);
        }
    }
    // Layer 2's metadata answers; layer 4's does not: asked again after 2 s, then 4 s, 8 s.
    r.receive(kListenerPort, tcnet::encode(tcnet::Metadata{{}, 2, "Drunken Kong", "Pulse"}));
    tcnet::Metrics mx;
    mx.layer = 2;
    mx.track_id = 468;
    for (int k = 0; k < 34; ++k) { // Metrics for layer 2 keep coming; none for layer 4.
        r.receive(kListenerPort, tcnet::encode(mx));
        out = r.run(450);
    }
    CHECK(count(r.sent, tcnet::kTypeRequest, tcnet::kDataMetadata, 2) == 1);
    CHECK(count(r.sent, tcnet::kTypeRequest, tcnet::kDataMetadata, 4) == 4); // 0, 2, 6, 14 s.
    CHECK(count(r.sent, tcnet::kTypeRequest, tcnet::kDataMetrics, 2) == 0);
    CHECK(count(r.sent, tcnet::kTypeRequest, tcnet::kDataMetrics, 4) >= 1); // Late: asked.
    // Probe types never answered: three requests each in all, then given up.
    for (const std::uint8_t type : {tcnet::kDataBeatGrid, tcnet::kDataCues,
                                    tcnet::kDataSmallWaveform, tcnet::kDataBigWaveform}) {
        CHECK(count(r.sent, tcnet::kTypeRequest, type) == 3);
    }
    const BridgeStatus &st = r.client.status();
    CHECK(st.data[1].data_type == tcnet::kDataMetadata);
    CHECK(st.data[1].answered == 1);
    CHECK_FALSE(st.data[1].given_up);
    CHECK(st.data[2].given_up);
    CHECK(st.data[0].answered == 34);
    const long long opt_ins = st.opt_ins_sent;
    CHECK(opt_ins >= 14); // Once a second.

    // A new track on layer 2: its metadata is asked for again.
    r.receive(tcnet::kManagementPort, tcnet::encode(bridge_status(265, 272)));
    out = r.run(100);
    CHECK(count(out, tcnet::kTypeRequest, tcnet::kDataMetadata, 2) == 1);

    // The Bridge falls silent: offline after 5 s, and nothing more is sent.
    out = r.run(5100);
    CHECK_FALSE(r.client.status().online);
    CHECK(r.run(5000).empty());
}

namespace {

std::filesystem::path private_djlink(const char *name) {
    std::string env;
#ifdef _MSC_VER
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, "PSYIGHT_DATA_DIR") == 0 && value != nullptr) {
        env = value;
    }
    std::free(value);
#else
    if (const char *value = std::getenv("PSYIGHT_DATA_DIR"); value != nullptr) {
        env = value;
    }
#endif
    const std::filesystem::path dir =
        !env.empty() ? std::filesystem::path(env)
                     : std::filesystem::path(PSYIGHT_TESTS_DIR) / ".." / ".." / "data";
    return dir / "djlink" / name;
}

} // namespace

// The captures of 2026-11-29 (private; docs/PLAN_FOLLOW_MODE.md): passes without them.
TEST_CASE("captures: the booth's Pro DJ Link and the Bridge's TCNet replay as measured") {
    const std::filesystem::path pdl = private_djlink("djlink-20261129-165715.jsonl");
    const std::filesystem::path passive = private_djlink("tcnet-20261129-172235.jsonl");
    const std::filesystem::path probe = private_djlink("tcnet-probe-20261129-173043.jsonl");
    if (!std::filesystem::exists(pdl) || !std::filesystem::exists(passive) ||
        !std::filesystem::exists(probe)) {
        MESSAGE("private captures absent (set PSYIGHT_DATA_DIR): skipped");
        return;
    }
    { // Pro DJ Link: beats from players 2, 3 and 4; the DJM-A9; no other decks.
        const Result<std::vector<LinkPacket>> log = read_link_log(pdl);
        REQUIRE(log.ok());
        DeckSet decks;
        std::set<int> beating;
        std::set<int> present;
        std::string mixer;
        for (const LinkPacket &p : log.value()) {
            decks.apply(p);
            for (const DeckState &d : decks.decks()) {
                if (d.present) {
                    present.insert(d.number);
                }
                if (d.beat_ns == p.t_ns) {
                    beating.insert(d.number);
                }
            }
            if (!decks.mixer_name().empty()) {
                mixer = decks.mixer_name();
            }
            decks.expire(p.t_ns);
        }
        CHECK(beating == std::set<int>{2, 3, 4});
        CHECK(present == std::set<int>{2, 3, 4});
        CHECK(mixer == "DJM-A9");
    }
    { // TCNet passive: layers 2 and 4 are players 2 and 4; the track IDs as they loaded.
        const Result<std::vector<LinkPacket>> log = read_link_log(passive);
        REQUIRE(log.ok());
        DeckSet decks;
        std::map<int, std::vector<std::uint32_t>> tracks;
        for (const LinkPacket &p : log.value()) {
            decks.apply(p);
            for (const DeckState &d : decks.decks()) {
                std::vector<std::uint32_t> &seen = tracks[d.number];
                if (d.track_id != 0 && (seen.empty() || seen.back() != d.track_id)) {
                    seen.push_back(d.track_id);
                }
            }
        }
        CHECK(decks.layer_player(2) == 2);
        CHECK(decks.layer_player(4) == 4);
        CHECK(tracks[2] == std::vector<std::uint32_t>{468, 265, 468});
        CHECK(tracks[4] == std::vector<std::uint32_t>{305, 272});
        CHECK(decks.deck(2)->track_changes == 3);
        CHECK(decks.deck(4)->track_changes == 2);
        CHECK(tracks[1].empty());
        CHECK(tracks[3].empty());
    }
    { // After the opt-in: titles, the pitch, playheads at the rate of 1 + pitch; the client.
        const Result<std::vector<LinkPacket>> log = read_link_log(probe);
        REQUIRE(log.ok());
        DeckSet decks;
        BridgeClient client;
        client.prepare({kBridgeAddress}, 50123);
        std::vector<BridgeSend> sent;
        std::int64_t next_tick = 0;
        std::int64_t first_ns = -1;
        double first_ms = 0.0;
        double last_ms = 0.0;
        std::int64_t last_ns = 0;
        for (const LinkPacket &p : log.value()) {
            while (next_tick <= p.t_ns) {
                next_tick = next_tick == 0 ? p.t_ns : next_tick;
                client.tick(next_tick, sent);
                next_tick += 50 * kMs;
            }
            decks.apply(p);
            client.on_packet(p);
            const DeckState &d2 = *decks.deck(2);
            if (p.port == tcnet::kTimePort && d2.playing && d2.has_position) {
                if (first_ns < 0) {
                    first_ns = p.t_ns;
                    first_ms = d2.playhead_ms;
                }
                last_ns = p.t_ns;
                last_ms = d2.playhead_ms;
            }
        }
        const DeckState &d2 = *decks.deck(2);
        const DeckState &d4 = *decks.deck(4);
        CHECK(d2.title == "Pulse");
        CHECK(d2.artist == "Drunken Kong");
        CHECK(d2.track_id == 468);
        CHECK(d4.title == "Superstition (Azid Mix)");
        CHECK(d4.artist.empty());
        CHECK(d4.track_id == 272);
        CHECK(d4.pitch == doctest::Approx(-0.0075));
        CHECK(d2.pitch == 0.0);
        const double rate = (last_ms - first_ms) / (static_cast<double>(last_ns - first_ns) / 1e6);
        CHECK(rate == doctest::Approx(1.0).epsilon(0.002));
        const BridgeStatus &st = client.status();
        CHECK(st.online);
        CHECK(st.listener_port == 65294);
        CHECK(st.opted_in);
        CHECK(st.data[0].answered > 300); // Metrics, unasked.
        CHECK(st.data[1].answered == 3);  // Metadata.
        CHECK(st.data[2].given_up);       // Beat grid.
        CHECK(st.data[5].given_up);       // Big waveform.
        for (const BridgeSend &s : sent) {
            CHECK(s.address == kBridgeAddress);
        }
    }
}
