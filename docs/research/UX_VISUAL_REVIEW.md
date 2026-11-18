# UX/UI and LED visual review, hexagon first, on Alien Army

**Status (2026-11-18):** the LED findings L1 to L12 and the new effect ideas were turned into `docs/PLAN_HEX_VISUALS.md` and implemented on `hex-visuals`, merged into `main`; see `docs/PROGRESS.txt` ("Hexagon visuals") for what the owner still has to check on the piece. The UI findings U1 to U9 are not implemented. The figures below describe the app before those changes.

Written 2026-11-10 for the owner, as advice only: no code was changed while writing it. Everything was judged on the hexagon in `psyight.psyproj` (408 pixels: rings of 156, 96 and 42, six spokes of 19, the Hexagon pack, brightness cap 44%, gamma 2.2, power budget 3.75 A, flash limiter off), playing "Alien Army" (hi-tech, 184 BPM, 417.5 s) with the owner's labelled sections. The track has no Demucs stems, so it was analysed from the mix. The numbers come from offscreen captures, `psyight_show_check` and `psyight_analyse`; the commands are under "How this was measured". Nothing was watched on the real piece and no audio was played, so every statement about how it looks on LEDs is a prediction marked [Verify]. Visual taste is the owner's call: the proposals are things to try, not decisions.

A first pass on OculusDrift (150 BPM) gave the same picture for the findings that do not depend on the track (1, 6, 7 and 8 below); its files are still in `captures/review/`.

Depends on SPEC 18 assumption A5 (about 20 mA per WS2812B channel at full).

## Bottom line

1. **The drop is the dimmest moment of the show.** The power budget estimates current from the frame's values before gamma, so a full white rig at the 44% cap is estimated at 10.7 A, scaled to 35%, and sent as byte 4 of 255. In the capture of the drop at 219.17 s the whole rig sits at about byte 3 for the first 200 ms. A Hex radar wedge in a groove goes out at byte 26. Fix the estimate (after measuring the real current), and the drop gets about nine times more light inside the same budget.
2. **The instant of the kick is the darkest instant of a groove.** In 40 captures taken exactly on a beat, every 8 bars through the track, the brightest pixel was at most byte 9 in 37 of them and never above 13, of 41 available. Hex radar ducks on the kick by design. Hex tunnel's kick hexagon starts in the empty centre: its first light is 82 ms after the kick, one 16th at this tempo, and its outer ring lights just before the next kick.
3. **A one-bar build leaves the build scene on for the next 16 bars.** Hex pressure, close to black without a riser, plays through the groove from 125 to 146 s and the breakdown from 188 to 198 s. Two things combine: a build of any length takes the build scene, and a section of exactly one phrase is "shorter than a phrase" or not by floating-point rounding (three of this track's four 8-bar sections after a one-bar build fall on the wrong side).
4. **On this track, detection decides the look before design does.** The detector finds a kick on 41% of the beats in the labelled grooves and 29% in the drops, so every kick layer is idle most of the time. The detected sections agree with the labels on 19% of bars and put the outro at 215 s. The app is saved by the labels; `psyight_show_check` ignores edited sections, so its figures describe a show the app does not play.
5. **Nothing in the Hexagon pack shows the bass detail.** Its layers read bass onsets as a step counter. On this track every note fills its slot (gate ratio median 1.00), so the information is in pitch (B1 55%, B0 12%, B2 3%: octave jumps), 109 slides and 86 long notes. A pitch clock fits both the track and the hexagon: twelve pitch classes on six corners and six side centres, the octave picking the ring.
6. **Sizes in metres and times in seconds do not fit a 40 cm piece at 184 BPM.** A burst ring (0.25 m wide) is wider than the rig (0.2 m centre to corner), so it is a whole-rig flash. The nebula is one flat colour and is black for the first 5 s of a 21 s breakdown. A kick's hexagon fades with a 0.5 s constant, a beat and a half at this tempo, so three are alive at once. Make sizes relative to the rig and decays relative to the beat.
7. **At a 44% cap the show has 42 output levels, and everything a scene draws between 5% and 22% is the same byte.** Outside Hex radar's wedge (byte 26), Comet rain's comets (14 to 20) and Hex tunnel's kick ring (13 to 18), every scene on this track sits at bytes 1 to 8. Design for position and on/off, add a peak hold to hits, and try spatial dithering under the diffuser.
8. **The screen hides all of this.** The preview draws dim separate dots where the real build is lines behind opal acrylic, and "Full brightness" undoes the power scaling, so it shows a white drop the LEDs do not get. The status line shows "palette +14" where it could say "Hex pressure, kept from the build at 124 s", which would have exposed finding 3 at a glance.

## How this was measured

Alien Army is `Alien Army.mp3` in the owner's music folder (`Musify\Download\Electric`), with its `.labels.json` beside it: grid 184.0 BPM, 36 labelled sections, marked done. `<audio>` below stands for that path.

- **The show as the app plays it:** `captures/review/alien/sample.py` captures the app once every 8 bars (40 captures, each on beat 3 of a bar, 9 ms after it with the project's latency offset), from the repo root with the real project. It reads the playing scene from the accent on the scene buttons and the brightest pixels from the rig preview. Results in `captures/review/alien/sample.txt`.
- **Contact sheets:** `captures/review/alien/sheet_<scene>.png`, eight frames per scene. `captures/review/alien/sheets.py` writes one scratch project per scene (that scene alone, tagged for every section), runs `psyight.exe --capture <out.png> --theme desk --audio <audio> --time <s> --frames 30` from that folder, crops the rig preview and tiles the crops with the cap undone (gain 1/0.4375). Times: a bar line in the groove at 100.48 s, the breakdown from 187.9 s, the build from 208.7 s, the drop at 219.17 s, the intro and the outro.
- **UI captures:** `psyight.exe --capture <out.png> --theme <desk|show> --audio <audio> --time <s> --frames 60` from the repo root: `captures/review/alien/desk-100.png` (groove), `show-219.png` (0.13 s into a drop), `desk-300.png` (a labelled groove that the detection calls outro).
- **Show metrics:** `psyight_show_check.exe --layers --project psyight.psyproj <audio>`: `captures/review/alien/show_check.txt`. Two more runs used scratch copies of the project with the flash limiter on, at the 44% cap and at 100%. All three use the detected sections, not the labels (finding L4b), so only their track-wide and per-layer figures are used here.
- **Detection:** `psyight_analyse.exe --sections-eval <audio>` and `psyight_analyse.exe --bars <audio>` (`captures/review/alien/bars.txt`).
- **Output bytes:** computed from `to_bytes` (`app/src/engine/limiters.cpp:175`). Bytes quoted "from the capture" were estimated by inverting the preview's screen gamma on the PNG, not read from frame data [Verify with a frame dump].

Limits of this evidence:

- The sheets are stills of a screen, at the times chosen, on one track. They show each scene as the automation plays it (variations that may mute a layer, palette rotation, energy dimming), not the bare preset.
- The 40 samples all fall on a beat. They say what the piece does on the kick, not between kicks.
- Hex implosion is in the library but not in the project, so it was not captured.
- The setup assistant, the Show tab rack, settings, preflight and the Perform view were judged from code and the older captures in `captures/`: capture mode only renders the default layout.
- Kick and bass figures come from the mix. With stems they may differ [Verify: run `tools/python/separate.py` on the track].

## What the track is, as the app sees it

| | Labelled by the owner | Detected (from the mix) |
|---|---|---|
| Sections | 36: groove 58% of bars, drop 13%, breakdown 12%, build 8%, intro 5%, outro 4% | 11: intro, groove, breakdown, a 75 s build, drop, groove, then outro from 215 s (48% of the track) |
| Agreement | | Boundaries within a bar: precision 1.00, recall 0.29. Bars with the same label: 19% |
| Kicks | | 878 on 1,280 grid beats (69%). In labelled grooves 41% of beats, 9% of bars with all four. In labelled drops 29% and 2%. In labelled breakdowns 86% |
| Bass | | 3,755 notes, 11.7 a bar. Gate ratio median 1.00. Confidence median 0.37, 39% below 0.3. Pitches B1 55%, B0 12%, F#2 3%, B2 3%. Slides 109, long notes 86 |

- At 184 BPM a beat is 326 ms, a 16th is 82 ms (4.9 frames at 60 frames a second), a bar 1.30 s and an 8-bar phrase 10.4 s. Sixteenths arrive 12.3 times a second.
- The labels cut the track into short sections: five of them are one or two bars long, and most of the rest are 4, 8 or 16 bars.
- The scene playing at the 40 sample points: Hex tunnel 12, Hex radar 6, Hex pressure 6, Drop bloom 5, Comet rain 5, Nebula 2, Hex echoes 2, Deep space 2. Three of Hex pressure's six are outside a build (finding L3).

## What works

- **One click from launch to light.** The app opens the last project and track in Preview, sending nothing; Ambient is one click and needs no track.
- **State is hard to mistake.** The ladder as a segmented control, Blackout and Hold fixed at the right, and "FLASH LIMITER OFF" in red at every tier.
- **The labels carry the show.** With the owner's sections the scene fits the section at 37 of the 40 sample points. The labelling mode is what makes a hi-tech track playable today.
- **The hex frame is the right abstraction.** Hex distance makes a ring one value, and the hex effects take their sizes as a share of the centre-to-edge distance, so they fit any hexagon.
- **Hex radar reads at 408 pixels and at 184 BPM.** A bright wedge on most of a dark rig (`sheet_Hex_radar.png`).
- **Hex tunnel's ripple is visible:** inner ring, then middle, then outer, 80 ms apart (`sheet_Hex_tunnel.png`). Its timing is finding L2.
- **Hex echoes shows single events.** In the intro one bass note is one hexagon travelling outwards over a dim field (`sheet_Hex_echoes.png`, 6.7 to 6.9 s).
- **Headroom.** Render, limit, patch and send: p50 0.22 ms, p99 0.65 ms on 408 pixels, against a 2 ms scene budget on 1,500. GUI frame time in the capture: mean 2.8 and 3.1 ms on two idle runs, in line with PROGRESS.
- **The tools made this review possible.** Deterministic capture, `psyight_show_check` and `psyight_analyse` gave every number here without touching the lights.

## UX/UI findings

Ranked by value. Effort: S under a day, M a few days, L more.

### U1. The preview does not predict the piece

- **Problem:** three separate gaps.
  - Shape: each pixel is a flat dot of 45% of the pitch (`app/src/gui/stage_canvas.cpp:362`, `:408`). The build kit puts an opal acrylic lattice over every channel, so the real piece is continuous lines whose neighbours mix [Verify on the piece].
  - Level: the preview shows the capped frame. In `captures/review/alien/desk-100.png` the brightest preview pixel is 43 of 255 on a background of 8, 8, 12; in `desk-300.png`, 72. The hexagon is close to invisible on a desk monitor.
  - "Full brightness" undoes the cap, Ambient's half and the power budget's scale (`app/src/gui/preview_view.cpp:2135` to `:2144`). The power scale depends on the frame's content, so undoing it shows a look the LEDs never produce. This is how finding L1 stays hidden: the drop is white on screen and byte 3 on the strip.
- **Proposed change:**
  - A "Diffused" draw mode: each strip as quads between neighbouring pixels with the two pixels' colours at the ends, plus one or two wider, fainter passes as glow. Dots stay for editing.
  - "Full brightness" undoes only the static dimming (cap, Ambient's half), never the power scale. When the power budget is limiting, say so on the canvas, not only in the status text.
  - Turn the lift on by default in Preflight and Preview and label the canvas when it is lifted.
- **Effort:** M. **Serves:** visual creativity (judging a look without the piece), then ease of operation.
- **Files:** `app/src/gui/stage_canvas.cpp`, `app/src/gui/preview_view.cpp`.
- **Cost:** about 400 quads times three passes. Estimate under 0.1 ms of GUI time; measure with the capture's frame time report.

### U2. The operator cannot see what is coming, or why the show chose what it did

- **Problem:** the status line is "groove (intensity 0.63), beat 4 of the bar, ... A estimated" (`app/src/gui/preview_view.cpp:412`). In file mode the engine knows the section's length and the phrase position (`EngineInputs::section_length_s`, `since_section_s`, `phrase_phase`), and the automation knows which section's scene it is showing, the variation, the fill, the palette and the energy dimming (`SceneMix` in `app/src/engine/automation.h:112`). The only one shown is "palette +14" or "palette +18" (`show-219.png`, `desk-300.png`), an index nobody can read.
- **Why it matters on this track:** 36 sections in seven minutes, five of them a bar or two long. At 131 s the scene buttons show Hex pressure lit during a groove, with nothing to say why (finding L3).
- **Proposed change:** a second line under the status: "Breakdown in 6 bars", a thin phrase progress bar, then the decision in words: "Hex pressure, kept from the build at 124 s, variation 2, palette Toxic, dimmed to 85%". Live mode cannot know a section's end (`section_end_known` is false): show only the phrase bar there.
- **Effort:** S to M. Display only: `ShowFrame` (`app/src/output/show.h:75`) needs the section timing and the owning section copied in. **Serves:** ease of live operation.
- **Files:** `app/src/output/show.h`, `app/src/output/show.cpp`, `app/src/gui/preview_view.cpp`.

### U3. An accepted failure blocks the fault banner

- **Problem:** the status bar shows the worst preflight failure, and warnings only when there is no failure (`app/src/gui/status_bar.cpp:57` to `:69`). The flash limiter being off is a failure (`app/src/output/preflight.cpp:146`); no node answering is a warning (`:205`). With the limiter off on purpose, as in this project, the banner is red for the whole session and a lost node never reaches it. The same message is already in the top bar.
- **Proposed change:** let the operator acknowledge a failure. It stays as a red chip, and the banner moves to the next problem. Or rank what stops light reaching the piece (network, nodes) first while the ladder is on Ambient, React or Show.
- **Effort:** S. **Serves:** reliability.
- **Files:** `app/src/gui/status_bar.cpp`, `app/src/main.cpp`, `app/src/output/preflight.cpp`.

### U4. Scenes are text chips, not cards

- **Problem:** SPEC 7.6 describes "a grid of scene cards like a clip launcher". The Show tab draws eight text buttons (`app/src/gui/preview_view.cpp:1871`). Nothing shows what a scene looks like, which section it is for, or its energy tag, until the tooltip.
- **Proposed change:** cards with a small live hexagon rendered from the current inputs, a stripe in the section colour (the theme already has `section_groove`, `section_breakdown`, `section_build`, `section_drop`) and the key number. The audition path already renders a scene off the show thread (`PreviewView::audition_bytes`, `app/src/gui/preview_view.cpp:2635`): reuse it at about 10 Hz. Hovering a card could audition it on the big preview, as the Browser does.
- **Effort:** M. **Serves:** ease of live operation, visual creativity.
- **Cost:** eight scene renders at 10 Hz. At the measured 0.2 ms for the whole pipeline per frame this is an estimate of under 0.3 ms per GUI frame averaged; measure before keeping it.

### U5. The eight macros do nothing in this show

- **Problem:** all eight macros in `psyight.psyproj` are unnamed and no scene in the Hexagon pack routes one. They hold the best place in the Show tab and a third of the Perform view (`desk-100.png`).
- **Proposed change:** ship the Hexagon pack with four named, routed macros, for example Darkness (scene brightness down), Kick punch (the kick layer's opacity), Bass size (arc or tail length) and Hue. The "Macro performer" preset in `app/src/engine/presets.cpp` shows the pattern. In the Operate tier, hide macros with no route.
- **Effort:** S. **Serves:** ease of live operation.

### U6. The Operate tier still opens on the labelling workspace

- **Problem:** the tier filter has six call sites (`app/src/gui/preview_view.cpp:866`, `:892`, `:899`, `:1971`, `:2115`; `app/src/gui/rig_view.cpp:112`). The analysis, bass roll, note inspector and scoring ignore it, and the saved workspaces of SPEC 9.1 are not built. In Preview at any tier, the hexagon is about 190 pixels across in a 444 by 215 panel while the analysis and bass roll take 76% of the window (`app/src/gui/layout.cpp:13` to `:18`).
- **Proposed change:** in the Operate tier use the Stage layout in every ladder state. The switch exists for React and Show; F7 already brings the analysis back.
- **Effort:** S to M. **Serves:** ease of live operation.

### U7. Blackout and Hold are small and adjacent

- **Problem:** in the 1080p capture both are menu-height text buttons at the top right, side by side. SPEC 9.1 asks for large hit targets in Operate. A click that lands on Hold in place of Blackout freezes the look where the operator wanted dark.
- **Proposed change:** in the Operate tier and the Show theme, make them at least twice the height with a fixed width, and separate them (Hold left of the brightness knob, Blackout alone in the corner). The Perform view's 3 em buttons are already right.
- **Effort:** S. **Serves:** reliability. Layout is the owner's call.

### U8. Setup ends before the lights move

- **Problem:** the assistant's steps are Rig, Output, Test patterns, Latency, Check (`app/src/gui/setup_assistant.cpp:17`). It ends with a paragraph telling the user to step up the ladder. A rig built from the hexagon template keeps the default scenes: no code suggests the Hexagon pack for a hexagonal rig.
- **Proposed change:** a sixth step, "Look": the pack that fits the rig preselected (Hexagon for the hexagon templates), with the audition on the preview, then a "Start ambient" button.
- **Effort:** S. **Serves:** ease of operation.

### U9. Small things

- The status line runs under the "Full brightness" button: "beat 1 of the bar, 3" then fragments of "(power limited)" (`show-219.png`). The one message that explains a dim drop is the one that is cut off.
- "1 nodes" (`app/src/main.cpp:147`).
- Capture mode still runs Art-Net discovery (the chip shows a node in an offscreen capture), so a capture depends on the network. Skip discovery there to keep captures byte-identical.

## LED visual findings

### L1. The drop is the dimmest moment (power budget)

- **Problem:** `estimated_current_a` sums the frame's values times 20 mA (`app/src/engine/limiters.cpp:44`). Those values are before gamma. The LED's current follows the duty cycle, which is the byte sent: `255 * level ^ gamma` (`:180`). The estimate is therefore too high everywhere except at full level, and worst for wide, bright frames.
- **Evidence, computed:** 408 pixels of white at the 44% cap: estimate 408 x 3 x 0.4375 x 20 mA = 10.7 A. Budget 3.75 A, so scale 0.35, level 0.153, byte 4. At 20 mA per channel, byte 4 on every channel draws about 0.38 A. Unscaled, the cap gives byte 41 and about 3.9 A.
- **Evidence, from the capture:** in `captures/review/alien/sheet_Drop_bloom.png` the first 200 ms of the drop at 219.17 s are a uniform dim grey, median byte about 3. The five on-beat samples inside drops peak at bytes 4, 13, 5, 2 and 13.
- **Proposed change:** estimate from duty: sum `level ^ gamma` per channel, plus a quiescent term per pixel [Verify: about 1 mA]. With that, white at the cap is about 3.9 A and the budget trims it by 5%, so the drop goes out near byte 37.
- **This is a protected zone.** Measure first: the "All on" test pattern at caps of 25, 44, 70 and 100% with a meter on the supply, against the app's estimate. Change the estimate only from that table, with the owner's sign-off.
- **Effort:** S after the measurement. **Serves:** visual creativity (the drop lands), reliability (the estimate becomes true).
- **Files:** `app/src/engine/limiters.cpp`, `app/tests/limiters_test.cpp`, SPEC 7.7 and its decision log.

### L2. The kick lands in the dark

- **Problem:** two scenes carry 17 of the 24 groove samples, and both are at their dimmest on the kick.
  - Hex radar ducks after each kick (Stutter gate, kick duck, depth 0.6). In `sheet_Hex_radar.png` the frames on the beat (+0, +326, +652, +978 ms) are at byte 8 or less; the frames on the off-beat have a wedge at byte 26. The accent is on the off-beat. That may be the intended sidechain look; it leaves the kick with no mark of its own.
  - Hex tunnel's Hex pulse runs its front from hex radius 0 (`front = travelled`, `app/src/engine/hex_effects.cpp:111`), and the innermost pixels are at 0.33. In `sheet_Hex_tunnel.png` the inner ring is dark at +0 and +41 ms, at byte 13 to 14 at +82 and +123 ms, the middle ring peaks at +123 to +205 ms and the outer ring at +246 ms. The next kick is at +326 ms.
- **Evidence over the track:** 40 captures on a beat: brightest pixel at most byte 9 in 37, at most 13 in all, median 3 (`sample.txt`).
- **Consequences [Verify on the piece]:** the inner ring flashes one 16th after the kick, and the outer ring glows into the next kick, so the ripple may read as leading the beat. The latency offset is set by eye on the kick flash, so part of this may already be tuned into the +9 ms.
- **Proposed change:**
  - Run the pulse's front from the rig's innermost hex radius to 1, so the inner ring lights on the kick. The optional Centre Y spokes would also fill the hole, at the cost of a rebuild.
  - Give `travel_beats` a tempo-safe default (half a beat), so the ring is home before the next kick.
  - In Hex radar, put a small kick mark where the duck leaves room: the "Spoke kick" below, on the spokes only.
- **Effort:** S. **Serves:** visual creativity, low latency.

### L3. A one-bar build keeps the build scene on

- **Problem:** at 131.1 and 141.6 s (labelled groove) and at 193.7 s (labelled breakdown) the app plays Hex pressure (`sample.txt`). Outside a build its riser is 0, so the rig is close to black: byte 1, about 500 lit screen pixels against about 2,000 in most Hex tunnel samples.
- **Cause, from the code:**
  - A section shorter than a phrase shows the scene of the section before it, unless it is a build or a drop (`held`, `app/src/engine/automation.cpp:28`). So the one-bar builds at 123.96 s and 186.57 s take the build scene.
  - The sections after them are exactly 8 bars. The test is `end - start < phrase_s` with no tolerance (`:30`, `phrase_s` at `:272`). For this track 8 bars is 10.434796088009072 s, and the labelled lengths are 10.434796088009065, ...051, ...051 and ...080: three below, one above. Those three are held, and inherit the build scene. The fourth (198.3 to 208.7 s) plays Nebula as intended.
- **Size:** about 31 s of this track, in three stretches, including 21 s of groove.
- **Proposed change:**
  - Compare with a tolerance (`kPhraseToleranceS` already exists at `:56` for the phrase count).
  - Let a held section look back past a build shorter than a phrase, to the last section that owned a scene of its own. A one-bar "build" is a fill before a return: it should colour that bar, not the next sixteen.
- **Effort:** S, with a test built from this track's label lengths. **Serves:** reliability, visual creativity.
- **Files:** `app/src/engine/automation.cpp`, `app/tests/automation_test.cpp`. File mode only.

### L4. Detection decides the look on this track

- **L4a. Kicks.** The detector finds a kick on 41% of beats in the labelled grooves and 29% in the drops (`bars.txt`). PROGRESS already records the cause it suspects: kicks about 50 ms off the constant-tempo grid on edited tracks, outside the detector's 10 ms window. Every kick layer in the pack is triggered by detected kicks: Hex tunnel's and Hex pressure's Hex pulse, Hex radar's duck, the Bursts in Comet rain and Drop bloom. On this track they are idle on most groove beats [Verify by ear that those beats have kicks].
  - **No-code workaround for this track:** set those layers' trigger to Beat. The grid is right (kick minus beat median +0.9 ms).
  - **Proposal:** see "Needs a decision" 4.
- **L4b. The check tool does not see the labels.** `psyight_show_check` reads the labelled grid but never the edited sections (`app/src/show_check_main.cpp` has no section timeline). On this track it reports Deep space for 48% of the time and Hex pressure for 18%, a show the app does not play. Its dark share, current and flash counts are therefore wrong for any track with edited sections.
  - **Proposed change:** build the `SectionTimeline` from the labels as the app does. Effort S. This serves the first priority directly: the tool that measures the show should measure the show.
- **L4c. Bass confidence never reaches the lights.** `EngineInputs::bass_confidence` is set (`app/src/engine/inputs.cpp:89`, `:186`) and read by no effect. On this track its median is 0.37 with 39% under 0.3. SPEC 6.7 describes a confidence fallback; a first step is to scale a bass layer's level by confidence, so doubtful notes are faint.

### L5. The Hexagon pack does not show the bass detail

- **Problem:** SPEC 7.3 lists duration-aware ideas as an owner requirement: gate ratio sets length, decay sets the trail, slides morph hue, long notes hold and breathe. In the pack, the bass reaches the hexagon three ways: Sectors clocked by bass note (Hex tunnel, Hex radar), Chase clocked by bass note (Comet rain) and Hex pulse triggered by bass note (Hex echoes). All three use the onset count or onset ages only. Conveyor and Bass bars, the two effects that read gate, decay and pitch, are not in the pack.
- **What this track offers:** the gate ratio is 1.00 almost everywhere, so length says nothing here. Pitch does: B1 for 55% of notes, B0 for 12%, B2 for 3%, so the bassline jumps octaves on one pitch class. 109 slides and 86 long notes in 3,755 are rare enough to deserve the brightest marks.
- **Proposed change:** "Pitch clock" first, then "Note arcs", both specified under "New effect ideas". Before any code: add a Bass bars layer with the Around mapping to Hex radar in the Show tab and watch whether pitch as an angle reads.
- **Effort:** M for both effects with tests. **Serves:** visual creativity, and it puts the first priority (detection accuracy) in front of an audience.

### L6. Sizes in metres and times in seconds

- **Sizes.** In `psyight.psyproj` the hexagon is 0.40 m corner to corner (PROGRESS calls it the 30 cm hexagon [Verify which is the real size]). Defaults in `app/src/engine/scene.h`:

| Effect | Setting | On a 0.2 m radius |
|---|---|---|
| Shockwave | width 0.25 m, 6 m/s | Wider than the rig; crosses it in 33 ms, two frames |
| Bursts | width 0.25 m, 3 m/s | A whole-rig flash, not a ring |
| Noise (Nebula) | scale 1.2 m | The rig spans a third of one period: one flat colour |
| Plasma | scale 1.4 m | The same |
| Build compression | wavelength 0.4 to 0.5 m | Less than one ring across the rig |

- **Evidence:** in `sheet_Nebula.png` the rig is black at 189 and 191 s, has a few pixels at 193 s, and is one even teal from 197 s: the whole piece passes through the noise field's trough together. In `show_check.txt` each Bursts layer alone makes about one flash per kick (Comet rain 839, Drop bloom 872, on 878 kicks): a flash needs a quarter of the pixels rising, which a ring would not do. In `sheet_Comet_rain.png` most of the rig is lit in the first 80 ms after the kick.
- **Times.** Decays are in seconds: Hex pulse 0.5 s, Bursts 0.3 s, Shockwave 0.25 s. At 184 BPM a beat is 0.326 s, so a kick's hexagon is still at 52% when the next kick arrives and three are alive at once.
- **Proposed change:**
  - Express sizes as a share of the rig's reach (`HexFrame::reach_m` or the bounding radius), as Hex pulse does with `width`. Keep saved values valid with a per-rig "effect scale" that defaults to 1 for existing projects and is set from the rig's size for new ones.
  - Offer decays in beats for anything triggered by a kick, a beat or a bass note, as `travel_beats` already is.
- **Effort:** M (every metre-based effect, tests, project schema). **Serves:** visual creativity. It also serves the Hive stage and any later rig, and any tempo.

### L7. Forty-two levels: gradients collapse, positions survive

- **Problem:** the cap is applied before gamma, so at 0.4375 the highest byte is 41 and there are 42 levels. Scene levels map to bytes like this:

| Scene level (before the cap) | Byte sent |
|---|---|
| below 0.046 | 0 |
| 0.046 to 0.221 | 1 |
| 0.222 to 0.279 | 2 |
| 0.279 to 0.325 | 3 |
| 0.326 to 0.365 | 4 |
| 1.0 | 41 |

  A fade from 22% to 5% is one byte, then off. Byte 1 to byte 2 doubles the light. At a 25% cap there are 13 levels; at 70%, 117.
- **Evidence:** the table is computed from `to_bytes` and `kVisibleFloor`. From the captures on this track: Hex radar's wedge about byte 26, Comet rain's comets 14 to 20, Hex tunnel's kick ring 13 to 18; Nebula, Hex echoes, Deep space and most of Hex pressure at bytes 1 to 8; the drop at 3 [Verify with a frame dump].
- **Proposed changes, in order:**
  1. **Design low-level scenes from position and on/off.** A breakdown of a few lit pixels at byte 20 reads better than a field at byte 2. See "Ring automaton" and "Phrase fill" below.
  2. **A peak hold on every hit.** The decays are bare exponentials from the first frame (`fade = exp(-age / decay_s)`, `app/src/engine/hex_effects.cpp:106`), so a kick is at full level for one 16.7 ms frame. Hold the peak for 30 to 50 ms, then decay: a closed form, no state. TouchDesigner's Trigger CHOP names the stage "Peak Length".
  3. **Spatial dithering under the diffuser.** Add a per-pixel, per-frame threshold before rounding, from `hash_unit(pixel, frame index)`, so neighbours round differently and the acrylic averages them. Deterministic, and replay reproduces it from the recorded frame index. FastLED's temporal dithering needs frequent refreshes ("The more often your code calls FastLED.show(), or FastLED.delay(), the higher-quality the dithering will be"); at 60 frames a second a single pixel flipping between byte 0 and 1 may flicker, which is why this proposal leans on the neighbours [Verify on the piece before keeping it].
- **Effort:** item 2 S, item 3 S plus a viewing test. **Serves:** visual creativity.
- **A note on the metric:** `psyight_show_check` counts dark pixels after the limiters (85% on this track, 65% with the cap at 100%), so the figure moves with the cap, and Rec. 709 luminance gives full UV violet (0.35, 0, 1) only 0.15. It cannot be held against SPEC 7.7's "30 to 50% dark". Count before the cap, on the largest channel.

### L8. Give each strip a job (no code)

- **Problem:** every layer of every scene in the pack has an empty group, so it plays on all nine strips. The rig's groups are `hex`, `inner`, `middle`, `outer`, `spokes`, `left` and `right`, and each layer has a strip-group menu in the Show tab.
- **Proposed experiment:** copy Hex tunnel and assign:
  - the kick's Hex pulse to `spokes` (114 pixels with real radial resolution, where the rings give only three radii);
  - the bass Sectors to `outer`;
  - a Hat sparkle to `inner`;
  - nothing on `middle`, or the slow ring wave alone.
  Then swap the roles each phrase with a second scene. Most of the piece stays dark, and each sound has a place the eye can learn. At 12 sixteenths a second, separation in space is what keeps kick and bass apart.
- **Effort:** none in code; an evening on the piece. **Serves:** visual creativity. If it works, the Hexagon pack's presets should carry groups, which needs the pack to name groups the hexagon templates always create.

### L9. Comet rain is noise at this tempo

- **Problem:** the mapping "Along strip" runs 0 to 1 along each strip whatever its length (`app/src/engine/space.cpp:88`). The outer ring (156 pixels) and a spoke (19) each carry four comets, so there are 36 comets on 408 pixels, a comet moves eight times faster on the ring, and on a spoke its tail is two pixels. At 11.7 bass notes a bar they all step 9 times a second, under a 16th gate at 12.3 a second and a whole-rig burst on each kick.
- **Evidence:** `sheet_Comet_rain.png`: 500 to 900 lit screen pixels in every ring in every frame, with no dark region to read motion against.
- **Proposed change:** an "Along strip, by length" mapping, with u in units of the longest strip, so speed and tail length match across strips and short strips carry fewer comets. For this pack: one comet per ring, none on the spokes, and no 16th gate above about 160 BPM.
- **Effort:** S. **Serves:** visual creativity.

### L10. The build does not climb on this track

- **Problem:** in `sheet_Hex_pressure.png` the brightest frame of the build from 208.7 s is at 213.5 s (a kick's hexagon on the inner ring, byte 14). From 217.0 s to the drop it is at bytes 1 to 4, then black.
- **Causes [Verify]:** the build is labelled as two 4-bar sections (208.74 and 213.96 s), and Build compression's speed ramp and the section progress restart at the second. The track's own last second before the drop is close to silence (the spectrogram in `show-219.png`), so the riser falls where the scene expects its top.
- **Proposed change:** treat consecutive build sections as one for progress and ramps. For the top of a build, let brightness follow the larger of the riser and the section progress, so a quiet last bar holds the tension it built and the dark gap comes only from the pre-drop gate.
- **Effort:** S to M. **Serves:** visual creativity.

### L11. Palette rotation erases each scene's colour

- **Problem:** the automation adds a palette shift to every scene's palette index every two phrases, 21 s at this tempo. The capture at 300 s shows "palette +18". Comet rain, made in Magenta storm, plays green (`sheet_Comet_rain.png`). Deep space, "Mono violet, almost dark", turns magenta and red before the 17 s outro is over (`sheet_Deep_space.png`). The drop has no colour of its own.
- **Proposed change (taste, the owner's call):** let a scene list the two or three palettes it may rotate through, or rotate hue inside its own palette. Sections then keep a colour identity over a set, which is how an audience learns the show's language.
- **Effort:** S to M. **Serves:** visual creativity.

### L12. A phrase has no shape, and other notes on motion

- Inside a section, bar 1 of a phrase looks like bar 8 until the phrase-end fill. An accumulating layer that fills over the phrase and clears on the phrase line would give the phrase a shape ("Phrase fill" below).
- Steps glide over 40 ms (`kStepGlideS`, `app/src/engine/space.cpp:10`): half a 16th at 184 BPM, 2.4 frames. A step is a jump with one in-between frame. A higher frame rate would help: see "Needs a decision".
- Flashes on this track with the detected sections, limiter off: 193, at most 7 in one second. With it on: 170, at most 3, and 129 frames held. Alone over the whole track, Hex echoes' bass pulses reach 11 a second and its hat bursts 10; Hex tunnel's kick hexagon 6. The stutter gate's figures alone are an artefact (a multiply layer rendered alone is a white field). With the labelled sections the counts will be higher (L4b). Whether the limiter stays off is the owner's decision.

### New effect ideas

Each is a pure function of pixel position, inputs, parameters and seed unless it says "state". Costs are estimates for 1,500 pixels, scaled from the measured costs in PROGRESS (chase 0.022 ms, wave 0.035 ms, noise 0.105 ms); none was measured.

**1. Pitch clock** (Bass layer; a polar form of Bass bars)

- The hexagon has six corners and six side centres: twelve positions, one per pitch class. Three rings: three octaves.

```
angle  = frac((midi + cents / 100) / 12)                  # turns; C at the top corner
ring   = clamp(floor((midi - low_midi) / 12), 0, 2)       # the octave picks the ring
v      = bump((turn - angle) / width) * env * confidence   on that ring only
```

- On Alien Army: B0, B1 and B2 sit at one angle on three rings, so the octave jumps are the motion, in and out along one spoke's direction. A slide glides along the ring.
- Nearly free to try: Bass bars with the Around mapping and a 12-semitone range already does the angle. The effect needs a wrap option and the ring choice.
- State: none. Cost: under 0.02 ms.

**2. Note arcs** (Bass layer; inspiration: SPEC 7.3's duration-aware list, and the "one sound, one mark" mapping described for Symphony in Acid)

- Mapping: Around, on one ring per note.
- Reads: `since_bass_onset_s`, `bass_active`, `since_bass_offset_s`, `bass_gate_ratio`, `bass_decay_tau_ms`, `bass_midi`, `bass_cents`, `bass_slide`, `bass_notes_so_far`, the slot length.

```
ring   = rings[(bass_notes_so_far - 1) mod 3]            # or by the note's slot in the beat
start  = corner[(bass_notes_so_far - 1) mod 6]            # arcs start on corners
held   = bass_active ? since_onset : gate_ratio * slot_s
length = arc_per_16th * held / slot_s                     # the pen runs while the note sounds
env    = bass_active ? 1 : exp(-since_offset / max(release_s, tau))
hue    = hue_offset + 28 * (midi + cents / 100)           # a slide sweeps the hue
v(pixel on ring) = frac(turn - start) < length ? velocity * env : 0
```

- A staccato note is a dash, a legato note a long arc, a long note keeps drawing. In live mode the note's end is unknown, and the arc simply grows until the offset arrives, so the same formula is causal.
- On Alien Army most arcs would be the same length (gate 1.00); the 86 long notes would stand out as arcs that keep growing. It earns more on tracks with a mixed gate, such as OculusDrift.
- State: none. Cost: under 0.02 ms. An arc of one side of the outer ring is 26 pixels, 6% of the rig, so it stays inside SPEC 7.2's "never full-field brightness".

**3. Spoke kick** (Kick layer; inspiration: TouchDesigner's Trigger CHOP envelope and Lag CHOP overshoot)

```
on the group "spokes":
head = overshoot(since_kick / travel_s)                   # damped spring, closed form: past 1, then settles
v    = envelope(since_kick) * tail(u - head)              # hold the peak 30 to 50 ms, then decay
at since_kick = 0 the spokes' inner ends are lit, so the hit is on the kick
```

- Six lines shooting from the inner ring to the corners, 19 pixels each: the only place on this piece where radial motion is smooth. With travel at half a beat it is home 160 ms before the next kick at 184 BPM.
- State: none. Cost: under 0.01 ms.

**4. Ring automaton** (Ambient, groove or breakdown texture; inspiration: Ksawery Komputery's cellular automata pieces)

- Each ring is a closed loop, which is a one-dimensional cellular automaton's natural boundary. One generation per 16th or per bass note, reseeded each phrase.

```
g     = steps since the phrase started                    # 16ths or bass notes
cells = the six corners alive                             # or a seeded row
repeat g times: cells[i] = rule[cells[i-1], cells[i], cells[i+1]]
v     = cells[index on the ring] * level                  # crossfade 40 ms between generations
```

- The ring lengths are 156, 96 and 42: 6 x 26, 6 x 16, 6 x 7. A symmetric rule (rule 90, rule 150) from a six-fold seed stays six-fold on every ring.
- On/off by construction, so it survives 42 levels (L7), and it steps on the 16th, as SPEC 7.2 asks of that timescale.
- State: none, but g can reach 128 in an 8-bar phrase: about 40,000 table look-ups a frame, an estimate of 0.02 to 0.05 ms. Needs the phrase length in steps, which `EngineInputs` does not carry [Verify].
- Elementary cellular automata are generic mathematics. The studio is closely identified with them, so the look should come from the hexagon and the music, not from their pieces.

**5. Phrase fill** (Phrase layer; inspiration: the accumulation in Symphony in Acid, "Letters grow from atoms into words, sentences and blocks of text")

```
k          = floor(phrase_phase * steps)                  # 16ths, beats or notes so far
lit(pixel) = order(pixel) < k * N / steps                 # order: seeded, inner to outer, or by side
level      = newest step bright, older steps at a low hold; all clear on the phrase line
```

- Variants of `order` give different pieces: side by side round the rings (18 sides over a phrase), spokes then rings, or seeded single pixels.
- State: none. Cost: under 0.01 ms.

**6. Polar noise** (Ambient; inspiration: translating the sampling plane through noise space, as the Noise TOP's transform does)

```
n = fbm(k_r * (hex_radius - flow * beats), k_a * cos(2 pi turn), k_a * sin(2 pi turn))
```

- Noise in ring and angle coordinates, flowing outwards or inwards on a clock: smoke in a tunnel, with no seam at the top because the angle enters as a point on a circle. Unlike Nebula it has structure at this size, since its scale is in rings, not metres, and it cannot go black all at once.
- State: none. Cost: about that of Noise, 0.1 ms.

**7. Corner sparks** (Hats layer)

- Hats light a few pixels at one of the 18 ring corners or 6 spoke ends, picked by `hash_unit(seed, hat index)`: glitter that draws the geometry, where Sparkle's random pixels blur it.
- State: none. Cost: under 0.01 ms.

**8. Radial echo** (Modifier; inspiration: the feedback loop, TouchDesigner's Feedback TOP with a transform and a decay inside the loop). **Needs state**: see the trails decision below.

```
state: bins[64] of colour over hex radius; cleared on a seek and on a scene change
each frame, dt from the render times:
    bins = shift(bins, speed * dt / beat_s) * exp(-dt / tau)     # outwards, decaying
    bins[r] = max(bins[r], mean of the layer below at hex radius r)
out(pixel) = lerp(bins, hex_radius(pixel))
```

- A feedback loop needs a spatial transform, and a sparse rig has no image to transform. One radial line of 64 bins is the hexagon's version of it: whatever happens in the middle travels outwards and fades.
- Cost: under 0.02 ms.

## Needs a decision

1. **Trails as a post-effect (open in PROGRESS).** Recommendation: yes, as memory in `ShowRenderer`, beside the modulation memory.
   - Start with one afterglow buffer per scene: `out = max(now, previous * exp(-dt / tau))`, with dt from the render times so the result does not depend on the frame rate.
   - Clear it where the modulation memory is cleared (a jump over `kSeekResetS`), and on a scene change.
   - Replay then reproduces it exactly whenever no frame was dropped, the same condition `psyight_replay` already reports for the limiters.
   - Per-layer buffers and the radial echo can follow once the per-scene one has been watched.
   - Many trail looks need no state at all (a closed-form tail behind a moving head, as Chase has). Use state only for true feedback.
2. **The power estimate (L1).** A safety limiter: change it only from a measurement, with sign-off. Recommendation: measure this week; it is the largest visual gain in this review.
3. **The held-section rule (L3).** The tolerance is a bug fix. Looking back past a short build changes what the automation does on every labelled track. Recommendation: do both, with this track's labels as the test, and re-run the section evaluation on the labelled set before keeping it.
4. **Kicks the detector misses inside a labelled groove or drop (L4a).** Three options: fix the detector (the real answer, waiting on labels per PROGRESS); a kick trigger that falls back to the grid's beat inside sections labelled groove or drop, as live mode already predicts kicks from the locked beat; or leave it and set triggers to Beat by hand. Recommendation: the workaround now, the detector next. A fallback in the engine would hide the detector's misses from the view that should show them.
5. **Note history in the engine inputs.** Note arcs for the last few notes (not only the sounding one) need each recent note's onset age, duration, pitch and gate, where `EngineInputs` keeps four onset ages. This changes `inputs_at` for file and live mode. Recommendation: after the gig test, file mode first, live mode filling what it knows.
6. **A formula layer (the Mapshroom idea, on the CPU).** Mapshroom's shaders declare three to six annotated uniforms that become sliders, and bind each to an audio feature. Psyight already generates knobs from `EffectParamInfo` and binds them through routes; what it lacks is authoring a look without a C++ build. A layer whose colour is a typed expression over a fixed set of variables (hex radius, turn, along, beat phase, kick age, bass gate, riser, three to six named knobs) would give that.
   - Cost: an interpreter, at an estimate of 50 to 100 ns a pixel, 0.1 to 0.15 ms on 1,500 pixels.
   - It stays pure, so determinism holds.
   - It needs either a small hand-written parser or a dependency (tinyexpr, zlib licence [Verify]), and it is beyond the current milestone.
   - Recommendation: not yet. Watch the existing scenes on the piece first; if new looks are still slow to try, build it with a hand-written parser.
7. **More than 60 frames a second.** Ksawery Komputery state 100 frames a second for FLUX, LAYERS, PORTAL and SYNC, and FLUX's write-up credits "a stable 100 FPS" for "an analog feeling". At 184 BPM a 16th is under five frames. 408 WS2812 pixels on one line take about 12.2 ms plus the reset [Verify], so about 80 frames a second at most; split over two or three lines the hexagon could reach 100. This touches the show thread's rate, the sender and the node's line set-up. Recommendation: an experiment after the gig, judged on 16th-note steps (L12).
8. **Palette rotation policy (L11).** Taste. Recommendation: per-scene palette lists.
9. **A GPU shader path for the engine.** Recommendation: no. The whole pipeline costs 0.2 ms on this rig; a GPU path would add read-back latency and a second implementation to keep deterministic, for no visible gain under a few thousand pixels.
10. **Workspaces per tier (U6).** SPEC 9.1 promises saved layouts per tier. Recommendation: build only the Operate one (the Stage layout) and drop the rest from the spec, or keep them as a later item.

## Hexagon viewing checklist

For the first evenings with the piece, playing Alien Army. PROGRESS marks each of these as not yet seen on the real hexagon.

| What, and where in the track | Watch for |
|---|---|
| Drop bloom, 219.2 s and 313.1 s | Is the drop's first beat brighter or dimmer than the groove before it (L1)? Compare with the power budget set to 0 for one play, at a safe cap |
| Hex tunnel, 52 to 122 s | Does the inner ring flash on the kick or after it (L2)? Does the outer ring seem to lead the next kick? How often is there no kick ring at all (L4a)? |
| Hex radar, 62 to 73 s and 94 to 115 s | The wedge is bright on the off-beat and the rig is dark on the kick: does that feel like a pumping groove or like a show a 16th out? |
| Hex pressure outside a build, 125 to 146 s and 188 to 198 s | The piece should be near black in a groove here (L3). Confirm, then check the same bars after the fix |
| Hex pressure, 208.7 to 219.2 s | Any sense of rising before the drop (L10)? Is the dark before the drop one beat or a whole second? |
| Comet rain, 334 to 400 s | Can any single comet be followed at this tempo (L9)? Does it read as green static? |
| Nebula, 198 to 208 s (and 20.9 to 31.3 s) | Black, then one colour (L6)? Do slow fades step (L7)? |
| Hex echoes, 0 to 20.9 s | Can single bass notes be seen as hexagons? Do the hat sparks read as echoes, or as whole-rig blinks? |
| Deep space, 400.5 s to the end | Does one slow arm hold attention at byte 6 or less, and does the palette changing under it help (L11)? |
| Hex implosion | Not in the project: load it from the library and compare with Hex pressure on the build at 208.7 s |
| Ambient aurora, and the node's fallback | Banding at low levels on slow waves (L7). Pull the signal: does the fallback take over without a jump? |
| Eye candy shows | Which of the nine survive the diffuser; drop the rest from the menu |
| Palette rotation | Does any palette make a section feel wrong (a red breakdown, a green drop)? |
| Brightness | At 25, 44 and 70% in a dark room: where do slow fades start to step, and where does the piece become uncomfortable? |
| The preview | With the piece beside the screen: what differs most (line or dots, colour mixing at joints, low-level colour)? That list is the specification for U1 |

## Other rigs

- **Hive stage (1.4 by 0.75 m, about 700 pixels).** The metre-based defaults fit it better, but plasma and nebula still span about one period: L6's rig-relative sizes help there too. Its hexagon is one part of a larger shape, so hex effects need the group mask (L8) to stay on it. The levels problem (L7) eases at the higher cap a stage needs.
- **Pillars and matrix.** The pitch clock and note arcs have no meaning there; Bass bars and Conveyor already cover them. Phrase fill, the peak hold, spatial dithering, decays in beats, the held-section fix and the power estimate carry over unchanged.
- **Pixels for later builds.** WS2812-class pixels have 8 bits a channel and no global current setting. Pixels with a separate brightness field or 16-bit channels (APA102, HD108 [Verify]) would keep low-level resolution at a low cap. This is a hardware and firmware question, noted only so the Hive stage's parts are not ordered before it is considered.

## Not recommended

- **Anything on a pixel grid:** typography (Loops, Symphony in Acid), camera mirrors (FLUX, ENTER), moiré and kaleidoscope modifiers. The hexagon has no grid, and it is already six-fold: the hex mappings do the kaleidoscope's work.
- **Necker cube, Honeycomb drift, Cube drop.** Dropped by the owner on 2026-10-28. A likely reason: they need shaded faces, which is exactly the gradient information that 42 levels and three rings cannot carry (L7).
- **Per-pixel temporal dithering, FastLED style.** At 60 frames a second it risks flicker at the lowest levels; the spatial form in L7 is the one to test.
- **More gradient ambient scenes** (plasma, interference, slow noise) for this piece at this cap. They land in bytes 1 to 4.
- **Tuning scene parameters to this one track.** The fixes above are units and rules (rig-relative sizes, beat-relative decays, the held-section rule), so that the same pack holds at 150 and at 184 BPM.
- **White for anything but kicks and drops.** Unchanged from SPEC 7.5; the hat and corner ideas above use palette colours.
- **Any change before the 2026-11-10 gig test.** Nothing in this review is a quick win for that day, and nothing proposed touches live-mode behaviour except decision 5.
- **Copying code, shaders or assets** from TouchDesigner files, Mapshroom, WLED or any studio. Everything above is a named generic technique or a principle.

## What was read about Ksawery Komputery

Only text pages were read; no video or photographs were viewed, so nothing here describes how their pieces look. The pages do not state a palette, a use of black or monochrome, or how light moves along the strips beyond the quotes below.

- **Pieces read about:** FLUX, ENTER, LAYERS, SYNC, PORTAL, CUBE, Loops, Data Traffic, Cellule & Cellular, the RRGGBB exhibition, Symphony in Acid, Cellular Automata.
- **Principles taken, each with its source:**
  - Sound and light are one score: FLUX "runs by code, and is tightly synchronised to the spatial sound score"; Cellule & Cellular is "tightly synced" to its sound; Symphony in Acid is "mapped tightly to the soundtrack". For Psyight: one sound, one mark, the same mark every time (L2, L5, L8).
  - Accumulation: "Letters grow from atoms into words, sentences and blocks of text" (Symphony in Acid). For Psyight: Phrase fill (L12).
  - Rules, not footage: "cellular automata algorithms" giving "the impression of artificial life" (Cellule & Cellular); Loops is "coded using a generative approach", "resulting in a different composition each time". For Psyight: Ring automaton, and the seeded variations that already exist.
  - A beam in the dark: SYNC is "sweeping the darkness like a scanning beam", "Emitting repetitive pulses and shifting frequencies". For Psyight: one element at a time (L8, L9); Hex radar and Deep space are already this.
  - Direction as depth: PORTAL's "smooth waves of motion that emphasize depth and direction"; ENTER's "bottom-to-top flow of the animation". For Psyight: in and out on the nested rings is this piece's depth axis; the pitch clock's octave jumps, Polar noise and Spoke kick use it.
  - Frame rate as a material: "a stable 100 FPS", which "really gives an analog feeling" (FLUX, Stash). For Psyight: decision 7.
  - Low pixel counts carry a show by timing: Data Traffic is 120 pixels of car lamps, with the sound of "mechanical light switches". For Psyight: L7's on/off design.
  - Steps as a style: "precise music synchronization, in low-fi, glitchy aesthetics" (FLUX, Stash). Steps and hard edges are a style, not a defect, when they are on the grid. On a hi-tech track at 184 BPM that asks for L2 and L4a to be right first.

## Sources

Opened in this session (through a page reader that returns text):

- Ksawery Komputery, studio site: https://ksawerykomputery.com/
- FLUX: https://ksawerykomputery.com/light-installations/flux
- ENTER: https://ksawerykomputery.com/light-installations/enter
- LAYERS: https://ksawerykomputery.com/light-installations/layers
- SYNC: https://ksawerykomputery.com/light-installations/sync
- PORTAL: https://ksawerykomputery.com/light-installations/portal
- CUBE: https://ksawerykomputery.com/light-installations/cube
- Loops: https://ksawerykomputery.com/light-installations/loops
- Data Traffic: https://ksawerykomputery.com/light-installations/data-traffic
- Cellule & Cellular: https://ksawerykomputery.com/light-installations/cellule-cellular
- RRGGBB: https://ksawerykomputery.com/exhibitions/rrggbb
- Symphony in Acid: https://ksawerykomputery.com/motion-design/max-cooper-symphony-in-acid
- Cellular Automata: https://ksawerykomputery.com/motion-design/cellular-automata
- Mode Festival line-up page: https://www.modefestival.com/lineup/ksawery-komputery
- Stash, "FLUX Interactive Light Installation by Ksawery Kirklewski": https://www.stashmedia.tv/flux-interactive-light-installation-by-ksawery-kirklewski/
- Signal Festival, FLUX 2023: https://www.signalfestival.com/en/history/2023/flux-3/
- Nobel Prize Museum, FLUX 2024: https://www.nobelprizemuseum.se/en/nobel-week-lights/previous-editions/festival-2024/flux-2024/
- TouchDesigner documentation: https://docs.derivative.ca/Feedback_TOP , https://docs.derivative.ca/Lag_CHOP , https://docs.derivative.ca/Filter_CHOP , https://docs.derivative.ca/Noise_TOP , https://docs.derivative.ca/Ramp_TOP , https://docs.derivative.ca/Lookup_TOP , https://docs.derivative.ca/Trigger_CHOP
- FastLED wiki, temporal dithering (last edited 2014): https://github.com/FastLED/FastLED/wiki/FastLED-Temporal-Dithering
- Adafruit, LED gamma correction: https://learn.adafruit.com/led-tricks-gamma-correction/the-issue , https://learn.adafruit.com/led-tricks-gamma-correction/the-quick-fix

Not opened or not usable, so not relied on:

- lichtrouten.de and blinkcincinnati.com pages on the studio (404).
- The WS2812B datasheet PDF (loaded, but no text could be read from it): the pixel's refresh time and quiescent current above are marked [Verify] for that reason.
- Mapshroom: not fetched in this session. Its description comes from `docs/TODO_MAPSHROOM.md`.
