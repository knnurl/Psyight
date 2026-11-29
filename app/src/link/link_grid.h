// The link grid (docs/PLAN_FOLLOW_MODE.md, phase 3 detail): a deck's beat packets as live mode's
// grid (analysis/live_analysis.h LinkGrid), through a bridge from the packets' steady clock to
// the capture clock. Pure and deterministic: the same decks and clock pairs give the same grids.
// No allocation after construction.
//
// Clock bridge. A live recording's clock file pairs the live clock (samples captured so far)
// with the steady clock once a second. Fitted by least squares over the last link_clock_pairs
// pairs: live_s = a + b * steady_s (b within link_clock_max_drift_ppm of 1; an offset only under
// link_clock_min_span_s). Assumes an offset and a constant rate over the window (a sound card's
// crystal against QueryPerformanceCounter [Verify on the DJM-A9]). Each pair counts the samples
// delivered so far, which arrive a WASAPI packet at a time, so a pair is late by up to a packet
// (about 10 ms): the fit averages that jitter, and its constant part, with the device latency,
// is not the bridge's to remove: it lands in the audio delay live mode measures from the kicks.
//
// Tracker. Each new beat packet (a new DeckState::beat_ns) adds round(elapsed / period) beats,
// at least one, to the link's count; the grid's phase moves link_phase_gain of the way to the
// arrival, or jumps to it when over link_rephase_beats off or at a new tempo (the pitch fader
// moved). The beat in the bar names the
// downbeat. Valid while the deck is present and playing, its BPM is known, a beat came within
// link_stale_beats beats, and the bridge has a pair. Players without absolute positions (the
// CDJ-2000NXS2 and older) can be the source: their beats give tempo, phase and downbeat; only the
// new-track rules need positions. Beat packets are taken to leave the player on the beat
// [Verify]: a constant offset there is part of the measured audio delay.
#pragma once

#include "analysis/live_analysis.h"
#include "link/decks.h"

#include <array>
#include <cstdint>

namespace psyight {

// The tempo heard from a deck: its BPM at 0% pitch times 1 + pitch. The one place the BPM's
// meaning is applied. Measured for the beat packet's BPM on CDJ-3000s (link/prodjlink.h); the
// position packet's is the decoders' [Verify].
double heard_bpm(const DeckState &deck);

class ClockBridge {
  public:
    static constexpr int kMaxPairs = 64;
    void prepare(int sample_rate_hz, const LiveParams &params = {});
    void reset();
    void add(long long live_clock_samples, std::int64_t steady_ns);
    bool ready() const { return count_ > 0; }
    // The live clock (s) at a steady clock time; before any pair, steady seconds.
    double live_s(std::int64_t steady_ns) const;
    // And back: the steady clock at a live clock time.
    std::int64_t steady_ns(double live_s) const;
    double rate() const { return rate_; } // Live seconds per steady second.
    double residual_rms_ms() const { return residual_rms_ms_; }
    int pairs() const { return count_; }

  private:
    void fit();

    int sample_rate_hz_ = 48000;
    LiveParams params_;
    std::array<long long, kMaxPairs> live_{};
    std::array<std::int64_t, kMaxPairs> steady_{};
    int count_ = 0;
    int next_ = 0;
    std::int64_t ref_ns_ = 0; // The newest pair: the fit is relative to it.
    double ref_live_s_ = 0.0;
    double offset_s_ = 0.0; // live_s = ref_live_s_ + offset_s_ + rate_ * (t - ref_ns_)
    double rate_ = 1.0;
    double residual_rms_ms_ = 0.0;
};

// Whether a deck's report starts a new track against the last one watched (the plan's reset
// triggers): a new track ID from the Bridge (DeckState::track_changes; no positions needed), or,
// with positions, its length changes by link_new_track_length_s or more, or its playhead lands
// within link_new_track_start_s of the start after being link_new_track_jump_s or more further
// on. Shared by the tracker and the follow engine.
struct TrackWatch {
    bool seen = false;
    double length_s = 0.0;
    double position_ms = 0.0;
    long long track_changes = 0;
};
bool watch_track(TrackWatch &watch, const DeckState &deck, std::int64_t now_ns,
                 const LiveParams &params);

class LinkGridTracker {
  public:
    void prepare(const LiveParams &params = {});
    void reset();
    // The source deck now (a deck not present: none). outside_generation, when not negative,
    // is a counter whose every change is a new track (phase 4's FollowState::generation).
    void update(const DeckState &deck, std::int64_t now_ns, long long outside_generation = -1);
    LinkGrid grid(const ClockBridge &bridge, std::int64_t now_ns) const;
    long long generation() const { return generation_; }

  private:
    LiveParams params_;
    int deck_ = 0;
    bool present_ = false;
    bool playing_ = false;
    double heard_bpm_ = 0.0;
    long long generation_ = 0;
    long long outside_ = -1;
    TrackWatch watch_{};
    bool have_beat_ = false;
    std::int64_t beat_ns_ = 0; // The last beat packet's arrival.
    long long beat_ = 0;       // Its number.
    double anchor_ns_ = 0.0;   // The grid's beat `beat_`, smoothed.
    double period_ns_ = 0.0;   // At the last beat.
    bool downbeat_known_ = false;
    long long downbeat_beat_ = 0;
};

} // namespace psyight
