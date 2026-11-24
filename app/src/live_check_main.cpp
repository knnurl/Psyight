// psyight_live_check: runs the live analysis (analysis/live_analysis.h) over a file as if it were
// arriving live, and measures it against the file-mode analysis of the same audio.
//
//   psyight_live_check <audio> [--block <samples>] [--student <weights>] [--trace <from s> <to s>]
//                      [--show <project.psyproj> [--dwell] [--commit-bars <n>] [--resume]]
//                      [--set] [--gain-db <dB>]
//
// Feeds the decoded mono mix in blocks (default 480 samples, a 10 ms WASAPI period) and reports:
// kicks against the file analysis's (stems when they exist) at +-20 ms; when the tempo was
// measured and the loop locked; the tempo and beat phase against the file grid (the labelled one
// when the track has labels) once locked, and how often the bar position agrees; the live bass
// notes against the labels' complete regions and against the file-mode student; the live section
// changes beside the file sections; and the processing cost per hop. --trace prints the beat state
// at each kick between two times; --show renders the project's show from the live state as live
// mode does and prints a timeline (between --trace's times when given). --dwell, with --show,
// then prints the live scene dwell over the frames rendered: scene changes per minute (a change of
// SceneMix::to at a new section, or when a breakdown held by live_breakdown_commit_bars commits;
// rotations and variations inside a section are not changes), the
// complete dwells in phrases (under a half, a half to one, one to two, over two; all, and with
// the dwells a drop or build brought in aside), each dwell under a phrase with its time and the
// sections before, during and after, and the live breakdowns by length in bars with how many a
// drop followed; then, for each live drop, the time from its start to the first frame that shows
// its scene alone, and the share of build time the tension and the riser spend within 0.05 of
// their build's highest. --commit-bars <n> and --resume override the project's
// live_breakdown_commit_bars and live_resume (Batch E candidates). Works with --set (DJ sets).
// Local tracks only.
//
// The link (docs/PLAN_FOLLOW_MODE.md, phase 3): --link <log> replays a packet log beside the
// audio (the clock pairs from --link-clock, by default the recording's <name>.clock.csv), the
// source deck --link-deck (1) giving live mode its grid; --link-ideal synthesises the log a
// CDJ-3000 on deck 1 would send for the labelled grid (--link-bpm-scale, --link-phase-beats and
// --link-delay-ms make it wrong or late, --link-drift-ppm sets the clocks' drift, 20 by default;
// --link-fallback-share overrides LiveParams::link_fallback_share;
// --write-link <prefix> keeps <prefix>.jsonl and <prefix>.clock.csv). An ideal link is a ceiling,
// not the field figure. --score-sections scores the live sections against the labelled ones
// (score_sections: boundaries within a bar, bars agreeing). --clock-check <csv> [<until s>] fits
// the clock bridge to a recording's clock file (up to a live time) and exits. Without these flags
// the output is as before.

#include "analysis/live_analysis.h"
#include "analysis/scoring.h"
#include "analysis/track_analysis.h"
#include "audio/audio_file.h"
#include "core/paths.h"
#include "engine/automation.h"
#include "engine/inputs.h"
#include "engine/limiters.h"
#include "engine/variations.h"
#include "io/labels.h"
#include "io/project.h"
#include "io/section_marks.h"
#include "io/stems.h"
#include "link/decks.h"
#include "link/link_grid.h"
#include "link/packet.h"
#include "link/prodjlink.h"
#include "ml/student.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <string>
#include <vector>

using namespace psyight;

namespace {

std::vector<BassNoteLabel> as_events(const std::vector<double> &times_s) {
    std::vector<BassNoteLabel> out;
    for (const double t : times_s) {
        out.push_back({t, t + 0.01, 0, 0.0, false, false, 1.0});
    }
    return out;
}

void print_notes(const char *name, const NoteScore &s) {
    std::printf("  %s: %d reference, %d live, %d matched: P %.3f, R %.3f, F %.3f; pitch %.3f; "
                "offsets |median| %.1f ms; gate MAE %.3f\n",
                name, s.reference_count, s.estimate_count, s.matched_count, s.onset_precision,
                s.onset_recall, s.onset_f, s.pitch_accuracy, 1e3 * s.offset_error_abs_median_s,
                s.gate_ratio_mae);
}

// The lit share of a frame: pixels at or above luminance 0.05.
double lit_share(const Frame &frame) {
    size_t lit = 0;
    for (const Rgb &c : frame) {
        lit += luminance(c) >= 0.05;
    }
    return frame.empty() ? 0.0 : static_cast<double>(lit) / static_cast<double>(frame.size());
}

double mean_luminance(const Frame &frame) {
    double sum = 0.0;
    for (const Rgb &c : frame) {
        sum += luminance(c);
    }
    return frame.empty() ? 0.0 : sum / static_cast<double>(frame.size());
}

// A scene held from one section change to the next change of scene (--dwell).
struct SceneDwell {
    double start_s = 0.0;
    double end_s = 0.0;
    int scene = 0;
    const char *section = ""; // The section that brought the scene in.
    double phrase_s = 0.0;    // At the dwell's end.
    double phrases() const { return phrase_s > 0.0 ? (end_s - start_s) / phrase_s : 0.0; }
};

// --dwell: scene changes per minute, dwells in phrases (all, and drops and builds aside), every
// dwell under a phrase with the sections around it, and the live breakdowns by length.
void print_dwell(const std::vector<SceneDwell> &dwells, const std::vector<LiveState> &states,
                 double shown_s) {
    const size_t changes = dwells.empty() ? 0 : dwells.size() - 1;
    std::printf("  scene dwell (a change of scene at a new section; rotations and variations "
                "inside a section aside): %zu changes in %.1f min, %.2f per minute\n",
                changes, shown_s / 60.0, shown_s > 0.0 ? 60.0 * changes / shown_s : 0.0);
    // The last dwell runs to the end of the file: it is not complete.
    std::array<int, 4> all{}, aside{};
    const auto bin = [](double phrases) {
        return phrases < 0.5 ? 0 : phrases < 1.0 ? 1 : phrases <= 2.0 ? 2 : 3;
    };
    for (size_t i = 0; i + 1 < dwells.size(); ++i) {
        const size_t b = static_cast<size_t>(bin(dwells[i].phrases()));
        ++all[b];
        const std::string section = dwells[i].section;
        aside[b] += section != "drop" && section != "build";
    }
    const int complete = all[0] + all[1] + all[2] + all[3];
    const int complete_aside = aside[0] + aside[1] + aside[2] + aside[3];
    std::printf("  dwell in phrases, %d complete (drops and builds aside: %d): under 0.5 %d (%d), "
                "0.5 to 1 %d (%d), 1 to 2 %d (%d), over 2 %d (%d); under a phrase %.1f%% "
                "(%.1f%%)\n",
                complete, complete_aside, all[0], aside[0], all[1], aside[1], all[2], aside[2],
                all[3], aside[3], complete > 0 ? 100.0 * (all[0] + all[1]) / complete : 0.0,
                complete_aside > 0 ? 100.0 * (aside[0] + aside[1]) / complete_aside : 0.0);
    for (size_t i = 0; i + 1 < dwells.size(); ++i) {
        if (dwells[i].phrases() < 1.0) {
            std::printf("    short dwell %.1f s (%.2f phrases): %s > %s > %s\n", dwells[i].start_s,
                        dwells[i].phrases(), i > 0 ? dwells[i - 1].section : "start",
                        dwells[i].section, dwells[i + 1].section);
        }
    }
    // Live breakdowns, by the declared sections: length to the next one, in bars of the tempo
    // then, and whether a drop followed (directly or after a build).
    struct Declared {
        LiveSection section;
        double start_s;
        double bar_s;
    };
    std::vector<Declared> declared;
    int count = 0;
    for (const LiveState &st : states) {
        if (st.section_count != count) {
            count = st.section_count;
            declared.push_back(
                {st.section, st.section_start_s, 4.0 * (st.tempo_known ? st.period_s : 0.5)});
        }
    }
    std::array<int, 4> lengths{}, to_drop{};
    for (size_t i = 0; i + 1 < declared.size(); ++i) {
        if (declared[i].section != LiveSection::breakdown) {
            continue;
        }
        const double bars = (declared[i + 1].start_s - declared[i].start_s) / declared[i].bar_s;
        const size_t b = bars < 4.0 ? 0 : bars < 8.0 ? 1 : bars < 16.0 ? 2 : 3;
        ++lengths[b];
        const LiveSection next = declared[i + 1].section;
        to_drop[b] +=
            next == LiveSection::drop || (next == LiveSection::build && i + 2 < declared.size() &&
                                          declared[i + 2].section == LiveSection::drop);
    }
    std::printf("  live breakdowns by length in bars (then a drop, directly or after a build): "
                "under 4 %d (%d), 4 to 7 %d (%d), 8 to 15 %d (%d), 16 and over %d (%d)\n",
                lengths[0], to_drop[0], lengths[1], to_drop[1], lengths[2], to_drop[2], lengths[3],
                to_drop[3]);
}

// Live figures measured on the rendered frames with --dwell, beside the dwells.
struct LiveFigures {
    std::vector<double> drop_scene_s; // Per live drop: its start to the first frame showing it.
    double build_s = 0.0;             // Frames in builds...
    double tension_top_s = 0.0;       // ...with the tension within 0.05 of its build's highest...
    double riser_top_s = 0.0;         // ...and the riser within 0.05 of its build's highest.
};

void print_live_figures(const LiveFigures &f) {
    std::vector<double> d = f.drop_scene_s;
    std::sort(d.begin(), d.end());
    std::printf("  drop scene: %zu live drops, from the drop's start to the first frame showing it "
                "alone: median %.2f s, max %.2f s\n",
                d.size(), d.empty() ? 0.0 : d[d.size() / 2], d.empty() ? 0.0 : d.back());
    std::printf("  builds: %.0f s; within 0.05 of the build's highest: tension %.0f%% of build "
                "time, riser %.0f%%\n",
                f.build_s, f.build_s > 0.0 ? 100.0 * f.tension_top_s / f.build_s : 0.0,
                f.build_s > 0.0 ? 100.0 * f.riser_top_s / f.build_s : 0.0);
}

// --show: the project's show rendered from the live states as live mode renders it (automation,
// the scene mix and the fade on silence; no limiters), at 60 fps. Prints a line every 2 s (only
// between --trace's times when given): the section, the scene, the automation's brightness, the
// intensity and riser, the mean luminance and lit share, and each of the scene's layers alone.
// With --dwell, then the scene dwell figures (print_dwell) over the frames rendered, the time
// from each live drop to its scene and the tension against the riser through builds.
// --commit-bars and --resume override the project's live_breakdown_commit_bars and live_resume.
int show_timeline(const std::vector<LiveState> &states, const std::filesystem::path &path,
                  double from_s, double to_s, double duration_s, bool dwell,
                  std::optional<int> commit_bars, bool resume) {
    Result<Project> loaded = load_project(path);
    if (!loaded) {
        std::fprintf(stderr, "%s\n", loaded.error().message.c_str());
        return 1;
    }
    if (commit_bars || resume) {
        loaded.value().automation.live_breakdown_commit_bars =
            commit_bars.value_or(loaded.value().automation.live_breakdown_commit_bars);
        loaded.value().automation.live_resume |= resume;
        std::printf("  automation overrides: live_breakdown_commit_bars %d, live_resume %s\n",
                    loaded.value().automation.live_breakdown_commit_bars,
                    loaded.value().automation.live_resume ? "on" : "off");
    }
    const Project &project = loaded.value();
    const Rig rig = rig_of(project);
    constexpr std::uint64_t kSeed = 1; // ShowConfig's.
    const SceneVariants variants = all_variations(project.scenes, project.automation.vary, kSeed);
    constexpr double kSilenceFadeS = 2.0; // As output/show.cpp.
    constexpr double kFps = 60.0;
    constexpr double kEveryS = 2.0;
    if (from_s < 0.0) {
        from_s = 0.0;
        to_s = duration_s;
    }
    std::printf("  show from the live state (%s), every %.0f s from %.0f to %.0f s:\n",
                path_to_utf8(path.filename()).c_str(), kEveryS, from_s, to_s);
    std::printf("    time  section    scene (weight)        bright intens riser  lum   lit  "
                "layers alone (lum)\n");
    ModMemory memory;
    size_t k = 0;
    double next_print_s = from_s;
    std::vector<SceneDwell> dwells;
    long long dwell_event = 0; // The section count, twice, plus one once a breakdown commits.
    double shown_s = 0.0;
    LiveFigures figures;
    int drop_seen = 0; // The section count of the last live drop measured.
    std::vector<std::pair<double, double>> build_frames; // Tension and riser in this build.
    int build_count = 0;
    const auto end_build = [&] {
        double top_tension = 0.0, top_riser = 0.0;
        for (const auto &[tension, riser] : build_frames) {
            top_tension = std::max(top_tension, tension);
            top_riser = std::max(top_riser, riser);
        }
        for (const auto &[tension, riser] : build_frames) {
            figures.build_s += 1.0 / kFps;
            figures.tension_top_s += tension >= top_tension - 0.05 ? 1.0 / kFps : 0.0;
            figures.riser_top_s += riser >= top_riser - 0.05 ? 1.0 / kFps : 0.0;
        }
        build_frames.clear();
    };
    for (long long f = 0; static_cast<double>(f) / kFps <= std::min(to_s, duration_s); ++f) {
        const double t_s = static_cast<double>(f) / kFps;
        while (k + 1 < states.size() && states[k + 1].analysed_s <= t_s) {
            ++k;
        }
        const LiveState &s = states[k];
        EngineInputs inputs = inputs_at(s, t_s);
        inputs.macros = project.macro_values;
        const SceneMix mix = automate_live(project.scenes, s, inputs, project.automation, -1);
        if (dwell) {
            shown_s = t_s;
            const char *section = s.silent ? "silent" : live_section_name(s.section);
            // A section change, or a waiting breakdown committing (live_breakdown_commit_bars):
            // a change of scene then is not a rotation.
            const double wait_s = project.automation.live_breakdown_commit_bars * 4.0 *
                                  (s.tempo_known ? s.period_s : 0.5);
            const bool committed =
                s.section != LiveSection::breakdown || t_s - s.section_start_s >= wait_s;
            const long long event = 2LL * s.section_count + (committed ? 1 : 0);
            if (dwells.empty() || (event != dwell_event && mix.to != dwells.back().scene)) {
                if (!dwells.empty()) {
                    dwells.back().end_s = t_s;
                }
                dwells.push_back({t_s, t_s, mix.to, section, 0.0});
            }
            dwell_event = event;
            dwells.back().end_s = t_s;
            dwells.back().phrase_s = 4.0 * s.phrase_bars * (s.tempo_known ? s.period_s : 0.5);
            if (!s.silent && s.section == LiveSection::drop && s.section_count != drop_seen &&
                mix.from < 0) {
                drop_seen = s.section_count;
                figures.drop_scene_s.push_back(t_s - s.section_start_s);
            }
            const bool in_build = !s.silent && s.section == LiveSection::build;
            if (!build_frames.empty() && (!in_build || s.section_count != build_count)) {
                end_build();
            }
            if (in_build) {
                build_count = s.section_count;
                build_frames.emplace_back(inputs.tension, inputs.riser);
            }
        }
        Frame frame = render_mix(project.scenes, mix, rig, inputs, project.palettes, kSeed, &memory,
                                 &variants);
        if (s.silent) {
            const double fade =
                std::clamp(1.0 - (t_s - s.silent_since_s) / kSilenceFadeS, 0.0, 1.0);
            for (Rgb &c : frame) {
                c = scaled(c, fade);
            }
        }
        if (t_s + 1e-9 < next_print_s) {
            continue;
        }
        next_print_s += kEveryS;
        const bool in_scene = mix.to >= 0 && mix.to < static_cast<int>(project.scenes.size());
        char scene[40];
        std::snprintf(scene, sizeof(scene), "%s (%.2f)",
                      in_scene ? project.scenes[static_cast<size_t>(mix.to)].name.c_str() : "none",
                      mix.from >= 0 ? mix.to_weight : 1.0);
        std::printf("    %5.0f  %-9s  %-20s  %5.2f  %5.2f  %4.2f  %5.3f  %3.0f%% ", t_s,
                    s.silent ? "silent" : live_section_name(s.section), scene, mix.brightness,
                    inputs.intensity, inputs.riser, mean_luminance(frame),
                    100.0 * lit_share(frame));
        if (in_scene) {
            const Scene &whole = project.scenes[static_cast<size_t>(mix.to)];
            for (const Layer &layer : whole.layers) {
                Scene one;
                one.palette = whole.palette;
                one.layers.push_back(layer);
                one.layers.back().blend = BlendMode::add;
                std::printf(
                    " %s %.3f", layer.effect->name(),
                    mean_luminance(render_scene(one, rig, inputs, project.palettes, kSeed)));
            }
        }
        std::printf("\n");
    }
    if (dwell) {
        end_build();
        print_dwell(dwells, states, shown_s);
        print_live_figures(figures);
    }
    return 0;
}

// --- The link (phase 3 of docs/PLAN_FOLLOW_MODE.md) ---

struct ClockPair {
    long long live_samples = 0;
    std::int64_t steady_ns = 0;
};

// A live recording's clock file: live_clock_samples,steady_clock_ns,utc after a header.
Result<std::vector<ClockPair>> read_clock(const std::filesystem::path &path) {
    std::ifstream in(path);
    if (!in) {
        return Error{"cannot read the clock file " + path_to_utf8(path)};
    }
    std::vector<ClockPair> pairs;
    std::string line;
    std::getline(in, line); // The header.
    while (std::getline(in, line)) {
        ClockPair p;
        long long steady = 0;
        if (sscanf_s(line.c_str(), "%lld,%lld", &p.live_samples, &steady) == 2) {
            p.steady_ns = steady;
            pairs.push_back(p);
        }
    }
    if (pairs.empty()) {
        return Error{"no clock pairs in " + path_to_utf8(path)};
    }
    return pairs;
}

// The steady clock at a live time, interpolated between the pairs (extrapolated at 1 s per s
// beyond them): when a packet stamped then had arrived, for the replay.
std::int64_t steady_at(const std::vector<ClockPair> &pairs, double live_s, int sr) {
    const double samples = live_s * sr;
    if (pairs.size() < 2) {
        return pairs[0].steady_ns +
               std::llround((samples - static_cast<double>(pairs[0].live_samples)) / sr * 1e9);
    }
    size_t i = 1;
    while (i + 1 < pairs.size() && static_cast<double>(pairs[i].live_samples) < samples) {
        ++i;
    }
    const ClockPair &a = pairs[i - 1];
    const ClockPair &b = pairs[i];
    const double span = static_cast<double>(b.live_samples - a.live_samples);
    const double f = span > 0.0 ? (samples - static_cast<double>(a.live_samples)) / span : 0.0;
    return a.steady_ns + std::llround(f * static_cast<double>(b.steady_ns - a.steady_ns));
}

// --link-ideal: the packets a CDJ-3000 on deck 1 would send for the labelled track, playing
// from 0 s at 0% pitch: a beat packet on every beat of the labelled grid (the BPM scaled by
// bpm_scale and the beats moved by phase_beats, to make it wrong), absolute positions every
// 30 ms, keep-alives every 1.5 s; each packet delay_ms before the room hears it. The steady clock
// runs drift_ppm slow against the capture clock from an arbitrary origin, and the clock pairs (one
// a second) are up to 10 ms late, as a WASAPI packet makes them (seeded, so runs repeat).
struct IdealLink {
    double bpm_scale = 1.0;
    double phase_beats = 0.0;
    double delay_ms = 0.0;
    double drift_ppm = 20.0;
};

void synthesise_link(const LabelGrid &grid, double duration_s, int sr, const IdealLink &o,
                     std::vector<LinkPacket> &packets, std::vector<ClockPair> &pairs) {
    constexpr std::int64_t kOrigin = 10'000'000'000'000;
    const auto steady = [&](double live_s) {
        return kOrigin + std::llround(live_s * 1e9 / (1.0 + 1e-6 * o.drift_ppm));
    };
    std::mt19937 rng(1);
    std::uniform_real_distribution<double> late(0.0, 0.010);
    pairs.clear();
    for (double t = 0.0; t <= duration_s + 1.0; t += 1.0) {
        pairs.push_back({std::llround(std::max(0.0, t - late(rng)) * sr), steady(t)});
    }
    const auto packet = [&](double heard_s, int port, std::vector<std::uint8_t> bytes) {
        LinkPacket p;
        p.t_ns = steady(heard_s - 1e-3 * o.delay_ms);
        p.port = port;
        p.src = "169.254.0.1";
        p.bytes = std::move(bytes);
        return p;
    };
    packets.clear();
    const double bpm = grid.bpm * o.bpm_scale;
    const double period_s = 60.0 / bpm;
    const double first_s = first_downbeat_in_audio_s(grid) + o.phase_beats * 60.0 / grid.bpm;
    const auto first_k = static_cast<long long>(std::ceil(-first_s / period_s));
    const auto beat_ms = static_cast<std::uint32_t>(std::lround(1e3 * period_s));
    for (long long k = first_k; first_s + static_cast<double>(k) * period_s < duration_s; ++k) {
        const int in_bar = static_cast<int>(((k % 4) + 4) % 4) + 1;
        const prodjlink::Beat beat{"CDJ-3000",
                                   1,
                                   bpm,
                                   0.0,
                                   in_bar,
                                   beat_ms,
                                   beat_ms * static_cast<std::uint32_t>(5 - in_bar)};
        packets.push_back(packet(first_s + static_cast<double>(k) * period_s, prodjlink::kBeatPort,
                                 prodjlink::encode(beat)));
    }
    const double length_s = std::round(duration_s);
    for (long long i = 0; 0.03 * static_cast<double>(i) < duration_s; ++i) {
        const double t = 0.03 * static_cast<double>(i);
        const prodjlink::Position position{"CDJ-3000", 1, length_s, 1e3 * t, 0.0, bpm};
        packets.push_back(packet(t, prodjlink::kBeatPort, prodjlink::encode(position)));
    }
    for (long long i = 0; 1.5 * static_cast<double>(i) < duration_s; ++i) {
        const prodjlink::KeepAlive keep{"CDJ-3000", 1, {169, 254, 0, 1}};
        packets.push_back(packet(1.5 * static_cast<double>(i), prodjlink::kAnnouncePort,
                                 prodjlink::encode(keep)));
    }
    std::stable_sort(packets.begin(), packets.end(),
                     [](const LinkPacket &a, const LinkPacket &b) { return a.t_ns < b.t_ns; });
}

// The link fed beside the audio, block by block, as the analysis thread would: the clock pairs
// counted so far into the bridge, the packets arrived by the block's end into the decks, the
// source deck through the tracker, the grid to the analyser.
struct LinkFeed {
    std::vector<LinkPacket> packets;
    std::vector<ClockPair> pairs;
    int deck = 1;
    int sr = 48000;
    DeckSet decks;
    ClockBridge bridge;
    LinkGridTracker tracker;
    size_t next_packet = 0;
    size_t next_pair = 0;

    void prepare(int sample_rate_hz) {
        sr = sample_rate_hz;
        bridge.prepare(sr);
        tracker.prepare();
    }
    LinkGrid before_block(size_t end_sample) {
        while (next_pair < pairs.size() &&
               pairs[next_pair].live_samples <= static_cast<long long>(end_sample)) {
            bridge.add(pairs[next_pair].live_samples, pairs[next_pair].steady_ns);
            ++next_pair;
        }
        const std::int64_t now_ns = steady_at(pairs, static_cast<double>(end_sample) / sr, sr);
        while (next_packet < packets.size() && packets[next_packet].t_ns <= now_ns) {
            decks.apply(packets[next_packet]);
            ++next_packet;
        }
        decks.expire(now_ns);
        tracker.update(*decks.deck(deck), now_ns);
        return tracker.grid(bridge, now_ns);
    }
};

// --clock-check: the bridge on a recording's clock file, causally: each pair predicted from the
// pairs before it (the bridge extrapolates up to a second), then the whole file's rate; pairs
// after until_s (live clock) are left out.
int clock_check(const std::filesystem::path &path, double until_s) {
    Result<std::vector<ClockPair>> pairs = read_clock(path);
    if (!pairs) {
        std::fprintf(stderr, "%s\n", pairs.error().message.c_str());
        return 1;
    }
    constexpr int kSr = 48000;
    std::erase_if(pairs.value(), [&](const ClockPair &p) {
        return static_cast<double>(p.live_samples) / kSr > until_s;
    });
    if (pairs.value().empty()) {
        return 1;
    }
    ClockBridge bridge;
    bridge.prepare(kSr);
    std::vector<double> errors_ms;
    for (const ClockPair &p : pairs.value()) {
        if (bridge.pairs() >= 10) {
            errors_ms.push_back(std::abs(
                1e3 * (bridge.live_s(p.steady_ns) - static_cast<double>(p.live_samples) / kSr)));
        }
        bridge.add(p.live_samples, p.steady_ns);
    }
    const ClockPair &a = pairs.value().front();
    const ClockPair &b = pairs.value().back();
    const double steady_s = static_cast<double>(b.steady_ns - a.steady_ns) * 1e-9;
    const double whole_ppm =
        1e6 * (static_cast<double>(b.live_samples - a.live_samples) / kSr / steady_s - 1.0);
    std::printf("%s: %zu pairs over %.0f s (at %d Hz); the capture clock against the steady one "
                "over the whole file %+.1f ppm, the bridge's last fit %+.1f ppm, residual RMS "
                "%.2f ms\n",
                path_to_utf8(path.filename()).c_str(), pairs.value().size(), steady_s, kSr,
                whole_ppm, 1e6 * (bridge.rate() - 1.0), bridge.residual_rms_ms());
    std::printf("  each pair predicted from those before it (%zu): |error| median %.2f ms, p95 "
                "%.2f ms, max %.2f ms\n",
                errors_ms.size(), percentile(errors_ms, 0.5), percentile(errors_ms, 0.95),
                percentile(errors_ms, 1.0));
    return 0;
}

// The link's effect on the live run: when the grid came, the delay measured, the status changes.
void print_link(const LiveAnalyser &live, const LinkFeed &feed, const std::string &source) {
    const std::vector<LiveState> &states = live.recorded_states();
    double first_s = -1.0, delay_at_s = -1.0;
    std::string changes;
    int shown = 0;
    LinkStatus status = LinkStatus::none;
    long long generation = -1;
    int generations = 0;
    for (const LiveState &s : states) {
        if (first_s < 0.0 && s.link_status == LinkStatus::following) {
            first_s = s.analysed_s;
        }
        if (delay_at_s < 0.0 && s.link_delay_known) {
            delay_at_s = s.analysed_s;
        }
        if (s.link_generation != generation) {
            generation = s.link_generation;
            generations += generation >= 0 ? 1 : 0;
        }
        if (s.link_status != status) {
            status = s.link_status;
            if (shown++ < 12) {
                char text[48];
                std::snprintf(text, sizeof(text), " %s@%.1f", link_status_name(status),
                              s.analysed_s);
                changes += text;
            }
        }
    }
    const LiveState &end = live.state();
    std::printf("  link: %s, deck %d, %zu packets; clock bridge %d pairs, %+.1f ppm, residual "
                "RMS %.2f ms\n",
                source.c_str(), feed.deck, feed.packets.size(), feed.bridge.pairs(),
                1e6 * (feed.bridge.rate() - 1.0), feed.bridge.residual_rms_ms());
    std::printf(
        "  link grid: first followed at %.2f s, first kick at %.2f s; delay %s %.1f ms (known at "
        "%.1f s); fallbacks %d, adoptions %d, generations %d; status changes:%s%s\n",
        first_s, live.recorded_kicks().empty() ? -1.0 : live.recorded_kicks().front(),
        end.link_delay_known ? "measured" : "not measured", end.link_delay_ms, delay_at_s,
        end.link_fallbacks, end.link_adoptions, generations,
        changes.empty() ? " none" : changes.c_str(), shown > 12 ? " ..." : "");
}

// --score-sections: the live sections as labels (in hindsight: each declared section from its
// start, replacing any declared before it that start later), scored against the labelled ones.
std::vector<SectionLabel> live_section_labels(const std::vector<LiveState> &states) {
    std::vector<SectionLabel> out{{0.0, "intro", "", ""}};
    int count = 0;
    for (const LiveState &s : states) {
        if (s.section_count == count) {
            continue;
        }
        count = s.section_count;
        const double start = std::max(0.0, s.section_start_s);
        while (!out.empty() && out.back().start_s >= start - 1e-9) {
            out.pop_back();
        }
        out.push_back({start, live_section_name(s.section), "", ""});
    }
    if (out.front().start_s > 0.0) {
        out.insert(out.begin(), SectionLabel{0.0, "intro", "", ""});
    }
    return out;
}

void print_section_score(const Labels &labels, const LiveAnalyser &live, double duration_s,
                         const std::filesystem::path &audio_path) {
    if (labels.sections.empty()) {
        std::printf("  sections vs labels: none labelled\n");
        return;
    }
    const SectionScore s = score_sections(
        labels.sections, live_section_labels(live.recorded_states()), labels.grid, duration_s);
    std::printf("  sections vs labels (%s, %s): boundaries within a bar %d labelled, %d live, %d "
                "matched: P %.3f, R %.3f, F %.3f; bars agreeing %d of %d (%.1f%%)\n",
                labels.sections_done ? "done" : "not done",
                held_out_track(path_to_utf8(audio_path.filename())) ? "held out" : "tune",
                s.labelled_boundaries, s.detected_boundaries, s.matched, s.precision(), s.recall(),
                s.f1(), s.bars_agreeing, s.bars, 100.0 * s.bar_accuracy());
}

void print_live_sections(const LiveAnalyser &live) {
    int count = 0;
    for (const LiveState &s : live.recorded_states()) {
        if (s.section_count != count) {
            count = s.section_count;
            std::printf(" %s@%.0f(+%.0f)", live_section_name(s.section), s.section_start_s,
                        s.analysed_s - s.section_start_s);
        }
    }
    std::printf("\n  (live: start@time(+seconds until it was known))\n");
}

// A run of kicks a steady interval apart, as found in hindsight.
struct KickRun {
    std::vector<double> times_s;
    double period_s = 0.0;
};

// The whole set's kicks in runs: each kick one period after the last (or two: a missed one);
// kicks between beats (off-beat percussion, double triggers) are skipped.
std::vector<KickRun> kick_runs(const std::vector<double> &kicks) {
    std::vector<KickRun> runs;
    KickRun run;
    for (const double t : kicks) {
        if (!run.times_s.empty()) {
            const double ioi = t - run.times_s.back();
            if (run.times_s.size() == 1) {
                if (ioi < 0.25) {
                    continue;
                }
                if (ioi <= 0.55) {
                    run.period_s = ioi;
                    run.times_s.push_back(t);
                    continue;
                }
            } else {
                const double r = ioi / run.period_s;
                if (r < 0.92) {
                    continue;
                }
                if (std::abs(r - 1.0) <= 0.08 || std::abs(r - 2.0) <= 0.16) {
                    run.period_s += 0.2 * (ioi / std::round(r) - run.period_s);
                    run.times_s.push_back(t);
                    continue;
                }
            }
            runs.push_back(std::move(run));
            run = {};
        }
        run.times_s.push_back(t);
    }
    if (!run.times_s.empty()) {
        runs.push_back(std::move(run));
    }
    return runs;
}

// --set: a DJ set has no file-mode reference (file mode assumes one tempo for the whole file), so
// the live run is measured against its own kicks seen in hindsight. Runs of run_kicks kicks or
// more are the grooves; a run after drop_after_bars bars without one is a drop (live mode's rule,
// known in hindsight). Measured: the predicted beat at each kick of a run from its fifth, the
// times the loop lost its lock, and the drops live mode declared, how late, and the false ones.
void set_report(const LiveAnalyser &live) {
    const LiveParams params;
    const std::vector<LiveState> &states = live.recorded_states();
    std::vector<KickRun> runs = kick_runs(live.recorded_kicks());
    std::erase_if(runs, [&](const KickRun &r) {
        return static_cast<int>(r.times_s.size()) < params.run_kicks;
    });
    std::vector<double> drops_s;
    size_t kicks_in_runs = 0;
    std::vector<double> periods;
    for (size_t i = 0; i < runs.size(); ++i) {
        kicks_in_runs += runs[i].times_s.size();
        periods.push_back(runs[i].period_s);
        if (i > 0) {
            const double gap_beats =
                (runs[i].times_s.front() - runs[i - 1].times_s.back()) / runs[i].period_s;
            if (gap_beats >= 4.0 * params.drop_after_bars - 0.5) {
                drops_s.push_back(runs[i].times_s.front());
            }
        }
    }
    // The state that predicted time t: the last one analysed up to t.
    const auto state_at = [&](double t) -> const LiveState * {
        const auto it =
            std::upper_bound(states.begin(), states.end(), t,
                             [](double v, const LiveState &s) { return v < s.analysed_s; });
        return it == states.begin() ? nullptr : &*(it - 1);
    };
    std::vector<double> abs_ms;
    size_t evaluated = 0;
    for (const KickRun &run : runs) {
        for (size_t k = 4; k < run.times_s.size(); ++k) {
            const double t = run.times_s[k];
            const LiveState *s = state_at(t);
            ++evaluated;
            if (s == nullptr || !s->locked) {
                continue;
            }
            const EngineInputs in = inputs_at(*s, t);
            const double beat = static_cast<double>(in.beat_index) + in.beat_phase;
            abs_ms.push_back(std::abs(std::remainder(beat, 1.0)) * s->period_s * 1e3);
        }
    }
    int lost = 0;
    bool was_locked = false;
    struct Declared {
        LiveSection section;
        double start_s, known_s;
    };
    std::vector<Declared> declared;
    int count = 0;
    for (const LiveState &s : states) {
        lost += was_locked && !s.locked;
        was_locked = s.locked;
        if (s.section_count != count) {
            count = s.section_count;
            declared.push_back({s.section, s.section_start_s, s.analysed_s});
        }
    }
    constexpr double kMatchS = 1.0;
    int caught = 0, as_groove = 0;
    std::vector<double> latency_s;
    std::vector<double> missed_s;
    for (const double t : drops_s) {
        const auto near = [&](LiveSection section) {
            return std::find_if(declared.begin(), declared.end(), [&](const Declared &d) {
                return d.section == section && std::abs(d.start_s - t) <= kMatchS;
            });
        };
        if (const auto d = near(LiveSection::drop); d != declared.end()) {
            ++caught;
            latency_s.push_back(d->known_s - t);
        } else {
            as_groove += near(LiveSection::groove) != declared.end();
            missed_s.push_back(t);
        }
    }
    int false_drops = 0;
    for (const Declared &d : declared) {
        if (d.section == LiveSection::drop &&
            std::none_of(drops_s.begin(), drops_s.end(),
                         [&](double t) { return std::abs(d.start_s - t) <= kMatchS; })) {
            ++false_drops;
        }
    }
    std::printf("  hindsight: %zu runs of %d+ kicks (median period %.0f ms), %zu kicks in them; "
                "%zu drops (a run after %d+ bars without one)\n",
                runs.size(), params.run_kicks, 1e3 * percentile(periods, 0.5), kicks_in_runs,
                drops_s.size(), params.drop_after_bars);
    std::printf("  beat at the kicks of a run (from its fifth): locked at %.1f%% of %zu; error "
                "|median| %.1f ms, |p95| %.1f ms, within 20 ms %.1f%%; lock lost %d times\n",
                evaluated > 0 ? 100.0 * static_cast<double>(abs_ms.size()) / evaluated : 0.0,
                evaluated, percentile(abs_ms, 0.5), percentile(abs_ms, 0.95),
                abs_ms.empty()
                    ? 0.0
                    : 100.0 *
                          static_cast<double>(std::count_if(abs_ms.begin(), abs_ms.end(),
                                                            [](double e) { return e <= 20.0; })) /
                          static_cast<double>(abs_ms.size()),
                lost);
    std::printf("  drops: caught %d of %zu (known after median %.1f s, max %.1f s), called a "
                "groove %d, missed %zu; live drops matching none %d\n",
                caught, drops_s.size(), latency_s.empty() ? 0.0 : percentile(latency_s, 0.5),
                latency_s.empty() ? 0.0 : percentile(latency_s, 1.0), as_groove, missed_s.size(),
                false_drops);
    if (!missed_s.empty()) {
        std::printf("  missed drops at:");
        for (size_t i = 0; i < missed_s.size() && i < 16; ++i) {
            std::printf(" %.0f", missed_s[i]);
        }
        std::printf("%s s\n", missed_s.size() > 16 ? " ..." : "");
    }

    // Live drops matching no hindsight drop, by what hindsight saw there: a drop declared late
    // (1 to 6 s after one), inside a run (the kicks never stopped), before a run after a gap
    // too short for a drop, or something else.
    int late = 0, in_run = 0, short_gap = 0, other = 0;
    std::string listed;
    for (const Declared &d : declared) {
        if (d.section != LiveSection::drop ||
            std::any_of(drops_s.begin(), drops_s.end(),
                        [&](double t) { return std::abs(d.start_s - t) <= kMatchS; })) {
            continue;
        }
        const double s = d.start_s;
        char what[64];
        if (std::any_of(drops_s.begin(), drops_s.end(),
                        [&](double t) { return s - t > kMatchS && s - t <= 6.0; })) {
            ++late;
            std::snprintf(what, sizeof(what), " %.0f:late", s);
        } else if (const auto r = std::find_if(runs.begin(), runs.end(),
                                               [&](const KickRun &k) {
                                                   return s >= k.times_s.front() + kMatchS &&
                                                          s <= k.times_s.back();
                                               });
                   r != runs.end()) {
            ++in_run;
            std::snprintf(what, sizeof(what), " %.0f:in-run", s);
        } else if (const auto n = std::find_if(runs.begin(), runs.end(),
                                               [&](const KickRun &k) {
                                                   return k.times_s.front() >= s - kMatchS &&
                                                          k.times_s.front() <= s + 4.0;
                                               });
                   n != runs.end() && n != runs.begin()) {
            ++short_gap;
            const double gap_beats = (n->times_s.front() - (n - 1)->times_s.back()) / n->period_s;
            std::snprintf(what, sizeof(what), " %.0f:gap%.0f", s, gap_beats);
        } else {
            ++other;
            std::snprintf(what, sizeof(what), " %.0f:other", s);
        }
        listed += what;
    }
    if (!listed.empty()) {
        std::printf("  false drops: late %d, in a run %d, after a short gap %d, other %d:%s\n",
                    late, in_run, short_gap, other, listed.c_str());
    }

    // A faster drop rule: kick fragments (2 or 3 steady kicks, not a run) inside the gaps that
    // end in a drop would fire it falsely.
    const std::vector<KickRun> all = kick_runs(live.recorded_kicks());
    int twos = 0, threes = 0, gaps_with_fragment = 0;
    for (size_t i = 1; i < runs.size(); ++i) {
        const double from = runs[i - 1].times_s.back();
        const double to = runs[i].times_s.front();
        if ((to - from) / runs[i].period_s < 4.0 * params.drop_after_bars - 0.5) {
            continue;
        }
        bool any = false;
        for (const KickRun &k : all) {
            if (k.times_s.front() > from && k.times_s.back() < to) {
                twos += k.times_s.size() == 2;
                threes += k.times_s.size() == 3;
                any |= k.times_s.size() >= 2;
            }
        }
        gaps_with_fragment += any;
    }
    std::printf(
        "  inside the %zu drop gaps: %d fragments of 2 kicks, %d of 3; %d gaps hold at least "
        "one (a drop on the 2nd kick would fire falsely in them)\n",
        drops_s.size(), twos, threes, gaps_with_fragment);

    // Builds: how long, and when the riser reached its top.
    std::vector<double> build_s, to_full_s;
    double full_time_s = 0.0, build_time_s = 0.0;
    for (size_t i = 0; i < states.size();) {
        if (states[i].section != LiveSection::build) {
            ++i;
            continue;
        }
        const int section = states[i].section_count;
        const double start = states[i].section_start_s;
        double full_at = -1.0, last = start;
        for (; i < states.size() && states[i].section_count == section; ++i) {
            if (full_at < 0.0 && states[i].riser >= 0.99) {
                full_at = states[i].analysed_s;
            }
            last = states[i].analysed_s;
        }
        build_s.push_back(last - start);
        build_time_s += last - start;
        if (full_at >= 0.0) {
            to_full_s.push_back(full_at - start);
            full_time_s += last - full_at;
        }
    }
    if (!build_s.empty()) {
        std::printf(
            "  builds: %zu, median %.0f s (longest %.0f s); riser at its top in %zu of them, "
            "median %.0f s in; %.0f%% of build time spent at the top\n",
            build_s.size(), percentile(build_s, 0.5), percentile(build_s, 1.0), to_full_s.size(),
            to_full_s.empty() ? 0.0 : percentile(to_full_s, 0.5),
            build_time_s > 0.0 ? 100.0 * full_time_s / build_time_s : 0.0);
    }
}

} // namespace

int wmain(int argc, wchar_t **argv) {
    std::filesystem::path audio_path;
    std::filesystem::path weights = "data/m4/student.weights";
    std::filesystem::path project_path;
    bool set_mode = false;
    bool dwell = false;
    std::optional<int> commit_bars;
    bool resume = false;
    double gain_db = 0.0; // Applied to the live input only (a mixer's master level knob).
    int block = 480;
    double trace_from_s = -1.0, trace_to_s = -1.0;
    std::filesystem::path link_log, link_clock, write_link;
    bool link_ideal = false;
    bool score_against_labels = false;
    int link_deck = 1;
    IdealLink ideal;
    LiveParams live_params;
    for (int i = 1; i < argc; ++i) {
        if (std::wcscmp(argv[i], L"--clock-check") == 0 && i + 1 < argc) {
            return clock_check(argv[i + 1], i + 2 < argc ? _wtof(argv[i + 2]) : 1e12);
        } else if (std::wcscmp(argv[i], L"--link") == 0 && i + 1 < argc) {
            link_log = argv[++i];
        } else if (std::wcscmp(argv[i], L"--link-clock") == 0 && i + 1 < argc) {
            link_clock = argv[++i];
        } else if (std::wcscmp(argv[i], L"--link-deck") == 0 && i + 1 < argc) {
            link_deck = std::clamp(_wtoi(argv[++i]), 1, kMaxDecks);
        } else if (std::wcscmp(argv[i], L"--link-ideal") == 0) {
            link_ideal = true;
        } else if (std::wcscmp(argv[i], L"--link-bpm-scale") == 0 && i + 1 < argc) {
            ideal.bpm_scale = _wtof(argv[++i]);
        } else if (std::wcscmp(argv[i], L"--link-phase-beats") == 0 && i + 1 < argc) {
            ideal.phase_beats = _wtof(argv[++i]);
        } else if (std::wcscmp(argv[i], L"--link-delay-ms") == 0 && i + 1 < argc) {
            ideal.delay_ms = _wtof(argv[++i]);
        } else if (std::wcscmp(argv[i], L"--link-drift-ppm") == 0 && i + 1 < argc) {
            ideal.drift_ppm = _wtof(argv[++i]);
        } else if (std::wcscmp(argv[i], L"--write-link") == 0 && i + 1 < argc) {
            write_link = argv[++i];
        } else if (std::wcscmp(argv[i], L"--link-fallback-share") == 0 && i + 1 < argc) {
            live_params.link_fallback_share = _wtof(argv[++i]);
        } else if (std::wcscmp(argv[i], L"--score-sections") == 0) {
            score_against_labels = true;
        } else if (std::wcscmp(argv[i], L"--block") == 0 && i + 1 < argc) {
            block = std::max(1, _wtoi(argv[++i]));
        } else if (std::wcscmp(argv[i], L"--trace") == 0 && i + 2 < argc) {
            trace_from_s = _wtof(argv[++i]);
            trace_to_s = _wtof(argv[++i]);
        } else if (std::wcscmp(argv[i], L"--student") == 0 && i + 1 < argc) {
            weights = argv[++i];
        } else if (std::wcscmp(argv[i], L"--show") == 0 && i + 1 < argc) {
            project_path = argv[++i];
        } else if (std::wcscmp(argv[i], L"--set") == 0) {
            set_mode = true;
        } else if (std::wcscmp(argv[i], L"--dwell") == 0) {
            dwell = true;
        } else if (std::wcscmp(argv[i], L"--commit-bars") == 0 && i + 1 < argc) {
            commit_bars = std::clamp(_wtoi(argv[++i]), 0, 8);
        } else if (std::wcscmp(argv[i], L"--resume") == 0) {
            resume = true;
        } else if (std::wcscmp(argv[i], L"--gain-db") == 0 && i + 1 < argc) {
            gain_db = _wtof(argv[++i]);
        } else {
            audio_path = argv[i];
        }
    }
    if (audio_path.empty()) {
        std::fprintf(stderr, "usage: psyight_live_check <audio> [--block <samples>] "
                             "[--student <weights>] [--trace <from s> <to s>] [--show "
                             "<project> [--dwell] [--commit-bars <n>] [--resume]] [--set] "
                             "[--gain-db <dB>] [--score-sections] [--link <log> [--link-clock "
                             "<csv>] | --link-ideal [--link-bpm-scale <k>] [--link-phase-beats "
                             "<x>] [--link-delay-ms <ms>] [--link-drift-ppm <ppm>] [--write-link "
                             "<prefix>]] [--link-deck <n>] [--link-fallback-share <x>]\n"
                             "       psyight_live_check --clock-check <clock.csv> [<until s>]\n");
        return 2;
    }
    const Result<StudentModel> model = load_student(weights);
    Result<AudioBuffer> audio = decode_audio_file(audio_path);
    if (!model || !audio) {
        std::fprintf(stderr, "%s\n", (!model ? model.error() : audio.error()).message.c_str());
        return 1;
    }
    const int sr = audio.value().sample_rate_hz;
    std::vector<float> mono = mono_mix(audio.value());

    // The file-mode reference: stems when they exist, the labelled grid when there are labels.
    TrackAnalysisOptions options;
    options.source = analysis_stems_exist(stem_paths_for(audio_path)) ? AnalysisSource::stems
                                                                      : AnalysisSource::mix;
    Labels labels;
    const bool labelled = std::filesystem::exists(labels_path_for(audio_path));
    if (labelled) {
        if (Result<Labels> l = load_labels(labels_path_for(audio_path)); l) {
            labels = l.value();
            options.grid =
                Grid{labels.grid.bpm, seconds_to_samples(labels.grid.first_downbeat_s, sr), sr};
        }
    }
    std::optional<TrackAnalysis> file;
    if (!set_mode) {
        Result<TrackAnalysis> analysed = analyse_track(mono, sr, audio_path, options);
        if (!analysed) {
            std::fprintf(stderr, "file analysis: %s\n", analysed.error().message.c_str());
            return 1;
        }
        file = std::move(analysed.value());
    }
    if (gain_db != 0.0) { // After the file-mode reference, which keeps the file's level.
        const auto gain = static_cast<float>(std::pow(10.0, gain_db / 20.0));
        for (float &s : mono) {
            s *= gain;
        }
    }

    // The link: a packet log with its recording's clock, or the ideal one from the labels.
    std::optional<LinkFeed> feed;
    std::string link_source;
    if (link_ideal || !link_log.empty()) {
        feed.emplace();
        feed->prepare(sr);
        feed->deck = link_deck;
        if (link_ideal) {
            if (!labelled || labels.grid.bpm <= 0.0) {
                std::fprintf(stderr, "--link-ideal needs the track's labelled grid\n");
                return 1;
            }
            synthesise_link(labels.grid, static_cast<double>(mono.size()) / sr, sr, ideal,
                            feed->packets, feed->pairs);
            char text[160];
            std::snprintf(text, sizeof(text),
                          "ideal from the labelled grid (BPM x%.4f, %+.2f beat, %.0f ms ahead, "
                          "clock %+.0f ppm)",
                          ideal.bpm_scale, ideal.phase_beats, ideal.delay_ms, ideal.drift_ppm);
            link_source = text;
            if (!write_link.empty()) {
                std::ofstream log(std::filesystem::path(write_link).concat(".jsonl"),
                                  std::ios::binary);
                for (const LinkPacket &p : feed->packets) {
                    log << link_packet_line(p);
                }
                std::ofstream clock(std::filesystem::path(write_link).concat(".clock.csv"),
                                    std::ios::binary);
                clock << "live_clock_samples,steady_clock_ns,utc\n";
                for (const ClockPair &p : feed->pairs) {
                    clock << p.live_samples << ',' << p.steady_ns << ",\n";
                }
            }
        } else {
            Result<std::vector<LinkPacket>> packets = read_link_log(link_log);
            if (link_clock.empty()) {
                link_clock = audio_path;
                link_clock.replace_extension(".clock.csv"); // As live input records it.
            }
            Result<std::vector<ClockPair>> pairs = read_clock(link_clock);
            if (!packets || !pairs) {
                std::fprintf(stderr, "%s\n",
                             (!packets ? packets.error() : pairs.error()).message.c_str());
                return 1;
            }
            feed->packets = std::move(packets.value());
            feed->pairs = std::move(pairs.value());
            link_source = "log " + path_to_utf8(link_log.filename()) + " with " +
                          path_to_utf8(link_clock.filename());
        }
    }

    LiveAnalyser live;
    if (Result<void> r = live.prepare(sr, model.value(), live_params); !r) {
        std::fprintf(stderr, "%s\n", r.error().message.c_str());
        return 1;
    }
    live.set_recording(true);
    std::vector<double> block_us;
    for (size_t at = 0; at < mono.size(); at += static_cast<size_t>(block)) {
        const size_t n = std::min(static_cast<size_t>(block), mono.size() - at);
        if (feed) {
            live.set_link(feed->before_block(at + n));
        }
        const auto start = std::chrono::steady_clock::now();
        live.process(std::span(mono).subspan(at, n));
        block_us.push_back(
            std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start)
                .count());
    }
    const double duration_s = static_cast<double>(mono.size()) / sr;
    std::sort(block_us.begin(), block_us.end());
    double total_us = 0.0;
    for (const double us : block_us) {
        total_us += us;
    }
    if (set_mode) {
        std::printf("%s: %.1f s, live analysis in blocks of %d samples at %+.0f dB; reference: "
                    "its own kicks in hindsight (--set)\n",
                    path_to_utf8(audio_path.filename()).c_str(), duration_s, block, gain_db);
    } else {
        std::printf("%s: %.1f s, live analysis in blocks of %d samples at %+.0f dB; reference: "
                    "file mode from the %s%s\n",
                    path_to_utf8(audio_path.filename()).c_str(), duration_s, block, gain_db,
                    options.source == AnalysisSource::stems ? "stems" : "mix",
                    labelled ? ", labelled grid" : ", detected grid");
    }
    std::printf("  cost: %.2f%% of real time; per block median %.0f us, p99 %.0f us, max %.0f us\n",
                100.0 * total_us * 1e-6 / duration_s, block_us[block_us.size() / 2],
                block_us[block_us.size() * 99 / 100], block_us.back());
    std::printf("  decision latency: kicks %.1f ms, bass onsets %.1f ms (plus up to one %.1f ms "
                "hop)\n",
                1e3 * (live.state().latency_s - 2.0 * live.frame_s()), 1e3 * live.state().latency_s,
                1e3 * live.frame_s());
    if (feed) {
        print_link(live, *feed, link_source);
    }

    // --trace a b: the beat state at every kick between a and b seconds.
    long long kicks_seen = 0;
    for (const LiveState &s : live.recorded_states()) {
        if (s.kicks != kicks_seen) {
            kicks_seen = s.kicks;
            if (s.last_kick_s >= trace_from_s && s.last_kick_s <= trace_to_s) {
                std::printf("  kick %.3f s: beat %lld, streak %d, last run beat %lld, error %+.1f "
                            "ms, %s, %s\n",
                            s.last_kick_s, s.last_kick_beat, s.kick_streak, s.last_run_beat,
                            s.last_error_ms, s.locked ? "locked" : "not locked",
                            live_section_name(s.section));
            }
        }
    }

    if (set_mode) {
        set_report(live);
        std::printf("  live sections:");
        print_live_sections(live);
        if (!project_path.empty()) {
            return show_timeline(live.recorded_states(), project_path, trace_from_s, trace_to_s,
                                 duration_s, dwell, commit_bars, resume);
        }
        return 0;
    }
    const TrackAnalysis &f = *file;

    // Kicks.
    const NoteScore kicks =
        score_notes(as_events(f.bass.kick_times_s), as_events(live.recorded_kicks()), 1.0, {});
    std::printf("  kicks: %d file, %d live, %d matched within 20 ms: P %.3f, R %.3f, F %.3f\n",
                kicks.reference_count, kicks.estimate_count, kicks.matched_count,
                kicks.onset_precision, kicks.onset_recall, kicks.onset_f);

    // Beat: after lock, the predicted beat against the file grid.
    const Grid &grid = f.grid;
    const double file_beat_s = 60.0 / grid.bpm;
    double tempo_at_s = -1.0, lock_at_s = -1.0;
    std::vector<double> phase_errors_ms;
    long long bar_checks = 0, bar_agree = 0;
    std::array<long long, 4> bar_offsets{}; // Live beat in bar minus file's, mod 4.
    for (const LiveState &s : live.recorded_states()) {
        if (s.tempo_known && tempo_at_s < 0.0) {
            tempo_at_s = s.analysed_s;
        }
        if (s.locked && lock_at_s < 0.0) {
            lock_at_s = s.analysed_s;
        }
        if (!s.locked || s.frames % 16 != 0) {
            continue;
        }
        const double t = s.analysed_s;
        const EngineInputs in = inputs_at(s, t);
        const double live_beat = static_cast<double>(in.beat_index) + in.beat_phase;
        const double file_slot = grid.slot_position(seconds_to_samples(t, sr));
        const double file_beat = file_slot / kSlotsPerBeat;
        const double phase = std::remainder(live_beat - file_beat, 1.0); // In beats.
        phase_errors_ms.push_back(1e3 * phase * file_beat_s);
        const auto file_beat_in_bar =
            static_cast<int>(((static_cast<long long>(std::floor(file_beat)) % 4) + 4) % 4);
        // Compare bar positions only where the two agree on the beat (half a beat).
        if (std::abs(phase) < 0.25) {
            const int live_in_bar = static_cast<int>(
                ((static_cast<long long>(std::llround(std::floor(live_beat - phase))) -
                  s.downbeat_beat) %
                     4 +
                 4) %
                4);
            ++bar_checks;
            bar_agree += live_in_bar == file_beat_in_bar;
            ++bar_offsets[static_cast<size_t>(((live_in_bar - file_beat_in_bar) % 4 + 4) % 4)];
        }
    }
    const LiveState &end = live.state();
    std::printf("  tempo measured at %.1f s, locked at %.1f s; final %.3f BPM (file %.3f)\n",
                tempo_at_s, lock_at_s, end.tempo_known ? 60.0 / end.period_s : 0.0, grid.bpm);
    if (!phase_errors_ms.empty()) {
        std::vector<double> abs_ms;
        for (const double e : phase_errors_ms) {
            abs_ms.push_back(std::abs(e));
        }
        std::printf("  beat phase after lock (live minus file, %zu checks): median %+.1f ms, "
                    "|median| %.1f ms, |p95| %.1f ms; within 20 ms %.1f%%; bar position agrees "
                    "%.1f%%\n",
                    phase_errors_ms.size(), percentile(phase_errors_ms, 0.5),
                    percentile(abs_ms, 0.5), percentile(abs_ms, 0.95),
                    100.0 *
                        static_cast<double>(std::count_if(abs_ms.begin(), abs_ms.end(),
                                                          [](double e) { return e <= 20.0; })) /
                        static_cast<double>(abs_ms.size()),
                    bar_checks > 0 ? 100.0 * bar_agree / bar_checks : 0.0);
        std::printf("  bar offset (live minus file, beats): 0: %lld, +1: %lld, +2: %lld, +3: %lld; "
                    "final downbeat from %s\n",
                    bar_offsets[0], bar_offsets[1], bar_offsets[2], bar_offsets[3],
                    end.downbeat_from_novelty ? "novelty" : "a kick break or the first lock");
    }

    // Bass.
    const std::vector<BassNoteLabel> live_notes = to_labels(live.recorded_notes());
    if (labelled) {
        const TrackScore score = score_track(labels, live_notes, {});
        for (const RegionScore &r : score.regions) {
            char name[96];
            std::snprintf(name, sizeof(name), "bass vs labels %.1f to %.1f s", r.region.start_s,
                          r.region.end_s);
            print_notes(name, r.score);
        }
    }
    if (Result<StudentResult> offline = analyse_student(model.value(), mono, sr, grid); offline) {
        print_notes("bass vs the file-mode student (whole track)",
                    score_notes(to_labels(offline.value().notes), live_notes,
                                grid.slot_length_samples() / sr, {}));
    }

    // Sections.
    std::printf("  file sections:");
    for (const DetectedSection &s : f.sections) {
        std::printf(" %s@%.0f", s.label.c_str(), s.start_s);
    }
    std::printf("\n  live sections:");
    print_live_sections(live);
    if (score_against_labels && labelled) {
        print_section_score(labels, live, duration_s, audio_path);
    }
    if (!project_path.empty()) {
        return show_timeline(live.recorded_states(), project_path, trace_from_s, trace_to_s,
                             duration_s, dwell, commit_bars, resume);
    }
    return 0;
}
