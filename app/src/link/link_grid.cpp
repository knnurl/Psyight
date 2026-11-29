#include "link/link_grid.h"

#include <algorithm>
#include <cmath>

namespace psyight {

double heard_bpm(const DeckState &deck) { return deck.track_bpm * (1.0 + deck.pitch); }

void ClockBridge::prepare(int sample_rate_hz, const LiveParams &params) {
    sample_rate_hz_ = sample_rate_hz > 0 ? sample_rate_hz : 48000;
    params_ = params;
    reset();
}

void ClockBridge::reset() {
    count_ = 0;
    next_ = 0;
    ref_ns_ = 0;
    ref_live_s_ = 0.0;
    offset_s_ = 0.0;
    rate_ = 1.0;
    residual_rms_ms_ = 0.0;
}

void ClockBridge::add(long long live_clock_samples, std::int64_t steady_ns) {
    live_[static_cast<size_t>(next_)] = live_clock_samples;
    steady_[static_cast<size_t>(next_)] = steady_ns;
    next_ = (next_ + 1) % kMaxPairs;
    count_ = std::min(count_ + 1, kMaxPairs);
    fit();
}

void ClockBridge::fit() {
    const int n = std::min(count_, std::clamp(params_.link_clock_pairs, 1, kMaxPairs));
    const auto at = [&](int i) { // i = 0: the newest pair.
        return static_cast<size_t>((next_ - 1 - i + 2 * kMaxPairs) % kMaxPairs);
    };
    ref_ns_ = steady_[at(0)];
    ref_live_s_ = static_cast<double>(live_[at(0)]) / sample_rate_hz_;
    std::array<double, kMaxPairs> x{}, y{};
    double x_mean = 0.0, y_mean = 0.0, x_min = 0.0;
    for (int i = 0; i < n; ++i) {
        x[static_cast<size_t>(i)] = static_cast<double>(steady_[at(i)] - ref_ns_) * 1e-9;
        y[static_cast<size_t>(i)] =
            static_cast<double>(live_[at(i)]) / sample_rate_hz_ - ref_live_s_;
        x_mean += x[static_cast<size_t>(i)];
        y_mean += y[static_cast<size_t>(i)];
        x_min = std::min(x_min, x[static_cast<size_t>(i)]);
    }
    x_mean /= n;
    y_mean /= n;
    double rate = 1.0;
    if (n >= 2 && -x_min >= params_.link_clock_min_span_s) {
        double sxx = 0.0, sxy = 0.0;
        for (int i = 0; i < n; ++i) {
            const double dx = x[static_cast<size_t>(i)] - x_mean;
            sxx += dx * dx;
            sxy += dx * (y[static_cast<size_t>(i)] - y_mean);
        }
        const double limit = 1e-6 * params_.link_clock_max_drift_ppm;
        rate = sxx > 0.0 ? std::clamp(sxy / sxx, 1.0 - limit, 1.0 + limit) : 1.0;
    }
    rate_ = rate;
    offset_s_ = y_mean - rate * x_mean;
    double squares = 0.0;
    for (int i = 0; i < n; ++i) {
        const double r =
            y[static_cast<size_t>(i)] - (offset_s_ + rate_ * x[static_cast<size_t>(i)]);
        squares += r * r;
    }
    residual_rms_ms_ = 1e3 * std::sqrt(squares / n);
}

double ClockBridge::live_s(std::int64_t steady_ns) const {
    if (count_ == 0) {
        return static_cast<double>(steady_ns) * 1e-9;
    }
    return ref_live_s_ + offset_s_ + rate_ * static_cast<double>(steady_ns - ref_ns_) * 1e-9;
}

std::int64_t ClockBridge::steady_ns(double live_s) const {
    if (count_ == 0) {
        return std::llround(live_s * 1e9);
    }
    return ref_ns_ + std::llround((live_s - ref_live_s_ - offset_s_) / rate_ * 1e9);
}

bool watch_track(TrackWatch &w, const DeckState &d, std::int64_t now_ns, const LiveParams &p) {
    const bool new_id = w.seen && d.track_changes != w.track_changes;
    w.track_changes = d.track_changes;
    if (!d.has_position) {
        w.seen = w.seen || d.track_changes != 0;
        return new_id;
    }
    if (new_id) {
        w.seen = true;
        w.length_s = d.track_length_s;
        w.position_ms = deck_position_ms(d, now_ns);
        return true;
    }
    const double position_ms = deck_position_ms(d, now_ns);
    bool fresh = false;
    if (w.seen) {
        fresh = (d.track_length_s > 0.0 && w.length_s > 0.0 &&
                 std::abs(d.track_length_s - w.length_s) >= p.link_new_track_length_s) ||
                (position_ms <= 1e3 * p.link_new_track_start_s &&
                 w.position_ms - position_ms >= 1e3 * p.link_new_track_jump_s);
    }
    w.seen = true;
    w.length_s = d.track_length_s;
    w.position_ms = position_ms;
    return fresh;
}

void LinkGridTracker::prepare(const LiveParams &params) {
    params_ = params;
    reset();
}

void LinkGridTracker::reset() {
    deck_ = 0;
    present_ = false;
    playing_ = false;
    heard_bpm_ = 0.0;
    generation_ = 0;
    outside_ = -1;
    watch_ = {};
    have_beat_ = false;
    beat_ns_ = 0;
    beat_ = 0;
    anchor_ns_ = 0.0;
    period_ns_ = 0.0;
    downbeat_known_ = false;
    downbeat_beat_ = 0;
}

void LinkGridTracker::update(const DeckState &d, std::int64_t now_ns, long long outside) {
    present_ = d.present;
    if (!d.present) {
        playing_ = false;
        deck_ = 0; // A deck that comes back is a new source.
        return;
    }
    bool fresh = false;
    if (d.number != deck_) {
        deck_ = d.number;
        fresh = true;
        have_beat_ = false;
        downbeat_known_ = false;
        watch_ = {};
    }
    if (outside >= 0 && outside != outside_) {
        fresh = fresh || outside_ >= 0;
        outside_ = outside;
    }
    fresh = watch_track(watch_, d, now_ns, params_) || fresh;
    if (fresh) {
        ++generation_;
    }
    playing_ = d.playing;
    heard_bpm_ = heard_bpm(d);
    if (d.beat_ns == 0 || heard_bpm_ <= 0.0 || (have_beat_ && d.beat_ns == beat_ns_)) {
        return;
    }
    const double period_ns = 60e9 / heard_bpm_;
    if (!have_beat_) {
        have_beat_ = true;
        beat_ = 0;
        anchor_ns_ = static_cast<double>(d.beat_ns);
    } else {
        const auto elapsed_ns = static_cast<double>(d.beat_ns - beat_ns_);
        const long long n = std::max(1LL, std::llround(elapsed_ns / period_ns));
        beat_ += n;
        const double predicted = anchor_ns_ + static_cast<double>(n) * period_ns;
        const double error = static_cast<double>(d.beat_ns) - predicted;
        // A new tempo (the pitch fader moved) re-phases too: the smoothing is for jitter, and
        // would take beats to catch up with the beat that the old tempo placed.
        const bool new_tempo = std::abs(period_ns - period_ns_) > 1e-4 * period_ns;
        anchor_ns_ = new_tempo || std::abs(error) > params_.link_rephase_beats * period_ns
                         ? static_cast<double>(d.beat_ns)
                         : predicted + params_.link_phase_gain * error;
    }
    period_ns_ = period_ns;
    beat_ns_ = d.beat_ns;
    if (d.beat_in_bar >= 1 && d.beat_in_bar <= 4) {
        downbeat_known_ = true;
        downbeat_beat_ = beat_ - (d.beat_in_bar - 1);
    }
}

LinkGrid LinkGridTracker::grid(const ClockBridge &bridge, std::int64_t now_ns) const {
    LinkGrid g;
    g.deck = deck_;
    g.generation = generation_;
    if (!present_ || !playing_ || !have_beat_ || heard_bpm_ <= 0.0 || !bridge.ready()) {
        return g;
    }
    const double period_ns = 60e9 / heard_bpm_;
    if (static_cast<double>(now_ns - beat_ns_) > params_.link_stale_beats * period_ns) {
        return g;
    }
    g.valid = true;
    g.period_s = period_ns * 1e-9 * bridge.rate();
    // The anchor's fraction of a nanosecond is below the bridge's error by far.
    g.anchor_s = bridge.live_s(static_cast<std::int64_t>(std::llround(anchor_ns_)));
    g.anchor_beat = beat_;
    g.downbeat_known = downbeat_known_;
    g.downbeat_beat = downbeat_beat_;
    return g;
}

} // namespace psyight
