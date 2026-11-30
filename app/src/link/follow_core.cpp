#include "link/follow_core.h"

#include <algorithm>

namespace psyight {

double deck_track_s(const DeckState &deck, std::int64_t t_ns) {
    if (!deck.has_position) {
        return 0.0;
    }
    if (!deck.playing) {
        return deck.playhead_ms / 1e3;
    }
    const double elapsed_s = static_cast<double>(t_ns - deck.position_ns) / 1e9;
    return deck.playhead_ms / 1e3 + elapsed_s * (1.0 + deck.pitch);
}

void FollowCore::prepare(const FollowCoreParams &params, const MediaLibrary *library,
                         const std::vector<std::string> &local_addresses, int listener_port) {
    params_ = params;
    library_ = library;
    if (library_ != nullptr) {
        matcher_.prepare(*library_);
    }
    client_.prepare(local_addresses, listener_port);
    engine_.prepare(params_.follow);
    reset();
}

void FollowCore::reset() {
    decks_ = DeckSet{};
    client_.reset();
    engine_.reset();
    snap_ = FollowSnapshot{};
    kicks_s_.clear();
    kick_deck_ = 0;
    kick_track_ = -1;
    kicks_since_check_ = 0;
    pins_.clear();
}

void FollowCore::on_packet(const LinkPacket &packet) {
    ++snap_.packets;
    decks_.apply(packet);
    if (params_.bridge) {
        client_.on_packet(packet);
    }
}

void FollowCore::match_deck(int deck, std::int64_t now_ns) {
    const DeckState &d = *decks_.deck(deck);
    DeckMatch m;
    m.track_changes = d.track_changes;
    m.track_id = d.track_id;
    m.title = d.title;
    m.artist = d.artist;
    m.queried = true;
    m.matched_ns = now_ns;
    if (library_ != nullptr) {
        TrackQuery q;
        q.title = d.title;
        q.artist = d.artist;
        q.playhead_s = deck_track_s(d, now_ns);
        q.length_s = d.track_length_s;
        q.bpm = d.track_bpm;
        m.match = matcher_.match(q, params_.match);
    } else {
        m.match.reason = "no library";
    }
    const auto pin = pins_.find(d.track_id);
    if (pin != pins_.end()) {
        pin_match(m.match, pin->second);
    }
    snap_.matches[static_cast<size_t>(deck - 1)] = std::move(m);
}

void FollowCore::tick(std::int64_t now_ns, std::vector<BridgeSend> *sends) {
    decks_.expire(now_ns);
    if (params_.bridge && sends != nullptr) {
        client_.tick(now_ns, *sends);
    }
    FollowInput in;
    in.now_ns = now_ns;
    in.decks = &decks_.decks();
    in.channel_player = params_.channel_player;
    in.forced = params_.forced;
    const FollowState &follow = engine_.update(in);

    for (int n = 1; n <= kMaxDecks; ++n) {
        const DeckState &d = *decks_.deck(n);
        DeckMatch &m = snap_.matches[static_cast<size_t>(n - 1)];
        if (!d.present) {
            m = DeckMatch{};
            continue;
        }
        const bool titled = !d.title.empty() && d.metadata_track_id == d.track_id;
        if (titled &&
            (m.track_changes != d.track_changes || m.title != d.title || m.artist != d.artist)) {
            match_deck(n, now_ns);
        } else if (!titled && m.track_changes != d.track_changes) {
            m = DeckMatch{}; // A new track, its title not known yet.
            m.track_changes = d.track_changes;
            m.track_id = d.track_id;
        }
    }

    const int lead = follow.lead;
    const long long lead_track = lead != 0 ? decks_.deck(lead)->track_changes : -1;
    if (lead != kick_deck_ || lead_track != kick_track_) {
        kicks_s_.clear();
        kick_deck_ = lead;
        kick_track_ = lead_track;
        kicks_since_check_ = 0;
        snap_.heard_kicks = 0;
    }
    snap_.now_ns = now_ns;
    snap_.decks = decks_.decks();
    snap_.mixer = decks_.mixer_name();
    snap_.follow = follow;
    snap_.bridge = client_.status();
}

void FollowCore::add_heard_kick(std::int64_t t_ns) {
    const int lead = snap_.follow.lead;
    if (lead == 0 || lead != kick_deck_) {
        return;
    }
    const DeckState &d = *decks_.deck(lead);
    if (!d.has_position || !d.playing) {
        return;
    }
    kicks_s_.push_back(deck_track_s(d, t_ns));
    if (static_cast<int>(kicks_s_.size()) > params_.kick_history) {
        kicks_s_.erase(kicks_s_.begin());
    }
    ++snap_.heard_kicks;
    if (++kicks_since_check_ >= params_.kick_check_every) {
        kicks_since_check_ = 0;
        check_kicks_of(lead);
    }
}

void FollowCore::check_kicks_of(int deck) {
    DeckMatch &m = snap_.matches[static_cast<size_t>(deck - 1)];
    if (!m.queried || m.match.candidates.empty() || m.match.confidence == MatchConfidence::pinned) {
        return;
    }
    std::vector<KickCheck> checks;
    for (const TrackCandidate &c : m.match.candidates) {
        const auto it = file_kicks_.find(c.path);
        checks.push_back(it != file_kicks_.end() ? check_kicks(kicks_s_, it->second, params_.match)
                                                 : KickCheck{});
    }
    confirm_by_kicks(m.match, checks, params_.match);
}

void FollowCore::set_file_kicks(const std::filesystem::path &file, std::vector<double> kicks_s) {
    std::sort(kicks_s.begin(), kicks_s.end());
    file_kicks_[file] = std::move(kicks_s);
}

bool FollowCore::has_file_kicks(const std::filesystem::path &file) const {
    return file_kicks_.count(file) != 0;
}

void FollowCore::pin(int deck, const std::filesystem::path &file) {
    const DeckState *d = decks_.deck(deck);
    if (d == nullptr || !d->present || d->track_id == 0) {
        return; // A pin needs the Bridge's track ID.
    }
    const std::uint32_t key = d->track_id;
    DeckMatch &m = snap_.matches[static_cast<size_t>(deck - 1)];
    if (file.empty()) {
        pins_.erase(key);
        m.track_changes = -1; // Matched again on the next tick.
        return;
    }
    pins_[key] = file;
    double duration_s = 0.0;
    if (library_ != nullptr) {
        for (const LibraryTrack &t : library_->tracks) {
            if (t.path == file) {
                duration_s = t.tags.duration_s;
                break;
            }
        }
    }
    m.queried = true;
    pin_match(m.match, file, duration_s);
}

} // namespace psyight
