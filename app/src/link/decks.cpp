#include "link/decks.h"

#include <algorithm>
#include <cmath>
#include <variant>

namespace psyight {

namespace {

constexpr double kAdvanceShare = 0.25; // Of the time passed, for "the position advances".
constexpr std::int64_t kMinElapsedNs = 10'000'000;
constexpr std::int64_t kStillNs = 150'000'000; // Unmoved this long between positions: stopped.

double beat_s_of(const DeckState &d) {
    const double bpm = d.track_bpm * (1.0 + d.pitch);
    return bpm > 0.0 ? 60.0 / bpm : 0.5;
}

bool tcnet_port(int port) {
    return port == tcnet::kManagementPort || port == tcnet::kTimePort || port == tcnet::kDataPort ||
           port == kListenerPort;
}

} // namespace

double deck_position_ms(const DeckState &deck, std::int64_t t_ns) {
    if (!deck.has_position) {
        return 0.0;
    }
    if (!deck.playing) {
        return deck.playhead_ms;
    }
    const double elapsed_ms = static_cast<double>(t_ns - deck.position_ns) / 1e6;
    return deck.playhead_ms + std::max(0.0, elapsed_ms) * (1.0 + deck.pitch);
}

const char *deck_state_name(const DeckState &deck) {
    if (deck.state_known) {
        return tcnet::layer_state_name(deck.state);
    }
    return deck.playing ? "playing" : "stopped";
}

DeckSet::DeckSet() {
    for (int i = 0; i < kMaxDecks; ++i) {
        decks_[static_cast<size_t>(i)].number = i + 1;
    }
}

const DeckState *DeckSet::deck(int number) const {
    return number >= 1 && number <= kMaxDecks ? &decks_[static_cast<size_t>(number - 1)] : nullptr;
}

int DeckSet::layer_player(int layer) const {
    if (layer < 1 || layer > tcnet::kLayers) {
        return 0;
    }
    if (!layers_known_) {
        return layer <= kMaxDecks ? layer : 0;
    }
    return layer_player_[static_cast<size_t>(layer - 1)];
}

DeckState &DeckSet::at(int number, std::int64_t t_ns) {
    DeckState &d = decks_[static_cast<size_t>(std::clamp(number, 1, kMaxDecks) - 1)];
    d.present = true;
    d.seen_ns = t_ns;
    return d;
}

void DeckSet::set_playing(DeckState &d, bool playing, std::int64_t t_ns) {
    if (playing && !d.playing) {
        d.started_ns = t_ns;
    }
    d.playing = playing;
}

void DeckSet::set_track(DeckState &d, std::uint32_t track_id) {
    if (track_id == d.track_id) {
        return;
    }
    if (track_id != 0) {
        ++d.track_changes;
    }
    d.track_id = track_id;
    if (d.metadata_track_id != track_id) {
        d.title.clear();
        d.artist.clear();
        d.metadata_track_id = 0;
    }
}

bool DeckSet::apply(const LinkPacket &packet) {
    if (packet.sent) {
        return false;
    }
    if (packet.port == prodjlink::kAnnouncePort || packet.port == prodjlink::kBeatPort) {
        const std::optional<prodjlink::Message> m = prodjlink::decode(packet.port, packet.bytes);
        if (!m) {
            return false;
        }
        apply(*m, packet.t_ns);
        return true;
    }
    if (tcnet_port(packet.port)) {
        const std::optional<tcnet::Message> m = tcnet::decode(packet.bytes);
        if (!m) {
            return false;
        }
        const bool applied = std::holds_alternative<tcnet::Status>(*m) ||
                             std::holds_alternative<tcnet::Time>(*m) ||
                             std::holds_alternative<tcnet::Metrics>(*m) ||
                             std::holds_alternative<tcnet::Metadata>(*m);
        if (!applied ||
            std::visit([](const auto &x) { return x.header.node_name; }, *m) == kTcnetNodeName) {
            return false;
        }
        apply(*m, packet.t_ns);
        return true;
    }
    return false;
}

void DeckSet::apply(const prodjlink::Message &message, std::int64_t t_ns) {
    if (const auto *k = std::get_if<prodjlink::KeepAlive>(&message)) {
        // A player's keep-alive (numbers 1 to 6); the mixer (33) and computers are not decks.
        if (k->device >= 1 && k->device <= kMaxDecks) {
            at(k->device, t_ns).name = k->name;
        }
    } else if (const auto *b = std::get_if<prodjlink::Beat>(&message)) {
        if (b->device >= 1 && b->device <= kMaxDecks) {
            DeckState &d = at(b->device, t_ns);
            d.name = b->name;
            d.track_bpm = b->bpm;
            d.pitch = b->pitch;
            d.beat_in_bar = b->beat_in_bar;
            d.beat_ns = t_ns;
            if (!d.has_position && !d.state_known) {
                set_playing(d, true, t_ns); // Beats come only while playing.
            }
        }
    } else if (const auto *o = std::get_if<prodjlink::OnAir>(&message)) {
        mixer_name_ = o->name;
        mixer_seen_ns_ = t_ns;
        for (int c = 0; c < o->channels && c < kMaxDecks; ++c) {
            DeckState &d = decks_[static_cast<size_t>(c)];
            d.on_air_known = true;
            d.on_air = o->on_air[static_cast<size_t>(c)];
        }
    } else if (const auto *p = std::get_if<prodjlink::Position>(&message)) {
        if (p->device >= 1 && p->device <= kMaxDecks) {
            DeckState &d = at(p->device, t_ns);
            d.name = p->name;
            const std::int64_t elapsed = t_ns - d.position_ns;
            if (d.has_position && elapsed >= kMinElapsedNs) {
                const double moved = p->playhead_ms - d.playhead_ms;
                const double expected = static_cast<double>(elapsed) / 1e6;
                if (moved > kAdvanceShare * expected) {
                    set_playing(d, true, t_ns);
                    d.position_ns = t_ns;
                    d.playhead_ms = p->playhead_ms;
                } else if (moved != 0.0 || elapsed >= kStillNs) {
                    // Moved backwards (a cue or a seek), or still for long enough: stopped.
                    set_playing(d, false, t_ns);
                    d.position_ns = t_ns;
                    d.playhead_ms = p->playhead_ms;
                }
                // Unmoved for less than kStillNs: keep the last report (no new evidence).
            } else if (!d.has_position) {
                d.position_ns = t_ns;
                d.playhead_ms = p->playhead_ms;
            }
            d.has_position = true;
            d.track_length_s = p->track_length_s;
            d.pitch = p->pitch;
            if (p->bpm > 0.0) {
                d.track_bpm = p->bpm / (1.0 + p->pitch); // Reported at pitch [Verify].
            }
        }
    }
}

void DeckSet::apply(const tcnet::Time &time, std::int64_t t_ns) {
    for (int l = 0; l < tcnet::kLayers; ++l) {
        const auto i = static_cast<size_t>(l);
        const int player = layer_player(l + 1);
        if (player < 1 || player > kMaxDecks) {
            continue;
        }
        // Before a status has named the layers, a layer is a deck once it reports a time.
        const bool loaded =
            layers_known_ || time.playhead_ms[i] != 0 || (time.has_totals && time.total_ms[i] != 0);
        if (!loaded && !decks_[static_cast<size_t>(player - 1)].present) {
            continue;
        }
        DeckState &d = at(player, t_ns);
        if (d.name.empty()) {
            d.name = time.header.node_name + " layer " + std::to_string(l + 1);
        }
        d.layer = l + 1;
        d.has_position = true;
        d.playhead_ms = time.playhead_ms[i];
        d.position_ns = t_ns;
        if (time.has_totals && time.total_ms[i] != 0) {
            d.track_length_s = time.total_ms[i] / 1000.0; // The Bridge sends 0: unknown.
        }
        if (time.has_states) {
            d.state = time.state[i];
            d.state_known = true;
            set_playing(d, tcnet::advancing(time.state[i]), t_ns);
        }
    }
}

void DeckSet::apply_status(const tcnet::Status &status, std::int64_t t_ns) {
    layers_known_ = true;
    for (int l = 0; l < tcnet::kLayers; ++l) {
        const auto i = static_cast<size_t>(l);
        int player = tcnet::layer_used(status, l) ? status.source[i] : 0;
        for (int k = 0; k < l && player != 0; ++k) {
            if (layer_player_[static_cast<size_t>(k)] == player) {
                player = 0; // A player on two layers: the first one.
            }
        }
        if (player > kMaxDecks) {
            player = 0;
        }
        layer_player_[i] = player;
        if (player == 0) {
            continue;
        }
        DeckState &d = at(player, t_ns);
        if (d.name.empty()) {
            d.name = status.layer_name[i];
        }
        d.layer = l + 1;
        d.state = status.state[i];
        d.state_known = true;
        set_playing(d, tcnet::advancing(status.state[i]), t_ns);
        set_track(d, status.track_id[i]);
    }
}

void DeckSet::apply(const tcnet::Message &message, std::int64_t t_ns) {
    if (const auto *s = std::get_if<tcnet::Status>(&message)) {
        apply_status(*s, t_ns);
    } else if (const auto *t = std::get_if<tcnet::Time>(&message)) {
        apply(*t, t_ns);
    } else if (const auto *m = std::get_if<tcnet::Metrics>(&message)) {
        const int player = layer_player(m->layer);
        if (player >= 1 && player <= kMaxDecks) {
            DeckState &d = at(player, t_ns);
            d.layer = m->layer;
            d.pitch = m->pitch;
            if (!layers_known_) { // The status's track ID wins: they can disagree at a load.
                set_track(d, m->track_id);
            }
        }
    } else if (const auto *md = std::get_if<tcnet::Metadata>(&message)) {
        const int player = layer_player(md->layer);
        if (player >= 1 && player <= kMaxDecks) {
            DeckState &d = at(player, t_ns);
            d.layer = md->layer;
            d.title = md->title;
            d.artist = md->artist;
            d.metadata_track_id = d.track_id;
        }
    }
}

void DeckSet::expire(std::int64_t now_ns, std::int64_t stale_ns) {
    for (DeckState &d : decks_) {
        if (d.present && now_ns - d.seen_ns > stale_ns) {
            const int number = d.number;
            d = DeckState{};
            d.number = number;
        } else if (d.present && d.playing && !d.has_position && !d.state_known && d.beat_ns != 0 &&
                   static_cast<double>(now_ns - d.beat_ns) / 1e9 > 2.0 * beat_s_of(d)) {
            d.playing = false; // Beats stopped.
        }
    }
    if (!mixer_name_.empty() && now_ns - mixer_seen_ns_ > stale_ns) {
        mixer_name_.clear();
        for (DeckState &d : decks_) {
            d.on_air_known = false;
            d.on_air = false;
        }
    }
}

} // namespace psyight
