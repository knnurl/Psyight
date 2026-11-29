// Follow mode's core (docs/PLAN_FOLLOW_MODE.md "Follow mode in the app"): the decks, the Bridge
// client, the follow engine and the track match of each deck, over stamped packets and ticks.
// Pure and deterministic, with no sockets or threads: the listener thread (link/listener.h)
// drives it live and psyight_follow_check drives it from a log, so a session replays to the same
// timeline.
//
// - Packets go to the decks (link/decks.h) and, when the Bridge source is on, the client
//   (link/bridge_client.h), whose sends tick() hands out.
// - tick(): stale decks expire, the follow engine picks the lead (with the operator's
//   channel-to-player map and forced deck), and a deck whose title is newly known for its track
//   is matched against the library (link/track_match.h) at its playhead then.
// - Kicks heard (on the steady clock) are placed in the lead deck's track time (its playhead at
//   that moment) and kept; given each candidate's kick times (its file analysis, supplied by the
//   app once analysed), they confirm or reject the candidates every few kicks, and the
//   confirmed one's median offset is the audio delay.
// - Pins: the operator's file for a track, by the Bridge's track ID, for the session.
#pragma once

#include "link/bridge_client.h"
#include "link/decks.h"
#include "link/follow.h"
#include "link/track_match.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace psyight {

struct FollowCoreParams {
    FollowParams follow;
    MatchParams match;
    std::array<int, kMaxDecks> channel_player{1, 2, 3, 4, 5, 6};
    int forced = 0;           // The operator's forced player; 0: none.
    int kick_history = 64;    // Heard kicks kept for the lead deck.
    int kick_check_every = 8; // New kicks between checks.
    bool bridge = false;      // Run the Bridge client (it sends).
};

// What a deck's track is, as far as the library knows.
struct DeckMatch {
    long long track_changes = -1; // The deck's track this is for.
    std::uint32_t track_id = 0;
    std::string title;
    std::string artist;
    bool queried = false; // A title was known and matched.
    TrackMatch match;
    std::int64_t matched_ns = 0;
};

struct FollowSnapshot {
    std::int64_t now_ns = 0;
    std::array<DeckState, kMaxDecks> decks{};
    std::string mixer;
    FollowState follow;
    std::array<DeckMatch, kMaxDecks> matches{};
    BridgeStatus bridge;
    long long packets = 0;
    long long heard_kicks = 0; // On the lead deck since it became the lead.
};

class FollowCore {
  public:
    // library: may be null (no matching); must outlive the core.
    void prepare(const FollowCoreParams &params, const MediaLibrary *library,
                 const std::vector<std::string> &local_addresses = {}, int listener_port = 0);
    void reset();
    void set_channel_player(const std::array<int, kMaxDecks> &map) { params_.channel_player = map; }
    void set_forced(int player) { params_.forced = player; }
    const FollowCoreParams &params() const { return params_; }

    void on_packet(const LinkPacket &packet);
    // Once a tick (about every 50 ms). The client's sends are appended to *sends when given
    // (and the Bridge source is on); null: the client does not run this tick.
    void tick(std::int64_t now_ns, std::vector<BridgeSend> *sends = nullptr);
    // A kick heard at steady time t_ns (the capture clock bridged to the packets' clock).
    void add_heard_kick(std::int64_t t_ns);
    // A candidate file's kick times (its analysis), for the kick checks; any deck's candidates.
    void set_file_kicks(const std::filesystem::path &file, std::vector<double> kicks_s);
    bool has_file_kicks(const std::filesystem::path &file) const;
    // The operator's file for a deck's current track (by its track ID, for the session; a deck
    // without one cannot be pinned); an empty path unpins.
    void pin(int deck, const std::filesystem::path &file);

    const FollowSnapshot &snapshot() const { return snap_; }
    const DeckSet &decks() const { return decks_; }

  private:
    void match_deck(int deck, std::int64_t now_ns);
    void check_kicks_of(int deck);

    FollowCoreParams params_;
    const MediaLibrary *library_ = nullptr;
    TrackMatcher matcher_;
    DeckSet decks_;
    BridgeClient client_;
    FollowEngine engine_;
    FollowSnapshot snap_;
    std::vector<double> kicks_s_; // The lead's heard kicks, in its track seconds.
    int kick_deck_ = 0;
    long long kick_track_ = -1;
    int kicks_since_check_ = 0;
    std::map<std::filesystem::path, std::vector<double>> file_kicks_;
    std::map<std::uint32_t, std::filesystem::path> pins_; // By track ID.
};

// The deck's playhead at t_ns in track seconds, before or after its last report (no clamp:
// a kick heard just before the last time packet is placed before it).
double deck_track_s(const DeckState &deck, std::int64_t t_ns);

} // namespace psyight
