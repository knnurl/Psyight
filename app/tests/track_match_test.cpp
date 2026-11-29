// Follow mode, case A (docs/PLAN_FOLLOW_MODE.md "Follow mode in the app", batch 2): matching a
// deck's title and artist to the library, the kick confirmation, and the core that ties the
// decks, the follow engine and the matches together.

#include "link/follow_core.h"
#include "link/tcnet.h"
#include "link/track_match.h"

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

using namespace psyight;

namespace {

constexpr std::int64_t kMs = 1'000'000;

LibraryTrack file(const char *path, const char *title, const char *artist, double duration_s,
                  double bpm = 0.0) {
    LibraryTrack t;
    t.path = path;
    t.tags.title = title;
    t.tags.artist = artist;
    t.tags.duration_s = duration_s;
    t.tags.bpm = bpm;
    return t;
}

// The owner's library, as far as these titles go (paths shortened).
MediaLibrary library() {
    MediaLibrary m;
    m.tracks = {
        file("C:/Music/MSI/06-raptor-pulse_of_your_life-pity.mp3", "Pulse of Your Life", "Raptor",
             471.3),
        file("C:/Music/Eastern-Bloc/Pulse.mp3", "Pulse", "Drunken Kong", 429.48),
        file("C:/Music/Low-pH-Techno/Len Faki x Juxta Position - Superstition (Azid Mix) "
             "[FIGUREX04].wav",
             "Superstition (Azid Mix)", "Len Faki x Juxta Position", 375.02),
        file("C:/Music/roof/Paradise Pulse (FREE DOWNLOAD).wav", "", "", 303.2),
        file("C:/Music/to-the-recordbox/Pulse.wav", "Pulse", "Drunken Kong", 429.40),
        file("C:/Music/to-the-recordbox/Superstition (Azid Mix).wav", "Superstition (Azid Mix)",
             "Len Faki", 374.18),
        file("C:/Music/untagged/Some Artist - Night Shift [CAT001].mp3", "", "", 400.0),
        file("C:/Music/short/Night Shift.mp3", "Night Shift", "Some Artist", 120.0),
    };
    return m;
}

// Kicks on every beat at `bpm` from `first_s`, with every 16th bar's second half silent (a
// break), to `end_s`.
std::vector<double> kicks(double bpm, double first_s, double end_s) {
    std::vector<double> out;
    const double beat = 60.0 / bpm;
    for (int k = 0; first_s + k * beat < end_s; ++k) {
        if ((k / 32) % 2 == 1 && k % 32 >= 16) {
            continue;
        }
        out.push_back(first_s + k * beat);
    }
    return out;
}

} // namespace

TEST_CASE("track match: names normalised") {
    CHECK(normalise_name("Superstition (Azid Mix) [FIGUREX04]") == "superstition azid mix");
    CHECK(normalise_name("  PULSE!  ") == "pulse");
    CHECK(normalise_name("Len Faki x Juxta Position") == "len faki x juxta position");
    CHECK(normalise_name("Café del Mar") == "caf\xc3\xa9 del mar"); // UTF-8 kept.
    CHECK(normalise_name("") == "");
}

TEST_CASE("track match: the Bridge's titles against the owner's library") {
    const MediaLibrary lib = library();
    TrackMatcher matcher;
    matcher.prepare(lib);
    CHECK(matcher.size() == lib.tracks.size());

    // "Pulse" by Drunken Kong at 241 s: the WAV and the MP3, 80 ms apart: copies of one
    // recording, usable, the WAV first. "Pulse of Your Life" and "Paradise Pulse" are not it.
    TrackMatch pulse = matcher.match({"Pulse", "Drunken Kong", 241.3, 0.0, 0.0});
    REQUIRE(pulse.candidates.size() == 2);
    CHECK(pulse.confidence == MatchConfidence::ambiguous);
    CHECK(pulse.duplicates);
    CHECK(pulse.usable);
    CHECK(pulse.best()->path == std::filesystem::path("C:/Music/to-the-recordbox/Pulse.wav"));
    CHECK(pulse.candidates[0].artist_agrees == 1);

    // "Superstition (Azid Mix)", no artist: two files 0.84 s apart, perhaps different edits:
    // ambiguous and not usable until the kicks or a pin settle it.
    TrackMatch sup = matcher.match({"Superstition (Azid Mix)", "", 31.0, 0.0, 0.0});
    REQUIRE(sup.candidates.size() == 2);
    CHECK(sup.confidence == MatchConfidence::ambiguous);
    CHECK_FALSE(sup.duplicates);
    CHECK_FALSE(sup.usable);

    // With the artist the Bridge might give, one file's artist contains it: still two.
    TrackMatch sup_artist = matcher.match({"Superstition (Azid Mix)", "Len Faki", 31.0, 0, 0});
    CHECK(sup_artist.candidates.size() == 2);
    CHECK(sup_artist.candidates[0].artist_agrees == 1);
    CHECK(sup_artist.candidates[1].artist_agrees == 1);

    // An untagged file found by its name ("Artist - Title [catalogue]"); the tagged file of the
    // same title is shorter than the playhead, so not the track.
    TrackMatch night = matcher.match({"Night Shift", "Some Artist", 200.0, 0.0, 0.0});
    REQUIRE(night.candidates.size() == 1);
    CHECK(night.confidence == MatchConfidence::likely);
    CHECK(night.usable);
    CHECK_FALSE(night.candidates[0].title_from_tags);
    // Earlier in the track, both; the tag's title ranks above the file name's.
    TrackMatch early = matcher.match({"Night Shift", "Some Artist", 60.0, 0.0, 0.0});
    REQUIRE(early.candidates.size() == 2);
    CHECK(early.candidates[0].title_from_tags);
    CHECK(early.confidence == MatchConfidence::likely);

    // The artist disagrees: ambiguous, not usable.
    TrackMatch wrong = matcher.match({"Pulse of Your Life", "Someone Else", 10.0, 0.0, 0.0});
    REQUIRE(wrong.candidates.size() == 1);
    CHECK(wrong.candidates[0].artist_agrees == -1);
    CHECK(wrong.confidence == MatchConfidence::ambiguous);
    CHECK_FALSE(wrong.usable);

    // A known length rules out files off by more than 1.5 s.
    TrackMatch length = matcher.match({"Superstition (Azid Mix)", "", 31.0, 376.4, 0.0});
    REQUIRE(length.candidates.size() == 1);
    CHECK(length.confidence == MatchConfidence::likely);

    // No title, no file of the title.
    CHECK(matcher.match({"", "", 0, 0, 0}).confidence == MatchConfidence::none);
    CHECK(matcher.match({"Unknown", "", 0, 0, 0}).candidates.empty());

    // A pin wins, also for a file outside the candidates.
    pin_match(sup, "C:/Music/to-the-recordbox/Superstition (Azid Mix).wav");
    CHECK(sup.confidence == MatchConfidence::pinned);
    CHECK(sup.usable);
    CHECK(sup.best()->path ==
          std::filesystem::path("C:/Music/to-the-recordbox/Superstition (Azid Mix).wav"));
    CHECK(sup.candidates.size() == 2);
}

TEST_CASE("track match: the kicks heard confirm the file and measure the delay") {
    // The file: kicks at 145 BPM from 0.3 s. Heard: 30 s of them from 60 s, 35 ms late, with
    // +-4 ms jitter and a few extra hits (a fill).
    const std::vector<double> file_a = kicks(145.0, 0.3, 400.0);
    std::vector<double> heard;
    int k = 0;
    for (const double t : file_a) {
        if (t >= 60.0 && t < 90.0) {
            heard.push_back(t + 0.035 + 0.004 * std::sin(1.7 * k++));
        }
    }
    heard.push_back(75.11);
    heard.push_back(75.23);
    const KickCheck a = check_kicks(heard, file_a);
    CHECK(a.checked);
    CHECK(a.share > 0.9);
    CHECK(a.delay_ms == doctest::Approx(35.0).epsilon(0.15));

    // Another track at 148 BPM: the kicks drift through its beat.
    const KickCheck b = check_kicks(heard, kicks(148.0, 0.1, 400.0));
    CHECK(b.share < 0.35);
    // The limit: the same tempo and arrangement a quarter of a beat later agrees as well, with
    // another delay (-68 ms): kick timing alone cannot tell it from the track.
    const KickCheck c = check_kicks(heard, kicks(145.0, 0.3 + 0.103, 400.0));
    CHECK(c.share > 0.9);
    CHECK(c.delay_ms == doctest::Approx(-68.0).epsilon(0.1));
    // The same tempo and phase, breaks in other bars: the file's kicks where none were heard,
    // and heard kicks where it has none, lower the share.
    std::vector<double> rearranged;
    const std::vector<double> shifted = kicks(145.0, 0.3 - 16 * 60.0 / 145.0, 420.0);
    for (const double t : shifted) {
        if (t > 0.0) {
            rearranged.push_back(t);
        }
    }
    const KickCheck d = check_kicks(heard, rearranged);
    CHECK(d.checked);
    CHECK(d.share < a.share - 0.2);
    // Too few heard kicks: not checked.
    CHECK_FALSE(check_kicks(std::vector<double>(heard.begin(), heard.begin() + 5), file_a).checked);

    // Three candidates of one title: the kicks settle it.
    TrackMatch m;
    for (const char *p : {"b.wav", "a.wav", "d.wav"}) {
        TrackCandidate cand;
        cand.path = p;
        cand.title = "Same";
        cand.duration_s = 400.0;
        cand.name_score = cand.score = 1.0;
        m.candidates.push_back(cand);
    }
    confirm_by_kicks(m, {b, a, d});
    CHECK(m.confidence == MatchConfidence::confirmed);
    CHECK(m.usable);
    CHECK(m.best()->path == std::filesystem::path("a.wav"));
    CHECK(m.best()->kicks.delay_ms == doctest::Approx(35.0).epsilon(0.15));
    // Two copies of the same recording, the second starting 26 ms later (an MP3's padding): the
    // kicks agree with both, each with its own delay. Ambiguous, but usable: following the first
    // with its delay is right either way.
    std::vector<double> padded = file_a;
    for (double &t : padded) {
        t += 0.026;
    }
    const KickCheck a2 = check_kicks(heard, padded);
    CHECK(a2.share > 0.9);
    CHECK(a2.delay_ms == doctest::Approx(9.0).epsilon(0.5));
    TrackMatch copies;
    copies.candidates = {m.candidates[0], m.candidates[0]};
    copies.candidates[1].path = "a.mp3";
    copies.candidates[1].duration_s = 401.0; // Not a duplicate by length.
    confirm_by_kicks(copies, {a, a2});
    CHECK(copies.confidence == MatchConfidence::ambiguous);
    CHECK_FALSE(copies.duplicates);
    CHECK(copies.usable);
}

namespace {

LinkPacket tcnet_packet(int port, std::vector<std::uint8_t> bytes, std::int64_t t_ns) {
    LinkPacket p;
    p.t_ns = t_ns;
    p.port = port;
    p.src = "169.254.192.157";
    p.bytes = std::move(bytes);
    return p;
}

} // namespace

TEST_CASE("follow core: a deck's title matched at its playhead, confirmed by the kicks, pinned") {
    const MediaLibrary lib = library();
    FollowCore core;
    FollowCoreParams params;
    params.channel_player = {4, 2, 3, 1, 5, 6}; // The booth's wiring.
    core.prepare(params, &lib);
    std::int64_t t = 1000 * kMs;
    tcnet::Status s;
    s.header.node_name = "BRIDGE24";
    s.header.node_type = tcnet::kNodeTypeMaster;
    s.source[1] = 2;
    s.state[1] = tcnet::LayerState::playing;
    s.track_id[1] = 468;
    s.layer_name[1] = "CDJ-3000";
    tcnet::Time tm;
    tm.header.node_name = "BRIDGE24";
    tm.state[1] = tcnet::LayerState::playing;
    const auto step = [&](double head_s) {
        tm.playhead_ms[1] = static_cast<std::uint32_t>(std::lround(head_s * 1e3));
        core.on_packet(tcnet_packet(tcnet::kManagementPort, tcnet::encode(s), t));
        core.on_packet(tcnet_packet(tcnet::kTimePort, tcnet::encode_time(tm), t));
        core.tick(t);
    };
    step(60.0);
    CHECK(core.snapshot().follow.lead == 2);
    CHECK_FALSE(core.snapshot().matches[1].queried); // No title yet.
    tcnet::Metadata md{{}, 2, "Drunken Kong", "Pulse"};
    md.header.node_name = "BRIDGE24";
    core.on_packet(tcnet_packet(kListenerPort, tcnet::encode(md), t));
    t += 50 * kMs;
    step(60.05);
    const DeckMatch &m = core.snapshot().matches[1];
    REQUIRE(m.queried);
    CHECK(m.track_id == 468);
    CHECK(m.match.confidence == MatchConfidence::ambiguous);
    CHECK(m.match.duplicates);
    CHECK(m.match.candidates.size() == 2);

    // The kicks heard, 30 ms after the deck's own position, agree with the WAV's analysis; the
    // MP3 here is another recording of the title (148 BPM): the WAV is confirmed.
    const std::vector<double> wav = kicks(145.0, 0.3, 429.0);
    const std::vector<double> mp3 = kicks(148.0, 0.2, 429.0);
    core.set_file_kicks("C:/Music/to-the-recordbox/Pulse.wav", wav);
    core.set_file_kicks("C:/Music/Eastern-Bloc/Pulse.mp3", mp3);
    CHECK(core.has_file_kicks("C:/Music/Eastern-Bloc/Pulse.mp3"));
    double head_s = 60.05;
    for (const double k : wav) {
        if (k < 61.0 || k > 80.0) {
            continue;
        }
        const double next = k + 0.030; // When the room hears it, on the deck's track time.
        t += static_cast<std::int64_t>((next - head_s) * 1e9);
        head_s = next;
        step(head_s);
        core.add_heard_kick(t);
    }
    const DeckMatch &after = core.snapshot().matches[1];
    CHECK(after.match.confidence == MatchConfidence::confirmed);
    CHECK(after.match.best()->path == std::filesystem::path("C:/Music/to-the-recordbox/Pulse.wav"));
    CHECK(after.match.best()->kicks.delay_ms == doctest::Approx(30.0).epsilon(0.1));
    CHECK(core.snapshot().heard_kicks == 30);

    // The operator pins the MP3 for this track ID; a new track drops the match until its title.
    core.pin(2, "C:/Music/Eastern-Bloc/Pulse.mp3");
    CHECK(core.snapshot().matches[1].match.confidence == MatchConfidence::pinned);
    s.track_id[1] = 265;
    step(head_s);
    CHECK_FALSE(core.snapshot().matches[1].queried);
    CHECK(core.snapshot().heard_kicks == 0);
    // Back to 468: matched again, and the pin still holds for it.
    s.track_id[1] = 468;
    step(head_s);
    core.on_packet(tcnet_packet(kListenerPort, tcnet::encode(md), t));
    step(head_s);
    CHECK(core.snapshot().matches[1].match.confidence == MatchConfidence::pinned);
    CHECK(core.snapshot().matches[1].match.best()->path ==
          std::filesystem::path("C:/Music/Eastern-Bloc/Pulse.mp3"));
}
