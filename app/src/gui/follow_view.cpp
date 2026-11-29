#include "gui/follow_view.h"

#include "core/paths.h"
#include "gui/widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>

namespace psyight {

namespace {

constexpr const char *kLibraryIndex = "psyight.library.json"; // The media library's (gui/player).
constexpr size_t kCandidatesAnalysed = 3;                     // Per deck, best first.
constexpr size_t kAnalysesKept = 12;

std::string clock_text(double s) {
    if (s < 0.0) {
        return "unknown";
    }
    char text[32];
    std::snprintf(text, sizeof(text), "%d:%04.1f", static_cast<int>(s / 60.0), std::fmod(s, 60.0));
    return text;
}

std::filesystem::path log_name() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_s(&tm, &t);
    char text[64];
    std::strftime(text, sizeof(text), "follow-%Y%m%d-%H%M%S.jsonl", &tm);
    return std::filesystem::path("data") / "djlink" / text;
}

} // namespace

FollowView::FollowView(Session &session, ProjectState &project)
    : session_(session), project_(project) {}

FollowView::~FollowView() { stop(); }

bool FollowView::on() const { return listener_ != nullptr && source_ != FollowSource::off; }

void FollowView::start_replay(const std::filesystem::path &log) {
    replay_text_ = path_to_utf8(log);
    open_ = true;
    start(FollowSource::replay);
}

void FollowView::start(FollowSource source) {
    stop();
    error_.clear();
    if (source == FollowSource::off) {
        return;
    }
    if (Result<MediaLibrary> index = load_library_index(kLibraryIndex); index) {
        library_ = std::make_shared<const MediaLibrary>(std::move(index.value()));
    } else {
        library_ = std::make_shared<const MediaLibrary>();
        error_ = "No media library index (" + std::string(kLibraryIndex) +
                 "): no track matching. Add folders in the Library.";
    }
    ListenerOptions options;
    options.source = source;
    options.replay_log = utf8_to_path(replay_text_);
    if (record_) {
        options.record_log = log_name();
    }
    options.core.channel_player = project_.project().follow.channel_player;
    options.core.forced = forced_;
    options.library = library_;
    auto listener = std::make_shared<FollowListener>();
    if (Result<void> r = listener->start(options); !r) {
        error_ = r.error().message;
        return;
    }
    listener_ = std::move(listener);
    source_ = source;
    sent_map_ = options.core.channel_player;
}

void FollowView::stop() {
    if (show_ != nullptr) {
        show_.reset();
        session_.set_follow_show(nullptr);
    }
    if (listener_ != nullptr) {
        listener_->stop(); // Here, not on whichever thread lets go of it last.
        listener_.reset();
    }
    source_ = FollowSource::off;
    if (analysing_.valid()) {
        analysing_.wait();
        analysing_ = {};
    }
    to_analyse_.clear();
}

void FollowView::update() {
    if (listener_ == nullptr) {
        return;
    }
    listener_->set_live(session_.live_input());
    const std::array<int, 6> &map = project_.project().follow.channel_player;
    if (map != sent_map_) {
        FollowCommand c;
        c.kind = FollowCommand::Kind::channel_map;
        c.channel_player = map;
        listener_->command(c);
        sent_map_ = map;
    }
    const std::shared_ptr<const FollowSnapshot> snap = listener_->snapshot();
    if (snap == nullptr) {
        return;
    }
    // The candidates to analyse: the lead's first, then the other decks'.
    const auto wanted = [&](const std::filesystem::path &p) {
        return analyses_.count(p) == 0 && analysis_errors_.count(p) == 0 && p != analysing_path_ &&
               std::find(to_analyse_.begin(), to_analyse_.end(), p) == to_analyse_.end();
    };
    for (int n = 1; n <= kMaxDecks; ++n) {
        const DeckMatch &m = snap->matches[static_cast<size_t>(n - 1)];
        for (size_t i = 0; i < m.match.candidates.size() && i < kCandidatesAnalysed; ++i) {
            const std::filesystem::path &p = m.match.candidates[i].path;
            if (wanted(p)) {
                if (n == snap->follow.lead) {
                    to_analyse_.push_front(p);
                } else {
                    to_analyse_.push_back(p);
                }
            }
        }
    }
    if (analysing_.valid() &&
        analysing_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        Result<FollowAnalysis> a = analysing_.get();
        if (a) {
            auto shared = std::make_shared<const FollowAnalysis>(std::move(a.value()));
            FollowCommand c;
            c.kind = FollowCommand::Kind::file_kicks;
            c.file = analysing_path_;
            c.kicks_s =
                std::make_shared<const std::vector<double>>(shared->analysis->bass.kick_times_s);
            listener_->command(c);
            analyses_[analysing_path_] = std::move(shared);
        } else {
            analysis_errors_[analysing_path_] = a.error().message;
        }
        analysing_path_.clear();
    }
    if (!analysing_.valid() && !to_analyse_.empty()) {
        analysing_path_ = to_analyse_.front();
        to_analyse_.pop_front();
        analysing_ = std::async(std::launch::async,
                                [path = analysing_path_] { return analyse_for_follow(path); });
    }
    if (analyses_.size() > kAnalysesKept) { // Keep those some deck still might play.
        for (auto it = analyses_.begin(); it != analyses_.end();) {
            bool used = false;
            for (const DeckMatch &m : snap->matches) {
                for (const TrackCandidate &c : m.match.candidates) {
                    used = used || c.path == it->first;
                }
            }
            it = used ? std::next(it) : analyses_.erase(it);
        }
    }
    publish_show();
}

void FollowView::publish_show() {
    const std::shared_ptr<const FollowSnapshot> snap = listener_->snapshot();
    std::shared_ptr<const FollowShow> next;
    const int lead = snap != nullptr ? snap->follow.lead : 0;
    if (lead >= 1 && lead <= kMaxDecks) {
        const DeckState &d = snap->decks[static_cast<size_t>(lead - 1)];
        const DeckMatch &m = snap->matches[static_cast<size_t>(lead - 1)];
        const TrackCandidate *best = m.match.best();
        const auto a = best != nullptr ? analyses_.find(best->path) : analyses_.end();
        if (d.has_position && m.match.usable && a != analyses_.end()) {
            const double delay_ms = best->kicks.checked ? best->kicks.delay_ms : 0.0;
            const double offset_s = (delay_ms + project_.project().follow.trim_ms) / 1e3;
            if (show_ != nullptr && show_->deck == lead && show_->file == best->path &&
                std::abs(show_->offset_s - offset_s) < 5e-4) {
                return; // Unchanged.
            }
            auto s = std::make_shared<FollowShow>();
            s->deck = lead;
            s->file = best->path;
            s->analysis = a->second->analysis;
            s->grid = a->second->grid;
            s->sections = a->second->sections;
            s->offset_s = offset_s;
            s->listener = listener_;
            next = std::move(s);
        }
    }
    if (next != nullptr || show_ != nullptr) {
        show_ = next;
        session_.set_follow_show(show_);
    }
}

void FollowView::draw() {
    if (open_) {
        ImGui::SetNextItemOpen(true);
        open_ = false;
    }
    if (!ImGui::CollapsingHeader(on() ? "Follow (on)###follow" : "Follow###follow")) {
        return;
    }
    const float em = ImGui::GetFontSize();
    ImGui::SetNextItemWidth(20.0f * em);
    if (ImGui::BeginCombo("Source###follow source", follow_source_name(source_))) {
        for (const FollowSource s : {FollowSource::off, FollowSource::pro_dj_link,
                                     FollowSource::bridge, FollowSource::replay}) {
            if (ImGui::Selectable(follow_source_name(s), s == source_) && s != source_) {
                start(s);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Off by default. Pro DJ Link only listens. The Bridge source also "
                          "sends to the PRO DJ LINK Bridge on this laptop (an opt-in once a "
                          "second and data requests), never to the booth network.");
    ImGui::SetNextItemWidth(20.0f * em);
    ImGui::InputText("Log to replay", &replay_text_);
    ImGui::SetItemTooltip("A packet log (data/djlink/*.jsonl), for the source Replay a log.");
    if (ImGui::Checkbox("Log the link to data/djlink", &record_) && on()) {
        start(source_); // Applies at once.
    }
    ImGui::SetItemTooltip("Every packet received and sent, as JSON lines, for "
                          "psyight_follow_check. Private: data/ is not in the repository.");
    if (!error_.empty()) {
        ImGui::TextWrapped("%s", error_.c_str());
    }
    if (!on()) {
        ImGui::TextDisabled("Follow mode is off: the show runs as without it.");
        return;
    }
    const std::shared_ptr<const FollowSnapshot> snap = listener_->snapshot();
    const std::shared_ptr<const ListenerStatus> status = listener_->status();
    if (snap == nullptr || status == nullptr) {
        return;
    }

    // What the show follows.
    if (show_ != nullptr) {
        ImGui::TextWrapped("The show follows deck %d's file %s, at the deck's position%s.",
                           show_->deck, path_to_utf8(show_->file.filename()).c_str(),
                           show_->offset_s != 0.0 ? " less the delay and trim" : "");
    } else if (session_.live_input() != nullptr) {
        ImGui::TextWrapped("No matched and analysed file for the lead deck: live mode, on the "
                           "lead deck's beats while they agree with the kicks heard.");
    } else {
        ImGui::TextWrapped("No matched and analysed file for the lead deck, and the live input "
                           "is off: the show runs as without follow mode. Start the live input "
                           "for live mode on the link's beats.");
    }
    draw_decks(*snap);
    draw_matches(*snap);
    draw_status(*snap, *status);
}

void FollowView::draw_decks(const FollowSnapshot &snap) {
    const std::array<int, 6> &map = project_.project().follow.channel_player;
    int rows = 1;
    for (const DeckState &d : snap.decks) {
        rows += d.present ? 1 : 0;
    }
    // Scrolls sideways when the Show window is narrower than the table.
    const ImVec2 size(0.0f, static_cast<float>(rows) * ImGui::GetFrameHeightWithSpacing() +
                                ImGui::GetStyle().ScrollbarSize);
    if (ImGui::BeginTable("follow decks", 9,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX,
                          size)) {
        ImGui::TableSetupScrollFreeze(1, 0);
        for (const char *h :
             {"Player", "Title", "Artist", "State", "Playhead", "BPM", "Pitch", "On air", "Lead"}) {
            ImGui::TableSetupColumn(h);
        }
        ImGui::TableHeadersRow();
        for (const DeckState &d : snap.decks) {
            if (!d.present) {
                continue;
            }
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%d", d.number);
            ImGui::SetItemTooltip(
                "%s%s", d.name.c_str(),
                d.layer != 0 ? (", TCNet layer " + std::to_string(d.layer)).c_str() : "");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(d.title.empty() ? "unknown" : d.title.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(d.artist.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(deck_state_name(d));
            ImGui::TableNextColumn();
            mono_text("%s", d.has_position ? clock_text(deck_track_s(d, snap.now_ns)).c_str()
                                           : "unknown");
            ImGui::TableNextColumn();
            if (d.track_bpm > 0.0) {
                mono_text("%.2f", d.track_bpm * (1.0 + d.pitch));
            } else {
                ImGui::TextDisabled("unknown");
            }
            ImGui::TableNextColumn();
            mono_text("%+.2f%%", 100.0 * d.pitch);
            ImGui::TableNextColumn();
            bool known = false;
            bool on_air = false;
            for (size_t c = 0; c < map.size(); ++c) {
                if (map[c] == d.number && snap.decks[c].on_air_known) {
                    known = true;
                    on_air = on_air || snap.decks[c].on_air;
                }
            }
            ImGui::TextUnformatted(!known ? "unknown" : on_air ? "on air" : "off");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(d.number == snap.follow.lead ? "lead" : "");
        }
        ImGui::EndTable();
    }
    if (snap.follow.lead != 0) {
        ImGui::Text("Lead: deck %d (%s, from %s)%s", snap.follow.lead,
                    follow_reason_name(snap.follow.reason),
                    follow_evidence_name(snap.follow.evidence), snap.follow.blend ? ", blend" : "");
    } else {
        ImGui::TextDisabled("No lead deck: none is playing.");
    }
    const float em = ImGui::GetFontSize();
    ImGui::SetNextItemWidth(8.0f * em);
    const std::string forced = forced_ == 0 ? "Automatic" : "Deck " + std::to_string(forced_);
    if (ImGui::BeginCombo("Lead deck", forced.c_str())) {
        for (int n = 0; n <= kMaxDecks; ++n) {
            const std::string label = n == 0 ? "Automatic" : "Deck " + std::to_string(n);
            if (ImGui::Selectable(label.c_str(), n == forced_)) {
                forced_ = n;
                FollowCommand c;
                c.kind = FollowCommand::Kind::forced;
                c.deck = n;
                listener_->command(c);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Force the deck the show follows, or let the mixer's on-air flags and "
                          "the decks' states choose.");
    if (ImGui::TreeNode("Mixer channels (the booth's wiring)")) {
        Project &p = project_.edit();
        bool changed = false;
        for (int c = 0; c < 4; ++c) {
            int &player = p.follow.channel_player[static_cast<size_t>(c)];
            ImGui::SetNextItemWidth(6.0f * em);
            const std::string label = "Channel " + std::to_string(c + 1);
            const std::string value = player == 0 ? "None" : "Player " + std::to_string(player);
            if (ImGui::BeginCombo(label.c_str(), value.c_str())) {
                for (int n = 0; n <= kMaxDecks; ++n) {
                    const std::string item = n == 0 ? "None" : "Player " + std::to_string(n);
                    if (ImGui::Selectable(item.c_str(), n == player)) {
                        player = n;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
        }
        if (changed) {
            project_.changed();
        }
        ImGui::TreePop();
    }
}

void FollowView::draw_matches(const FollowSnapshot &snap) {
    if (!ImGui::TreeNodeEx("Matched files", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    for (const DeckMatch &m : snap.matches) {
        if (!m.queried) {
            continue;
        }
        const int deck = static_cast<int>(&m - snap.matches.data()) + 1;
        ImGui::Text("Deck %d, \"%s\": %s (%s)%s", deck, m.title.c_str(),
                    match_confidence_name(m.match.confidence), m.match.reason.c_str(),
                    m.match.usable ? "" : ", not followed");
        ImGui::PushID(deck);
        for (size_t i = 0; i < m.match.candidates.size(); ++i) {
            const TrackCandidate &c = m.match.candidates[i];
            ImGui::PushID(static_cast<int>(i));
            const bool pinned = m.match.confidence == MatchConfidence::pinned && i == 0;
            if (pinned) {
                if (ImGui::SmallButton("Unpin")) {
                    FollowCommand cmd;
                    cmd.kind = FollowCommand::Kind::pin;
                    cmd.deck = deck;
                    listener_->command(cmd);
                }
            } else if (ImGui::SmallButton("Pin")) {
                FollowCommand cmd;
                cmd.kind = FollowCommand::Kind::pin;
                cmd.deck = deck;
                cmd.file = c.path;
                listener_->command(cmd);
            }
            ImGui::SetItemTooltip("Follow this file for this track (by its track ID) for the "
                                  "session.");
            ImGui::SameLine();
            const std::string state = analyses_.count(c.path) != 0          ? "analysed"
                                      : c.path == analysing_path_           ? "analysing"
                                      : analysis_errors_.count(c.path) != 0 ? "analysis failed"
                                                                            : "not analysed";
            ImGui::Text("%s  %.1f s  %s", path_to_utf8(c.path.filename()).c_str(), c.duration_s,
                        state.c_str());
            ImGui::SetItemTooltip("%s", path_to_utf8(c.path).c_str());
            if (c.kicks.checked) {
                ImGui::SameLine();
                mono_text(" kicks %d of %d, delay %+.0f ms", c.kicks.agreeing, c.kicks.heard,
                          c.kicks.delay_ms);
            }
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    ImGui::TreePop();
}

void FollowView::draw_status(const FollowSnapshot &snap, const ListenerStatus &status) {
    const float em = ImGui::GetFontSize();
    // The delay: measured by the kicks on the lead's file, and the trim.
    double measured_ms = 0.0;
    bool measured = false;
    if (snap.follow.lead != 0) {
        const TrackCandidate *best =
            snap.matches[static_cast<size_t>(snap.follow.lead - 1)].match.best();
        if (best != nullptr && best->kicks.checked) {
            measured = true;
            measured_ms = best->kicks.delay_ms;
        }
    }
    if (measured) {
        ImGui::Text("Audio delay: %+.0f ms measured from %lld kicks heard", measured_ms,
                    snap.heard_kicks);
    } else {
        ImGui::TextDisabled("Audio delay: not measured (needs the live input and an analysed "
                            "match)");
    }
    double trim = project_.project().follow.trim_ms;
    ImGui::SetNextItemWidth(10.0f * em);
    if (drag_double("Trim###follow trim", &trim, 1.0f, -500.0, 500.0, "%.0f ms")) {
        project_.edit().follow.trim_ms = trim;
        project_.changed();
    }
    ImGui::SetItemTooltip("Added to the measured delay: positive shows the lights later.");
    // Live mode on the link grid.
    if (const std::shared_ptr<const LiveInput> live = session_.live_input(); live != nullptr) {
        const LiveState s = live->state();
        ImGui::Text("Link grid: %s%s, live mode %s", status.grid.valid ? "from deck " : "none",
                    status.grid.valid ? std::to_string(status.grid.deck).c_str() : "",
                    link_status_name(s.link_status));
        if (s.link_delay_known) {
            ImGui::SameLine();
            ImGui::Text("(kicks %+.0f ms after the beats)", s.link_delay_ms);
        }
    } else {
        ImGui::TextDisabled("Link grid: the live input is off.");
    }
    if (!ImGui::TreeNode("Network")) {
        return;
    }
    for (const PortStatus &p : status.ports) {
        std::string holders;
        for (const std::string &h : p.holders) {
            holders += (holders.empty() ? "" : ", ") + h;
        }
        ImGui::Text("UDP %d: %s%s%s", p.port, p.open ? "listening" : p.error.c_str(),
                    holders.empty() ? "" : "; also held by ", holders.c_str());
    }
    if (status.source == FollowSource::bridge) {
        const BridgeStatus &b = snap.bridge;
        ImGui::Text("Bridge: %s%s, its port %d, ours %d; %lld opt-ins and %lld requests sent",
                    b.online ? ("online at " + b.address).c_str() : "not heard",
                    b.opted_in ? ", opted in" : "", b.listener_port, status.client_port,
                    b.opt_ins_sent, b.requests_sent);
        for (const BridgeDataStatus &d : b.data) {
            ImGui::BulletText("%s: %lld answered, %lld asked%s", tcnet::data_type_name(d.data_type),
                              d.answered, d.asked, d.given_up ? ", never answered: given up" : "");
        }
        if (status.refused > 0) {
            ImGui::Text("Refused %lld sends to %s: not an address of this laptop.", status.refused,
                        status.last_refused.c_str());
        }
    }
    if (!status.log_path.empty()) {
        ImGui::Text("Logging to %s (%lld packets)", status.log_path.c_str(), status.logged);
    }
    if (status.source == FollowSource::replay) {
        ImGui::Text("Replay %s", status.replay_done ? "finished" : "running");
    }
    ImGui::Text("%lld packets; mixer %s", snap.packets,
                snap.mixer.empty() ? "not heard" : snap.mixer.c_str());
    ImGui::TreePop();
}

} // namespace psyight
