// Follow mode's listener (docs/PLAN_FOLLOW_MODE.md phase 8, "Follow mode in the app" batch 3):
// a thread that receives the link's packets, stamps them with the steady clock, runs follow
// mode's core (link/follow_core.h) and publishes what it knows as snapshots. The Windows
// implementation is listener_win32.cpp (Winsock).
//
// Sources:
// - Pro DJ Link: passive UDP on 50000 and 50001 (SO_REUSEADDR, beside rekordbox or AnyDesk if
//   they hold them; whoever else holds a port is named). Nothing is sent.
// - Bridge: the same, plus TCNet on 60000 to 60002 (SO_REUSEADDR: the Bridge holds 60001 and
//   60002) and the Bridge client's own socket. Only here does Psyight send: the client's opt-in
//   and requests, to an address of this machine's own (checked against its interfaces and by
//   binding to it before every first send to an address; refused otherwise, as tcnet_probe.py).
// - Replay: a packet log played at its own pace (sent packets skipped), nothing opened.
// Every 50 ms the core ticks (the client's sends go out then), and with live input running: a
// clock pair (live clock, steady clock) a second into a clock bridge, the kicks heard handed to
// the core, and the lead deck's beats as live mode's link grid (link/link_grid.h, phase 3); the
// grid goes to the live input, which applies it between analysis blocks. Stopping hands the live
// input an invalid grid. Optionally every packet (received and sent) is logged as JSON lines,
// so psyight_follow_check replays the session.
// The GUI reads snapshots (atomic shared pointers, replaced every tick) and the decks' clocks
// (a seqlock, for the show thread's playhead); its commands (map, forced deck, pins, a file's
// kicks) go through a lock-free queue. No thread waits on another.
#pragma once

#include "audio/live_input.h"
#include "core/result.h"
#include "core/spsc_queue.h"
#include "engine/inputs.h"
#include "link/follow_core.h"

#include <array>
#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace psyight {

enum class FollowSource { off, pro_dj_link, bridge, replay };
const char *follow_source_name(FollowSource source); // Sentence case, for the GUI.

struct ListenerOptions {
    FollowSource source = FollowSource::off;
    std::filesystem::path replay_log; // Replay: the log.
    std::filesystem::path record_log; // Empty: not logged.
    FollowCoreParams core;
    std::shared_ptr<const MediaLibrary> library; // Null: no matching.
};

struct PortStatus {
    int port = 0;
    bool open = false;
    std::string error;
    std::vector<std::string> holders; // Other programs bound to it ("rekordbox.exe (1234)").
};

struct ListenerStatus {
    FollowSource source = FollowSource::off;
    std::vector<PortStatus> ports;
    int client_port = 0; // The Bridge client's socket.
    std::vector<std::string> local_addresses;
    std::string log_path;
    long long logged = 0;
    long long sent = 0;
    long long refused = 0; // Sends refused: not an address of this machine.
    std::string last_refused;
    std::string error;
    bool replay_done = false;
    bool live = false; // Live input running: clock pairs, kicks, the link grid.
    LinkGrid grid;     // The grid last given to live mode.
    double clock_residual_ms = 0.0;
};

// A deck's clock for the show thread: trivially copyable.
struct DeckClock {
    bool present = false;
    bool has_position = false;
    bool playing = false;
    double playhead_ms = 0.0;
    std::int64_t position_ns = 0;
    double pitch = 0.0;
    long long track_changes = 0;
};
using DeckClocks = std::array<DeckClock, kMaxDecks>;
// The deck's position in track seconds at steady time t_ns (extrapolated while playing).
double deck_clock_s(const DeckClock &clock, std::int64_t t_ns);

struct FollowCommand {
    enum class Kind { channel_map, forced, pin, file_kicks } kind = Kind::forced;
    std::array<int, kMaxDecks> channel_player{1, 2, 3, 4, 5, 6};
    int deck = 0; // forced: the player (0: none); pin: the deck.
    std::filesystem::path file;
    std::shared_ptr<const std::vector<double>> kicks_s;
};

class FollowListener {
  public:
    FollowListener();
    ~FollowListener();
    FollowListener(const FollowListener &) = delete;
    FollowListener &operator=(const FollowListener &) = delete;

    Result<void> start(const ListenerOptions &options);
    void stop();
    bool running() const { return thread_.joinable(); }

    // Any thread.
    std::shared_ptr<const FollowSnapshot> snapshot() const { return snapshot_.load(); }
    std::shared_ptr<const ListenerStatus> status() const { return status_.load(); }
    DeckClocks deck_clocks() const { return clocks_.load(); }
    // One thread (the GUI).
    void command(const FollowCommand &c) const { commands_.try_push(c); }
    void set_live(std::shared_ptr<const LiveInput> live) const { live_.store(std::move(live)); }

  private:
    struct Impl;
    void run();

    ListenerOptions options_;
    std::unique_ptr<Impl> impl_;
    std::atomic<std::shared_ptr<const FollowSnapshot>> snapshot_;
    std::atomic<std::shared_ptr<const ListenerStatus>> status_;
    Seqlock<DeckClocks> clocks_;
    mutable SpscQueue<FollowCommand> commands_{64};
    mutable std::atomic<std::shared_ptr<const LiveInput>> live_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

// The show's source in follow mode, case A (decision 6): the lead deck's matched file, its
// analysis, and where the deck is. Published by the GUI (gui/follow_view.h) through the session;
// the show thread reads the deck's clock from the listener.
struct FollowShow {
    int deck = 0;
    std::filesystem::path file;
    std::shared_ptr<const TrackAnalysis> analysis;
    Grid grid;
    std::shared_ptr<const SectionTimeline> sections;
    // Track time shown = the deck's position - offset_s, where offset_s is the audio delay the
    // kicks measured (0 until measured) plus the operator's trim (positive: the lights later).
    double offset_s = 0.0;
    std::shared_ptr<const FollowListener> listener;
};

} // namespace psyight
