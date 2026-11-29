// Track matching for follow mode, case A (docs/PLAN_FOLLOW_MODE.md decision 3 and "Follow mode
// in the app", batch 2): which file of the laptop's library a deck is playing, from what the
// Bridge says (title, artist), the deck's playhead, and, with live audio, the kicks heard.
// Pure and deterministic: the same library and query give the same ranking.
//
// Candidates: files whose normalised title (lower case, punctuation and bracketed suffixes
// such as "[FIGUREX04]" removed, spaces collapsed) equals the deck's: the tag's title, else the
// file name, also the part after its first or last " - " ("Artist - Title"). Then:
// - a file shorter than the deck's playhead (less playhead_margin_s) is not the track;
// - the artist, when both are known, agrees when one normalised name contains the other ("Len
//   Faki" in "Len Faki x Juxta Position"); disagreeing ranks lower;
// - the track length (when the deck knows it; the Bridge does not) within length_tolerance_s,
//   and the BPM (when both know it) within bpm_tolerance;
// - the kicks heard against each candidate's kicks at the deck's position (check_kicks): their
//   median offset is the audio delay, and the share within kick_window_ms of it says whether the
//   file is the one playing.
// Confidence, honestly: none (no candidate); ambiguous (two or more rank within tie_score, or
// the only one's artist disagrees); likely (one leads, its artist agrees or is unknown, kicks not
// checked); confirmed (the kicks agree on one: at least kick_confirm_share of kick_min or more
// kicks, and kick_margin_share more than any other); pinned (the operator chose the file).
// Duplicates: ambiguous candidates of the same title and artist (one containing the other)
// whose lengths agree within duplicate_tolerance_s (the same recording in two folders or
// formats: "Pulse" as WAV and MP3, 80 ms apart); the best of them (WAV or FLAC first, as MP3
// decoders pad the start) is usable for the show. Copies further apart in length ("Superstition
// (Azid Mix)", 0.84 s) may be edits that start at another offset: ambiguous, not usable, until
// the kicks or a pin settle it. The kicks cannot tell copies apart (a different start is a
// different delay, and each candidate's median offset absorbs it), but once they agree with the
// best of candidates sharing the title and artist it is safe to follow with its own delay:
// usable. Different artists' tracks of one title stay unusable while tied.
#pragma once

#include "io/media_library.h"

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace psyight {

struct MatchParams {
    double playhead_margin_s = 1.0;
    double length_tolerance_s = 1.5; // Decision 3.
    double bpm_tolerance = 0.5;      // Decision 3.
    double tie_score = 0.05;
    double duplicate_tolerance_s = 0.25;
    int kick_min = 8;
    double kick_window_ms = 25.0;
    double kick_max_delay_ms = 120.0; // A kick further from every file kick is not counted.
    double kick_confirm_share = 0.6;
    double kick_margin_share = 0.25;
    size_t max_candidates = 8;
};

// Lower case ASCII, every other ASCII character but letters and digits a space, bracketed
// "[...]" groups removed, spaces collapsed and trimmed; bytes over 127 kept (UTF-8 names).
std::string normalise_name(std::string_view name);

struct TrackQuery {
    std::string title; // The Bridge's metadata.
    std::string artist;
    double playhead_s = 0.0; // Where the deck is (track seconds); 0: unknown.
    double length_s = 0.0;   // 0: unknown.
    double bpm = 0.0;        // At 0% pitch; 0: unknown.
};

struct KickCheck {
    bool checked = false;
    int heard = 0;    // Heard kicks inside the file.
    int agreeing = 0; // Within kick_window_ms of the delay.
    // F measure: agreeing heard kicks over those heard, and the file's kicks over the heard span
    // that a heard kick lands on (an arrangement with kicks where none were heard scores low).
    double share = 0.0;
    double delay_ms = 0.0; // Heard minus the file's kick (median of those near one).
};

// Heard kicks (in the file's track seconds, before any delay) against the file's kick times
// (sorted). checked once kick_min heard kicks fall within kick_max_delay_ms of a file kick.
// A limit, by construction: a different track at the same tempo whose beats sit within
// kick_max_delay_ms of the heard ones, with kicks in the same places, agrees like the track with
// another delay; only breaks and fills in other places tell it apart. The candidates already
// share the title, so this settles copies and confirms, but is no fingerprint.
KickCheck check_kicks(std::span<const double> heard_s, std::span<const double> file_kicks_s,
                      const MatchParams &params = {});

struct TrackCandidate {
    size_t track = 0; // Into the library's tracks.
    std::filesystem::path path;
    std::string title;
    std::string artist;
    double duration_s = 0.0;
    bool title_from_tags = false; // Else from the file name.
    int artist_agrees = 0;        // 1 agrees, -1 disagrees, 0 unknown.
    double name_score = 0.0;      // From the names, length and BPM.
    double score = 0.0;           // name_score plus the kicks' term.
    KickCheck kicks;
};

enum class MatchConfidence { none, ambiguous, likely, confirmed, pinned };
const char *match_confidence_name(MatchConfidence confidence);

struct TrackMatch {
    std::vector<TrackCandidate> candidates; // Best first.
    MatchConfidence confidence = MatchConfidence::none;
    bool duplicates = false; // Ambiguous among copies of one recording.
    // The show may follow the best: confirmed, likely, pinned, duplicates, or its kicks agree
    // among copies of one title.
    bool usable = false;
    std::string reason;
    const TrackCandidate *best() const { return candidates.empty() ? nullptr : &candidates[0]; }
};

class TrackMatcher {
  public:
    // Precomputes each track's names (the library must outlive the matcher's results' use).
    void prepare(const MediaLibrary &library);
    TrackMatch match(const TrackQuery &query, const MatchParams &params = {}) const;
    size_t size() const { return keys_.size(); }

  private:
    struct Keys {
        std::vector<std::string> tag_titles; // Normalised.
        std::vector<std::string> file_titles;
        std::string artist; // Normalised tag artist, else the file name's part before " - ".
    };
    const MediaLibrary *library_ = nullptr;
    std::vector<Keys> keys_;
};

// The kick checks (one per candidate, in order) folded into the ranking and the confidence.
void confirm_by_kicks(TrackMatch &match, const std::vector<KickCheck> &checks,
                      const MatchParams &params = {});
// The operator's choice: the file first, confidence pinned (a file not among the candidates is
// added).
void pin_match(TrackMatch &match, const std::filesystem::path &file, double duration_s = 0.0);

} // namespace psyight
