// Follow mode, phase 4 (docs/PLAN_FOLLOW_MODE.md decision 5): the lead deck from the faders, the
// on-air flags or the last started; blends, hysteresis, stops, stale decks, the forced deck,
// section hints, decks without positions, the time left, new tracks and determinism.

#include "link/follow.h"
#include "link/link_grid.h"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <vector>

using namespace psyight;

namespace {

constexpr std::int64_t kS = 1'000'000'000;

struct Mix {
    std::array<DeckState, kMaxDecks> decks{};
    FollowEngine engine;
    FollowInput input;
    std::int64_t now = 100 * kS;

    Mix() {
        engine.prepare();
        for (int i = 0; i < kMaxDecks; ++i) {
            decks[static_cast<size_t>(i)].number = i + 1;
        }
        input.decks = &decks;
    }
    DeckState &deck(int n) { return decks[static_cast<size_t>(n - 1)]; }
    void play(int n, double length_s = 400.0, double at_ms = 0.0) {
        DeckState &d = deck(n);
        d.present = true;
        d.playing = true;
        d.started_ns = now;
        d.seen_ns = now;
        d.has_position = true;
        d.track_length_s = length_s;
        d.playhead_ms = at_ms;
        d.position_ns = now;
        d.track_bpm = 150.0;
    }
    // Advances the clock, the playing decks reporting as they go.
    const FollowState &tick(double seconds = 0.1) {
        for (int k = 0; k < static_cast<int>(seconds / 0.1 + 0.5); ++k) {
            now += kS / 10;
            for (DeckState &d : decks) {
                if (d.present && d.playing) {
                    d.playhead_ms = deck_position_ms(d, now);
                    d.position_ns = now;
                    d.seen_ns = now;
                }
            }
            input.now_ns = now;
            engine.update(input);
        }
        return engine.state();
    }
};

} // namespace

TEST_CASE("follow: with nothing else known, the last started leads until it stops") {
    Mix m;
    CHECK(m.tick().lead == 0);
    m.play(1);
    FollowState s = m.tick();
    CHECK(s.lead == 1);
    CHECK(s.reason == FollowReason::chosen);
    CHECK(s.evidence == FollowEvidence::last_started);
    m.tick(10.0);
    m.play(2); // The next track starts: a blend as far as anyone can tell; the lead is kept.
    s = m.tick();
    CHECK(s.lead == 1);
    CHECK(s.blend);
    CHECK(s.reason == FollowReason::kept);
    CHECK(s.share[0] == doctest::Approx(0.5));
    m.deck(1).playing = false; // Stopped: the other leads.
    s = m.tick();
    CHECK(s.lead == 2);
    CHECK(s.reason == FollowReason::chosen);
    CHECK(s.lead_changes == 2);
    CHECK(s.generation == 2);
    // Two decks start with no lead: the later one.
    Mix n;
    n.play(3);
    n.now += kS;
    n.play(4);
    CHECK(n.tick().lead == 4);
}

TEST_CASE("follow: the on-air flags, and the hold before a quiet lead is dropped") {
    Mix m;
    m.play(1);
    m.play(2);
    for (int c = 0; c < 4; ++c) {
        m.deck(c + 1).on_air_known = true;
    }
    m.deck(2).on_air = true; // Only channel 2 on air: deck 2, though deck 1 started as early.
    FollowState s = m.tick();
    CHECK(s.lead == 2);
    CHECK(s.evidence == FollowEvidence::on_air);
    m.deck(1).on_air = true; // A blend: kept.
    CHECK(m.tick(5.0).lead == 2);
    m.deck(2).on_air = false; // Off air: held for quiet_hold_s, then handed over.
    CHECK(m.tick(0.5).lead == 2);
    m.deck(2).on_air = true; // Back (a cut): nothing changed.
    CHECK(m.tick(0.5).lead == 2);
    m.deck(2).on_air = false;
    CHECK(m.tick(0.8).lead == 2);
    s = m.tick(0.4);
    CHECK(s.lead == 1);
    CHECK(s.lead_changes == 2);
    // Every deck off air (the DJ cut the master): the lead stays.
    m.deck(1).on_air = false;
    CHECK(m.tick(3.0).lead == 1);
}

TEST_CASE("follow: faders and crossfader give levels; a wobble does not flip the lead") {
    Mix m;
    m.play(1);
    m.play(2);
    MixerFaders f;
    f.fader[0] = 1.0;
    f.fader[1] = 1.0;
    f.assign[0] = CrossfaderAssign::a;
    f.assign[1] = CrossfaderAssign::b;
    f.crossfader = 0.0;
    m.input.faders = f;
    FollowState s = m.tick();
    CHECK(s.evidence == FollowEvidence::faders);
    CHECK(s.lead == 1);
    CHECK(s.level[1] == 0.0);
    m.input.faders->crossfader = 0.75; // A at half, B full.
    s = m.tick(3.0);
    CHECK(s.level[0] == doctest::Approx(0.5));
    CHECK(s.level[1] == doctest::Approx(1.0));
    CHECK(s.share[1] == doctest::Approx(2.0 / 3.0));
    CHECK(s.lead == 1); // Still audible: kept in the blend.
    CHECK(s.blend);
    // The crossfader to B and back within the hold: no change.
    m.input.faders->crossfader = 1.0;
    m.tick(0.6);
    m.input.faders->crossfader = 0.75;
    CHECK(m.tick(2.0).lead == 1);
    // To B for good: deck 2.
    m.input.faders->crossfader = 1.0;
    s = m.tick(1.2);
    CHECK(s.lead == 2);
    CHECK(s.lead_changes == 2);
    // A channel fader down on a thru channel works the same way.
    Mix t;
    t.play(1);
    t.play(3);
    MixerFaders g;
    g.fader[0] = 1.0;
    g.fader[2] = 0.05;
    t.input.faders = g;
    CHECK(t.tick().lead == 1);
    t.input.faders->fader[0] = 0.0;
    t.input.faders->fader[2] = 0.9;
    CHECK(t.tick(0.5).lead == 1);
    CHECK(t.tick(1.0).lead == 3);
}

TEST_CASE("follow: the channel map, the forced deck") {
    Mix m;
    m.play(3);
    m.play(4);
    MixerFaders f;
    f.fader[0] = 1.0; // Channel 1 carries player 4.
    m.input.faders = f;
    m.input.channel_player = {4, 2, 3, 1, 5, 6};
    FollowState s = m.tick();
    CHECK(s.lead == 4);
    CHECK(s.level[3] == 1.0);
    m.input.forced = 3; // The operator's choice wins, faders or not.
    s = m.tick();
    CHECK(s.lead == 3);
    CHECK(s.reason == FollowReason::forced);
    m.input.forced = 0; // Let go: kept while it plays; its fader is down and deck 4 is audible,
                        // so deck 4 leads after the hold.
    s = m.tick();
    CHECK(s.lead == 3);
    CHECK(s.reason == FollowReason::kept);
    CHECK(m.tick(1.2).lead == 4);
    m.input.forced = 6; // A deck not present: ignored.
    CHECK(m.tick().lead == 4);
}

TEST_CASE("follow: section hints hand over to an incoming groove or drop") {
    Mix m;
    m.play(1);
    m.tick(30.0);
    m.play(2);
    m.input.hints[0] = SectionHint::groove;
    m.input.hints[1] = SectionHint::intro;
    CHECK(m.tick(10.0).lead == 1);
    m.input.hints[0] = SectionHint::outro; // The lead in its outro...
    m.input.hints[1] = SectionHint::breakdown;
    CHECK(m.tick(5.0).lead == 1);
    m.input.hints[1] = SectionHint::drop; // ...and the incoming track's drop lands.
    FollowState s = m.tick();
    CHECK(s.lead == 2);
    CHECK(s.reason == FollowReason::handover);
    // No flip back: the old lead in its outro is not entering anything.
    CHECK(m.tick(5.0).lead == 2);
    // Within min_lead_s of a change, no handover.
    m.input.hints[1] = SectionHint::outro;
    m.input.hints[0] = SectionHint::groove;
    m.input.forced = 1;
    m.tick();
    m.input.forced = 0;
    m.input.hints[0] = SectionHint::outro;
    m.input.hints[1] = SectionHint::drop;
    CHECK(m.tick(1.0).lead == 1);
    CHECK(m.tick(1.5).lead == 2);
    // Case C (no hints): the lead is kept through the whole blend.
    Mix c;
    c.play(1);
    c.tick(5.0);
    c.play(2);
    CHECK(c.tick(60.0).lead == 1);
}

TEST_CASE("follow: stale decks, decks without positions, the time left, new tracks") {
    Mix m;
    m.play(1, 300.0, 100000.0);
    FollowState s = m.tick();
    CHECK(s.lead == 1);
    CHECK(s.left_s == doctest::Approx(300.0 - 100.1).epsilon(1e-6));
    // An older player: beats only, no position. It can lead; the time left is unknown.
    DeckState &old = m.deck(2);
    old.present = true;
    old.playing = true;
    old.started_ns = m.now;
    old.seen_ns = m.now;
    old.track_bpm = 140.0;
    old.has_position = false;
    // Deck 1 goes silent on the link (unplugged): stale after 3 s, deck 2 leads.
    m.deck(1).present = true;
    const std::int64_t last_seen = m.now;
    for (int k = 0; k < 40; ++k) {
        m.now += kS / 10;
        m.deck(1).seen_ns = last_seen; // No more reports from it.
        m.deck(2).seen_ns = m.now;
        m.input.now_ns = m.now;
        m.engine.update(m.input);
    }
    s = m.engine.state();
    CHECK(s.lead == 2);
    CHECK(s.left_s == -1.0);

    // A new track on the lead: a new generation, the same lead; the link tracker takes it.
    Mix n;
    n.play(1, 420.0, 60000.0);
    LinkGridTracker tracker;
    tracker.prepare();
    s = n.tick();
    tracker.update(n.deck(1), n.now, s.generation);
    const long long tracker_generation = tracker.generation();
    const long long generation = s.generation;
    n.tick(2.0);
    n.deck(1).track_length_s = 380.0; // Loaded and played.
    n.deck(1).playhead_ms = 0.0;
    s = n.tick();
    CHECK(s.lead == 1);
    CHECK(s.lead_changes == 1);
    CHECK(s.generation == generation + 1);
    tracker.update(n.deck(1), n.now, s.generation);
    CHECK(tracker.generation() == tracker_generation + 1); // Once, though both saw it.
}

TEST_CASE("follow: the same inputs give the same states") {
    const auto run = [] {
        Mix m;
        std::vector<FollowState> states;
        m.play(1);
        MixerFaders f;
        f.fader[0] = 1.0;
        f.assign[0] = CrossfaderAssign::a;
        f.assign[1] = CrossfaderAssign::b;
        m.input.faders = f;
        for (int k = 0; k < 200; ++k) {
            if (k == 50) {
                m.play(2);
                m.input.faders->fader[1] = 1.0;
            }
            m.input.faders->crossfader = k < 100 ? 0.0 : std::min(1.0, (k - 100) / 50.0);
            states.push_back(m.tick());
        }
        return states;
    };
    const std::vector<FollowState> a = run();
    const std::vector<FollowState> b = run();
    REQUIRE(a.size() == b.size());
    for (size_t i = 0; i < a.size(); ++i) {
        REQUIRE(a[i] == b[i]);
    }
    CHECK(a.back().lead == 2);
}
