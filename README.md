<p align="center"><img src="assets/icon/psyight_logo.png" alt="Psyight logo" width="240"></p>

# Psyight

Psyight listens to music and turns it into LED pixel shows. It detects musical events with high accuracy and drives WS2812-class strips over sACN or Art-Net. It is built first for dark psytrance at around 150 to 160 BPM, where the rolling bassline matters as much as the kick: every bass note's onset, length, gate, decay, pitch and slide is tracked, not just the beat.

It is a Windows desktop application in C++20 with a Dear ImGui interface, plus firmware for a custom STM32F767 pixel node.

**Status:** a personal project under active development. The analysis, engine, output, live mode and operator tools all work in software. Real-LED and venue testing are still to come, so expect rough edges.

**New to Psyight?** Start with the [tutorial](docs/TUTORIAL.md): its main text is enough to set up and run a show, and its "In depth" blocks cover every control, the measurements behind live mode and the test tools.

## What it does

**Analysis (file mode).** A whole track is analysed ahead of playback:
- tempo, beat grid, downbeats and 8-bar phrases;
- kicks and hats;
- the bassline as notes (onset, offset, gate ratio, pitch in MIDI and cents, decay, slides, velocity, confidence);
- sections (intro, groove, breakdown, build, drop, outro), each with an energy level, plus a riser curve through builds.

Optional offline Demucs stems improve every detector.

**Live mode.** A causal path for DJ sets, from WASAPI loopback or an audio interface:
- a small causal neural network (trained offline, run in plain C++ with no ML runtime) for kicks, hats and bass;
- a phase-locked loop for the beat, with prediction;
- the same section rules, applied causally.

**Show engine.**
- Effects run on rig geometry in metres:
  - plasma, kick shockwave, bass conveyor, hat sparkle and residual shimmer;
  - build compression and the drop burst;
  - chase and scanner, waves, a spiral, noise and fire;
  - bursts and fireworks, bass bars (a pitch meter), strobe accents and a stutter gate.
- Pattern effects map pixels along strips, across the rig or radially, with mirrored wings, and lock their motion to the 16th, beat, bar, phrase, bass notes or kicks.
- Layers with blend modes and group masks.
- A modulation matrix: musical sources, LFOs, macros and MIDI; curves, smoothing, quantise.
- Palettes, and scenes chosen per section and energy level by automation. Builds can follow the riser and go dark before the drop. Scene presets and show packs are included.
- Rendering is deterministic: the same audio, settings and seed always give the same frames, so recordings replay exactly.

**Safety.**
- A flash limiter (at most 3 full-field flashes a second) is on by default.
- A brightness cap, a power budget and preflight checks.
- A state ladder (Preview, Ambient, React, Show), so nothing reaches the lights by accident.

**Output.**
- sACN (E1.31) and Art-Net with sync, sent through the network port where the node was found.
- A virtual node and test patterns.
- Automatic node discovery, and node setup from the rig: data lines and pins, colour orders and what the node does when the signal stops.

**Rigs.** Templates (pillars, matrix panels) and 18 presets, each adjustable (counts, sizes, overall width, density), your own saved rigs, and rigs drawn in Inkscape, Fusion or any vector or CAD editor (SVG or DXF: one strip per path, groups from layers; rigs export back to SVG or DXF with channels, pixel marks and wiring to build from; a starting drawing is in [docs/examples](docs/examples/)).

**Operator tools.**
- An Ableton-style device rack for scenes.
- A Perform view, MIDI learn and a setup assistant.
- Undo for show edits.
- A bass roll with labelling and scoring against hand-labelled ground truth.
- A labelling mode for sections and phrases across a music library, with a score of the detection against the labelled tracks.
- In live mode, silence ends the music: the beat lets go and the lights fade out.

## Repository layout

```
app/                  the application (CMake, vcpkg manifest)
  src/analysis/       front end, beat tracker, bass tracker, sections, live analysis
  src/engine/         pixel model, effects, modulation, scenes, automation, limiters
  src/output/         sACN, Art-Net, test patterns
  src/gui/            panels, plots, bass roll, show rack
  tests/              doctest suites and a synthetic test-signal generator
firmware/node-f767/   STM32F767 Art-Net and sACN pixel node (8 strips, DMA driven)
hardware/node-power-board/  4-channel node carrier PCB (KiCad 10): 5 V 20 A in, 4 fused outputs, ESP32 or Nucleo
tools/python/         offline only: Demucs separation, model training and export
tools/fusion/         a Fusion script that builds the build kit's one DXF as stacked parts
prototypes/           browser prototypes from the design phase
docs/                 specification, operator guide, results, plans
assets/               fonts and the icon (tools/python/make_icon.py builds psyight.ico from the logo)
```

## Building

You need:
- Windows 10 or 11, x64;
- Visual Studio 2022 with the C++ workload (its bundled vcpkg is used);
- CMake 3.25 or later.

Open the "x64 Native Tools Command Prompt for VS 2022" (or PowerShell after `Launch-VsDevShell.ps1 -Arch amd64 -HostArch amd64`). Then, from `app/`:

```
cmake --preset windows-msvc
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release
build\windows-msvc\release\psyight.exe
```

The default Developer PowerShell targets x86, which the build rejects. A Visual Studio 2026 18.0 shell fails too: its bundled vcpkg doesn't know the v145 toolset.

To build a portable zip, run `cmake --build --preset windows-msvc-release --target package`. It writes `build\windows-msvc\Psyight-<version>-win64.zip`, which runs on any Windows 10 or 11 x64 machine.

The node firmware builds separately: see [firmware/node-f767/README.md](firmware/node-f767/README.md).

The node power board (schematic, PCB, Gerbers, BOM and assembly guide) is in [hardware/node-power-board](hardware/node-power-board/).

## Model weights and audio

No audio, stems, track labels or trained weights are in this repository. The live-mode network is trained offline on private music with `tools/python` and loaded from `data/m4/student.weights`. Without those weights, file mode works fully but live mode is unavailable.

## Documentation

- [docs/TUTORIAL.md](docs/TUTORIAL.md): setting up and running a show, at two depths.
- [docs/SPEC.md](docs/SPEC.md): requirements and design, with a decision log.
- [docs/OPERATOR_GUIDE.md](docs/OPERATOR_GUIDE.md): running a show, the full reference.
- [docs/results/](docs/results/): measured accuracy, latency and soak results per milestone.
- [CLAUDE.md](CLAUDE.md): conventions for working on the code (written for an AI coding agent, useful for humans too).

## Third-party code

Libraries come through vcpkg or are vendored under permissive licences only: Dear ImGui, ImPlot, GLFW, miniaudio, pffft, nlohmann/json, spdlog, doctest, RtMidi, and Signalsmith Stretch. Their notices ship in the package's `licenses` folder. Fonts: Inter and JetBrains Mono (SIL Open Font License 1.1); icons: Lucide (ISC).

## Licence

No licence has been chosen yet. Until one is, all rights are reserved: you're welcome to read the code, but please ask before reusing it.
