// Follow mode in the app (docs/PLAN_FOLLOW_MODE.md "Follow mode in the app", batch 3): the
// listener replaying a log, the follow settings saved with the project, and the show crossing
// over when its source changes.

#include "io/project.h"
#include "link/listener.h"
#include "output/show.h"

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace psyight;

TEST_CASE("follow settings: saved with the project only when changed") {
    Project p = default_project();
    const Result<std::string> plain = to_project_json(p);
    REQUIRE(plain.ok());
    CHECK(plain.value().find("\"follow\"") == std::string::npos); // Older files read the same.
    p.follow.channel_player = {4, 2, 3, 1, 5, 6};
    p.follow.trim_ms = -12.5;
    const Result<std::string> changed = to_project_json(p);
    REQUIRE(changed.ok());
    const Result<Project> back = parse_project_json(changed.value());
    REQUIRE(back.ok());
    CHECK(back.value().follow == p.follow);
    const Result<Project> old = parse_project_json(plain.value());
    REQUIRE(old.ok());
    CHECK(old.value().follow == FollowSettings{});
}

namespace {

std::shared_ptr<const TrackAnalysis> analysis_with_kicks(double first_s) {
    auto a = std::make_shared<TrackAnalysis>();
    a->sample_rate_hz = 48000;
    a->duration_s = 30.0;
    a->grid = {150.0, seconds_to_samples(first_s, 48000), 48000};
    for (int k = 0; k < 70; ++k) {
        a->bass.kick_times_s.push_back(first_s + 0.4 * k);
    }
    a->sections = {{0.0, 30.0, "groove", 1.0}};
    return a;
}

double max_difference(const Frame &a, const Frame &b) {
    double d = 0.0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
        d = std::max({d, std::abs(double{a[i].r} - b[i].r), std::abs(double{a[i].g} - b[i].g),
                      std::abs(double{a[i].b} - b[i].b)});
    }
    return d;
}

} // namespace

TEST_CASE("show renderer: a new source crosses over in follow mode, cuts otherwise") {
    const std::shared_ptr<const TrackAnalysis> a = analysis_with_kicks(1.0);
    const std::shared_ptr<const TrackAnalysis> b = analysis_with_kicks(1.2);
    ShowConfig cut;
    cut.analysis = a;
    cut.grid = a->grid;
    cut.limiter.flash_limiter = false;
    ShowConfig cross = cut;
    cross.source_crossfade_s = 1.0;
    ShowRenderer r_cut;
    ShowRenderer r_cross;
    ShowFrame last_a;
    for (int f = 0; f < 120; ++f) {
        const double t_s = 2.0 + f / 60.0;
        const ShowFrame x = r_cut.render(cut, t_s);
        const ShowFrame y = r_cross.render(cross, t_s);
        REQUIRE(x.frame == y.frame); // Same until the source changes.
        last_a = y;
    }
    // Another file (another deck's track): the cut shows it at once, the crossover starts from
    // the last frame shown and reaches it in a second.
    cut.analysis = cross.analysis = b;
    cut.grid = cross.grid = b->grid;
    ++cut.version;
    ++cross.version;
    const double t0 = 2.0 + 120 / 60.0;
    const ShowFrame first_cut = r_cut.render(cut, t0);
    const ShowFrame first_cross = r_cross.render(cross, t0);
    CHECK(max_difference(first_cross.frame, last_a.frame) <
          max_difference(first_cut.frame, last_a.frame) + 1e-9);
    CHECK(max_difference(first_cross.frame, last_a.frame) < 1e-3);
    ShowFrame x, y;
    for (int f = 1; f <= 70; ++f) {
        x = r_cut.render(cut, t0 + f / 60.0);
        y = r_cross.render(cross, t0 + f / 60.0);
    }
    CHECK(max_difference(x.frame, y.frame) < 1e-3); // Over: the new source alone.
}

TEST_CASE("follow listener: a replayed log fills the decks and their clocks") {
    const std::filesystem::path log =
        std::filesystem::temp_directory_path() / "psyight-follow-replay-test.jsonl";
    {
        std::ofstream out(log, std::ios::binary);
        std::int64_t t = 5'000'000'000;
        tcnet::Status s;
        s.header.node_name = "BRIDGE24";
        s.header.node_type = tcnet::kNodeTypeMaster;
        s.source[1] = 2;
        s.state[1] = tcnet::LayerState::playing;
        s.track_id[1] = 468;
        s.layer_name[1] = "CDJ-3000";
        tcnet::Time tm;
        tm.header.node_name = "BRIDGE24";
        tm.state[1] = tcnet::LayerState::playing;
        tcnet::Metadata md{{}, 2, "Drunken Kong", "Pulse"};
        md.header.node_name = "BRIDGE24";
        for (int k = 0; k < 10; ++k) {
            tm.playhead_ms[1] = 60000 + 16 * k;
            for (const auto &[port, bytes] :
                 {std::pair{tcnet::kManagementPort, tcnet::encode(s)},
                  std::pair{tcnet::kTimePort, tcnet::encode_time(tm)}}) {
                LinkPacket p;
                p.t_ns = t;
                p.port = port;
                p.src = "169.254.192.157";
                p.bytes = bytes;
                out << link_packet_line(p);
            }
            t += 16'000'000;
        }
        LinkPacket p;
        p.t_ns = t;
        p.port = kListenerPort;
        p.src = "169.254.192.157";
        p.bytes = tcnet::encode(md);
        out << link_packet_line(p);
        p.sent = true; // A request Psyight sent: skipped on replay.
        p.bytes = tcnet::encode(tcnet::Request{{}, tcnet::kDataMetadata, 2});
        out << link_packet_line(p);
    }
    FollowListener listener;
    ListenerOptions options;
    options.source = FollowSource::replay;
    options.replay_log = log;
    REQUIRE(listener.start(options).ok());
    std::shared_ptr<const FollowSnapshot> snap;
    for (int k = 0; k < 150; ++k) { // Up to 3 s: the log spans 0.16 s.
        snap = listener.snapshot();
        if (snap != nullptr && snap->decks[1].title == "Pulse" && listener.status()->replay_done) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    REQUIRE(snap != nullptr);
    CHECK(snap->decks[1].present);
    CHECK(snap->decks[1].title == "Pulse");
    CHECK(snap->decks[1].track_id == 468);
    CHECK(snap->follow.lead == 2);
    CHECK(listener.status()->replay_done);
    const DeckClock clock = listener.deck_clocks()[1];
    CHECK(clock.present);
    CHECK(clock.has_position);
    CHECK(clock.playing);
    CHECK(deck_clock_s(clock, clock.position_ns) == doctest::Approx(60.144));
    listener.stop();
    CHECK_FALSE(listener.running());
    std::filesystem::remove(log);
}
