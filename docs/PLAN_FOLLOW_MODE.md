# Plan: follow mode (the show from the decks' own tracks)

Written 2026-11-11 at the owner's request: "do all the infrastructure that might be needed so we're ready when we have access to CDJs". Branch `follow-mode` (from `hex-visuals`). Background: `docs/STANDALONE_PLAN.md` (Pro DJ Link section), `tools/python/djlink_log.py`.

## Goal

At a set on linked CDJs, the show runs as if each playing track were loaded in Psyight: the whole analysis of the track is known ahead, so builds, drops and section changes land on time, and the operator sees what is coming (the analysis view's waveform, sections and bass roll scrolling with the deck). Live audio analysis stays as the fallback and the cross-check.

Not in scope: joining the link as a player (a virtual CDJ), sending anything to the CDJs or the mixer, reading the players' USB or NFS shares. Those are levels 2 and 3 of the standalone plan, later and only if a real gap remains.

## What passive listening gives (and does not)

| Source | Gives | Not |
|---|---|---|
| Pro DJ Link, UDP 50001, broadcast | beats (BPM, pitch, beat in bar, time to the next beat and bar), the mixer's on-air flags per channel, CDJ-3000 absolute position (playhead ms, track length, pitch, BPM, about every 30 ms) | which track is loaded (the track ID is only in status packets, sent to devices that join) |
| Pro DJ Link, UDP 50000 | device names, numbers and types (keep-alives) | |
| TCNet from PRO DJ LINK Bridge, UDP 60000 to 60002 | each layer's playhead and total time, its state (playing, paused...) | metadata (title, artist) needs an opt-in and requests to the Bridge (localhost only; a later step) |
| The mixer's MIDI (USB), once MIDI output is on at the mixer | channel faders, crossfader, trims as control changes: how much of each deck the room hears | anything about the tracks |

Players without absolute positions (the CDJ-2000NXS2 and older) send beats but not where they are in the track, so a passive listener cannot follow them: with those players, follow mode needs a later level (joining the link) and the show stays on live audio.

Byte offsets come from Deep Symmetry's protocol analysis and the TCNet V3.5.1B specification. Every offset not yet seen in a capture is marked [Verify] in the code, and one capture with the hardware settles them.

## Key decisions

1. **Passive only.** Sockets bind and listen; nothing is sent. A booth is never disturbed.
2. **Protocol-agnostic core.** Decoders turn packets into deck updates; everything after (deck state, track matching, following, the show) works on deck updates, so the two protocols and a simulator feed the same path.
3. **Identify the track by length and BPM, confirm by audio, override by hand.** Candidates from the media library (or a rekordbox XML collection): track length within 1.5 s, BPM within 0.5 when both are known. With live input on, the kicks heard are compared with each candidate file's kicks at the reported position; the candidate whose kicks line up wins and the median difference is the audio delay. The operator can pin a file to a deck.
4. **One clock.** Packets are stamped on arrival with the steady clock (the clock live recordings already log). A deck's position at time t is its last reported playhead plus (t - stamp) times its speed (1 + pitch) while playing. A constant offset (the CDJ to mixer to room delay against the packets) is measured from the audio when possible, and trimmed by hand.
5. **The lead deck.** The show follows one deck, among those playing. What the room hears comes, best first, from the mixer's MIDI faders (each channel's fader level times its crossfader side, so a blend is a proportion), else the link's on-air flags, else the deck that started playing last. With two decks audible (a blend), the current lead is kept until it goes quiet (fader down, off air) or stops, unless the other reaches a groove or drop while the lead is in its outro or intro (the incoming drop is what must land). The operator can force a deck. The mixer channel to player mapping is taken as channel n to player n, and can be set by hand.
6. **Follow mode reuses file mode.** The lead deck's matched file is analysed ahead (as the media player preloads), and the show renders from that analysis at the deck's position: section ends, builds and drops known in advance (EngineInputs::section_end_known). Decks that load a track are analysed while they cue.
7. **Recorded and replayable.** Link packets are logged as JSON lines in the format `djlink_log.py` writes (steady clock ns, port, source, hex), alongside live recordings, and `psyight_follow_check` replays a log (or a simulated session) offline.
8. **Works without the files (owner, 2026-11-18).** Most guest DJs' tracks are not on the laptop, so follow mode has three cases, and the one that needs nothing is built first:
   - A. The laptop has the file: matched by length and BPM, the show from its file-mode analysis (decision 6).
   - B. No file, but the Bridge is running: the deck's beat grid, whole-track waveform and cues requested from the Bridge on localhost (the booth network untouched), so energy dips and returns, and the DJ's hot cues, are known ahead [Verify: what the Bridge gives without a licensed application]. After the hardware day.
   - C. No file, no Bridge data: link-assisted live mode. Live audio still finds the sections, but the lead deck's beats give live mode its tempo, beat phase and downbeat from the first beat (no acquisition, no lock time, no lost lock between grooves), and a new lead deck or a new track on it starts the sections afresh (an intro), as a silence does. The kicks heard are checked against the link's beats: their median phase error is the audio delay (CDJ to mixer to room, trimmable), and when the kicks keep disagreeing (a track whose grid the DJ never fixed in rekordbox) live mode falls back to its own loop and says so.
   Also cheap, later: the DJ's playlist or a USB copy before the gig turns tracks into case A; the live analysis of each track kept by length and BPM gives a replayed track the look-ahead.

## Phases (each a commit, each tested)

1. Packets and decoders: the packet log format (read and write), Pro DJ Link (keep-alive, beat, on-air, absolute position) and TCNet (header, time packet) decoders, and matching encoders for the simulator and tests. Done.
2. Deck state: deck updates applied per device, position extrapolated, stale decks timed out. Done.
3. Link grid for live mode (case C): a deck's beats as live mode's grid (tempo, beat phase, downbeat) through a clock bridge between the packets' steady clock and the capture clock; the audio delay from the kicks; the fallback to live mode's own loop when the kicks disagree; a new track or lead starts the sections afresh. With no link grid given, live mode is unchanged (byte-identical). Measured on the labelled tracks with a link log synthesised from their labelled grids (an ideal link: the ceiling, not the field figure): lock time, downbeats on the right bar, sections against the labels, with and without the link.
4. Follow engine: the lead deck (from MIDI fader levels, on-air flags or the last started), handovers in a blend, the operator's forced deck, the time left on the lead's track; what comes next (the next section and drop) when the lead's track is known (cases A and B), as an input the engine already takes.
5. Track matching (case A): candidates from a library by length and BPM; confirmation by kick alignment.
6. Bridge data (case B), once the hardware day shows what the Bridge sends.
7. Simulator: a scripted DJ session as packets in both protocols (decks load, play, pitch, blend, stop).
8. Listener: a passive UDP listener thread per protocol, snapshots for other threads, the packet log written as it runs.
9. `psyight_follow_check`: a link log or a simulated session, plus a music folder or rekordbox XML, gives the timeline (lead deck, matched track, position, sections ahead), and optionally renders the show from the matched files.
10. App: Show > Follow (source: off, Pro DJ Link, TCNet, simulator, a log; decks; matches with a manual override; the lead; the offset), the mixer's MIDI faders read through the existing MIDI input (the control map learnt by moving each fader, saved with the project), live mode on the link grid, the show driven from the lead deck's file when there is one, the analysis view following the deck.

## Phase 3 and 4 detail (written 2026-11-18, before the code)

### Phase 3: the link grid for live mode (case C)

Three pure parts, all deterministic and allocation-free after prepare, so a log replays to the same states:

1. **Clock bridge** (`link/link_grid.h`, `ClockBridge`). The packets carry the steady clock (ns); live mode runs on the capture clock (samples). Pairs (live_clock_samples, steady_clock_ns), as the recording's `.clock.csv` writes them once a second, are fitted by least squares over the last `link_clock_pairs` (60) pairs: live_s = a + b * steady_s. Under `link_clock_min_span_s` (5 s) of pairs, b is 1 (an offset only); b is clamped to within `link_clock_max_drift_ppm` (1000 ppm) of 1. Assumption: the two clocks differ by an offset and a constant rate over a minute (a sound card's crystal against QueryPerformanceCounter, tens of ppm [Verify on the A9]). Error: each pair stamps the samples counted so far, which arrive a WASAPI packet (about 10 ms) at a time, so a pair is late by up to a packet; the fit averages that jitter to under a millisecond, and its constant part (half a packet plus the device's latency) is not removed by the bridge but lands in the measured audio delay (item 3), which is why the delay is measured, not assumed. The bridge reports its residual RMS.
2. **Link grid tracker** (`LinkGridTracker`). Fed the source deck's `DeckState` each tick: a new beat packet (a new `beat_ns`) adds round(elapsed / period) beats (at least one) to the link's beat count; the grid's phase moves `link_phase_gain` (0.3) of the way to each arrival (network jitter smoothed), and jumps to it when the arrival is more than `link_rephase_beats` (0.1) off (a seek, a hot cue) or the heard tempo changed (the pitch fader moved: smoothing would take beats to catch up). The beat in the bar names the downbeat: the beat count minus (beat_in_bar - 1). Heard period: 60 / (track_bpm * (1 + pitch)), in one function, `heard_bpm()`; `DeckState::track_bpm` is the BPM at 0% pitch whichever packet set it (the decoders carry the [Verify] on what each packet's BPM field holds). The grid is valid while the deck is present and playing, its BPM is known, a beat came within `link_stale_beats` (2) beats and the bridge has a pair. Decks without absolute positions (CDJ-2000NXS2 and older) can be the grid's source: the beats alone give tempo, phase and downbeat; only the new-track rules below need positions.
   - **Reset triggers** (a new generation, which starts live mode's sections afresh): a change of source deck; the track length changing by `link_new_track_length_s` (0.5 s) or more; the playhead landing within `link_new_track_start_s` (10 s) of the start after being `link_new_track_jump_s` (4 s) or more further on (a jump back to the start, or stopped and started again from near 0); or an outside generation (phase 4's lead changes) changing. Without positions only the source change and the outside generation apply.
3. **Live mode on the link** (`LiveBeat::set_link`, `LiveAnalyser::set_link`, a `LinkGrid` set by the analysis thread between blocks; trivially copyable, no locks, no allocation). While following, the PLL neither acquires nor steers: tempo_known and locked are true and period, anchor and downbeat come from the link (the period unrounded, as the link knows it); kicks are placed on the link's beats (within `capture_beats`) and feed runs and sections as before; a kick break no longer moves the downbeat, nor does bar novelty. The beat numbering continues across adoption (the link's beats take the live numbers nearest them).
   - **Audio delay**: each kick's error against the nearest link beat (wrapped to half a beat). Until known, kicks within `link_max_delay_ms` (80 ms) of the link's beats are collected; the median of the first `link_delay_kicks` (8) is the delay. Then only agreeing kicks update it: the median of the last `link_delay_window` (32). The grid is the link's beats plus the delay plus `link_trim_ms` (0, the operator's trim; the nudge command adds to it while following). The delay is kept through a fallback and across new tracks (the same chain), and starts again only on reset().
   - **Agreement**: a kick agrees when its error is within `link_agree_beats` (0.06 of a beat, 24 ms at 150 BPM) of the delay (before the delay is known: within `link_max_delay_ms` of the link's beats). Judged per beat, not per kick, so a 16th-note kick roll does not count as disagreement: over the last `link_check_bars` (4) bars, with at least `link_check_min_kicks` (8) kicks, the beats holding an agreeing kick must be at least `link_fallback_share` (0.5) of min(kicks, beats in the window).
   - **Fallback**: when that fails, live mode returns to its own loop (a reacquisition: the link's last grid runs free until the loop measures the tempo) and `LiveState::link_status` says `disagrees`. The kicks are still judged against the link. **Re-adoption**: over the last `link_readopt_bars` (8) bars, at least `link_readopt_min_kicks` (16) kicks with agreeing beats at least `link_readopt_share` (0.9) of min(kicks, beats), with the delay known. A wrong BPM (the error sweeps through the beat) agrees for a few beats at a time, so it does not come back; a grid that disagreed for a passage does. A new generation, or the operator's relock, adopts the link again at once.
   - **New track or source**: as `on_silence` does for the sections (intro, energy low, no streak, the riser 0), without letting go of the grid; the next run is a groove (no drop from the gap across the change).
   - **No link given**: every new path is behind a valid grid, so live mode is byte-identical.
4. **Measurement** (`psyight_live_check`): `--link <log> [--link-clock <csv>] [--link-deck <n>]` replays a packet log against the audio (the clock pairs from the recording's `.clock.csv`), and `--link-ideal` synthesises the log a CDJ-3000 on deck 1 would send for a labelled track (beat packets on every labelled beat, absolute positions every 30 ms, keep-alives, a clock with 20 ppm drift and pair jitter), with `--link-bpm-scale`, `--link-phase-beats` and `--link-delay-ms` to make it wrong or late, and `--write-link <prefix>` to keep it. `--score-sections` scores the live sections against the labelled ones (score_sections: boundaries within a bar, bars agreeing). An ideal link is a ceiling, not the field figure: real grids are the DJ's rekordbox analysis.

### Phase 4: the follow engine

`link/follow.h`, `FollowEngine`: a pure state machine, one `update()` per tick. Inputs: the decks, the mixer's faders when known (each channel's fader 0 to 1, the crossfader 0 (A) to 1 (B), each channel's assign A, B or thru; read over MIDI in phase 10), the channel-to-player map (channel n to player n by default), an operator-forced deck, and per-deck section hints (empty in case C).

- **Levels** (best source first): with faders, a player's level is its channel's fader times the crossfader's gain on its side (linear: A gets min(1, 2 (1 - x)), B min(1, 2 x), thru 1 [Verify: the DJM's crossfader curve]); else with the mixer's on-air flags, 1 on air and 0 off (the flag of channel c read for the player channel c maps to); else every playing deck counts as audible (1), as nothing says otherwise. A deck that is not present, not playing, or silent on the link for longer than the stale time is 0. Shares are the levels over their sum.
- **The lead**: a forced deck that is present wins. Otherwise the lead is kept while it plays and is not quiet; it is dropped when it stops or goes stale, or when its level stays under `quiet_level` (0.1) for `quiet_hold_s` (1 s, the hysteresis: a fader wobble does not flip it) while another deck is at `audible_level` (0.25) or more. A new lead is the loudest playing deck at audible_level or more (else the loudest playing), ties to the one that started last, then the lower number; with no level evidence that is the last started. In a blend the lead is kept, unless the section hints show it in its intro or outro and an audible other deck in a groove or drop, and the lead has led for `min_lead_s` (2 s).
- **Outputs**: the lead (0 for none), why (forced, chosen, kept, handover), the evidence the levels came from (faders, on air, last started), each deck's level and share, the time left on the lead's track (track length minus position, track seconds; -1 unknown, as for decks without positions), a lead-change counter, and a generation that counts lead changes and new tracks on the lead (the same reset rules as phase 3, one function) for phase 3's tracker to take as its outside generation.

## On the hardware day (owner)

Detailed in `docs/STUDIO_CHECKLIST.md`.

1. Laptop on the CDJs' switch; quit rekordbox and AnyDesk.
2. `python tools/python/djlink_log.py` for a few minutes: two tracks, one blend, a pitch change, with live input recording from the DJM-A9 at the same time.
3. The mixer's MIDI: `tools/studio/midilisten.ps1` while moving each channel fader and the crossfader, for the control map.
4. `psyight_follow_check` on that log: the decoders' [Verify] offsets checked, the delay measured (if the tool is not built yet, the log and recording are kept for it). Then the same with the Bridge and `--tcnet`.
5. Follow mode in the app.

## Open points

- Whether the DJM-A9 and the CDJ models at hand send on-air flags and CDJ-3000 absolute positions to a passive listener [Verify].
- Whether the CDJ-3000 position packet's BPM is the track's or the tempo heard (with the pitch applied) [Verify].
- Whether a beat packet leaves the player on the beat as heard at its output, and how late the room's audio reaches the capture clock against the packets' arrival (the phase-3 delay measures the sum; expected within 80 ms) [Verify].
- The DJM-A9's MIDI control map for faders and crossfader, and whether it sends them continuously [Verify].
- Whether the Bridge sends time packets without an opt-in [Verify]; its manual says some information needs a licensed application.
- Reverse engineering for commercial use: see the standalone plan's licence note [Verify before any commercial use].
