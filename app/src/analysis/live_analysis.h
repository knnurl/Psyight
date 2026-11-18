// Live-mode analysis (SPEC sections 4.3, 6.5 and 6.8, M5): strictly causal, a hop at a time,
// from mono audio as it arrives (loopback or an interface). Deterministic: the same samples give
// the same states, whatever the block sizes they arrive in.
//
// Per student frame (5.33 ms): causal features (StudentFeatureStream), the M4 student
// (StudentStream), then causal decoding of its heads:
// - Kicks: peaks of the kick head, confirmed one frame after the peak.
// - Bass: onset peaks confirmed three frames after the peak, so the decoder's +-2-frame kick mask
//   can see kicks after it; a note ends when the gate falls below its threshold (after the minimum
//   length) or at the next onset; pitch is the most common class so far. The offline decoder's
//   minimum gap keeps the strongest of two close peaks; here the later one is dropped.
// - Hats: peaks of the hat head. Residual activity: the residual head, smoothed. Residual
//   centroid and flatness: from the feature frame's bands above 400 Hz (band powers, so flatness
//   is on a coarser scale than file mode's per-bin value).
// Beat: a second-order phase-locked loop on kick onsets. The tempo is acquired from the folded
// inter-onset intervals of the first kicks; each kick near a predicted beat then corrects the phase
// by pll_phase_gain and the period by pll_period_gain of the error; lock is declared after
// lock_kicks kicks within lock_beats. Kicks far from every predicted beat several times in a row
// (a new track in a mix) restart the acquisition. Between kicks (breakdowns) the loop runs free.
// Kicks count for downbeats and sections only in runs of run_kicks consecutive beats (a bar), so
// stray hits in a breakdown do not end it; a section that a run starts is known when the run is
// (a bar late) but begins at its first kick. Downbeat: the first kick of a run
// that returns after a bar or more. Until the first such break, bar-level novelty decides (it
// replaces the arbitrary phase of the first lock), as in file mode: per beat, the mean feature
// frame in 24 short-window and 24 long-window band groups; the novelty at beat k is the distance
// between the means of beats k..k+3 and k-4..k-1 (known a bar late); each bar phase keeps a slowly
// forgetting mean of its novelty (clipped at 3 times the overall mean), and the best phase becomes
// the downbeat when it leads the next by downbeat_margin. Sections: breakdown after breakdown_bars
// bars without a kick, build when the residual activity rises build_rise in a breakdown or a riser
// lifts the residual's flatness build_flatness_ratio times above its lowest since the breakdown
// began, and to build_min_flatness at least (file mode's rule, causally); both rules read 1 s
// averages, as the 50 ms ones fluctuate past the thresholds. Drop when the kick returns after
// drop_after_bars bars, groove otherwise; phrases restart at section starts.
//
// Link grid (docs/PLAN_FOLLOW_MODE.md, phase 3 detail): given a deck's beats (LinkGrid, from
// link/link_grid.h), the loop neither acquires nor steers: tempo, phase and downbeat are the
// link's plus the measured audio delay, and the kicks feed runs and sections on its beats. The
// kicks are judged against it; when they keep disagreeing, live mode returns to its own loop
// (LiveState::link_status says so) and takes the link again when they agree for long enough. A
// new generation (a new track or source deck) starts the sections afresh. Without a grid none of
// this runs: the states are those of live mode alone.
//
// Latency, measured from the audio a decision describes: the student's lookahead plus one frame
// for kicks and hats, plus three for bass onsets (latency_s), plus up to one hop of buffering. The
// beat phase is predicted, so it carries no latency once locked. Allocates only in prepare(),
// except when recording (tools and tests).
#pragma once

#include "analysis/bass_tracker.h"
#include "analysis/student_data.h"
#include "core/result.h"
#include "ml/student.h"

#include <array>
#include <limits>
#include <memory>
#include <span>
#include <vector>

namespace psyight {

enum class LiveSection { intro, groove, breakdown, build, drop };
const char *live_section_name(LiveSection section); // As file mode's labels.

struct LiveParams {
    double min_bpm = 120.0;
    double max_bpm = 230.0;        // Hi-tech: the labelled tracks run up to 214 BPM.
    int acquire_kicks = 8;         // Kicks used to measure the tempo before the loop starts.
    double acquire_spread = 0.04;  // Folded intervals must agree within this fraction.
    double pll_phase_gain = 0.25;  // Of each kick's phase error, applied to the phase.
    double pll_period_gain = 0.05; // Of each kick's phase error, applied to the period.
    // The tempo published (LiveState::period_s) rounded to whole BPM: tracks are made at whole
    // tempos. The loop itself keeps its unrounded period, so a pitched track (a DJ's tempo
    // fader) shows the nearest whole BPM while each kick still steers the phase.
    bool whole_bpm = true;
    double capture_beats = 0.25; // A kick this close to a predicted beat steers the loop.
    double lock_beats = 0.06;    // Within this, a kick counts towards lock (24 ms at 150 BPM).
    int lock_kicks = 4;
    int reacquire_kicks = 4; // Consecutive kicks outside the capture range: start again.
    int breakdown_bars = 2;
    int drop_after_bars = 8;
    int drop_bars = 8;
    int phrase_bars = 8;
    double build_rise =
        6.0 / 90.0; // Residual activity rise (6 dB) that turns a breakdown into a build.
    double build_flatness_ratio = 2.5; // Riser: flatness over its breakdown floor.
    double build_min_flatness = 0.03;
    double build_flatness_smoothing_s = 1.0; // The flatness average the riser rule reads.
    double energy_step = 3.0 / 90.0;         // Residual activity (3 dB) over a groove's mean: high.
    double energy_memory_s = 60.0;           // The grooves' mean activity averages over this.
    double residual_smoothing_s = 0.05;
    double kick_threshold = 0.5;
    double hat_threshold = 0.5;
    int event_min_gap_frames = 4; // Kicks and hats, as the offline decoder's kick peaks.
    int run_kicks = 4; // Kicks on consecutive beats that make a run (sections, downbeats).
    // A run may bridge one beat without a kick once it has two (a missed detection, a fill, a
    // kick-kick-kick-gap pattern): without it such grooves never made a run, the last run went
    // stale and a later run was taken for a drop (21 of 44 false drops on 20 DJ sets).
    bool run_bridges_a_beat = true;
    double novelty_memory_bars = 32.0;
    int novelty_min_bars = 8;     // Bars of novelty before it may decide.
    double downbeat_margin = 0.1; // Of the best phase's mean.
    // Silence: the input below silence_rms (about -55 dBFS) for silence_s ends the music: the
    // beat lets go (tempo unknown, acquiring again) and the section returns to the intro.
    double silence_rms = 0.0018;
    double silence_s = 1.5;
    // Input gain: a mixer's level is not a mastered file's, and the student's features are
    // absolute levels (at -18 dB its kicks fell from F 0.93 to 0.52 on a labelled track). A
    // follower tracks the loud parts (the level of 1 s averages, rising with agc_attack_s and
    // falling with agc_release_s, so breakdowns barely lower it; held through silence; starting
    // at agc_start_db). Inside the range the student handles, agc_low_db to agc_high_db, the gain
    // is 0 dB and the analysis is untouched; outside it, the gain brings the level to the nearer
    // edge, within agc_min_db to agc_max_db, moving at most agc_slew_db_per_s. Silence is judged
    // before it. The low edge: the labelled tracks' grooves sit at -11 to -7 dBFS and 6 dB lower
    // costs nothing measurable (kick F -0.003); an edge at -12 kept nudging DJ sets recorded at
    // -12 dBFS, and lost the lock more often (143 times on 20 sets against 123).
    double agc_low_db = -16.0;
    double agc_high_db = -6.0;
    double agc_start_db = -9.0;
    double agc_attack_s = 1.0;
    double agc_release_s = 20.0;
    double agc_learn_s = 10.0; // The first music: falling as fast as rising, to learn the level.
    double agc_min_db = -6.0;
    double agc_max_db = 24.0;
    double agc_slew_db_per_s = 3.0;

    // Link grid (docs/PLAN_FOLLOW_MODE.md, phase 3 detail): a deck's beats as the grid. Unused
    // while no grid is given.
    // The clock bridge: a least-squares fit over the last link_clock_pairs (live clock, steady
    // clock) pairs; under link_clock_min_span_s of pairs an offset only; the rate within
    // link_clock_max_drift_ppm of 1.
    int link_clock_pairs = 60; // At most ClockBridge::kMaxPairs.
    double link_clock_min_span_s = 5.0;
    double link_clock_max_drift_ppm = 1000.0;
    // The tracker: each beat packet's arrival moves the grid's phase link_phase_gain of the way
    // (network jitter smoothed), or all the way when over link_rephase_beats off (a seek, a cue).
    double link_phase_gain = 0.3;
    double link_rephase_beats = 0.1;
    double link_stale_beats = 2.0; // No beat packet for this many beats: no grid.
    // A new track on the source deck (sections afresh): its length changes by
    // link_new_track_length_s, or its playhead lands within link_new_track_start_s of the start
    // after being link_new_track_jump_s or more further on.
    double link_new_track_length_s = 0.5;
    double link_new_track_start_s = 10.0;
    double link_new_track_jump_s = 4.0;
    // The audio delay (CDJ to mixer to room to capture clock): the median error of the first
    // link_delay_kicks kicks within link_max_delay_ms of the link's beats, then of the last
    // link_delay_window agreeing kicks; measured again after a fallback. The operator's trim adds
    // to it.
    double link_max_delay_ms = 80.0;
    int link_delay_kicks = 8;
    int link_delay_window = 32; // At most 64.
    double link_trim_ms = 0.0;
    // Agreement: a kick within link_agree_beats of a link beat (plus the delay), judged by link
    // beat (the beats holding a kick; one holding several, a roll or a fill, counts once).
    // Fallback when, over the last link_check_bars bars with link_check_min_beats such beats or
    // more, those holding an agreeing kick fall under link_fallback_share of them; re-adoption
    // when, over link_readopt_bars bars with link_readopt_min_beats or more, they reach
    // link_readopt_share.
    double link_agree_beats = 0.06;
    int link_check_bars = 4;
    int link_check_min_beats = 8;
    double link_fallback_share = 0.5;
    int link_readopt_bars = 8;
    int link_readopt_min_beats = 16;
    double link_readopt_share = 0.9;
};

inline constexpr double kLiveNever = -std::numeric_limits<double>::infinity();

// An operator command for the analysis thread (audio/live_input.h queues them).
struct LiveCommand {
    enum class Kind { downbeat, nudge, relock } kind = Kind::nudge;
    double value = 0.0; // downbeat: the time on the live clock (s); nudge: seconds.
};

// A deck's beats as live mode's grid (link/link_grid.h builds it from the packets), on the live
// clock, before the audio delay. Trivially copyable: the analysis thread hands one over between
// blocks.
struct LinkGrid {
    bool valid = false; // False: no link; live mode runs its own loop.
    int deck = 0;
    // Changes on a new track or a new source deck: the sections start afresh.
    long long generation = 0;
    double period_s = 0.0;     // As heard (the pitch applied).
    double anchor_s = 0.0;     // A link beat on the live clock, as the packets say...
    long long anchor_beat = 0; // ...and its number in the link's count.
    bool downbeat_known = false;
    long long downbeat_beat = 0; // A link beat that is a downbeat.
};

// Whether the beat is the link's: none (no grid), following it, or back on live mode's own
// loop because the kicks heard disagree with it.
enum class LinkStatus { none, following, disagrees };
const char *link_status_name(LinkStatus status);

// Everything the engine needs, in source seconds (the capture clock). Trivially copyable, so it
// can be published through a seqlock.
struct LiveState {
    long long frames = 0;    // Student frames decoded.
    double analysed_s = 0.0; // The newest frame decoded describes this time.
    double latency_s = 0.0;  // Bass onset decision delay (kicks: two frames less).
    // Beat.
    bool tempo_known = false;
    bool locked = false;
    double period_s = 0.4;
    double anchor_s = 0.0;       // A predicted beat...
    long long anchor_beat = 0;   // ...and its index.
    long long downbeat_beat = 0; // A beat index on a downbeat.
    long long phrase_beat = 0;   // A beat where a phrase starts (phrases are phrase_bars long).
    int phrase_bars = 8;
    double last_error_ms = 0.0; // The last steering kick's phase error.
    long long last_kick_beat = std::numeric_limits<long long>::min();
    int kick_streak = 0;             // Consecutive beats with a kick, up to the last kick.
    long long streak_start_beat = 0; // The streak's first kick.
    long long last_run_beat = std::numeric_limits<long long>::min(); // Last kick in a run.
    long long last_break_beat =
        std::numeric_limits<long long>::min(); // Last downbeat from a break.
    bool downbeat_from_novelty = false;
    // Events.
    double last_kick_s = kLiveNever;
    long long kicks = 0;
    double last_hat_s = kLiveNever;
    long long hats = 0;
    // The last four hats and bass onsets, newest first (kLiveNever when fewer).
    std::array<double, 4> recent_hats_s{kLiveNever, kLiveNever, kLiveNever, kLiveNever};
    std::array<double, 4> recent_bass_onsets_s{kLiveNever, kLiveNever, kLiveNever, kLiveNever};
    double residual_level = 0.0; // 0 to 1, as file mode's residual level.
    double residual_centroid_hz = 0.0;
    double residual_flatness = 0.0;
    // Bass.
    bool bass_active = false;
    int bass_midi = 0;
    double bass_onset_s = kLiveNever;
    double bass_end_s = kLiveNever; // Of the last finished note.
    double bass_confidence = 0.0;
    double bass_typical_s = 0.06; // Recent note length, for the note phase while one sounds.
    long long bass_notes = 0;
    // Section.
    LiveSection section = LiveSection::intro;
    double section_start_s = 0.0;
    int section_count = 0;
    int section_energy = 1;    // 0 low, 1 mid, 2 high (as file mode's DetectedSection::energy).
    bool silent = false;       // The music stopped (LiveParams::silence_s of silence).
    double silent_since_s = 0; // When it was found silent (the show fades from here).
    double input_gain_db = 0;  // Applied to the input (LiveParams::agc_target_db).
    double riser = 0.0;        // 0 to 1 through a build (as file mode's riser curve).
    // 0 to 1: the residual's activity against the grooves' mean, 0.5 at the mean and 0 or 1
    // two energy steps below or above (as file mode's intensity, causally).
    double intensity = 0.5;
    // For the scene rotation (engine/automation.h): starts of each kind so far, the current one
    // included, and the section before the current one.
    std::array<int, 5> section_occurrences{};
    bool has_previous = false;
    LiveSection previous_section = LiveSection::intro;
    int previous_occurrence = 0;
    int previous_energy = 1;
    double previous_length_s = 0.0; // Its phrases (the rotation it ended on).
    // The section before that one, as the previous_* fields (a groove that returns after a short
    // breakdown resumes the look it left: AutomationParams::live_resume).
    bool has_earlier = false;
    LiveSection earlier_section = LiveSection::intro;
    int earlier_occurrence = 0;
    int earlier_energy = 1;
    double earlier_length_s = 0.0;
    // The look a section shows when the automation's live_resume takes it up (Batch E6): the
    // section whose look it is (itself, or the groove or drop it continues across breakdowns
    // shorter than a phrase, through any number of them), that section's occurrence, its energy
    // when it ended (-1 while it is the current section: the live energy) and its section count
    // (the variations' seed), and the phrases that look had run before this section. Kept for the
    // current section, the previous one and the one before that.
    struct LookRecord {
        LiveSection section = LiveSection::intro;
        int occurrence = 0;
        int energy = -1;
        int key = 0;
        long long phrases_before = 0;
        bool continued = false; // Continues an earlier section's look.
        bool operator==(const LookRecord &) const = default;
    };
    LookRecord look;
    LookRecord previous_look;
    LookRecord earlier_look;
    // The link grid (phase 3 of docs/PLAN_FOLLOW_MODE.md); untouched while none is given.
    LinkStatus link_status = LinkStatus::none;
    int link_deck = 0;
    bool link_delay_known = false;
    double link_delay_ms = 0.0; // The kicks heard after the link's beats (median).
    int link_fallbacks = 0;     // Times the kicks' disagreement sent live mode back to its loop.
    int link_adoptions = 0;     // Times the link became the grid.
    double link_status_since_s = 0.0;
    long long link_generation =
        -1; // The grid's generation last seen (sections afresh on a new one).

    bool operator==(const LiveState &) const = default; // Tests: determinism.
};

// The beat, downbeat, phrase and section half of the live analysis, driven by kick times: the
// loop and the rules above. Writes the beat and section fields of a LiveState and reads its
// residual_level. Separate so that tests can drive it with exact kick times.
class LiveBeat {
  public:
    void prepare(const LiveParams &params); // The only allocation.
    void reset();
    void on_kick(LiveState &state, double t_s);
    void update(LiveState &state, double t_s); // Once a frame: breakdowns, builds, drop ends.
    static double position(const LiveState &state, double t_s); // In beats.
    static double time_of(const LiveState &state, long long beat);

    // Operator controls (SPEC 6.5: tap and nudge always available).
    // The beat nearest t_s becomes a downbeat; it counts as a break cue, so novelty leaves it.
    static void set_downbeat(LiveState &state, double t_s);
    static void nudge(LiveState &state, double seconds); // Moves the predicted beats later.
    void relock(LiveState &state);                       // Measures the tempo again.
    // The music stopped: no tempo, no prediction, the intro; the next kicks acquire afresh.
    void on_silence(LiveState &state);

    // The link grid for the frame at t_s, before its kicks (phase 3 of docs/PLAN_FOLLOW_MODE.md).
    // An invalid grid leaves everything as it was without one. While following, the beat fields
    // come from the link, the kicks feed runs and sections, and are judged against it (the audio
    // delay, the fallback to the loop and the re-adoption); a new generation starts the
    // sections afresh.
    void set_link(LiveState &state, const LinkGrid &grid, double t_s);
    bool following_link() const { return link_following_; }
    // Following a link that names its downbeats: kick breaks and novelty leave the bar alone.
    bool link_downbeat() const { return link_following_ && link_.downbeat_known; }
    // Operator controls while following: the nudge adds to the trim, the downbeat shifts the
    // link's bar; relock_link (after relock) adopts a valid link again.
    void nudge_link(double seconds) { link_nudge_s_ += seconds; }
    void set_link_downbeat(LiveState &state, double t_s);
    void relock_link(LiveState &state, double t_s);

  private:
    void set_section(LiveState &state, LiveSection section, double start_s);
    double published(double period_s) const;          // Rounded to whole BPM when whole_bpm.
    void count_run(LiveState &state, long long beat); // Runs, downbeats and sections of a kick.
    void link_kick(LiveState &state, double t_s);     // A kick while following.
    void judge_link_kick(LiveState &state, double t_s);
    void adopt_link(LiveState &state, double t_s);
    void leave_link(LiveState &state, LinkStatus status, double t_s);
    void apply_link(LiveState &state) const;         // The link's grid into the beat fields.
    void start_afresh(LiveState &state, double t_s); // A new track: the sections from an intro.

    LiveParams params_;
    // The link grid.
    LinkGrid link_{};
    bool link_valid_ = false;
    bool link_following_ = false;
    bool link_rejected_ = false; // The kicks disagreed with this generation's grid.
    long long link_offset_ = 0;  // Live beat numbers minus the link's.
    long long link_downbeat_shift_ = 0;
    double link_nudge_s_ = 0.0;
    double delay_s_ = 0.0;
    bool delay_known_ = false;
    std::array<double, 64> delay_errors_{};
    int delay_count_ = 0;
    int delay_next_ = 0;
    struct LinkKick {
        double t_s = 0.0;
        long long beat = 0; // The link beat it is nearest.
        bool agrees = false;
    };
    std::array<LinkKick, 256> link_kicks_{}; // The recent kicks, judged.
    int link_kick_count_ = 0;
    int link_kick_next_ = 0;
    std::vector<double> acquire_kicks_s_; // Recent kick times while acquiring.
    bool acquiring_ = true;
    int off_grid_kicks_ = 0;
    int in_lock_kicks_ = 0;
    double loop_period_s_ = 0.4;   // The loop's own period (LiveState::period_s may be rounded).
    double breakdown_floor_ = 1.0; // Lowest residual activity since the breakdown began.
    double flatness_slow_ = 0.0;   // The residual's flatness, averaged over about a second.
    double level_slow_ = 0.0;      // The residual's activity, averaged likewise.
    double flatness_floor_ = 1.0;  // Lowest flatness_slow_ since the breakdown began.
    double groove_mean_ = -1.0;    // Mean level_slow_ in grooves and drops; negative: none yet.
    long long energy_phrase_ = 0;  // The phrase the groove energy was judged in.
    int energy_section_ = -1;      // The section count it was judged at.
    double last_update_s_ = -1.0;
    long long drop_end_beat_ = 0;
};

class LiveAnalyser {
  public:
    // The model must outlive the analyser.
    Result<void> prepare(int sample_rate_hz, const StudentModel &model,
                         const LiveParams &params = {});
    void reset();
    // Mono samples in arrival order, any block size.
    void process(std::span<const float> samples);
    void apply(const LiveCommand &command);
    // The link grid for the samples processed next (the analysis thread, between blocks; an
    // invalid grid: none). Kept until replaced.
    void set_link(const LinkGrid &grid) { link_ = grid; }
    const LiveState &state() const { return state_; }
    double frame_s() const { return frame_s_; }

    // Tools and tests: keep every kick and finished note (allocates).
    void set_recording(bool on) { recording_ = on; }
    const std::vector<double> &recorded_kicks() const { return recorded_kicks_; }
    const std::vector<BassNote> &recorded_notes() const { return recorded_notes_; }
    // The state after each frame's decisions, newest last (recording only).
    const std::vector<LiveState> &recorded_states() const { return recorded_states_; }

  private:
    static constexpr int kRing = 16; // Frames of head outputs kept (a power of two).
    struct Frame {
        float kick = 0, onset = 0, gate = 0, hat = 0, residual = 0;
        int pitch_class = 0;
        float centroid_hz = 0, flatness = 0; // From the features of this input frame.
    };
    Frame &at(long long frame) { return ring_[static_cast<size_t>(frame & (kRing - 1))]; }
    void run_frame(double raw_rms);   // Features, student, decoding for the next input frame.
    void update_gain(double raw_rms); // The input gain for the hop just filled.
    void decode_frame(long long j);   // j: the input frame the newest outputs describe.
    void scan_note(long long j);      // Gate and pitch of the sounding note up to frame j.
    void add_beat_features();         // Bar-level novelty for the downbeat (see above).

    void on_kick(double t_s);
    void finish_note(double end_s);
    void begin_note(long long frame, double onset_s);

    const StudentModel *model_ = nullptr;
    LiveParams params_;
    int sample_rate_hz_ = 0;
    double frame_s_ = 0.0;
    StudentFeatureStream features_;
    std::unique_ptr<StudentStream> student_;
    std::vector<float> pending_; // Samples of the hop being filled.
    long long quiet_frames_ = 0; // Consecutive input hops below the silence level.
    double short_power_ = 0.0;   // The input's 1 s mean power, raw (input gain).
    double level_db_ = 0.0;      // The follower: the loud parts' level.
    long long music_frames_ = 0; // Hops of input above the silence level.
    double gain_db_ = 0.0;
    size_t pending_count_ = 0;
    std::vector<float> feature_frame_, binary_, pitch_;
    long long input_frames_ = 0; // Feature frames computed.
    std::array<Frame, kRing> ring_{};
    long long last_kick_frame_ = -1000;
    long long last_hat_frame_ = -1000;
    long long last_onset_frame_ = -1000;
    long long note_frame_ = -1;             // Onset frame of the sounding note.
    long long scan_ = 0;                    // Next frame of the sounding note to scan.
    std::array<long long, 8> candidates_{}; // Bass onset peaks waiting for the kick mask.
    int candidate_count_ = 0;
    std::array<long long, 4> recent_kick_frames_{};
    std::vector<float> short_centres_hz_; // Centre of each short band.
    std::vector<int> pitch_counts_;
    // Downbeat novelty: the beat being summed, the last 8 beats' means, the novelty per phase.
    static constexpr int kGroups = 48;
    long long beat_now_ = std::numeric_limits<long long>::min();
    std::array<double, kGroups> beat_sum_{};
    int beat_frames_ = 0;
    std::array<std::array<double, kGroups>, 8> beat_means_{};
    long long beats_summed_ = 0;
    std::array<double, 4> phase_novelty_{};
    double novelty_mean_ = 0.0;
    long long novelty_count_ = 0;
    LiveBeat beat_;
    LiveState state_;
    LinkGrid link_{};
    bool recording_ = false;
    std::vector<double> recorded_kicks_;
    std::vector<BassNote> recorded_notes_;
    std::vector<LiveState> recorded_states_;
};

} // namespace psyight
