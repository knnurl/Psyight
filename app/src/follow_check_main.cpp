// psyight_follow_check (docs/PLAN_FOLLOW_MODE.md, phase 9): replays link logs through follow
// mode's core (link/follow_core.h) as the app runs it, and prints the timeline.
//
//   psyight_follow_check <log.jsonl>... [--library <index.json>] [--folders <dir>...]
//                        [--channel-map <p1,p2,...>] [--force <player>] [--bridge-client]
//                        [--local <address>] [--analyse] [--every <s>]
//   psyight_follow_check --kick-test <heard audio> <candidate>... [--at <s>] [--seconds <s>]
//                        [--delay-ms <ms>] [--student <weights>]
//
// Timeline: the logs (Pro DJ Link, TCNet, both; merged by their steady clock) are ticked every
// 50 ms of log time, and each change is printed at its time from the first packet: decks
// appearing, their states, track IDs, titles and artists, pitch and BPM, the mixer's on-air
// flags, the lead deck and why (the follow engine with --channel-map, mixer channel n's player
// as the n-th number, and --force), the Bridge client's status (--bridge-client runs it, as the
// app would with the Bridge source on, counting what it would send; nothing is sent; its
// "local" addresses are --local, by default the Bridge's address in the log, since the captures
// were made on the laptop the Bridge ran on), and each deck's match against the library with its
// candidates. The library is the media library's index (--library, by default
// psyight.library.json in the working directory), or the --folders scanned (with that index as
// the cache). --analyse analyses each matched candidate as file mode does and reports the time.
// --every prints every deck's state at that interval too.
//
// Kick test: no live audio was recorded with the captures, so the kick confirmation is measured
// here on local files. The heard audio runs through live mode's analysis (the M4 student, as
// in the app); its kicks between --at and --at + --seconds (60 and 30 by default), delayed by
// --delay-ms (as the room hears them after the packets), are checked against each candidate's
// file-mode kicks, as if a deck played the heard file from its start; then the candidates are
// ranked as one title's candidates would be. Local tracks only.

#include "analysis/live_analysis.h"
#include "audio/audio_file.h"
#include "core/paths.h"
#include "link/follow_analysis.h"
#include "link/follow_core.h"
#include "link/packet.h"
#include "ml/student.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace psyight;

namespace {

constexpr std::int64_t kTickNs = 50'000'000;

std::string narrow(const wchar_t *w) { return path_to_utf8(std::filesystem::path(w)); }

std::string candidates_text(const TrackMatch &m) {
    std::string out;
    for (const TrackCandidate &c : m.candidates) {
        char line[64];
        std::snprintf(line, sizeof(line), "\n           %.2f  %6.1f s  ", c.score, c.duration_s);
        out += line;
        out += path_to_utf8(c.path);
        if (!c.artist.empty()) {
            out += "  (" + c.artist + ")";
        }
        if (c.kicks.checked) {
            std::snprintf(line, sizeof(line), "  kicks %d/%d, delay %+.0f ms", c.kicks.agreeing,
                          c.kicks.heard, c.kicks.delay_ms);
            out += line;
        }
    }
    return out;
}

struct Seen {
    bool present = false;
    std::string state;
    std::uint32_t track = 0;
    std::string title;
    std::string artist;
    double pitch = 0.0;
    double bpm = 0.0;
    bool on_air = false;
    bool on_air_known = false;
    int layer = 0;
    MatchConfidence confidence = MatchConfidence::none;
    std::filesystem::path best;
};

int timeline(const std::vector<std::filesystem::path> &logs, const MediaLibrary *library,
             const FollowCoreParams &params, std::string local, bool analyse, double every_s) {
    std::vector<LinkPacket> packets;
    std::map<int, long long> per_port;
    for (const std::filesystem::path &log : logs) {
        Result<std::vector<LinkPacket>> read = read_link_log(log);
        if (!read) {
            std::fprintf(stderr, "%s: %s\n", path_to_utf8(log).c_str(),
                         read.error().message.c_str());
            return 1;
        }
        long long sent = 0;
        for (LinkPacket &p : read.value()) {
            sent += p.sent ? 1 : 0;
            ++per_port[p.sent ? -p.port - 1 : p.port];
            packets.push_back(std::move(p));
        }
        std::printf("%s: %zu packets (%lld sent by the logger)\n", path_to_utf8(log).c_str(),
                    read.value().size(), sent);
    }
    std::stable_sort(packets.begin(), packets.end(),
                     [](const LinkPacket &a, const LinkPacket &b) { return a.t_ns < b.t_ns; });
    if (packets.empty()) {
        std::printf("no packets\n");
        return 0;
    }
    for (const auto &[port, n] : per_port) {
        if (port >= 0) {
            std::printf(
                "  received on %s: %lld\n",
                port == kListenerPort ? "the client's socket" : std::to_string(port).c_str(), n);
        } else {
            std::printf("  sent by the logger to %d: %lld\n", -port - 1, n);
        }
    }
    if (local.empty() && params.bridge) {
        for (const LinkPacket &p : packets) {
            const std::optional<tcnet::Header> h = tcnet::decode_header(p.bytes);
            if (!p.sent && h && h->node_type == tcnet::kNodeTypeMaster &&
                (h->type == tcnet::kTypeOptIn || h->type == tcnet::kTypeStatus)) {
                local = p.src;
                break;
            }
        }
    }
    const std::int64_t t0 = packets.front().t_ns;
    const auto at = [&](std::int64_t t) { return static_cast<double>(t - t0) / 1e9; };
    std::printf("span %.1f s; channel map", at(packets.back().t_ns));
    for (int c = 0; c < kMaxDecks; ++c) {
        std::printf(" %d:%d", c + 1, params.channel_player[static_cast<size_t>(c)]);
    }
    std::printf("; library %zu files%s\n\n", library != nullptr ? library->tracks.size() : 0,
                params.bridge ? ("; Bridge client on, local " + local).c_str() : "");

    FollowCore core;
    core.prepare(params, library,
                 local.empty() ? std::vector<std::string>{} : std::vector<std::string>{local},
                 50123);
    std::array<Seen, kMaxDecks> seen{};
    int lead = 0;
    long long generation = 0;
    BridgeStatus bridge;
    BridgeStatus last_online; // The client's last status while the Bridge was online.
    std::vector<BridgeSend> sends;
    std::map<std::uint8_t, long long> would_send;
    std::set<std::filesystem::path> to_analyse;
    std::string mixer;
    std::int64_t next_tick = t0;
    std::int64_t next_every = t0;
    size_t i = 0;
    const std::int64_t end = packets.back().t_ns + 4 * kDeckStaleNs;
    while (next_tick <= end) {
        while (i < packets.size() && packets[i].t_ns <= next_tick) {
            core.on_packet(packets[i++]);
        }
        sends.clear();
        core.tick(next_tick, &sends);
        for (const BridgeSend &s : sends) {
            ++would_send[s.bytes.size() > 24 && s.bytes[7] == tcnet::kTypeRequest ? s.bytes[24]
                                                                                  : s.bytes[7]];
        }
        const FollowSnapshot &snap = core.snapshot();
        const double t = at(next_tick);
        if (snap.mixer != mixer) {
            std::printf("%8.2f mixer: %s\n", t, snap.mixer.empty() ? "gone" : snap.mixer.c_str());
            mixer = snap.mixer;
        }
        for (int n = 1; n <= kMaxDecks; ++n) {
            const DeckState &d = snap.decks[static_cast<size_t>(n - 1)];
            const DeckMatch &m = snap.matches[static_cast<size_t>(n - 1)];
            Seen &s = seen[static_cast<size_t>(n - 1)];
            // The mixer's channel n flag, kept on deck n whether or not player n is present.
            if (d.on_air_known != s.on_air_known || d.on_air != s.on_air) {
                std::printf("%8.2f mixer channel %d (player %d): %s\n", t, n,
                            params.channel_player[static_cast<size_t>(n - 1)],
                            !d.on_air_known ? "unknown"
                            : d.on_air      ? "on air"
                                            : "off air");
                s.on_air = d.on_air;
                s.on_air_known = d.on_air_known;
            }
            if (d.present != s.present) {
                std::printf("%8.2f deck %d: %s%s%s\n", t, n, d.present ? "present, " : "gone",
                            d.present ? d.name.c_str() : "",
                            d.present && d.layer != 0
                                ? (", layer " + std::to_string(d.layer)).c_str()
                                : "");
                const Seen before = s;
                s = Seen{};
                s.present = d.present;
                s.layer = d.layer;
                s.on_air = before.on_air; // The mixer's channel, not the deck.
                s.on_air_known = before.on_air_known;
            }
            if (!d.present) {
                continue;
            }
            if (d.layer != s.layer) {
                std::printf("%8.2f deck %d: on TCNet layer %d\n", t, n, d.layer);
                s.layer = d.layer;
            }
            const std::string state = deck_state_name(d);
            if (state != s.state) {
                std::printf("%8.2f deck %d: %s\n", t, n, state.c_str());
                s.state = state;
            }
            if (d.track_id != s.track) {
                std::printf("%8.2f deck %d: track ID %u%s\n", t, n, d.track_id,
                            d.track_id == 0 ? " (unloaded)" : "");
                s.track = d.track_id;
            }
            if (d.title != s.title || d.artist != s.artist) {
                if (!d.title.empty()) {
                    std::printf("%8.2f deck %d: \"%s\"%s%s, at %.1f s\n", t, n, d.title.c_str(),
                                d.artist.empty() ? ", no artist" : " by ", d.artist.c_str(),
                                deck_track_s(d, next_tick));
                }
                s.title = d.title;
                s.artist = d.artist;
            }
            if (std::abs(d.pitch - s.pitch) >= 0.001) {
                std::printf("%8.2f deck %d: pitch %+.2f%%\n", t, n, 100.0 * d.pitch);
                s.pitch = d.pitch;
            }
            if (std::abs(d.track_bpm - s.bpm) >= 0.05) {
                std::printf("%8.2f deck %d: %.2f BPM (track), %.2f heard\n", t, n, d.track_bpm,
                            d.track_bpm * (1.0 + d.pitch));
                s.bpm = d.track_bpm;
            }
            const TrackCandidate *best = m.match.best();
            const std::filesystem::path best_path = best != nullptr ? best->path : "";
            if (m.queried && (m.match.confidence != s.confidence || best_path != s.best)) {
                std::printf("%8.2f deck %d: match %s (%s)%s%s\n", t, n,
                            match_confidence_name(m.match.confidence), m.match.reason.c_str(),
                            m.match.usable ? ", the show would follow the first" : "",
                            candidates_text(m.match).c_str());
                s.confidence = m.match.confidence;
                s.best = best_path;
                for (const TrackCandidate &c : m.match.candidates) {
                    to_analyse.insert(c.path);
                }
            }
        }
        if (snap.follow.lead != lead || snap.follow.generation != generation) {
            std::printf(
                "%8.2f lead: %s (%s, evidence %s), generation %lld%s\n", t,
                snap.follow.lead == 0 ? "none"
                                      : ("deck " + std::to_string(snap.follow.lead)).c_str(),
                follow_reason_name(snap.follow.reason), follow_evidence_name(snap.follow.evidence),
                snap.follow.generation, snap.follow.lead == lead ? " (new track)" : "");
            lead = snap.follow.lead;
            generation = snap.follow.generation;
        }
        const BridgeStatus &b = snap.bridge;
        if (params.bridge && (b.online != bridge.online || b.opted_in != bridge.opted_in ||
                              b.listener_port != bridge.listener_port)) {
            std::printf("%8.2f Bridge: %s%s, listener port %d\n", t,
                        b.online ? ("online at " + b.address).c_str() : "offline",
                        b.opted_in ? ", opted in" : "", b.listener_port);
        }
        if (params.bridge) {
            for (size_t k = 0; k < b.data.size(); ++k) {
                if (b.data[k].given_up && !bridge.data[k].given_up) {
                    std::printf("%8.2f Bridge: %s never answered after %lld requests: given up\n",
                                t, tcnet::data_type_name(b.data[k].data_type), b.data[k].asked);
                }
            }
            bridge = b;
            if (b.online) {
                last_online = b;
            }
        }
        if (every_s > 0.0 && next_tick >= next_every) {
            next_every += static_cast<std::int64_t>(every_s * 1e9);
            for (const DeckState &d : snap.decks) {
                if (d.present) {
                    std::printf("%8.2f   deck %d %-8s track %u at %.1f s%s\n", t, d.number,
                                deck_state_name(d), d.track_id, deck_track_s(d, next_tick),
                                d.number == snap.follow.lead ? "  (lead)" : "");
                }
            }
        }
        next_tick += kTickNs;
    }
    if (params.bridge) {
        std::printf("\nBridge client, what it would have sent:");
        for (const auto &[type, n] : would_send) {
            std::printf(" %s %lld,",
                        type == tcnet::kTypeOptIn ? "opt-in" : tcnet::data_type_name(type), n);
        }
        std::printf("\n  answered while online (unasked ones too):");
        for (const BridgeDataStatus &d : last_online.data) {
            std::printf(" %s %lld/%lld%s,", tcnet::data_type_name(d.data_type), d.answered, d.asked,
                        d.given_up ? " (given up)" : "");
        }
        std::printf("\n");
    }
    if (analyse) {
        std::printf("\nAnalysing the candidates as file mode does:\n");
        for (const std::filesystem::path &p : to_analyse) {
            Result<FollowAnalysis> a = analyse_for_follow(p);
            if (!a) {
                std::printf("  %s: %s\n", path_to_utf8(p).c_str(), a.error().message.c_str());
                continue;
            }
            const TrackAnalysis &t = *a.value().analysis;
            std::printf("  %s: %.1f s of audio in %.0f ms (%s), %.3f BPM, %zu kicks, %zu "
                        "sections%s\n",
                        path_to_utf8(p).c_str(), t.duration_s, a.value().elapsed_ms,
                        t.source == AnalysisSource::stems ? "stems" : "mix", t.beats.bpm,
                        t.bass.kick_times_s.size(), t.sections.size(),
                        a.value().sections != nullptr ? ", edited sections" : "");
        }
    }
    return 0;
}

int kick_test(const std::filesystem::path &heard_path,
              const std::vector<std::filesystem::path> &candidates, double at_s, double seconds,
              double delay_ms, const std::filesystem::path &weights) {
    const Result<StudentModel> model = load_student(weights);
    Result<AudioBuffer> audio = decode_audio_file(heard_path);
    if (!model || !audio) {
        std::fprintf(stderr, "%s\n", (!model ? model.error() : audio.error()).message.c_str());
        return 1;
    }
    const int sr = audio.value().sample_rate_hz;
    const std::vector<float> mono = mono_mix(audio.value());
    LiveAnalyser live;
    if (Result<void> r = live.prepare(sr, model.value()); !r) {
        std::fprintf(stderr, "%s\n", r.error().message.c_str());
        return 1;
    }
    live.set_recording(true);
    const size_t end =
        std::min(mono.size(), static_cast<size_t>((at_s + seconds) * sr) + static_cast<size_t>(sr));
    for (size_t k = 0; k < end; k += 480) {
        live.process(std::span(mono).subspan(k, std::min<size_t>(480, end - k)));
    }
    std::vector<double> heard;
    for (const double k : live.recorded_kicks()) {
        if (k >= at_s && k < at_s + seconds) {
            heard.push_back(k + delay_ms / 1e3);
        }
    }
    std::printf("heard %s: %zu live kicks from %.0f to %.0f s, delayed %+.0f ms\n",
                path_to_utf8(heard_path.filename()).c_str(), heard.size(), at_s, at_s + seconds,
                delay_ms);
    TrackMatch match;
    std::vector<KickCheck> checks;
    for (const std::filesystem::path &c : candidates) {
        Result<FollowAnalysis> a = analyse_for_follow(c);
        if (!a) {
            std::printf("  %s: %s\n", path_to_utf8(c).c_str(), a.error().message.c_str());
            continue;
        }
        const TrackAnalysis &t = *a.value().analysis;
        std::vector<double> kicks = t.bass.kick_times_s;
        std::sort(kicks.begin(), kicks.end());
        const KickCheck k = check_kicks(heard, kicks);
        std::printf("  %s: analysed in %.0f ms, %zu kicks; heard kicks %d in it, %d agree "
                    "(share %.2f), delay %+.1f ms%s\n",
                    path_to_utf8(c).c_str(), a.value().elapsed_ms, kicks.size(), k.heard,
                    k.agreeing, k.share, k.delay_ms, k.checked ? "" : " (too few to check)");
        TrackCandidate cand;
        cand.path = c;
        cand.title = "same title";
        cand.duration_s = t.duration_s;
        cand.name_score = 1.0;
        cand.score = 1.0;
        match.candidates.push_back(cand);
        checks.push_back(k);
    }
    confirm_by_kicks(match, checks);
    std::printf("ranked as one title's candidates: %s (%s)%s\n",
                match_confidence_name(match.confidence), match.reason.c_str(),
                candidates_text(match).c_str());
    return 0;
}

} // namespace

int wmain(int argc, wchar_t **argv) {
    std::vector<std::filesystem::path> logs;
    std::filesystem::path library_path = "psyight.library.json";
    std::vector<std::filesystem::path> folders;
    FollowCoreParams params;
    std::string local;
    bool analyse = false;
    double every_s = 0.0;
    std::filesystem::path heard;
    std::vector<std::filesystem::path> candidates;
    double at_s = 60.0, seconds = 30.0, delay_ms = 0.0;
    std::filesystem::path weights = "data/m4/student.weights";
    bool reading_folders = false;
    for (int i = 1; i < argc; ++i) {
        if (std::wcscmp(argv[i], L"--library") == 0 && i + 1 < argc) {
            library_path = argv[++i];
        } else if (std::wcscmp(argv[i], L"--folders") == 0) {
            reading_folders = true;
            continue;
        } else if (std::wcscmp(argv[i], L"--channel-map") == 0 && i + 1 < argc) {
            const std::string map = narrow(argv[++i]);
            size_t c = 0;
            for (size_t from = 0; from <= map.size() && c < static_cast<size_t>(kMaxDecks);) {
                const size_t comma = std::min(map.find(',', from), map.size());
                params.channel_player[c++] = std::atoi(map.substr(from, comma - from).c_str());
                from = comma + 1;
            }
        } else if (std::wcscmp(argv[i], L"--force") == 0 && i + 1 < argc) {
            params.forced = _wtoi(argv[++i]);
        } else if (std::wcscmp(argv[i], L"--bridge-client") == 0) {
            params.bridge = true;
        } else if (std::wcscmp(argv[i], L"--local") == 0 && i + 1 < argc) {
            local = narrow(argv[++i]);
        } else if (std::wcscmp(argv[i], L"--analyse") == 0) {
            analyse = true;
        } else if (std::wcscmp(argv[i], L"--every") == 0 && i + 1 < argc) {
            every_s = _wtof(argv[++i]);
        } else if (std::wcscmp(argv[i], L"--kick-test") == 0 && i + 1 < argc) {
            heard = argv[++i];
        } else if (std::wcscmp(argv[i], L"--at") == 0 && i + 1 < argc) {
            at_s = _wtof(argv[++i]);
        } else if (std::wcscmp(argv[i], L"--seconds") == 0 && i + 1 < argc) {
            seconds = _wtof(argv[++i]);
        } else if (std::wcscmp(argv[i], L"--delay-ms") == 0 && i + 1 < argc) {
            delay_ms = _wtof(argv[++i]);
        } else if (std::wcscmp(argv[i], L"--student") == 0 && i + 1 < argc) {
            weights = argv[++i];
        } else if (argv[i][0] == L'-') {
            std::fprintf(stderr, "unknown option %s\n", narrow(argv[i]).c_str());
            return 2;
        } else if (!heard.empty()) {
            candidates.emplace_back(argv[i]);
        } else if (reading_folders) {
            folders.emplace_back(argv[i]);
        } else {
            logs.emplace_back(argv[i]);
        }
        reading_folders = reading_folders && argv[i][0] != L'-';
    }
    if (!heard.empty()) {
        return kick_test(heard, candidates, at_s, seconds, delay_ms, weights);
    }
    if (logs.empty()) {
        std::fprintf(stderr,
                     "usage: psyight_follow_check <log.jsonl>... [--library <index.json>] "
                     "[--folders <dir>...] [--channel-map <p1,p2,...>] [--force <player>] "
                     "[--bridge-client] [--local <address>] [--analyse] [--every <s>]\n"
                     "       psyight_follow_check --kick-test <heard audio> <candidate>... "
                     "[--at <s>] [--seconds <s>] [--delay-ms <ms>] [--student <weights>]\n");
        return 2;
    }
    MediaLibrary library;
    if (std::filesystem::exists(library_path)) {
        Result<MediaLibrary> loaded = load_library_index(library_path);
        if (loaded) {
            library = std::move(loaded.value());
        } else {
            std::fprintf(stderr, "library index: %s\n", loaded.error().message.c_str());
        }
    }
    if (!folders.empty()) {
        const auto start = std::chrono::steady_clock::now();
        library = scan_library(folders, library);
        std::printf(
            "scanned %zu files in %.1f s\n", library.tracks.size(),
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    }
    return timeline(logs, &library, params, local, analyse, every_s);
}
