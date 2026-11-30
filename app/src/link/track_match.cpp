#include "link/track_match.h"

#include "core/paths.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace psyight {

namespace {

constexpr double kTagTitle = 1.0;
constexpr double kFileTitle = 0.8;
constexpr double kArtist = 0.5;
constexpr double kLength = 0.3;
constexpr double kBpm = 0.2;
constexpr double kBpmWrong = -0.3;
constexpr double kKicks = 2.0;     // Times (share - kKickBase).
constexpr double kKickBase = 0.3;  // A wrong file's share is about 0.1 to 0.2.
constexpr double kLossless = 0.01; // Under tie_score: orders copies, never breaks a tie.

void add_unique(std::vector<std::string> &keys, std::string key) {
    if (!key.empty() && std::find(keys.begin(), keys.end(), key) == keys.end()) {
        keys.push_back(std::move(key));
    }
}

bool artist_contains(const std::string &a, const std::string &b) {
    return a.find(b) != std::string::npos || b.find(a) != std::string::npos;
}

bool bpm_agrees(double a, double b, double tolerance) {
    return std::abs(a - b) <= tolerance || std::abs(a - 2.0 * b) <= tolerance ||
           std::abs(2.0 * a - b) <= tolerance;
}

void settle(TrackMatch &m, const MatchParams &p) {
    std::stable_sort(
        m.candidates.begin(), m.candidates.end(),
        [](const TrackCandidate &a, const TrackCandidate &b) { return a.score > b.score; });
    if (m.candidates.size() > p.max_candidates) {
        m.candidates.resize(p.max_candidates);
    }
    m.duplicates = false;
    m.usable = false;
    if (m.candidates.empty()) {
        m.confidence = MatchConfidence::none;
        m.reason = "no file of this title";
        return;
    }
    const TrackCandidate &best = m.candidates[0];
    size_t tied = 1;
    while (tied < m.candidates.size() && m.candidates[tied].score >= best.score - p.tie_score) {
        ++tied;
    }
    double other_share = 0.0;
    for (size_t i = 1; i < m.candidates.size(); ++i) {
        other_share = std::max(other_share, m.candidates[i].kicks.share);
    }
    const bool kicks_agree = best.kicks.checked && best.kicks.share >= p.kick_confirm_share;
    // The tied candidates: of the same title and artist (one containing the other), and copies
    // when their lengths agree too.
    bool same_names = true;
    bool copies = true;
    for (size_t i = 1; i < tied; ++i) {
        const TrackCandidate &c = m.candidates[i];
        same_names = same_names && normalise_name(c.title) == normalise_name(best.title) &&
                     artist_contains(normalise_name(c.artist), normalise_name(best.artist));
        copies = copies && std::abs(c.duration_s - best.duration_s) <= p.duplicate_tolerance_s;
    }
    copies = copies && same_names;
    if (kicks_agree && best.kicks.share - other_share >= p.kick_margin_share) {
        m.confidence = MatchConfidence::confirmed;
        m.reason = "the kicks heard agree with this file only";
    } else if (tied >= 2) {
        m.confidence = MatchConfidence::ambiguous;
        m.duplicates = copies;
        m.reason = kicks_agree && same_names
                       ? "the kicks agree with copies of one title (each with its own delay)"
                   : copies ? "copies of one recording"
                            : "several files of this title";
    } else if (best.artist_agrees < 0) {
        m.confidence = MatchConfidence::ambiguous;
        m.reason = "the artist differs";
    } else {
        m.confidence = MatchConfidence::likely;
        m.reason = best.artist_agrees > 0 ? "title and artist" : "title (no artist to check)";
    }
    // Kicks agreeing with the best of several copies of one title make it safe to follow: its
    // own measured delay absorbs a copy's different start.
    m.usable = m.confidence == MatchConfidence::confirmed ||
               m.confidence == MatchConfidence::likely || m.duplicates ||
               (kicks_agree && same_names);
}

} // namespace

std::string normalise_name(std::string_view name) {
    std::string out;
    int bracket = 0;
    for (const char ch : name) {
        const auto c = static_cast<unsigned char>(ch);
        if (c == '[') {
            ++bracket;
            continue;
        }
        if (c == ']') {
            bracket = std::max(0, bracket - 1);
            continue;
        }
        if (bracket > 0) {
            continue;
        }
        char keep = ' ';
        if (c >= 'A' && c <= 'Z') {
            keep = static_cast<char>(c - 'A' + 'a');
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 128) {
            keep = ch;
        }
        if (keep == ' ' && (out.empty() || out.back() == ' ')) {
            continue;
        }
        out.push_back(keep);
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

const char *match_confidence_name(MatchConfidence confidence) {
    switch (confidence) {
    case MatchConfidence::none:
        return "none";
    case MatchConfidence::ambiguous:
        return "ambiguous";
    case MatchConfidence::likely:
        return "likely";
    case MatchConfidence::confirmed:
        return "confirmed";
    case MatchConfidence::pinned:
        return "pinned";
    }
    return "none";
}

KickCheck check_kicks(std::span<const double> heard, std::span<const double> file,
                      const MatchParams &p) {
    KickCheck k;
    if (file.empty()) {
        return k;
    }
    const double max_s = p.kick_max_delay_ms / 1e3;
    std::vector<double> errors;
    int inside = 0;
    for (const double h : heard) {
        if (h < file.front() - max_s || h > file.back() + max_s) {
            continue; // Outside the file's kicks.
        }
        ++inside;
        const auto it = std::lower_bound(file.begin(), file.end(), h);
        double e = 1e9;
        if (it != file.end()) {
            e = h - *it;
        }
        if (it != file.begin() && std::abs(h - *(it - 1)) < std::abs(e)) {
            e = h - *(it - 1);
        }
        if (std::abs(e) <= max_s) {
            errors.push_back(e);
        }
    }
    k.heard = inside;
    if (static_cast<int>(errors.size()) < p.kick_min) {
        return k;
    }
    std::vector<double> sorted = errors;
    std::nth_element(sorted.begin(),
                     sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2), sorted.end());
    const double delay = sorted[sorted.size() / 2];
    const double window = p.kick_window_ms / 1e3;
    for (const double e : errors) {
        k.agreeing += std::abs(e - delay) <= window ? 1 : 0;
    }
    // The file's kicks over the heard span: those with a heard kick at their place (plus the
    // delay). A file with kicks where none were heard (another arrangement) is not the track.
    std::vector<double> heard_sorted(heard.begin(), heard.end());
    std::sort(heard_sorted.begin(), heard_sorted.end());
    const double from = heard_sorted.front() - delay - window;
    const double to = heard_sorted.back() - delay + window;
    int file_inside = 0;
    int file_matched = 0;
    for (auto it = std::lower_bound(file.begin(), file.end(), from); it != file.end() && *it <= to;
         ++it) {
        ++file_inside;
        const double want = *it + delay;
        const auto h = std::lower_bound(heard_sorted.begin(), heard_sorted.end(), want - window);
        file_matched += h != heard_sorted.end() && *h <= want + window ? 1 : 0;
    }
    k.checked = true;
    k.delay_ms = 1e3 * delay;
    const double precision = inside > 0 ? static_cast<double>(k.agreeing) / inside : 0.0;
    const double recall = file_inside > 0 ? static_cast<double>(file_matched) / file_inside : 0.0;
    k.share = precision + recall > 0.0 ? 2.0 * precision * recall / (precision + recall) : 0.0;
    return k;
}

void TrackMatcher::prepare(const MediaLibrary &library) {
    library_ = &library;
    keys_.clear();
    keys_.reserve(library.tracks.size());
    for (const LibraryTrack &t : library.tracks) {
        Keys k;
        add_unique(k.tag_titles, normalise_name(t.tags.title));
        const std::string stem = path_to_utf8(t.path.stem());
        add_unique(k.file_titles, normalise_name(stem));
        const size_t first = stem.find(" - ");
        const size_t last = stem.rfind(" - ");
        std::string file_artist;
        if (first != std::string::npos) {
            add_unique(k.file_titles, normalise_name(stem.substr(first + 3)));
            add_unique(k.file_titles, normalise_name(stem.substr(last + 3)));
            file_artist = stem.substr(0, first);
        }
        k.artist = normalise_name(t.tags.artist.empty() ? file_artist : t.tags.artist);
        keys_.push_back(std::move(k));
    }
}

TrackMatch TrackMatcher::match(const TrackQuery &q, const MatchParams &p) const {
    TrackMatch m;
    const std::string title = normalise_name(q.title);
    const std::string artist = normalise_name(q.artist);
    if (library_ == nullptr || title.empty()) {
        m.reason = title.empty() ? "no title from the deck" : "no library";
        return m;
    }
    for (size_t i = 0; i < keys_.size(); ++i) {
        const Keys &k = keys_[i];
        const bool tag =
            std::find(k.tag_titles.begin(), k.tag_titles.end(), title) != k.tag_titles.end();
        const bool file = !tag && std::find(k.file_titles.begin(), k.file_titles.end(), title) !=
                                      k.file_titles.end();
        if (!tag && !file) {
            continue;
        }
        const LibraryTrack &t = library_->tracks[i];
        const double duration = t.tags.duration_s;
        if (q.playhead_s > 0.0 && duration > 0.0 && duration < q.playhead_s - p.playhead_margin_s) {
            continue; // Shorter than where the deck already is.
        }
        TrackCandidate c;
        c.track = i;
        c.path = t.path;
        c.title = display_title(t);
        c.artist = t.tags.artist;
        c.duration_s = duration;
        c.title_from_tags = tag;
        double score = tag ? kTagTitle : kFileTitle;
        std::string ext = path_to_utf8(t.path.extension());
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (ext == ".wav" || ext == ".flac") {
            score += kLossless; // Orders copies; MP3 decoders pad the start.
        }
        if (!artist.empty() && !k.artist.empty()) {
            c.artist_agrees = artist_contains(artist, k.artist) ? 1 : -1;
            score += c.artist_agrees * kArtist;
        }
        if (q.length_s > 0.0 && duration > 0.0) {
            if (std::abs(duration - q.length_s) > p.length_tolerance_s) {
                continue;
            }
            score += kLength;
        }
        if (q.bpm > 0.0 && t.tags.bpm > 0.0) {
            score += bpm_agrees(q.bpm, t.tags.bpm, p.bpm_tolerance) ? kBpm : kBpmWrong;
        }
        c.name_score = score;
        c.score = score;
        m.candidates.push_back(std::move(c));
    }
    settle(m, p);
    return m;
}

void confirm_by_kicks(TrackMatch &m, const std::vector<KickCheck> &checks, const MatchParams &p) {
    if (m.confidence == MatchConfidence::pinned) {
        return;
    }
    for (size_t i = 0; i < m.candidates.size() && i < checks.size(); ++i) {
        TrackCandidate &c = m.candidates[i];
        c.kicks = checks[i];
        c.score = c.name_score + (c.kicks.checked ? kKicks * (c.kicks.share - kKickBase) : 0.0);
    }
    settle(m, p);
}

void pin_match(TrackMatch &m, const std::filesystem::path &file, double duration_s) {
    auto it = std::find_if(m.candidates.begin(), m.candidates.end(),
                           [&](const TrackCandidate &c) { return c.path == file; });
    TrackCandidate pinned;
    if (it != m.candidates.end()) {
        pinned = *it;
        m.candidates.erase(it);
    } else {
        pinned.path = file;
        pinned.title = path_to_utf8(file.stem());
        pinned.duration_s = duration_s;
    }
    m.candidates.insert(m.candidates.begin(), std::move(pinned));
    m.confidence = MatchConfidence::pinned;
    m.duplicates = false;
    m.usable = true;
    m.reason = "pinned by the operator";
}

} // namespace psyight
