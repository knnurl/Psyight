// Watches an input device's delivery against the steady clock and says when to reopen it.
//
// Why (2026-11-30): three long recordings from the DJM-A9's USB input broke the same way, at
// 5:02, 20:03 and 53:55: from one moment on, the device delivered about 43,100 samples a second
// instead of 48,000, chopped into runs of about 22 samples of music and 32 to 39 of near-silence,
// until the input was stopped; a new start was clean. Psyight's own buffers lost nothing: the
// damage arrived with the samples. The owner's laptop also drops its USB devices on low battery.
// Either way the cure is the same: notice, and reopen the device.
//
// Short delivery: a window (2 s) that received over 4% fewer samples than the clock says it
// should; two in a row reopen the device (one alone can be a stall the next window makes up; the
// fault is about 10% short, normal jitter is within one device period, about 0.5%). Silence: no
// samples at all for 2 s (the device is gone), only for input devices (loopback delivers nothing
// while nothing plays). After a reopen the wait before the next one doubles, from 2 s up to 30 s,
// while the device stays faulty (a device that is gone is retried at that pace); a clean window
// resets it.
//
// A pure state machine over (steady time, samples delivered): tests drive it directly.
#pragma once

#include "core/timebase.h"

#include <algorithm>
#include <cstdint>

namespace psyight {

struct CaptureGuardParams {
    double window_s = 2.0;
    double short_fraction = 0.04; // A window this much short of the clock counts as short.
    int short_windows = 2;        // Short windows in a row: reopen.
    double silent_s = 2.0;        // No samples this long: reopen.
    double retry_s = 2.0;         // The wait after a reopen before another, doubling while faulty.
    double retry_max_s = 30.0;
};

enum class CaptureFault { none, short_delivery, silent };

class CaptureGuard {
  public:
    CaptureGuard(int sample_rate_hz, const CaptureGuardParams &params = {})
        : rate_hz_(sample_rate_hz), p_(params), backoff_s_(params.retry_s) {}

    // Often (the analysis thread): the steady clock and the samples the device delivered so far.
    // Returns the fault when the device should be reopened now.
    CaptureFault update(std::int64_t t_ns, SampleIndex delivered) {
        if (!started_) {
            restart_window(t_ns, delivered);
            started_ = true;
            return CaptureFault::none;
        }
        if (delivered != last_delivered_) {
            last_delivered_ = delivered;
            progress_ns_ = t_ns;
        }
        const bool may = t_ns >= next_allowed_ns_;
        if (seconds(t_ns - progress_ns_) >= p_.silent_s && may) {
            return CaptureFault::silent;
        }
        const double elapsed_s = seconds(t_ns - window_ns_);
        if (elapsed_s < p_.window_s) {
            return CaptureFault::none;
        }
        const double expected = elapsed_s * rate_hz_;
        const auto got = static_cast<double>(delivered - window_delivered_);
        ratio_ = got / expected;
        if (got > 0.0 && ratio_ < 1.0 - p_.short_fraction) {
            ++short_count_;
            deficit_ += static_cast<SampleIndex>(expected - got);
        } else {
            short_count_ = 0;
            deficit_ = 0;
            if (got > 0.0) {
                backoff_s_ = p_.retry_s; // A clean window: the device is well again.
            }
        }
        window_ns_ = t_ns;
        window_delivered_ = delivered;
        return short_count_ >= p_.short_windows && may ? CaptureFault::short_delivery
                                                       : CaptureFault::none;
    }

    // After a reopen (whether or not it worked): a fresh window, and the next reopen waits.
    void reopened(std::int64_t t_ns, SampleIndex delivered) {
        restart_window(t_ns, delivered);
        next_allowed_ns_ = t_ns + static_cast<std::int64_t>(backoff_s_ * 1e9);
        backoff_s_ = std::min(backoff_s_ * 2.0, p_.retry_max_s);
    }

    // Samples the short windows behind the last fault lacked (to analyse and record as silence,
    // so the live clock keeps real time).
    SampleIndex deficit() const { return deficit_; }
    // The last full window's delivery against the clock (1: as it should be).
    double last_ratio() const { return ratio_; }

  private:
    static double seconds(std::int64_t ns) { return static_cast<double>(ns) * 1e-9; }
    void restart_window(std::int64_t t_ns, SampleIndex delivered) {
        window_ns_ = t_ns;
        window_delivered_ = delivered;
        last_delivered_ = delivered;
        progress_ns_ = t_ns;
        short_count_ = 0;
        deficit_ = 0;
    }

    int rate_hz_;
    CaptureGuardParams p_;
    bool started_ = false;
    std::int64_t window_ns_ = 0;
    SampleIndex window_delivered_ = 0;
    SampleIndex last_delivered_ = 0;
    std::int64_t progress_ns_ = 0;
    int short_count_ = 0;
    SampleIndex deficit_ = 0;
    double ratio_ = 1.0;
    double backoff_s_;
    std::int64_t next_allowed_ns_ = 0;
};

} // namespace psyight
