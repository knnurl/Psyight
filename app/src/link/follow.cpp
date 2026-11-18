#include "link/follow.h"

#include <algorithm>

namespace psyight {

const char *follow_evidence_name(FollowEvidence evidence) {
    switch (evidence) {
    case FollowEvidence::none:
        return "none";
    case FollowEvidence::faders:
        return "faders";
    case FollowEvidence::on_air:
        return "on air";
    case FollowEvidence::last_started:
        return "last started";
    }
    return "none";
}

const char *follow_reason_name(FollowReason reason) {
    switch (reason) {
    case FollowReason::none:
        return "none";
    case FollowReason::forced:
        return "forced";
    case FollowReason::chosen:
        return "chosen";
    case FollowReason::kept:
        return "kept";
    case FollowReason::handover:
        return "handover";
    }
    return "none";
}

void FollowEngine::prepare(const FollowParams &params) {
    params_ = params;
    reset();
}

void FollowEngine::reset() {
    state_ = FollowState{};
    quiet_since_ns_ = -1;
    watch_ = {};
}

void FollowEngine::set_lead(int deck, FollowReason reason, std::int64_t now_ns) {
    if (deck != state_.lead) {
        ++state_.lead_changes;
        ++state_.generation;
        state_.lead_since_ns = now_ns;
        quiet_since_ns_ = -1;
        watch_ = {};
    }
    state_.lead = deck;
    state_.reason = reason;
}

const FollowState &FollowEngine::update(const FollowInput &in) {
    FollowState &s = state_;
    if (in.decks == nullptr) {
        return s;
    }
    const std::array<DeckState, kMaxDecks> &decks = *in.decks;
    const auto stale_ns = static_cast<std::int64_t>(params_.stale_s * 1e9);
    const auto alive = [&](int number) {
        if (number < 1 || number > kMaxDecks) {
            return false;
        }
        const DeckState &d = decks[static_cast<size_t>(number - 1)];
        return d.present && d.playing && in.now_ns - d.seen_ns <= stale_ns;
    };

    // Levels, from the best evidence there is.
    s.level = {};
    const bool on_air_known =
        std::any_of(decks.begin(), decks.end(), [](const DeckState &d) { return d.on_air_known; });
    if (in.faders) {
        s.evidence = FollowEvidence::faders;
        const MixerFaders &m = *in.faders;
        const double x = std::clamp(m.crossfader, 0.0, 1.0);
        for (int c = 0; c < std::min(m.channels, kMaxDecks); ++c) {
            const auto i = static_cast<size_t>(c);
            const int player = in.channel_player[i];
            if (!alive(player)) {
                continue;
            }
            const double side = m.assign[i] == CrossfaderAssign::a ? std::min(1.0, 2.0 * (1.0 - x))
                                : m.assign[i] == CrossfaderAssign::b ? std::min(1.0, 2.0 * x)
                                                                     : 1.0;
            double &level = s.level[static_cast<size_t>(player - 1)];
            level = std::max(level, std::clamp(m.fader[i], 0.0, 1.0) * side);
        }
    } else if (on_air_known) {
        s.evidence = FollowEvidence::on_air;
        for (int c = 0; c < kMaxDecks; ++c) {
            const auto i = static_cast<size_t>(c);
            const int player = in.channel_player[i];
            if (alive(player) && decks[i].on_air_known && decks[i].on_air) {
                s.level[static_cast<size_t>(player - 1)] = 1.0;
            }
        }
    } else {
        s.evidence = FollowEvidence::last_started;
        for (int d = 1; d <= kMaxDecks; ++d) {
            s.level[static_cast<size_t>(d - 1)] = alive(d) ? 1.0 : 0.0;
        }
    }
    double sum = 0.0;
    for (const double level : s.level) {
        sum += level;
    }
    for (size_t i = 0; i < s.share.size(); ++i) {
        s.share[i] = sum > 0.0 ? s.level[i] / sum : 0.0;
    }

    // The best playing deck other than `except`: the loudest, then the last started, then the
    // lower number; only audible ones when `audible`, only those whose hint is a groove or a
    // drop when `entering`.
    const auto best = [&](int except, bool audible, bool entering) {
        int pick = 0;
        for (int d = 1; d <= kMaxDecks; ++d) {
            const auto i = static_cast<size_t>(d - 1);
            if (d == except || !alive(d) || (audible && s.level[i] < params_.audible_level)) {
                continue;
            }
            if (entering &&
                !(in.hints[i] == SectionHint::groove || in.hints[i] == SectionHint::drop)) {
                continue;
            }
            if (pick == 0) {
                pick = d;
                continue;
            }
            const auto j = static_cast<size_t>(pick - 1);
            if (s.level[i] > s.level[j] ||
                (s.level[i] == s.level[j] && decks[i].started_ns > decks[j].started_ns)) {
                pick = d;
            }
        }
        return pick;
    };

    const bool forced_present = in.forced >= 1 && in.forced <= kMaxDecks &&
                                decks[static_cast<size_t>(in.forced - 1)].present;
    if (forced_present) {
        set_lead(in.forced, FollowReason::forced, in.now_ns);
    } else {
        bool keep = alive(s.lead);
        if (keep) {
            const double level = s.level[static_cast<size_t>(s.lead - 1)];
            if (level < params_.quiet_level) {
                quiet_since_ns_ = quiet_since_ns_ < 0 ? in.now_ns : quiet_since_ns_;
            } else {
                quiet_since_ns_ = -1;
            }
            const bool quiet_long =
                quiet_since_ns_ >= 0 &&
                static_cast<double>(in.now_ns - quiet_since_ns_) >= params_.quiet_hold_s * 1e9;
            if (quiet_long && best(s.lead, true, false) != 0) {
                keep = false;
            }
        }
        if (keep) {
            const std::optional<SectionHint> &hint = in.hints[static_cast<size_t>(s.lead - 1)];
            const bool lead_ending = hint == SectionHint::intro || hint == SectionHint::outro;
            const int incoming = lead_ending ? best(s.lead, true, true) : 0;
            if (incoming != 0 &&
                static_cast<double>(in.now_ns - s.lead_since_ns) >= params_.min_lead_s * 1e9) {
                set_lead(incoming, FollowReason::handover, in.now_ns);
            } else if (s.reason == FollowReason::forced || best(s.lead, true, false) != 0) {
                s.reason = FollowReason::kept; // Kept in a blend, or the operator let go.
            }
        } else {
            int next = best(s.lead, true, false);
            if (next == 0) {
                next = best(s.lead, false, false);
            }
            if (next != 0 || s.lead != 0) {
                set_lead(next, next != 0 ? FollowReason::chosen : FollowReason::none, in.now_ns);
            }
        }
    }

    s.blend = false;
    for (int d = 1; d <= kMaxDecks; ++d) {
        s.blend = s.blend ||
                  (d != s.lead && s.level[static_cast<size_t>(d - 1)] >= params_.audible_level);
    }

    // The lead's track: a new one is a new generation; the time left.
    s.left_s = -1.0;
    if (s.lead != 0) {
        const DeckState &lead = decks[static_cast<size_t>(s.lead - 1)];
        if (watch_track(watch_, lead, in.now_ns, params_.track_rules)) {
            ++s.generation;
        }
        if (lead.has_position && lead.track_length_s > 0.0) {
            s.left_s = std::max(0.0, lead.track_length_s - deck_position_ms(lead, in.now_ns) / 1e3);
        }
    }
    return s;
}

} // namespace psyight
