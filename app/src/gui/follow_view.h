// Show > Follow (docs/PLAN_FOLLOW_MODE.md "Follow mode in the app", batch 3): follow mode's
// controls and what it knows, and the GUI side of following.
// - The source: off (the default), Pro DJ Link only (passive), the PRO DJ LINK Bridge on this
//   laptop (the only source that sends, and only to the Bridge on this machine), or a log
//   replayed. Starting it starts the listener (link/listener.h); the link can be logged to
//   data/djlink for psyight_follow_check.
// - The decks (player, title, artist, state, playhead, BPM, pitch, on air), the lead and why, the
//   forced deck, the channel-to-player map (saved with the project), each deck's match with its
//   candidates and a pin, the audio delay (measured by the kicks) and the trim (project), live
//   mode's link grid status, the Bridge's status and the ports.
// - Each frame (update): the live input handed to the listener; the lead deck's candidates
//   analysed in the background, one at a time, as file mode would (link/follow_analysis.h), and
//   their kicks handed to the listener for the kick check; the show's source: when the lead
//   deck's match is usable and its file analysed, the session's FollowShow (the show renders that
//   analysis at the deck's position less the delay and trim); otherwise none, and the show runs as
//   without follow mode (live mode, on the link's grid while the live input runs). A change of
//   source crosses over for kSourceCrossfadeS.
#pragma once

#include "gui/project_state.h"
#include "gui/session.h"
#include "link/follow_analysis.h"
#include "link/listener.h"

#include <deque>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <string>

namespace psyight {

class FollowView {
  public:
    static constexpr double kSourceCrossfadeS = 1.0;

    FollowView(Session &session, ProjectState &project);
    ~FollowView();
    FollowView(const FollowView &) = delete;
    FollowView &operator=(const FollowView &) = delete;

    void update();   // Once a frame, before the show's config is built.
    void draw();     // The Follow section of the Show window.
    bool on() const; // A source is running.
    // Capture mode (gui/capture.h --follow-replay): replays a log with the section open.
    void start_replay(const std::filesystem::path &log);

  private:
    void start(FollowSource source);
    void stop();
    void publish_show();
    void draw_decks(const FollowSnapshot &snap);
    void draw_matches(const FollowSnapshot &snap);
    void draw_status(const FollowSnapshot &snap, const ListenerStatus &status);

    Session &session_;
    ProjectState &project_;
    std::shared_ptr<FollowListener> listener_;
    FollowSource source_ = FollowSource::off;
    std::string replay_text_;
    bool record_ = false;
    bool open_ = false; // Open the section on the next draw.
    std::string error_;
    std::shared_ptr<const MediaLibrary> library_;
    std::array<int, 6> sent_map_{};
    int forced_ = 0;
    // Analyses of candidates, by file; the queue and the one running.
    std::map<std::filesystem::path, std::shared_ptr<const FollowAnalysis>> analyses_;
    std::map<std::filesystem::path, std::string> analysis_errors_;
    std::deque<std::filesystem::path> to_analyse_;
    std::future<Result<FollowAnalysis>> analysing_;
    std::filesystem::path analysing_path_;
    std::shared_ptr<const FollowShow> show_;
};

} // namespace psyight
