// Live analysis (analysis/live_analysis.h): streaming features against the batch ones, block-size
// invariance of the whole analyser (fixture weights), and the beat loop and section rules driven
// by exact kick times.

#include "analysis/live_analysis.h"
#include "audio/audio_file.h"
#include "audio/capture_guard.h"
#include "audio/live_input.h"
#include "engine/inputs.h"

#include <doctest/doctest.h>
#include <miniaudio.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace psyight;

namespace {

constexpr int kRate = 48000;

std::vector<float> test_signal(int samples) {
    std::vector<float> out(static_cast<size_t>(samples));
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> noise(-0.05f, 0.05f);
    for (int i = 0; i < samples; ++i) {
        const double t = static_cast<double>(i) / kRate;
        const double kick = std::fmod(t, 0.4) < 0.08 ? std::sin(2 * 3.14159265 * 55 * t) : 0.0;
        out[static_cast<size_t>(i)] = static_cast<float>(
            0.4 * std::sin(2 * 3.14159265 * 43.65 * t) + 0.5 * kick + noise(rng));
    }
    return out;
}

// Drives a LiveBeat with kicks, updating sections every 5 ms as the analyser would.
struct BeatRig {
    LiveParams params;
    LiveBeat beat;
    LiveState state;
    double now_s = 0.0;

    BeatRig() {
        beat.prepare(params);
        state.phrase_bars = params.phrase_bars;
    }
    void advance_to(double t_s) {
        for (; now_s + 0.005 <= t_s; now_s += 0.005) {
            beat.update(state, now_s);
        }
    }
    void kick(double t_s) {
        advance_to(t_s);
        ++state.kicks;
        state.last_kick_s = t_s;
        beat.on_kick(state, t_s);
    }
    // Predicted beat phase error at t_s against beats at first_s + k * period_s, in seconds.
    double phase_error_s(double t_s, double first_s, double period_s) const {
        const EngineInputs in = inputs_at(state, t_s);
        const double live = static_cast<double>(in.beat_index) + in.beat_phase;
        const double truth = (t_s - first_s) / period_s;
        return std::remainder(live - truth, 1.0) * period_s;
    }
};

} // namespace

TEST_CASE("live: streaming student features equal the batch features") {
    const std::vector<float> signal = test_signal(kRate * 2 + 100);
    const Result<StudentFeatures> batch = student_features(signal, kRate);
    REQUIRE(batch.ok());
    StudentFeatureStream stream;
    REQUIRE(stream.prepare(kRate).ok());
    const int hop = stream.params().hop_samples;
    std::vector<float> frame(static_cast<size_t>(stream.dims()));
    int different = 0;
    for (int k = 0; k < batch.value().frames; ++k) {
        if (k > 0) {
            stream.push(std::span(signal).subspan(static_cast<size_t>((k - 1) * hop), hop));
        }
        stream.frame(frame);
        different +=
            std::memcmp(frame.data(),
                        batch.value().values.data() + static_cast<size_t>(k) * stream.dims(),
                        frame.size() * sizeof(float)) != 0;
    }
    CHECK(different == 0);
}

TEST_CASE("live: the analysis does not depend on the block size") {
    const Result<StudentModel> model =
        load_student(std::filesystem::path(PSYIGHT_TESTS_DIR) / "data" / "student_fixture");
    REQUIRE(model.ok());
    const std::vector<float> signal = test_signal(kRate * 3);
    std::vector<std::vector<BassNote>> notes;
    std::vector<std::vector<double>> kicks;
    std::vector<LiveState> ends;
    for (const size_t block : {size_t{1}, size_t{480}, size_t{4096}}) {
        LiveAnalyser live;
        REQUIRE(live.prepare(kRate, model.value()).ok());
        live.set_recording(true);
        for (size_t at = 0; at < signal.size(); at += block) {
            live.process(std::span(signal).subspan(at, std::min(block, signal.size() - at)));
        }
        notes.push_back(live.recorded_notes());
        kicks.push_back(live.recorded_kicks());
        ends.push_back(live.state());
    }
    // Input frames 0 to 562 (one per full hop, plus frame 0), less the 2-frame lookahead.
    CHECK(ends[0].frames == kRate * 3 / 256 + 1 - 2);
    for (size_t i = 1; i < ends.size(); ++i) {
        CHECK(kicks[i] == kicks[0]);
        REQUIRE(notes[i].size() == notes[0].size());
        for (size_t n = 0; n < notes[0].size(); ++n) {
            CHECK(notes[i][n].onset_s == notes[0][n].onset_s);
            CHECK(notes[i][n].offset_s == notes[0][n].offset_s);
            CHECK(notes[i][n].pitch_midi == notes[0][n].pitch_midi);
        }
        CHECK(ends[i].frames == ends[0].frames);
        CHECK(ends[i].residual_level == ends[0].residual_level);
        CHECK(ends[i].residual_centroid_hz == ends[0].residual_centroid_hz);
        CHECK(ends[i].bass_notes == ends[0].bass_notes);
    }
}

TEST_CASE("live beat: acquires, locks and predicts a steady kick with jitter") {
    BeatRig rig;
    const double period = 0.4; // 150 BPM.
    std::mt19937 rng(9);
    std::uniform_real_distribution<double> jitter(-0.003, 0.003);
    int locked_after = -1;
    for (int k = 0; k < 64; ++k) {
        rig.kick(1.0 + k * period + jitter(rng));
        if (rig.state.locked && locked_after < 0) {
            locked_after = k + 1;
        }
    }
    CHECK(rig.state.tempo_known);
    REQUIRE(rig.state.locked);
    CHECK(locked_after <= 16);
    CHECK(60.0 / rig.state.period_s == doctest::Approx(150.0).epsilon(0.002));
    for (const double t : {26.5, 26.62, 26.9}) {
        CHECK(std::abs(rig.phase_error_s(t, 1.0, period)) < 0.004);
    }
    // Locked with kicks on every beat: the kick is predicted, not waited for.
    const EngineInputs in = inputs_at(rig.state, 1.0 + 64 * period + 0.01);
    CHECK(in.since_kick_s == doctest::Approx(0.01).epsilon(0.5));
    CHECK(rig.state.section == LiveSection::groove);
}

TEST_CASE("live beat: the tempo is published in whole BPM; a pitched track keeps its phase") {
    for (const double true_bpm : {150.0, 145.6}) {
        CAPTURE(true_bpm);
        BeatRig rig;
        const double period = 60.0 / true_bpm;
        std::mt19937 rng(4);
        std::uniform_real_distribution<double> jitter(-0.003, 0.003);
        for (int k = 0; k < 96; ++k) {
            rig.kick(1.0 + k * period + jitter(rng));
        }
        REQUIRE(rig.state.locked);
        CHECK(60.0 / rig.state.period_s == std::round(true_bpm)); // 150, 146.
        for (const double t : {1.0 + 95.3 * period, 1.0 + 95.7 * period}) {
            CHECK(std::abs(rig.phase_error_s(t, 1.0, period)) < 0.006);
        }
    }
}

TEST_CASE("live beat: follows a tempo ramp and ignores off-beat hits") {
    BeatRig rig;
    double t = 1.0;
    double period = 0.4;
    for (int k = 0; k < 160; ++k) {
        if (k >= 32 && k < 96) {
            period = 60.0 / (150.0 + 2.0 * (k - 32) / 64.0); // 150 to 152 BPM over 64 beats.
        }
        rig.kick(t);
        if (k % 8 == 3) {
            rig.kick(t + 0.5 * period); // An off-beat percussion hit.
        }
        t += period;
    }
    CHECK(rig.state.locked);
    CHECK(60.0 / rig.state.period_s == doctest::Approx(152.0).epsilon(0.002));
    CHECK(std::abs(rig.phase_error_s(t - 0.1, t, period)) < 0.005);
}

TEST_CASE("live beat: a new track at another phase is reacquired") {
    BeatRig rig;
    double t = 1.0;
    for (int k = 0; k < 40; ++k, t += 0.4) {
        rig.kick(t);
    }
    REQUIRE(rig.state.locked);
    const double new_first = t + 0.2; // Half a beat later, and 152 BPM.
    const double new_period = 60.0 / 152.0;
    int relocked_after = -1;
    for (int k = 0; k < 40; ++k) {
        rig.kick(new_first + k * new_period);
        if (k > 4 && rig.state.locked && relocked_after < 0) {
            relocked_after = k + 1;
        }
    }
    CHECK(relocked_after > 0);
    CHECK(relocked_after <= 24);
    CHECK(std::abs(rig.phase_error_s(new_first + 40 * new_period, new_first, new_period)) < 0.005);
}

TEST_CASE("live beat: breakdowns, drops, downbeats and the run rule") {
    BeatRig rig;
    const double period = 0.4;
    const auto beat_s = [&](int b) { return 1.0 + b * period; };
    for (int b = 0; b < 32; ++b) {
        rig.kick(beat_s(b));
    }
    REQUIRE(rig.state.locked);
    // A one-bar fill: the kick misses beats 32 to 35 and returns on 36, a downbeat.
    for (int b = 36; b < 64; ++b) {
        rig.kick(beat_s(b));
    }
    CHECK(rig.state.section == LiveSection::groove);
    EngineInputs in = inputs_at(rig.state, beat_s(40) + 0.01);
    CHECK(in.beat_in_bar == 0);
    CHECK(in.bar_phase < 0.01);
    // Nine bars without a kick run: a breakdown from beat 64; a stray kick on beat 80 does not end
    // it; the kick returning on beat 100 is a drop, for 8 bars, then a groove.
    rig.advance_to(beat_s(73));
    CHECK(rig.state.section == LiveSection::breakdown);
    CHECK(rig.state.section_start_s == doctest::Approx(beat_s(64)).epsilon(1e-3));
    rig.kick(beat_s(80));
    rig.advance_to(beat_s(99));
    CHECK(rig.state.section == LiveSection::breakdown);
    for (int b = 100; b < 140; ++b) {
        rig.kick(beat_s(b));
        if (b == 103) { // The run of 4 that returns on beat 100 is complete.
            CHECK(rig.state.section == LiveSection::drop);
            CHECK(rig.state.section_start_s == doctest::Approx(beat_s(100)).epsilon(1e-3));
            in = inputs_at(rig.state, beat_s(103) + 0.01);
            CHECK(in.bar_index == 0);
            CHECK(in.beat_in_bar == 3);
            CHECK(in.phrase_index == 0);
            CHECK(in.section == "drop");
        }
    }
    CHECK(rig.state.section == LiveSection::groove);
    CHECK(rig.state.section_start_s == doctest::Approx(beat_s(132)).epsilon(1e-3));
}

TEST_CASE("live beat: the section history fields keep their values (Batch E adds, not changes)") {
    // The kick sequence of the test above, then a short breakdown and a groove again. At every
    // section change: the present fields, against their values before Batch E.
    BeatRig rig;
    const auto beat_s = [](int b) { return 1.0 + b * 0.4; };
    struct Row {
        LiveSection section;
        double start_s;
        bool has_previous;
        LiveSection previous_section;
        int previous_occurrence;
        int previous_energy;
        double previous_length_s;
        bool has_earlier = false;
        LiveSection earlier_section = LiveSection::intro;
        int earlier_occurrence = 0;
        int earlier_energy = 1;
        double earlier_length_s = 0.0;
    };
    std::vector<Row> rows;
    int count = 0;
    const auto record = [&] {
        if (rig.state.section_count != count) {
            count = rig.state.section_count;
            const LiveState &s = rig.state;
            rows.push_back({s.section, s.section_start_s, s.has_previous, s.previous_section,
                            s.previous_occurrence, s.previous_energy, s.previous_length_s,
                            s.has_earlier, s.earlier_section, s.earlier_occurrence,
                            s.earlier_energy, s.earlier_length_s});
        }
    };
    const auto kicks = [&](int from, int to) {
        for (int b = from; b < to; ++b) {
            rig.kick(beat_s(b));
            record();
        }
    };
    kicks(0, 32);
    kicks(36, 64);
    for (int b = 64; b < 100; ++b) {
        rig.advance_to(beat_s(b));
        record();
    }
    kicks(100, 160);
    for (int b = 160; b < 180; ++b) { // Five bars without a kick: a breakdown.
        rig.advance_to(beat_s(b));
        record();
    }
    kicks(180, 220);
    // groove, breakdown, drop, groove, breakdown, groove.
    const std::vector<Row> before = {
        {LiveSection::groove, 4.2, false, LiveSection::intro, 0, 1, 4.2},
        {LiveSection::breakdown, 26.6, true, LiveSection::groove, 0, 1, 22.4},
        {LiveSection::drop, 41.0, true, LiveSection::breakdown, 0, 0, 14.4},
        {LiveSection::groove, 53.8, true, LiveSection::drop, 0, 2, 12.8},
        {LiveSection::breakdown, 65.0, true, LiveSection::groove, 1, 1, 11.2},
        {LiveSection::groove, 73.0, true, LiveSection::breakdown, 1, 0, 8.0},
    };
    REQUIRE(rows.size() == before.size());
    for (size_t i = 0; i < rows.size(); ++i) {
        CAPTURE(i);
        CHECK(rows[i].section == before[i].section);
        CHECK(rows[i].start_s == doctest::Approx(before[i].start_s).epsilon(1e-6));
        CHECK(rows[i].has_previous == before[i].has_previous);
        CHECK(rows[i].previous_section == before[i].previous_section);
        CHECK(rows[i].previous_occurrence == before[i].previous_occurrence);
        CHECK(rows[i].previous_energy == before[i].previous_energy);
        CHECK(rows[i].previous_length_s ==
              doctest::Approx(before[i].previous_length_s).epsilon(1e-6));
        // The added fields: the section before the previous one.
        const Row *earlier = i > 0 ? &before[i - 1] : nullptr;
        CHECK(rows[i].has_earlier == (earlier != nullptr && earlier->has_previous));
        if (earlier != nullptr && earlier->has_previous) {
            CHECK(rows[i].earlier_section == earlier->previous_section);
            CHECK(rows[i].earlier_occurrence == earlier->previous_occurrence);
            CHECK(rows[i].earlier_energy == earlier->previous_energy);
            CHECK(rows[i].earlier_length_s ==
                  doctest::Approx(earlier->previous_length_s).epsilon(1e-6));
        }
    }
}

TEST_CASE("live beat: a kick-kick-kick-gap groove is still a groove, not a breakdown then a drop") {
    for (const bool bridges : {true, false}) {
        CAPTURE(bridges);
        BeatRig rig;
        rig.params.run_bridges_a_beat = bridges;
        rig.beat.prepare(rig.params);
        const auto beat_s = [](int b) { return 1.0 + b * 0.4; };
        for (int b = 0; b < 32; ++b) {
            rig.kick(beat_s(b));
        }
        REQUIRE(rig.state.section == LiveSection::groove);
        int sections = rig.state.section_count;
        for (int b = 32; b < 72; ++b) { // Three kicks and a gap, ten bars.
            if (b % 4 != 3) {
                rig.kick(beat_s(b));
            }
        }
        for (int b = 72; b < 88; ++b) {
            rig.kick(beat_s(b));
        }
        if (bridges) {
            CHECK(rig.state.section == LiveSection::groove);
            CHECK(rig.state.section_count == sections); // No breakdown, no drop.
        } else {
            CHECK(rig.state.section_count > sections); // The old rule: a breakdown, then more.
        }
    }
}

TEST_CASE("live beat: a flatness riser in a breakdown is a build; flat texture is not") {
    const double period = 0.4;
    const auto beat_s = [&](int b) { return 1.0 + b * period; };
    const auto breakdown_with = [&](auto flatness_at) {
        BeatRig rig;
        for (int b = 0; b < 32; ++b) {
            rig.kick(beat_s(b));
        }
        REQUIRE(rig.state.locked);
        for (int b = 32; b < 72; ++b) { // Ten bars without a kick.
            rig.state.residual_flatness = flatness_at(b);
            rig.advance_to(beat_s(b + 1));
        }
        return rig.state.section;
    };
    // Tonal for six bars, then a riser climbing to 0.15 over the last four.
    CHECK(breakdown_with([](int b) { return b < 56 ? 0.01 : 0.01 + 0.14 * (b - 56) / 16.0; }) ==
          LiveSection::build);
    // Noisy from the start and fading: texture, not a riser.
    CHECK(breakdown_with([](int b) { return 0.12 - 0.1 * (b - 32) / 40.0; }) ==
          LiveSection::breakdown);
}

TEST_CASE("live inputs: bass, hats and residual from the state") {
    LiveState s;
    s.bass_notes = 3;
    s.bass_active = true;
    s.bass_midi = 28;
    s.bass_onset_s = 10.0;
    s.bass_typical_s = 0.08;
    s.last_hat_s = 10.01;
    s.hats = 7;
    s.residual_level = 0.4;
    EngineInputs in = inputs_at(s, 10.04);
    CHECK(in.bass_active);
    CHECK(in.bass_midi == 28);
    CHECK(in.bass_note_phase == doctest::Approx(0.5));
    CHECK(in.since_hat_s == doctest::Approx(0.03));
    CHECK(in.hats_so_far == 7);
    CHECK(in.residual_level == doctest::Approx(0.4));
    s.bass_active = false;
    s.bass_end_s = 10.06;
    in = inputs_at(s, 10.1);
    CHECK_FALSE(in.bass_active);
    CHECK(in.since_bass_offset_s == doctest::Approx(0.04));
    CHECK(in.since_kick_s == kNever); // No kick yet.
}

TEST_CASE("live input: capture and analysis threads run at real-time pace (null backend)") {
    const Result<StudentModel> loaded =
        load_student(std::filesystem::path(PSYIGHT_TESTS_DIR) / "data" / "student_fixture");
    REQUIRE(loaded.ok());
    LiveInput live(std::make_shared<const StudentModel>(loaded.value()));
    CaptureOptions options;
    options.null_backend = true;
    REQUIRE(live.start(options).ok());
    const auto start = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    const double elapsed_s =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    const double clock_s = static_cast<double>(live.now()) / live.sample_rate_hz();
    const LiveState state = live.state();
    MESSAGE("live clock " << clock_s << " s after " << elapsed_s << " s; analysed to "
                          << state.analysed_s << " s; delay " << live.analysis_delay_ms()
                          << " ms; load " << 100.0 * live.load() << "%");
    CHECK(clock_s == doctest::Approx(elapsed_s).epsilon(0.25));
    CHECK(state.frames > 50);
    CHECK(clock_s - state.analysed_s < 0.1); // The analysis keeps up.
    CHECK(live.dropped() == 0);
    CHECK_FALSE(state.tempo_known); // Silence: no kicks.
    live.stop();
    CHECK_FALSE(live.running());
}

namespace {

// Drives a CaptureGuard with a device delivering 480-sample callbacks at `rate(t_s)` samples a
// second (0: nothing), ticking every 2 ms like the analysis thread, for `seconds`. Returns the
// times (s) the guard asked for a reopen; each is followed by reopened().
std::vector<double> guard_run(CaptureGuard &guard, double seconds,
                              const std::function<double(double)> &rate,
                              std::vector<SampleIndex> *deficits = nullptr) {
    std::vector<double> reopens;
    double owed = 0.0;
    SampleIndex delivered = 0;
    for (std::int64_t t_ns = 0; t_ns < static_cast<std::int64_t>(seconds * 1e9);
         t_ns += 2'000'000) {
        const double t_s = static_cast<double>(t_ns) * 1e-9;
        owed += rate(t_s) * 0.002;
        while (owed >= 480.0) { // Whole device periods only, as WASAPI delivers them.
            delivered += 480;
            owed -= 480.0;
        }
        if (guard.update(t_ns, delivered) != CaptureFault::none) {
            reopens.push_back(t_s);
            if (deficits != nullptr) {
                deficits->push_back(guard.deficit());
            }
            guard.reopened(t_ns, delivered);
        }
    }
    return reopens;
}

} // namespace

TEST_CASE("capture guard: a healthy device, with jitter and a stall it makes up, is left alone") {
    CaptureGuard guard(kRate);
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> jitter(-0.005, 0.005);
    CHECK(guard_run(guard, 120.0, [&](double) { return kRate * (1.0 + jitter(rng)); }).empty());
    CHECK(guard.last_ratio() == doctest::Approx(1.0).epsilon(0.02));
    // A 300 ms stall, then the backlog at once: one short window at most, made up by the next.
    CaptureGuard stalled(kRate);
    CHECK(guard_run(stalled, 30.0, [](double t) {
              return t >= 9.9 && t < 10.2 ? 0.0 : t >= 10.2 && t < 10.5 ? 2.0 * kRate : kRate;
          }).empty());
}

TEST_CASE("capture guard: the DJM-A9's fault (43,100 samples a second) reopens within 6 s") {
    // Measured 2026-11-30 in three recordings: from one moment on, 43,100 to 43,500 a second.
    CaptureGuard guard(kRate);
    std::vector<SampleIndex> deficits;
    const std::vector<double> reopens = guard_run(
        guard, 60.0, [](double t) { return t >= 20.0 ? 43100.0 : static_cast<double>(kRate); },
        &deficits);
    REQUIRE_FALSE(reopens.empty());
    CHECK(reopens.front() > 20.0);
    CHECK(reopens.front() < 26.0);
    // What the short windows lacked: about 10% of the seconds they span (2 to 4 s).
    CHECK(deficits.front() > static_cast<SampleIndex>(0.08 * kRate * 2.0));
    CHECK(deficits.front() < static_cast<SampleIndex>(0.12 * kRate * 4.0));
    // Still faulty: reopened again, never sooner than the last wait (two short windows, 4 s, at
    // first, then the back-off), the waits growing.
    REQUIRE(reopens.size() >= 4);
    for (size_t i = 2; i < reopens.size(); ++i) {
        CHECK(reopens[i] - reopens[i - 1] >= reopens[i - 1] - reopens[i - 2] - 0.01);
    }
    CHECK(reopens.back() - reopens[reopens.size() - 2] > reopens[1] - reopens[0] + 1.0);
    // Once a reopen cures it, no more reopens.
    CaptureGuard cured(kRate);
    double cured_at = 1e9;
    const std::vector<double> once = guard_run(cured, 60.0, [&](double t) {
        return t >= 20.0 && t < cured_at ? 43100.0 : static_cast<double>(kRate);
    });
    REQUIRE_FALSE(once.empty());
    cured_at = once.front();
    CaptureGuard again(kRate);
    CHECK(guard_run(again, 60.0, [&](double t) {
              return t >= 20.0 && t < cured_at ? 43100.0 : static_cast<double>(kRate);
          }).size() == 1);
}

TEST_CASE(
    "capture guard: a device gone (unplugged, the laptop's USB off) is retried, backing off") {
    CaptureGuard guard(kRate);
    const std::vector<double> reopens =
        guard_run(guard, 120.0, [](double t) { return t < 10.0 ? kRate : 0.0; });
    REQUIRE(reopens.size() >= 4);
    CHECK(reopens[0] == doctest::Approx(12.0).epsilon(0.01)); // 2 s without samples.
    CHECK(reopens[1] - reopens[0] == doctest::Approx(2.0).epsilon(0.02));
    CHECK(reopens[2] - reopens[1] == doctest::Approx(4.0).epsilon(0.02));
    CHECK(reopens[3] - reopens[2] == doctest::Approx(8.0).epsilon(0.02));
    for (size_t i = 1; i < reopens.size(); ++i) {
        CHECK(reopens[i] - reopens[i - 1] <= 30.0 + 1e-6);
    }
}

TEST_CASE("capture: restart reopens the device, the clock carries on (null backend)") {
    Capture capture;
    CaptureOptions options;
    options.null_backend = true;
    REQUIRE(capture.open(options).ok());
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const SampleIndex before = capture.captured();
    CHECK(before > 0);
    REQUIRE(capture.restart().ok());
    CHECK(capture.captured() >= before);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(capture.captured() > before + kRate / 20);
    CHECK(capture.device_period_frames() > 0);
    capture.close();
    // A file source has no device to reopen.
    CHECK_FALSE(capture.restart().ok());
}

// On real hardware, skipped in CI: an input device (PSYIGHT_TEST_INPUT names it, e.g.
// "Microphone (2- DJM-A9)"; unset: the default) reopened three times while capturing. Capture
// only, nothing is played.
//   psyight_tests -tc="capture: restart on a real input*" --no-skip
TEST_CASE("capture: restart on a real input device keeps the clock" * doctest::skip()) {
    Capture capture;
    CaptureOptions options;
    options.source = CaptureSource::input;
    char *name = nullptr;
    size_t length = 0;
    if (_dupenv_s(&name, &length, "PSYIGHT_TEST_INPUT") == 0 && name != nullptr) {
        options.device_name = name;
    }
    std::free(name);
    REQUIRE(capture.open(options).ok());
    const auto start = std::chrono::steady_clock::now();
    std::vector<float> sink(1 << 16);
    const auto drain_for = [&](int ms) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < until) {
            while (capture.read(sink) > 0) {
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    drain_for(500);
    for (int i = 0; i < 3; ++i) {
        const SampleIndex before = capture.captured();
        const auto t0 = std::chrono::steady_clock::now();
        REQUIRE(capture.restart().ok());
        const double took_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                .count();
        drain_for(500);
        MESSAGE("restart " << i + 1 << " took " << took_ms << " ms; captured " << before << " -> "
                           << capture.captured());
        CHECK(capture.captured() > before + kRate / 4);
    }
    const double elapsed_s =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    MESSAGE("captured " << static_cast<double>(capture.captured()) / kRate << " s in " << elapsed_s
                        << " s, " << capture.dropped() << " dropped");
    CHECK(capture.dropped() == 0);
    capture.close();
}

TEST_CASE("live: the input gain brings a quiet input to the trained level, holds through silence") {
    const Result<StudentModel> loaded =
        load_student(std::filesystem::path(PSYIGHT_TESTS_DIR) / "data" / "student_fixture");
    REQUIRE(loaded.ok());
    const std::vector<float> signal = test_signal(kRate * 30);
    const auto run = [&](double gain_db, int silence_s) {
        LiveAnalyser live;
        REQUIRE(live.prepare(kRate, loaded.value()).ok());
        std::vector<float> scaled = signal;
        for (float &s : scaled) {
            s *= static_cast<float>(std::pow(10.0, gain_db / 20.0));
        }
        scaled.resize(scaled.size() + static_cast<size_t>(kRate * silence_s), 0.0f);
        for (size_t at = 0; at < scaled.size(); at += 480) {
            live.process(std::span(scaled).subspan(at, std::min<size_t>(480, scaled.size() - at)));
        }
        return live.state().input_gain_db;
    };
    double power = 0.0;
    for (const float s : signal) {
        power += static_cast<double>(s) * s;
    }
    const double level_db = 10.0 * std::log10(power / static_cast<double>(signal.size()));
    REQUIRE(level_db > LiveParams{}.agc_low_db);
    REQUIRE(level_db < LiveParams{}.agc_high_db);
    CHECK(run(0.0, 0) == 0.0); // In the trained range: untouched.
    const double quiet = run(-18.0, 0);
    // Lifted to the trained range's lower edge.
    CHECK(level_db - 18.0 + quiet == doctest::Approx(LiveParams{}.agc_low_db).epsilon(0.05));
    CHECK(run(-18.0, 3) == doctest::Approx(quiet).epsilon(0.01));     // Silence holds it.
    CHECK(run(-40.0, 0) == doctest::Approx(LiveParams{}.agc_max_db)); // Capped.
    CHECK(run(-60.0, 0) == doctest::Approx(0.0)); // Below the silence level: no music, no gain.
}

TEST_CASE("capture: a chosen pair of a device's channels is mixed to mono") {
    const std::array<float, 6> frame{0.1f, 0.3f, 0.5f, 0.7f, 0.2f, -0.2f};
    CHECK(mix_frame(frame.data(), 0, 6) == doctest::Approx(1.6f / 6.0f));
    CHECK(mix_frame(frame.data(), 2, 2) == doctest::Approx(0.6f)); // Channels 3 and 4.
    CHECK(mix_frame(frame.data(), 4, 2) == doctest::Approx(0.0f));
    CHECK(mix_frame(frame.data(), 5, 1) == doctest::Approx(-0.2f)); // The last alone.
}

TEST_CASE("live input: the recording is the analysed input, sample for sample, with its clock") {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "psyight_live_record_test";
    std::error_code error;
    std::filesystem::remove_all(dir, error);
    std::filesystem::create_directories(dir);
    const std::vector<float> signal = test_signal(kRate * 3);
    const std::filesystem::path source = dir / "source.wav";
    {
        const ma_encoder_config config =
            ma_encoder_config_init(ma_encoding_format_wav, ma_format_f32, 1, kRate);
        ma_encoder encoder;
        REQUIRE(ma_encoder_init_file_w(source.c_str(), &config, &encoder) == MA_SUCCESS);
        ma_uint64 written = 0;
        ma_encoder_write_pcm_frames(&encoder, signal.data(), signal.size(), &written);
        ma_encoder_uninit(&encoder);
    }
    const Result<StudentModel> loaded =
        load_student(std::filesystem::path(PSYIGHT_TESTS_DIR) / "data" / "student_fixture");
    REQUIRE(loaded.ok());
    LiveInput live(std::make_shared<const StudentModel>(loaded.value()));
    CaptureOptions options;
    options.source = CaptureSource::file;
    options.file = source;
    const std::filesystem::path record = dir / "recordings" / "take.wav";
    REQUIRE(live.start(options, {}, record).ok());
    CHECK(live.recording() == record);
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    live.stop();
    CHECK(live.record_dropped() == 0);

    Result<AudioBuffer> taken = decode_audio_file(record);
    REQUIRE(taken.ok());
    CHECK(taken.value().sample_rate_hz == kRate);
    const std::vector<float> mono = mono_mix(taken.value());
    CHECK(mono.size() == static_cast<size_t>(std::llround(live.recorded_s() * kRate)));
    REQUIRE(mono.size() > static_cast<size_t>(kRate / 2));
    size_t differ = 0;
    for (size_t i = 0; i < mono.size(); ++i) {
        differ += mono[i] != signal[i % signal.size()];
    }
    CHECK(differ == 0);

    std::ifstream clock(dir / "recordings" / "take.clock.csv");
    std::string line;
    int lines = 0;
    while (std::getline(clock, line)) {
        ++lines;
    }
    CHECK(lines >= 2); // The header, then a line at least at the end.
    clock.close();
    std::filesystem::remove_all(dir, error);
}

TEST_CASE("live beat: the operator sets the downbeat and nudges the beat") {
    BeatRig rig;
    for (int b = 0; b < 32; ++b) {
        rig.kick(1.0 + b * 0.4);
    }
    REQUIRE(rig.state.locked);
    // Pressed 60 ms late on beat 41 (a human on the "one"): beat 41 becomes a downbeat.
    LiveBeat::set_downbeat(rig.state, 1.0 + 41 * 0.4 + 0.06);
    EngineInputs in = inputs_at(rig.state, 1.0 + 41 * 0.4 + 0.01);
    CHECK(in.beat_in_bar == 0);
    // Live beat numbers count from the kick where the tempo was acquired (the 9th).
    CHECK(rig.state.downbeat_beat == std::llround(LiveBeat::position(rig.state, 1.0 + 41 * 0.4)));
    CHECK_FALSE(rig.state.downbeat_from_novelty);
    const double before = inputs_at(rig.state, 20.0).beat_phase;
    LiveBeat::nudge(rig.state, 0.010);
    const double after = inputs_at(rig.state, 20.0).beat_phase;
    CHECK(before - after == doctest::Approx(0.010 / 0.4).epsilon(0.01)); // Beats come later.
    rig.beat.relock(rig.state);
    CHECK_FALSE(rig.state.locked);
    CHECK(rig.state.tempo_known); // The beat keeps running while it measures again.
}

TEST_CASE("live beat: a double trigger on one beat does not break a run") {
    BeatRig rig;
    for (int b = 0; b < 40; ++b) {
        rig.kick(1.0 + b * 0.4);
        if (b > 12) {
            rig.kick(1.0 + b * 0.4 + 0.03); // A second detection 30 ms later, same beat.
        }
    }
    CHECK(rig.state.locked);
    CHECK(rig.state.kick_streak >= 20);
    CHECK(rig.state.section == LiveSection::groove);
    CHECK(60.0 / rig.state.period_s == doctest::Approx(150.0).epsilon(0.002));
}

TEST_CASE("live beat: a run returning soon after a declared breakdown ends it") {
    BeatRig rig;
    const auto beat_s = [](int b) { return 1.0 + b * 0.4; };
    for (int b = 0; b < 24; ++b) {
        rig.kick(beat_s(b));
    }
    // No kick on beats 24 to 31, so a breakdown is declared 2 bars after beat 23; the run that
    // completes on beat 35 started on beat 32, 8 beats after the last run (not more).
    for (int b = 32; b < 40; ++b) {
        rig.kick(beat_s(b));
        if (b == 31 + 1) {
            CHECK(rig.state.section == LiveSection::breakdown);
        }
    }
    CHECK(rig.state.section == LiveSection::groove);
    CHECK(rig.state.section_start_s == doctest::Approx(beat_s(32)).epsilon(1e-3));
}

TEST_CASE("live beat: the riser rises through a build, never falls, and ends with it; energy") {
    const double period = 0.4;
    const auto beat_s = [&](int b) { return 1.0 + b * period; };
    BeatRig rig;
    for (int b = 0; b < 32; ++b) {
        rig.kick(beat_s(b));
    }
    REQUIRE(rig.state.locked);
    CHECK(rig.state.section_energy == 1);
    double last = 0.0;
    bool rose = false;
    for (int b = 32; b < 72; ++b) { // Ten bars without a kick; a riser over the last four.
        rig.state.residual_flatness = b < 56 ? 0.01 : 0.01 + 0.3 * (b - 56) / 16.0;
        rig.advance_to(beat_s(b + 1));
        if (rig.state.section == LiveSection::groove) {
            CHECK(b < 40); // The breakdown is declared after two bars.
        } else if (rig.state.section == LiveSection::breakdown) {
            CHECK(rig.state.riser == 0.0);
            CHECK(rig.state.section_energy == 0);
        } else {
            REQUIRE(rig.state.section == LiveSection::build);
            CHECK(rig.state.riser >= last);
            CHECK(rig.state.section_energy == 1);
            rose = rose || rig.state.riser > 0.5;
            last = rig.state.riser;
        }
    }
    CHECK(rose);
    CHECK(inputs_at(rig.state, beat_s(72)).riser == doctest::Approx(rig.state.riser));
    rig.state.residual_flatness = 0.01;
    for (int b = 72; b < 80; ++b) {
        rig.kick(beat_s(b));
    }
    CHECK(rig.state.section == LiveSection::drop);
    CHECK(rig.state.riser == 0.0);
    CHECK(rig.state.section_energy == 2);
}

TEST_CASE("live: silence ends the music: the beat lets go, then sound brings it back") {
    const Result<StudentModel> model =
        load_student(std::filesystem::path(PSYIGHT_TESTS_DIR) / "data" / "student_fixture");
    REQUIRE(model.ok());
    LiveAnalyser live;
    REQUIRE(live.prepare(kRate, model.value()).ok());
    const std::vector<float> music = test_signal(kRate * 2);
    live.process(music);
    CHECK_FALSE(live.state().silent);
    const std::vector<float> quiet(static_cast<size_t>(kRate), 0.0f);
    live.process(quiet); // One second: not yet.
    CHECK_FALSE(live.state().silent);
    live.process(quiet); // Two: silent (1.5 s), found at about 3.5 s.
    REQUIRE(live.state().silent);
    CHECK(live.state().silent_since_s == doctest::Approx(3.5).epsilon(0.02));
    CHECK_FALSE(live.state().tempo_known);
    CHECK_FALSE(live.state().locked);
    CHECK(live.state().section == LiveSection::intro);
    live.process(music); // Sound again.
    CHECK_FALSE(live.state().silent);
}

TEST_CASE("live beat: on silence a locked beat stops predicting") {
    BeatRig rig;
    for (int b = 0; b < 32; ++b) {
        rig.kick(1.0 + b * 0.4);
    }
    REQUIRE(rig.state.locked);
    REQUIRE(rig.state.tempo_known);
    rig.state.silent = true;
    rig.state.silent_since_s = 14.0;
    rig.beat.on_silence(rig.state);
    CHECK_FALSE(rig.state.tempo_known);
    CHECK_FALSE(rig.state.locked);
    CHECK(rig.state.section == LiveSection::intro);
    const EngineInputs in = inputs_at(rig.state, 20.0);
    CHECK(in.since_kick_s > 6.0); // The last real kick, not a predicted beat.
    CHECK(in.beat_phase == 0.0);
}

TEST_CASE("live beat: the look records follow grooves through short breaks") {
    BeatRig rig;
    const auto beat_s = [](int b) { return 1.0 + b * 0.4; };
    for (int b = 0; b < 64; ++b) {
        rig.kick(beat_s(b));
    }
    REQUIRE(rig.state.section == LiveSection::groove);
    const LiveState::LookRecord first = rig.state.look;
    CHECK_FALSE(first.continued);
    CHECK(first.section == LiveSection::groove);
    // Two short breaks (three kickless bars each would stay a groove: use five) between grooves.
    int b = 64;
    for (int round = 0; round < 2; ++round) {
        for (int k = 0; k < 20; ++k) { // Five bars without a kick: a breakdown under a phrase.
            rig.advance_to(beat_s(b + k));
        }
        b += 20;
        for (int k = 0; k < 24; ++k) {
            rig.kick(beat_s(b + k));
        }
        b += 24;
        CAPTURE(round);
        REQUIRE(rig.state.section == LiveSection::groove);
        CHECK(rig.state.look.continued);
        CHECK(rig.state.look.key == first.key);
        CHECK(rig.state.look.occurrence == first.occurrence);
    }
}
