// Follow mode, phase 3 (docs/PLAN_FOLLOW_MODE.md): the clock bridge, the link grid from encoded
// beat packets, and live mode on a link grid (the audio delay, the fallback to the loop, the
// re-adoption, a new track, and nothing changed without a grid). Synthetic, exact data.

#include "analysis/live_analysis.h"
#include "engine/inputs.h"
#include "link/decks.h"
#include "link/link_grid.h"
#include "link/prodjlink.h"
#include "ml/student.h"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <random>
#include <vector>

using namespace psyight;

namespace {

constexpr int kRate = 48000;
constexpr std::int64_t kBaseNs = 15'000'000'000'000; // An arbitrary steady clock origin.

// The steady clock at a live time, for a capture clock that runs drift_ppm fast.
std::int64_t steady_at(double live_s, double drift_ppm) {
    return kBaseNs + std::llround(live_s * 1e9 / (1.0 + 1e-6 * drift_ppm));
}

ClockBridge bridge_for(double drift_ppm, double until_s, double jitter_ms = 0.0) {
    ClockBridge bridge;
    bridge.prepare(kRate);
    std::mt19937 rng(3);
    std::uniform_real_distribution<double> jitter(0.0, 1e-3 * jitter_ms);
    for (double t = 0.0; t <= until_s + 1e-9; t += 1.0) {
        // Each pair counts the samples delivered so far: up to jitter_ms late.
        const double counted_s = std::max(0.0, t - jitter(rng));
        bridge.add(std::llround(counted_s * kRate), steady_at(t, drift_ppm));
    }
    return bridge;
}

LinkPacket beat_packet(int device, double bpm, double pitch, int beat_in_bar, std::int64_t t_ns) {
    LinkPacket p;
    p.t_ns = t_ns;
    p.port = prodjlink::kBeatPort;
    p.bytes = prodjlink::encode(
        prodjlink::Beat{"CDJ-3000", device, bpm, pitch, beat_in_bar,
                        static_cast<std::uint32_t>(60000.0 / (bpm * (1 + pitch))), 0});
    return p;
}

LinkPacket position_packet(int device, double playhead_ms, double length_s, std::int64_t t_ns,
                           double bpm = 150.0) {
    LinkPacket p;
    p.t_ns = t_ns;
    p.port = prodjlink::kBeatPort;
    p.bytes =
        prodjlink::encode(prodjlink::Position{"CDJ-3000", device, length_s, playhead_ms, 0.0, bpm});
    return p;
}

// A LiveBeat driven by exact kicks and a link grid, frames every 5 ms as the analyser would.
struct LinkRig {
    LiveParams params;
    LiveBeat beat;
    LiveState state;
    LinkGrid grid;
    double now_s = 0.0;
    std::vector<LiveState> states;

    LinkRig() {
        beat.prepare(params);
        state.phrase_bars = params.phrase_bars;
    }
    void frame(double t_s) {
        beat.set_link(state, grid, t_s);
        beat.update(state, t_s);
        states.push_back(state);
    }
    void advance_to(double t_s) {
        for (; now_s + 0.005 <= t_s; now_s += 0.005) {
            frame(now_s);
        }
    }
    void kick(double t_s) {
        advance_to(t_s);
        beat.set_link(state, grid, t_s);
        ++state.kicks;
        state.last_kick_s = t_s;
        beat.on_kick(state, t_s);
    }
    double phase_error_s(double t_s, double first_s, double period_s) const {
        const EngineInputs in = inputs_at(state, t_s);
        const double live = static_cast<double>(in.beat_index) + in.beat_phase;
        return std::remainder(live - (t_s - first_s) / period_s, 1.0) * period_s;
    }
};

LinkGrid fixed_grid(double first_s, double period_s, long long generation = 1) {
    LinkGrid g;
    g.valid = true;
    g.deck = 1;
    g.generation = generation;
    g.period_s = period_s;
    g.anchor_s = first_s;
    g.anchor_beat = 0;
    g.downbeat_known = true;
    g.downbeat_beat = 0;
    return g;
}

} // namespace

TEST_CASE("clock bridge: offset, drift and the jitter of the pairs") {
    // Exact pairs, 40 ppm: the fit is the clock.
    ClockBridge exact = bridge_for(40.0, 60.0);
    CHECK(exact.rate() == doctest::Approx(1.0 + 40e-6).epsilon(1e-9));
    for (const double t : {30.0, 59.5, 61.0}) {
        CHECK(std::abs(exact.live_s(steady_at(t, 40.0)) - t) < 2e-5);
        CHECK(std::abs(exact.live_s(exact.steady_ns(t)) - t) < 1e-6);
    }
    // One pair: an offset only.
    ClockBridge one;
    one.prepare(kRate);
    one.add(48000, kBaseNs);
    CHECK(one.rate() == 1.0);
    CHECK(one.live_s(kBaseNs + 500'000'000) == doctest::Approx(1.5));
    // Pairs up to 10 ms late (a WASAPI packet): within a millisecond after the constant half
    // packet, which the audio delay absorbs; the residual shows the jitter.
    ClockBridge late = bridge_for(40.0, 120.0, 10.0);
    CHECK(std::abs(late.rate() - (1.0 + 40e-6)) < 60e-6);
    for (const double t : {100.0, 120.0}) {
        CHECK(std::abs(late.live_s(steady_at(t, 40.0)) - (t - 0.005)) < 2e-3);
    }
    CHECK(late.residual_rms_ms() > 1.0);
    CHECK(late.residual_rms_ms() < 4.0);
}

TEST_CASE("link grid: tempo, phase and downbeat from encoded beat packets, pitch applied") {
    LiveParams params;
    LinkGridTracker tracker;
    tracker.prepare(params);
    DeckSet decks;
    const ClockBridge bridge = bridge_for(20.0, 200.0);
    // Deck 2 at 145 BPM, +2%: beats every 60 / 147.9 s, the bar starting on the third packet.
    double period_s = 60.0 / (145.0 * 1.02);
    double t = 10.0;
    int k = 0;
    for (; k < 40; ++k, t += period_s) {
        decks.apply(beat_packet(2, 145.0, 0.02, (k + 2) % 4 + 1, steady_at(t, 20.0)));
        tracker.update(*decks.deck(2), steady_at(t + 0.001, 20.0));
    }
    LinkGrid g = tracker.grid(bridge, steady_at(t, 20.0));
    REQUIRE(g.valid);
    CHECK(g.deck == 2);
    CHECK(g.period_s == doctest::Approx(period_s * (1 + 20e-6)).epsilon(1e-6));
    // The grid's beats land on the packets' arrivals; beat 2 (the third) is a downbeat.
    // (Within 0.1 ms: the BPM gives the period in the packets' clock, the 20 ppm of the capture
    // clock is the bridge's, so the smoothed phase lags each arrival by about 19 us.)
    const double last_s = t - period_s;
    CHECK(std::abs(g.anchor_s - last_s) < 1e-4);
    CHECK(g.anchor_beat == 39);
    CHECK(((g.downbeat_beat - 2) % 4 + 4) % 4 == 0);

    // The DJ moves the pitch to -1%: the next beats come at the new period, the grid follows.
    period_s = 60.0 / (145.0 * 0.99);
    for (; k < 48; ++k, t += period_s) {
        decks.apply(beat_packet(2, 145.0, -0.01, (k + 2) % 4 + 1, steady_at(t, 20.0)));
        tracker.update(*decks.deck(2), steady_at(t + 0.001, 20.0));
    }
    g = tracker.grid(bridge, steady_at(t, 20.0));
    CHECK(60.0 / g.period_s == doctest::Approx(145.0 * 0.99).epsilon(1e-4));
    CHECK(std::abs(g.anchor_s - (t - period_s)) < 2e-4);
    CHECK(g.anchor_beat == 47);

    // Stale: no beat for over two beats, no grid.
    CHECK_FALSE(tracker.grid(bridge, steady_at(t + 2.5 * period_s, 20.0)).valid);
    // No bridge pair yet: no grid.
    CHECK_FALSE(tracker.grid(ClockBridge{}, steady_at(t, 20.0)).valid);
}

TEST_CASE("link grid: arrival jitter is smoothed, a jump re-phases at once") {
    LinkGridTracker tracker;
    tracker.prepare({});
    DeckSet decks;
    const ClockBridge bridge = bridge_for(0.0, 100.0);
    const double period_s = 0.4;
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> jitter(-0.002, 0.002);
    double grid_squares = 0.0, arrival_squares = 0.0;
    for (int k = 0; k < 64; ++k) {
        const double beat_s = 5.0 + k * period_s;
        const double late_s = jitter(rng);
        decks.apply(beat_packet(1, 150.0, 0.0, k % 4 + 1, steady_at(beat_s + late_s, 0.0)));
        tracker.update(*decks.deck(1), steady_at(beat_s + 0.003, 0.0));
        const LinkGrid g = tracker.grid(bridge, steady_at(beat_s + 0.003, 0.0));
        if (k >= 16) {
            const double error_s = std::remainder(g.anchor_s - 5.0, period_s);
            grid_squares += error_s * error_s;
            arrival_squares += late_s * late_s;
        }
    }
    // The grid's error under half the arrivals' (the filter's variance is g / (2 - g) of theirs).
    CHECK(std::sqrt(grid_squares) < 0.6 * std::sqrt(arrival_squares));
    // A hot cue: the next beat comes 0.3 beat early; the grid jumps to it.
    const double jump_s = 5.0 + 64 * period_s - 0.3 * period_s;
    decks.apply(beat_packet(1, 150.0, 0.0, 1, steady_at(jump_s, 0.0)));
    tracker.update(*decks.deck(1), steady_at(jump_s + 0.001, 0.0));
    const LinkGrid g = tracker.grid(bridge, steady_at(jump_s + 0.001, 0.0));
    CHECK(std::abs(g.anchor_s - jump_s) < 2e-5);
    CHECK(g.downbeat_beat == g.anchor_beat);
}

TEST_CASE("link grid: a new track, a new source deck and an outside generation") {
    LiveParams params;
    LinkGridTracker tracker;
    tracker.prepare(params);
    DeckSet decks;
    std::int64_t t = kBaseNs;
    const std::int64_t step = 30'000'000;
    double head = 60000.0;
    const auto play = [&](int device, double length_s, int packets) {
        for (int i = 0; i < packets; ++i, t += step, head += 30.0) {
            decks.apply(position_packet(device, head, length_s, t));
            tracker.update(*decks.deck(device), t);
        }
    };
    play(1, 420.0, 10);
    const long long first = tracker.generation();
    CHECK(first == 1); // The first source.
    play(1, 420.0, 10);
    CHECK(tracker.generation() == first); // Playing on: nothing new.
    play(1, 380.0, 3);                    // Another track loaded: its length.
    CHECK(tracker.generation() == first + 1);
    head = 0.0; // Back to the start of the same track (60 s further on before).
    play(1, 380.0, 3);
    CHECK(tracker.generation() == first + 2);
    head = 2000.0; // A small jump back near the start: under link_new_track_jump_s, nothing.
    play(1, 380.0, 3);
    CHECK(tracker.generation() == first + 2);
    play(2, 300.0, 3); // Another deck.
    CHECK(tracker.generation() == first + 3);
    tracker.update(*decks.deck(2), t, 7); // The follow engine's counter, first seen.
    CHECK(tracker.generation() == first + 3);
    tracker.update(*decks.deck(2), t, 8); // ...and changed.
    CHECK(tracker.generation() == first + 4);
    // An older player (beats, no positions): only a change of deck is a new track.
    DeckSet old;
    LinkGridTracker beats_only;
    beats_only.prepare(params);
    for (int k = 0; k < 8; ++k) {
        old.apply(beat_packet(3, 140.0, 0.0, k % 4 + 1, t));
        beats_only.update(*old.deck(3), t);
        t += 428'571'428;
    }
    CHECK(beats_only.generation() == 1);
    CHECK_FALSE(old.deck(3)->has_position);
}

TEST_CASE("live on the link: the grid from the first beat, the audio delay from the kicks") {
    LinkRig rig;
    const double period = 0.4;
    const double first = 2.0;
    const double delay = 0.025; // The room hears each beat 25 ms after its packet.
    rig.grid = fixed_grid(first, period);
    rig.advance_to(first + 0.1);
    // No kick yet: the beat is already the link's (no acquisition).
    CHECK(rig.state.tempo_known);
    CHECK(rig.state.locked);
    CHECK(rig.state.link_status == LinkStatus::following);
    CHECK(rig.state.period_s == period);
    CHECK(rig.state.section == LiveSection::intro);
    for (int b = 8; b < 72; ++b) {
        rig.kick(first + b * period + delay);
    }
    CHECK(rig.state.link_delay_known);
    CHECK(rig.state.link_delay_ms == doctest::Approx(25.0).epsilon(1e-6));
    CHECK(std::abs(rig.phase_error_s(first + 70.4 * period, first + delay, period)) < 1e-6);
    // The link's bar: beat 64 is a downbeat, whatever the kicks.
    const EngineInputs in = inputs_at(rig.state, first + 64 * period + delay + 0.01);
    CHECK(in.beat_in_bar == 0);
    CHECK(rig.state.section == LiveSection::groove);
    // The run was known at its fourth kick, before the delay was (eight kicks): on the link's
    // beat itself.
    CHECK(rig.state.section_start_s == doctest::Approx(first + 8 * period).epsilon(1e-6));
    CHECK(rig.state.link_fallbacks == 0);
    CHECK(rig.state.link_adoptions == 1);
    // A breakdown and a drop on the link's beats, as without it.
    rig.advance_to(first + 110 * period);
    CHECK(rig.state.section == LiveSection::breakdown);
    for (int b = 112; b < 140; ++b) {
        rig.kick(first + b * period + delay);
    }
    CHECK(rig.state.locked); // Never let go between the grooves.
    CHECK(rig.state.section == LiveSection::drop);
    CHECK(rig.state.link_status == LinkStatus::following);
}

TEST_CASE("live on the link: a 16th kick roll or a percussion burst is not disagreement") {
    LinkRig rig;
    const double period = 0.4;
    rig.grid = fixed_grid(1.0, period);
    for (int b = 0; b < 32; ++b) {
        rig.kick(1.0 + b * period);
    }
    for (int s = 0; s < 4 * 32; ++s) { // 8 bars of 16ths.
        rig.kick(1.0 + 32 * period + s * period / 4.0);
    }
    CHECK(rig.state.link_status == LinkStatus::following);
    CHECK(rig.state.link_fallbacks == 0);
    // A burst of percussion taken for kicks, 13 hits over five beats off the grid (as Phase
    // Change's intro): five beats hold them, under the eight a judgement needs.
    LinkRig burst;
    burst.grid = fixed_grid(1.0, period);
    for (int h = 0; h < 13; ++h) {
        burst.kick(5.0 + 0.137 + h * 0.15);
    }
    CHECK(burst.state.link_status == LinkStatus::following);
}

TEST_CASE("live on the link: a wrong grid falls back to the loop, and stays out") {
    for (const bool half_beat : {true, false}) {
        CAPTURE(half_beat);
        LinkRig rig;
        const double period = 0.4;
        // Half a beat off, or 1% fast from a beat that agreed.
        rig.grid =
            half_beat ? fixed_grid(1.0 + 0.5 * period, period) : fixed_grid(1.0, period / 1.01);
        int fell_at = -1;
        for (int b = 0; b < 400; ++b) {
            rig.kick(1.0 + b * period);
            if (fell_at < 0 && rig.state.link_status == LinkStatus::disagrees) {
                fell_at = b;
            }
        }
        REQUIRE(fell_at >= 0);
        CHECK(fell_at <= (half_beat ? 8 : 24)); // Kicks 0 to 7 judge a half-beat grid at once.
        CHECK(rig.state.link_fallbacks == 1);   // A wrong BPM agrees for moments, never 8 bars.
        CHECK(rig.state.link_status == LinkStatus::disagrees);
        // Its own loop locked to the kicks.
        CHECK(rig.state.locked);
        CHECK(std::abs(rig.phase_error_s(1.0 + 399.5 * period, 1.0, period)) < 0.004);
    }
}

TEST_CASE("live on the link: re-adopted after a passage that disagreed") {
    LinkRig rig;
    const double period = 0.4;
    rig.grid = fixed_grid(1.0, period);
    for (int b = 0; b < 32; ++b) {
        rig.kick(1.0 + b * period);
    }
    // Eight bars where the kicks sit a third of a beat late (the audio stretched, or another
    // track's kick over this one): live mode leaves the link...
    for (int b = 32; b < 64; ++b) {
        rig.kick(1.0 + (b + 0.33) * period);
    }
    CHECK(rig.state.link_status == LinkStatus::disagrees);
    // ...and takes it again once they agree for eight bars.
    int back_at = -1;
    for (int b = 64; b < 120; ++b) {
        rig.kick(1.0 + b * period);
        if (back_at < 0 && rig.state.link_status == LinkStatus::following) {
            back_at = b;
        }
    }
    REQUIRE(back_at > 0);
    CHECK(back_at - 64 <= 34);
    CHECK(rig.state.link_adoptions == 2);
    CHECK(rig.state.link_fallbacks == 1);
    CHECK(std::abs(rig.phase_error_s(1.0 + 119.5 * period, 1.0, period)) < 1e-6);
}

TEST_CASE("live on the link: a delay measured on an intro's late kick is measured again") {
    // The intro's kick sounds 45 ms after the beat, the groove's on it (Pops Master): the first
    // eight kicks set 45 ms, the groove disagrees, live mode falls back, measures the delay
    // again and takes the link back.
    LinkRig rig;
    const double period = 0.4;
    rig.grid = fixed_grid(1.0, period);
    for (int b = 0; b < 8; ++b) {
        rig.kick(1.0 + b * period + 0.045);
    }
    CHECK(rig.state.link_delay_ms == doctest::Approx(45.0).epsilon(1e-6));
    int fell_at = -1, back_at = -1;
    for (int b = 8; b < 96; ++b) {
        rig.kick(1.0 + b * period);
        if (fell_at < 0 && rig.state.link_status == LinkStatus::disagrees) {
            fell_at = b;
        }
        if (fell_at >= 0 && back_at < 0 && rig.state.link_status == LinkStatus::following) {
            back_at = b;
        }
    }
    REQUIRE(fell_at > 0);
    REQUIRE(back_at > fell_at);
    CHECK(back_at - fell_at <= 48);
    CHECK(rig.state.link_delay_ms == doctest::Approx(0.0).epsilon(1e-6));
    CHECK(std::abs(rig.phase_error_s(1.0 + 95.5 * period, 1.0, period)) < 1e-6);
}

TEST_CASE("live on the link: a new track starts the sections afresh and keeps the grid") {
    LinkRig rig;
    const double period = 0.4;
    rig.grid = fixed_grid(1.0, period);
    for (int b = 0; b < 64; ++b) {
        rig.kick(1.0 + b * period);
    }
    REQUIRE(rig.state.section == LiveSection::groove);
    const int sections = rig.state.section_count;
    // The DJ loads another track on the deck: a new generation, the link's beats run on.
    rig.grid.generation = 2;
    rig.advance_to(1.0 + 64.5 * period);
    CHECK(rig.state.section == LiveSection::intro);
    CHECK(rig.state.section_count == sections + 1);
    CHECK(rig.state.tempo_known);
    CHECK(rig.state.locked);
    CHECK(rig.state.link_status == LinkStatus::following);
    // Its kicks come in after 12 bars of intro: a groove, not a drop over the change.
    for (int b = 112; b < 120; ++b) {
        rig.kick(1.0 + b * period);
    }
    CHECK(rig.state.section == LiveSection::groove);
    CHECK(rig.state.section_start_s == doctest::Approx(1.0 + 112 * period).epsilon(1e-6));
}

TEST_CASE("live on the link: the grid goes away, the loop takes over; same input, same states") {
    const auto run = [] {
        LinkRig rig;
        const double period = 0.4;
        rig.grid = fixed_grid(1.0, period);
        for (int b = 0; b < 48; ++b) {
            rig.kick(1.0 + b * period + 0.01);
        }
        rig.grid.valid = false; // The deck stopped (its beats went stale).
        for (int b = 48; b < 96; ++b) {
            rig.kick(1.0 + b * period + 0.01);
        }
        return rig;
    };
    const LinkRig a = run();
    CHECK(a.state.link_status == LinkStatus::none);
    CHECK(a.state.locked); // Its own loop, acquired from the kicks.
    CHECK(a.state.link_fallbacks == 0);
    const LinkRig b = run();
    REQUIRE(a.states.size() == b.states.size());
    for (size_t i = 0; i < a.states.size(); ++i) {
        REQUIRE(a.states[i] == b.states[i]);
    }
}

TEST_CASE("live on the link: an invalid grid every frame changes nothing") {
    LinkRig with;
    with.grid = LinkGrid{}; // Never valid.
    LinkRig without;
    std::mt19937 rng(11);
    std::uniform_real_distribution<double> jitter(-0.004, 0.004);
    std::vector<double> kicks;
    for (int b = 0; b < 160; ++b) {
        if (b < 64 || b >= 100) {
            kicks.push_back(1.0 + b * 0.4 + jitter(rng));
        }
    }
    // `without` never sees set_link, as live mode before the link.
    const auto step_without = [&](double t_s) {
        for (; without.now_s + 0.005 <= t_s; without.now_s += 0.005) {
            without.beat.update(without.state, without.now_s);
            without.states.push_back(without.state);
        }
    };
    for (const double t : kicks) {
        with.kick(t);
        step_without(t);
        ++without.state.kicks;
        without.state.last_kick_s = t;
        without.beat.on_kick(without.state, t);
    }
    with.advance_to(70.0);
    step_without(70.0);
    REQUIRE(with.states.size() == without.states.size());
    for (size_t i = 0; i < with.states.size(); ++i) {
        REQUIRE(with.states[i] == without.states[i]);
    }
    CHECK(with.state.locked);
    CHECK(with.state.link_status == LinkStatus::none);
    CHECK(with.state.link_generation == -1);
}

TEST_CASE("live analyser: an invalid link grid changes nothing; a valid one replays the same") {
    const Result<StudentModel> model =
        load_student(std::filesystem::path(PSYIGHT_TESTS_DIR) / "data" / "student_fixture");
    REQUIRE(model.ok());
    std::vector<float> signal(static_cast<size_t>(kRate * 4));
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> noise(-0.05f, 0.05f);
    for (size_t i = 0; i < signal.size(); ++i) {
        const double t = static_cast<double>(i) / kRate;
        const double kick = std::fmod(t, 0.4) < 0.08 ? std::sin(2 * 3.14159265 * 55 * t) : 0.0;
        signal[i] = static_cast<float>(0.5 * kick + noise(rng));
    }
    // mode 0: no set_link; 1: an invalid grid before every block; 2: a valid grid.
    const auto run = [&](int mode) {
        LiveAnalyser live;
        REQUIRE(live.prepare(kRate, model.value()).ok());
        live.set_recording(true);
        for (size_t at = 0; at < signal.size(); at += 480) {
            if (mode == 1) {
                live.set_link(LinkGrid{});
            } else if (mode == 2) {
                live.set_link(fixed_grid(0.0, 0.4));
            }
            live.process(std::span(signal).subspan(at, std::min<size_t>(480, signal.size() - at)));
        }
        return live.recorded_states();
    };
    const std::vector<LiveState> alone = run(0);
    const std::vector<LiveState> invalid = run(1);
    REQUIRE(alone.size() == invalid.size());
    for (size_t i = 0; i < alone.size(); ++i) {
        REQUIRE(alone[i] == invalid[i]);
    }
    const std::vector<LiveState> linked = run(2);
    const std::vector<LiveState> again = run(2);
    REQUIRE(linked.size() == again.size());
    for (size_t i = 0; i < linked.size(); ++i) {
        REQUIRE(linked[i] == again[i]);
    }
    CHECK(linked.back().link_status == LinkStatus::following);
    CHECK(linked.back().tempo_known);
    CHECK(linked.back().period_s == 0.4);
}