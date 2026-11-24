// The follow engine (docs/PLAN_FOLLOW_MODE.md, phase 4 and decision 5): which deck the show
// follows. A pure state machine, one update() a tick over the decks as the link reports them;
// the same inputs give the same outputs. No allocation.
//
// Levels, best evidence first: the mixer's faders (each channel's fader times the crossfader's
// gain on its side: linear, A min(1, 2 (1 - x)), B min(1, 2 x), thru 1 [Verify: the DJM's
// crossfader curve]); else the mixer's on-air flags (1 on air, 0 off; DeckSet keeps channel c's
// flag on deck c, read here for the player channel c maps to); else every playing deck counts as
// audible, nothing saying otherwise. A deck not present, not playing, or silent on the link for
// longer than stale_s is 0.
// The lead: a forced deck that is present wins. Otherwise the lead is kept while it plays; it is
// dropped when it stops or goes stale, or when its level stays under quiet_level for quiet_hold_s
// while another deck is at audible_level or more (the hysteresis: a fader wobble does not flip
// it). A new lead is the loudest playing deck at audible_level or more (else the loudest
// playing), ties to the one that started last, then the lower number. In a blend the lead is
// kept unless the section hints show it in its intro or outro and an audible other deck in a
// groove or drop, and it has led for min_lead_s.
// Decks without absolute positions (older players) can lead; their time left is unknown and
// only a change of lead is a new track for them (link_grid.h watch_track needs positions).
#pragma once

#include "analysis/live_analysis.h"
#include "link/decks.h"
#include "link/link_grid.h"

#include <array>
#include <cstdint>
#include <optional>

namespace psyight {

enum class CrossfaderAssign { thru, a, b };

// The mixer's faders as read over its MIDI (phase 10): per channel, 1 to channels.
struct MixerFaders {
    int channels = 4;
    std::array<double, kMaxDecks> fader{}; // 0 to 1.
    double crossfader = 0.5;               // 0: full A, 1: full B.
    std::array<CrossfaderAssign, kMaxDecks> assign{};
};

// Where a deck's track is, when its analysis is known ahead (cases A and B; empty in case C).
enum class SectionHint { intro, groove, breakdown, build, drop, outro };

struct FollowInput {
    std::int64_t now_ns = 0;
    const std::array<DeckState, kMaxDecks> *decks = nullptr;
    std::optional<MixerFaders> faders;
    // The player each mixer channel carries (channel n: player n by default; 0: none).
    std::array<int, kMaxDecks> channel_player{1, 2, 3, 4, 5, 6};
    int forced = 0; // An operator-forced player, 0 for none.
    std::array<std::optional<SectionHint>, kMaxDecks> hints{};
};

struct FollowParams {
    double quiet_level = 0.1;
    double audible_level = 0.25;
    double quiet_hold_s = 1.0;
    double min_lead_s = 2.0;
    double stale_s = 3.0;   // As DeckSet's kDeckStaleNs.
    LiveParams track_rules; // The new-track rules (link_new_track_*), shared with phase 3.
};

enum class FollowEvidence { none, faders, on_air, last_started };
enum class FollowReason { none, forced, chosen, kept, handover };
const char *follow_evidence_name(FollowEvidence evidence);
const char *follow_reason_name(FollowReason reason);

struct FollowState {
    int lead = 0; // 0: none.
    FollowReason reason = FollowReason::none;
    FollowEvidence evidence = FollowEvidence::none;
    std::array<double, kMaxDecks> level{}; // Per deck, 0 to 1.
    std::array<double, kMaxDecks> share{}; // Levels over their sum.
    bool blend = false;                    // Another deck audible beside the lead.
    // The lead's track: length minus position, in track seconds (heard in left_s / (1 + pitch));
    // -1 when unknown.
    double left_s = -1.0;
    long long lead_changes = 0;
    // Lead changes plus new tracks on the lead: phase 3's tracker takes it as its outside
    // generation, so each starts live mode's sections afresh.
    long long generation = 0;
    std::int64_t lead_since_ns = 0;

    bool operator==(const FollowState &) const = default;
};

class FollowEngine {
  public:
    void prepare(const FollowParams &params = {});
    void reset();
    const FollowState &update(const FollowInput &input);
    const FollowState &state() const { return state_; }

  private:
    void set_lead(int deck, FollowReason reason, std::int64_t now_ns);

    FollowParams params_;
    FollowState state_;
    std::int64_t quiet_since_ns_ = -1; // The lead under quiet_level since; -1: not quiet.
    TrackWatch watch_{};
};

} // namespace psyight
