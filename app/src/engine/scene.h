// Effects, layers and scenes (SPEC sections 7.3 and 7.6). An effect is a deterministic function of
// (pixel position, engine inputs, palette, seed) returning colours; a scene is a stack of layers,
// each an effect with a blend mode and opacity. Rendering is pure: the same rig, inputs, palette
// and seed give the same frame (SPEC 4.2 determinism).
//
// Effect library v0, after the browser prototypes:
// - plasma: two sine fields at different speeds (ambient; brighter outside grooves);
// - shockwave: a white ring from the rig's centre at each kick (white is for kicks, SPEC 7.5);
// - conveyor: one lit segment in every period_segments, stepping one segment per bass note along
//   each strip, hue from pitch (28 degrees per semitone), lit length from gate ratio, brightness
//   from velocity and decay. At most 1 / period_segments of a strip is lit, so neither a step nor
//   a note's attack brightens a quarter of the field at the 16th rate (SPEC 7.2: motion steps,
//   never full-field brightness);
// - sparkle: random pixels flashing on each hat;
// - shimmer: a sparse seeded subset of pixels twinkling smoothly in the rests, from the residual
//   (non-bass) level, hue from its centroid; it fades in after each note rather than switching;
// - build compression: rings contracting toward the centre during builds, speeding up and
//   brightening through the section (the speed ramp is integrated, so the motion never jumps);
// - drop burst: a white disc released from the centre at the start of a drop (white is for
//   kicks and drops, SPEC 7.5; the flash limiter still applies).
// Pattern effects (engine/pattern_effects.cpp), on a mapping of the pixels to 0 to 1 with mirrored
// wings and a clock free or locked to the music (engine/space.h):
// - chase: comets with fading tails running along the mapping, looping or bouncing (a scanner),
//   one palette colour each;
// - wave: a waveform (sine, triangle, ramp, square, bump) across the mapping, `spread` cycles
//   wide, moving with the clock; colour from the palette along the mapping;
// - strobe: full-field flashes on a trigger (the drop's start, a build's last beat, kicks, beats
//   or bars), rolling on 16ths for `flashes`; white or palette. The flash limiter still applies;
// - stutter: a gate for the layers below (multiply blend): open and closed on the 16th, 8th or
//   beat grid, with the bassline's gate, ducking after each kick like a sidechain, or dark for
//   a build's last gap_beats so the drop lands out of darkness;
// - noise: a drifting smooth noise field across the rig (ambient, breakdowns), coloured from the
//   palette and shifted by the residual's brightness;
// - fire: flames rising from the base of the mapping, flickering with noise; they reach higher
//   with the riser through a build;
// - bursts: rings expanding from seeded pixels on each kick, hat, beat, bar or bass note, up to
//   `keep` overlapping (grid triggers and kicks), optionally broken into sparks (fireworks);
// - spiral: arms rotating around the rig's centre with the clock (a pinwheel on a frame, a
//   spiral on a matrix);
// - bass bars: a pitch meter, a marker or a bar at the sounding bass note's pitch along the
//   mapping (low_midi to high_midi), brightness from its velocity and decay like the conveyor.
// Hexagon effects (engine/hex_effects.cpp), on the rig seen as a hexagon (engine/space.h: hex
// distance, so each hexagon ring about the centre is lit at once):
// - hex pulse: hexagons travelling out from the centre (or in from the edge) on each kick, beat,
//   bar, bass note or hat, crossing from centre to edge in travel_beats; from the rig's
//   innermost pixels by default, so the hit lands where there is light;
// - cube: the hexagon as a cube seen corner-on: three faces in three shades of one colour and
//   the Y of edges between them, flipping on the beat, bar, two bars, phrase or kick between the
//   cube seen from above and from below (the Necker cube);
// - sectors: six (or 3 to 12) slices round the centre, a chase, alternating halves, a fill or a
//   seeded slice stepping on a clock (the 16ths of a rolling bassline);
// - interference: three waves at 120 degrees summed into a hexagonal lattice of light drifting
//   with a clock, its contrast pumped by each kick.
// Hexagon-visuals effects (engine/hex2_effects.cpp), on the rig's hexagon rings and spokes
// (engine/space.h hex_topology):
// - pitch clock: the bass note as a marker round a ring, twelve pitch classes round the hexagon,
//   the octave picking the ring; the spoke at the note lights too; dimmed when the tracker
//   doubts the note.
// - note arcs: each bass note draws an arc round a ring from a corner, growing while it is held
//   (arc_per_16th a 16th), so gate ratio and long notes read as length; long notes breathe.
// - spoke kick: on each kick (or the beat when the detector misses one) a light runs out along
//   the spokes from their inner ends, easing past the corner, with a tail and a short hold on the
//   hit; the rings can flash as it passes.
// - corner sparks: each hat lights a few seeded ring corners or spoke ends, short bursts
//   echoing over the last few hats.
// - polar noise: a noise field in hex radius and angle, seamless round the hexagon, flowing out
//   (or in) on a clock; for intros, breakdowns and builds.
// - phrase fill: the rig fills unit by unit through each phrase (hexagon sides, rings, spokes or
//   pixels), the newest bright and the rest held dim, clearing on the phrase line: the phrase
//   gets a shape.
// - ring automaton: each hexagon ring is a row of cells running an elementary cellular
//   automaton (rule 90, 150...), a generation per step through the phrase, reseeded each phrase
//   (corners, seeded random, one cell); positions, not gradients, so it reads at low levels.
#pragma once

#include "engine/colour.h"
#include "engine/inputs.h"
#include "engine/modulation.h"
#include "engine/rig.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace psyight {

struct EffectContext {
    const Rig &rig;
    const EngineInputs &in;
    const Palette &palette;
    std::uint64_t seed = 0;
};

class Effect {
  public:
    virtual ~Effect() = default;
    virtual const char *name() const = 0;
    // Writes one colour per rig pixel into out (out.size() == rig.pixels.size()).
    virtual void render(const EffectContext &context, std::span<Rgb> out) const = 0;
};

struct PlasmaParams {
    double speed_hz = 0.08;      // Field drift.
    double scale_m = 1.4;        // Spatial period.
    double groove_level = 0.15;  // Brightness during grooves and drops.
    double ambient_level = 0.45; // Brightness in intros, breakdowns, builds and outros.
    int size_units = 1;          // 0 metres, 1 per metre of the rig's reach (engine/shape.h).
};

struct ShockwaveParams {
    double speed_m_per_s = 6.0;
    double width_m = 0.25;
    double decay_s = 0.25; // Time constant of the ring's brightness.
    int size_units = 1;    // 0 metres, 1 per metre of the rig's reach (engine/shape.h).
    int time_units = 1;    // 0 seconds, 1 beats against 150 BPM (engine/shape.h).
    double hold_s = 0.0;   // Peak hold before the decay (engine/shape.h hit_envelope).
};

struct ConveyorParams {
    int segment_pixels = 12; // One step along the strip per note.
    int period_segments = 5; // One lit segment in this many.
    double hue_per_semitone_deg = 28.0;
    double hue_offset_deg = 270.0; // Hue of MIDI 0 (C-1); E1 (28) lands at 334, magenta.
    double release_s = 0.03;       // Fade after the note ends.
    // Segment length in pixels, or as a share of the rig's longest strip (the same physical
    // length on every strip, so a short spoke shows whole segments).
    int segment_units = 0;
    double segment_share = 0.08;
};

struct SparkleParams {
    double density = 0.04; // Share of pixels lit per hat.
    double decay_s = 0.06;
};

struct ShimmerParams {
    double level = 0.6;
    double rate_hz = 3.0;  // Twinkle rate of each pixel.
    double density = 0.15; // Share of pixels that shimmer.
    double fade_s = 0.03;  // Fade-in time constant after a note ends.
};

struct BuildParams {
    double wavelength_m = 0.5;
    double start_speed_hz = 0.5; // Rings per second passing a point at the build's start.
    double speed_ramp = 3.0;     // Extra speed at the end, as a multiple of the start speed.
    double start_level = 0.15;
    double end_level = 0.75;
    int size_units = 1; // 0 metres, 1 per metre of the rig's reach (engine/shape.h).
};

struct DropBurstParams {
    double speed_m_per_s = 4.0;
    double decay_s = 0.35;
    double duration_s = 1.5; // After the drop starts.
    int size_units = 1;      // 0 metres, 1 per metre of the rig's reach (engine/shape.h).
    int time_units = 1;      // 0 seconds, 1 beats against 150 BPM (engine/shape.h).
    double hold_s = 0.0;     // Peak hold before the decay (engine/shape.h hit_envelope).
    int colour = 0;          // White, palette (its first colour).
};

// Mapping and clock values are engine/space.h's Mapping and Clock.
struct ChaseParams {
    int mapping = 0; // Along the strip.
    int wings = 1;
    int clock = 2;      // Beat.
    double rate = 0.25; // Passes per clock division: one a bar.
    int count = 2;      // Comets, evenly spaced.
    double tail = 0.2;  // Of the mapping's length.
    int bounce = 0;     // 1: there and back.
    double level = 1.0;
};

struct WaveParams {
    int mapping = 1; // Across x.
    int wings = 1;
    int clock = 3;       // Bar.
    double rate = 1.0;   // Cycles per clock division.
    int shape = 0;       // Sine, triangle, ramp, square, bump.
    double spread = 1.0; // Cycles across the mapping.
    double width = 0.3;  // Square duty, bump width.
    double level = 0.8;
    double colour_spread = 0.5; // Palette span across the mapping.
    // Cycles added per turn round the rig's centre, each strip by the turn of its mean position
    // (0 at the top, clockwise), so strips round the piece pulse one after another (0: off).
    double turn_offset = 0.0;
    // With the radial mapping: from the rig's centre (0), or from each strip's own centre (1:
    // engine/space.h strip_radial), so a pulse runs from each dome's middle to its edge.
    int radial_from = 0;
};

struct StrobeParams {
    int trigger = 0; // Drop start, build end, kick, beat, bar.
    int flashes = 2; // On successive 16ths after the trigger.
    int every = 1;   // Kicks, beats or bars: every nth.
    double decay_s = 0.05;
    double level = 1.0;
    int colour = 0; // White, palette.
};

struct StutterParams {
    int mode = 0;      // Grid, bass gate, kick duck, pre-drop gap, pre-drop gap (joined builds),
                       // pre-drop gap (detected: the section's pre-drop, else as joined builds).
    int division = 0;  // 16th, 8th, beat (grid mode).
    double duty = 0.5; // Grid: share open; kick duck: share of a beat to reopen.
    double depth = 1.0;
    double release_s = 0.02; // Closing fade.
    double gap_beats = 1.0;  // Pre-drop gap: dark for the build's last beats.
};

struct NoiseParams {
    double scale_m = 0.7;
    double speed_hz = 0.1; // How fast the field evolves.
    int octaves = 2;
    double contrast = 1.5;
    double level = 0.5;
    double colour_spread = 0.8;
    double brightness_colour = 0.3; // Palette shift with the residual's brightness.
    int size_units = 1;             // 0 metres, 1 per metre of the rig's reach (engine/shape.h).
};

struct FireParams {
    int mapping = 2;          // Across y: flames rise from the bottom.
    double height = 0.5;      // Of the mapping the flames reach.
    double riser_boost = 0.6; // Extra height at the riser's top, as a share of `height`.
    double speed_m_per_s = 0.8;
    double scale_m = 0.25;
    double flicker = 0.6;
    double level = 1.0;
    int colours = 0;    // Fire, palette.
    int size_units = 1; // 0 metres, 1 per metre of the rig's reach (engine/shape.h).
};

struct BurstsParams {
    int trigger = 0; // Kick, hat, beat, bar, bass note.
    int every = 1;
    int keep = 3; // Overlapping bursts (hats and bass notes: at most kEventHistory).
    double speed_m_per_s = 3.0;
    double width_m = 0.25;
    double decay_s = 0.3;
    double sparks = 0.0; // 0: whole rings; towards 1: broken into sparks.
    double level = 0.9;
    int size_units = 1;  // 0 metres, 1 per metre of the rig's reach (engine/shape.h).
    int time_units = 1;  // 0 seconds, 1 beats against 150 BPM (engine/shape.h).
    double hold_s = 0.0; // Peak hold before the decay (engine/shape.h hit_envelope).
};

struct SpiralParams {
    int arms = 3;
    double twist = 1.0; // Turns across the radius.
    int clock = 2;      // Beat.
    double rate = 0.25; // Turns per clock division.
    double width = 0.35;
    double level = 0.8;
    double colour_spread = 1.0;
};

struct BassBarsParams {
    int mapping = 1;    // Across x.
    int low_midi = 24;  // C1 at u = 0.
    int high_midi = 48; // C3 at u = 1.
    int mode = 0;       // Marker, bar.
    double width = 0.1; // Marker width, of the mapping.
    double release_s = 0.08;
    double level = 1.0;
    int colours = 0; // Pitch hue (as the conveyor), palette.
    int wrap = 0;    // Off, octave: the pitch class only, 0 to 1 per octave (Around: a clock).
};

struct HexPulseParams {
    int trigger = 0; // Kick, beat, bar, bass note, hat.
    int every = 1;
    int direction = 0;         // Out from the centre, in from the edge.
    double travel_beats = 1.0; // From centre to edge.
    double width = 0.12;       // Of the centre-to-edge distance.
    double decay_s = 0.5;
    int keep = 3; // Pulses alive at once (hats and bass notes: at most kEventHistory).
    double level = 1.0;
    int colours = 0;    // A palette step per pulse, or the palette from centre to edge.
    int corners = 0;    // Auto, up and down, sideways (engine/space.h hex_frame).
    int time_units = 1; // 0 seconds, 1 beats against 150 BPM (engine/shape.h).
    // Where a pulse starts: 0 the centre (hex distance 0), 1 the rig's innermost pixels, so the
    // first ring lights on the hit rather than a 16th after it.
    int start = 1;
    double hold_s = 0.0; // Peak hold before the decay (engine/shape.h hit_envelope).
};

struct CubeParams {
    int flip = 1;               // Beat, bar, two bars, phrase, kick.
    double fade_s = 0.08;       // The crossfade at a flip.
    double shade = 0.85;        // The darkest face: 0 all alike, 1 black.
    double edges = 1.0;         // The Y's brightness (on its own, not times the faces' level).
    double edge_width = 0.04;   // Of the centre-to-edge distance.
    double level = 0.55;        // The faces' brightness: below the edges, so the Y stands out.
    double colour_spread = 0.0; // Palette span over the faces; 0: one colour, shaded.
    int corners = 0;
};

struct SectorsParams {
    int mode = 0;  // Chase, alternate, fill, random.
    int count = 6; // Slices.
    int align = 0; // Centred on the corners, or on the flat sides.
    int clock = 1; // 16th.
    double rate = 1.0;
    double tail = 2.0; // Steps a slice takes to fade.
    double level = 0.9;
    double colour_spread = 1.0; // Palette span round the slices.
    int corners = 0;
};

struct InterferenceParams {
    double scale_m = 0.25; // The lattice's spacing.
    int clock = 0;         // Free.
    double rate = 0.15;    // Drift: lattice spacings per clock division.
    double contrast = 2.0;
    double kick_pump = 0.5; // Extra contrast on each kick, fading over half a beat.
    double level = 0.6;
    double colour_spread = 0.6;
    int corners = 0;
    int size_units = 1; // 0 metres, 1 per metre of the rig's reach (engine/shape.h).
};

// Pitch clock (bass): twelve pitch classes round the hexagon, the octave picks the ring.
struct PitchClockParams {
    int low_midi = 23;   // Octave 0 starts here (B0).
    int ring_order = 0;  // Which ring the lowest octave takes: inside, outside.
    double width = 0.04; // Half-width of the marker, in turns.
    int top_pitch = 0;   // Pitch class at the top corner (0 = C).
    int spokes = 1;      // Light the spoke within `width` of the note.
    double release_s = 0.08;
    int colours = 0;         // Pitch hue (as Bass bars), palette.
    double confidence = 0.5; // Doubtful notes dimmer: level times 1 - this * (1 - confidence).
    double level = 1.0;
    int trail = 0; // Earlier notes (EngineInputs::notes) as markers, each half the one after.
};

// Note arcs (bass): each note draws an arc round a hexagon ring from a corner, as long as the note
// is held, so gate ratio, length and slides read as arc length.
struct NoteArcsParams {
    int ring_mode = 0;               // Cycle, by slot, outer only.
    double arc_per_16th = 1.0 / 6.0; // Turns per 16th held (a sixth: one side).
    int direction = 2;               // Clockwise, anticlockwise, alternate per bar.
    double release_s = 0.06;
    double breathe = 0.3; // Swell of notes held over two 16ths (2 Hz).
    int history = 1;      // Past notes drawn (above 1 needs the note history input).
    int colours = 0;      // Pitch hue, palette.
    double confidence = 0.5;
    double level = 1.0;
};

// Spoke kick (kick): on each kick a light runs out along the spokes from their inner ends, easing
// past the corner and back, with a tail; optionally each ring flashes as it passes.
struct SpokeKickParams {
    int trigger = 5; // engine/shape.h kHitTriggerOptions: kick, else beat.
    int every = 1;
    double travel_beats = 0.5; // Inner end to corner.
    double overshoot = 0.1;    // Past the corner and back (engine/shape.h overshoot_ease).
    double tail = 0.35;        // Of the spoke's length.
    double hold_s = 0.04;      // Full level on the hit before the decay.
    double decay_beats = 0.75;
    int rings = 0;   // Off, flash as it passes.
    int colours = 0; // Palette, white.
    double level = 1.0;
};

// Corner sparks (hats): each hat lights a few seeded corners or spoke ends, short bursts that
// echo over the last few hats.
struct CornerSparksParams {
    int trigger = 4; // engine/shape.h kHitTriggerOptions: hat.
    int span = 3;    // Pixels along the strip either side of the site.
    int count = 2;   // Sites per event.
    int keep = 3;    // Events drawn (echoes).
    double decay_s = 0.08;
    int sites = 2; // Ring corners, spoke ends, both.
    double colour_spread = 1.0;
    double level = 0.8;
};

// Polar noise (ambient): a noise field in hex radius and angle, so it is seamless round the
// hexagon and flows in or out on a clock.
struct PolarNoiseParams {
    double rings_scale = 2.0; // Noise periods from the centre to the edge.
    double lobes = 3.0;       // Noise periods round the circle.
    int clock = 2;            // engine/space.h Clock: beat.
    double flow = 0.125;      // Radii a clock division; positive: outwards.
    int octaves = 2;
    double contrast = 1.5;
    double floor = 0.0;             // The darkest it goes.
    double brightness_colour = 0.3; // Palette shift with the residual's brightness (as Noise).
    double colour_spread = 0.8;
    double level = 0.5;
};

// Phrase fill (phrase scale): the rig fills unit by unit through each phrase (sides, rings,
// spokes or pixels), the newest bright, the rest held dim, and clears on the phrase line.
struct PhraseFillParams {
    int order = 0;            // By side, inner to outer, spokes then rings, random pixels.
    int steps = 32;           // Steps a phrase.
    double hold_level = 0.25; // Units lit earlier.
    double head_level = 1.0;  // The newest.
    double head_decay_beats = 1.0;
    double clear_beats = 0.5; // Fade to black over the phrase's last beats.
    double colour_spread = 1.0;
    double level = 0.8;
};

// Ring automaton (phrase scale): each hexagon ring is a row of cells running an elementary
// cellular automaton, one generation per step through the phrase, reseeded each phrase.
struct RingAutomatonParams {
    int rule = 90;           // Wolfram's rule number.
    int generations = 64;    // Generations a phrase.
    int seed_mode = 0;       // Corners, random, one cell.
    double density = 0.15;   // Random seeds: share of cells alive.
    int spokes = 0;          // Off, carry their corner's cell.
    double crossfade = 0.25; // Share of a step spent fading to the next generation.
    double colour_spread = 0.6;
    double level = 0.8;
};

// Arm notes (bass): the bassline drawn on the arms (strips tagged "arms", else every strip that is
// not a closed ring) as an instrument. Arms are taken in turn round the centre from the top,
// clockwise; a note picks its arm by pitch and lights it from the end nearer the centre outwards
// (by distance from the centre, so the wiring direction does not matter) as far as it is held,
// then fades with its decay. A slide cross-fades from the previous note's arm. "Each note in
// turn" moves on `step` arms a note whatever its pitch (a bassline on one pitch does not hold one
// arm); "Palette by pitch" keeps pitch in the colour instead.
struct ArmNotesParams {
    int arm_mode = 0;         // Pitch class, scale step, all arms, each note in turn.
    int step = 5;             // Each note in turn: arms moved on a note.
    int arms_per_note = 1;    // Arms a note lights, spread evenly round (not with all arms).
    int top_pitch = 0;        // Pitch class on the first arm (0 = C).
    double per_16th = 1.0;    // Share of the arm per 16th held: 1 reaches the gate ratio.
    double release = 1.0;     // Fade after the note: times its decay time constant.
    double slide_16ths = 1.0; // A slide's cross-fade, in 16ths.
    int trail = 0;            // Earlier notes (EngineInputs::notes) kept, dimmer by age.
    int colours = 0;          // Pitch hue, palette by arm, palette by pitch.
    double confidence = 0.5;  // Doubtful notes dimmer: level times 1 - this * (1 - confidence).
    double level = 1.0;
};

// An effect as data: its type (the variant's alternative) and parameters (engine/effect_spec.h
// makes the effect and describes the parameters).
enum class EffectType {
    plasma,
    shockwave,
    conveyor,
    sparkle,
    shimmer,
    build,
    drop_burst,
    chase,
    wave,
    strobe,
    stutter,
    noise,
    fire,
    bursts,
    spiral,
    bass_bars,
    hex_pulse,
    cube,
    sectors,
    interference,
    pitch_clock,
    note_arcs,
    spoke_kick,
    corner_sparks,
    polar_noise,
    phrase_fill,
    ring_automaton,
    arm_notes
};
using EffectParams =
    std::variant<PlasmaParams, ShockwaveParams, ConveyorParams, SparkleParams, ShimmerParams,
                 BuildParams, DropBurstParams, ChaseParams, WaveParams, StrobeParams, StutterParams,
                 NoiseParams, FireParams, BurstsParams, SpiralParams, BassBarsParams,
                 HexPulseParams, CubeParams, SectorsParams, InterferenceParams, PitchClockParams,
                 NoteArcsParams, SpokeKickParams, CornerSparksParams, PolarNoiseParams,
                 PhraseFillParams, RingAutomatonParams, ArmNotesParams>;
struct EffectSpec {
    EffectParams params;
    EffectType type() const { return static_cast<EffectType>(params.index()); }
};

std::unique_ptr<Effect> make_plasma(const PlasmaParams &params = {});
std::unique_ptr<Effect> make_shockwave(const ShockwaveParams &params = {});
std::unique_ptr<Effect> make_conveyor(const ConveyorParams &params = {});
std::unique_ptr<Effect> make_sparkle(const SparkleParams &params = {});
std::unique_ptr<Effect> make_shimmer(const ShimmerParams &params = {});
std::unique_ptr<Effect> make_build(const BuildParams &params = {});
std::unique_ptr<Effect> make_drop_burst(const DropBurstParams &params = {});
std::unique_ptr<Effect> make_chase(const ChaseParams &params = {});
std::unique_ptr<Effect> make_wave(const WaveParams &params = {});
std::unique_ptr<Effect> make_strobe(const StrobeParams &params = {});
std::unique_ptr<Effect> make_stutter(const StutterParams &params = {});
std::unique_ptr<Effect> make_noise(const NoiseParams &params = {});
std::unique_ptr<Effect> make_fire(const FireParams &params = {});
std::unique_ptr<Effect> make_bursts(const BurstsParams &params = {});
std::unique_ptr<Effect> make_spiral(const SpiralParams &params = {});
std::unique_ptr<Effect> make_bass_bars(const BassBarsParams &params = {});
std::unique_ptr<Effect> make_hex_pulse(const HexPulseParams &params = {});
std::unique_ptr<Effect> make_cube(const CubeParams &params = {});
std::unique_ptr<Effect> make_sectors(const SectorsParams &params = {});
std::unique_ptr<Effect> make_interference(const InterferenceParams &params = {});
std::unique_ptr<Effect> make_pitch_clock(const PitchClockParams &params = {});
std::unique_ptr<Effect> make_note_arcs(const NoteArcsParams &params = {});
std::unique_ptr<Effect> make_spoke_kick(const SpokeKickParams &params = {});
std::unique_ptr<Effect> make_corner_sparks(const CornerSparksParams &params = {});
std::unique_ptr<Effect> make_polar_noise(const PolarNoiseParams &params = {});
std::unique_ptr<Effect> make_phrase_fill(const PhraseFillParams &params = {});
std::unique_ptr<Effect> make_ring_automaton(const RingAutomatonParams &params = {});
std::unique_ptr<Effect> make_arm_notes(const ArmNotesParams &params = {});

// Effects are immutable once made, so copies of a scene (for the show thread) share them. `spec`
// describes `effect` for saving and editing; make_layer (engine/effect_spec.h) keeps them in step,
// and an edit of the spec remakes the effect.
struct Layer {
    std::shared_ptr<const Effect> effect;
    BlendMode blend = BlendMode::add;
    float opacity = 1.0f;
    bool enabled = true;
    EffectSpec spec;
    std::string group; // Group mask (SPEC 7.3): only strips with this tag; empty for all.

    // The effect with this frame's modulated settings (routes with ModTarget::setting on layer
    // `index`, values in route order): `effect` itself when none moves a setting.
    std::shared_ptr<const Effect> effect_for(const std::vector<ModRoute> &routes,
                                             const std::vector<double> &values, size_t index) const;
};

// Post-effects (engine/post.h): applied to a scene's frame after its layers, in order. Unlike
// effects they have memory (the frames before), held by the show renderer per scene.
enum class PostType { afterglow, radial_echo }; // Append only.
// Afterglow: every pixel keeps its brightest recent colour, fading over decay_beats.
struct AfterglowParams {
    double decay_beats = 1.0;
    double amount = 1.0; // How much of the glow is shown.
};
// Radial echo: the frame's colour by hex radius travels out (or in) and fades, shown under it.
struct RadialEchoParams {
    double speed = 1.0; // Reaches per beat; negative: inwards.
    double decay_beats = 1.0;
    double feed = 1.0; // How much of the scene enters the echo.
    double mix = 0.7;  // How much of the echo is shown.
};
struct PostSpec {
    std::variant<AfterglowParams, RadialEchoParams> params;
    bool enabled = true;
    PostType type() const { return static_cast<PostType>(params.index()); }
};

struct Scene {
    std::string name;
    std::vector<Layer> layers; // Bottom first.
    int palette = 0;           // Into the palette list.
    // The palettes this scene rotates through (PaletteRotation::scene_list): a phrase shift of k
    // takes palette_list[k mod size]; empty: `palette` only. Indices into the palette list.
    std::vector<int> palette_list;
    std::vector<std::string> sections; // Section labels this scene suits (automation, SPEC 7.6).
    std::vector<ModRoute> routes;      // Modulation (SPEC 7.4).
    std::vector<PostSpec> post;        // After the layers, in order (engine/post.h).
};

// Renders the layers bottom to top onto black, with the scene's modulation applied. memory: the
// routes' memory (one per route, resized to fit) for holding and smoothing; null renders each
// route's instantaneous value, a pure function of the inputs.
Frame render_scene(const Scene &scene, const Rig &rig, const EngineInputs &inputs,
                   const std::vector<Palette> &palettes, std::uint64_t seed,
                   std::vector<ModRouteState> *memory = nullptr);
// The same with an explicit palette instead of the scene's.
Frame render_scene(const Scene &scene, const Rig &rig, const EngineInputs &inputs,
                   const Palette &palette, std::uint64_t seed,
                   std::vector<ModRouteState> *memory = nullptr);

// Layer edits that keep each route on the same layer: removing a layer removes its routes and
// renumbers the rest; swapping two layers swaps their routes' indices.
void remove_layer(Scene &scene, size_t index);
void swap_layers(Scene &scene, size_t a, size_t b);

// The group masks the scenes' layers use that no strip of the rig carries, sorted, each once:
// those layers render nothing on this rig (a pack made for another rig).
std::vector<std::string> missing_groups(const std::vector<Scene> &scenes, const Rig &rig);

// Plasma (alpha), conveyor (add), shimmer (add), sparkle (add), shockwave (screen).
Scene default_scene();

// The default library: Groove and "Groove, staccato" (shorter conveyor segments, the second
// palette) for grooves, Drop (groove plus the burst), Ambient (intro, breakdown, outro), Build.
std::vector<Scene> default_scenes();

} // namespace psyight
