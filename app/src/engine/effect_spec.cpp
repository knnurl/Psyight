#include "engine/effect_spec.h"

#include "engine/shape.h"
#include "engine/space.h"

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace psyight {

namespace {

// One parameter of a params struct: a double or an int member.
template <typename P> struct Field {
    EffectParamInfo info;
    double P::*real = nullptr;
    int P::*whole = nullptr;
};

template <typename P> const std::vector<Field<P>> &fields();

// Sizes and speeds in metres or relative to the rig (engine/shape.h).
template <typename P> Field<P> size_units_field() {
    return {{"size_units", "Sizes", "", 0.0, 1.0, true,
             "Sizes and speeds in metres, or relative to the rig's reach (per metre of it)",
             kSizeUnitsOptions},
            nullptr,
            &P::size_units};
}

// Times in seconds or in beats (engine/shape.h).
template <typename P> Field<P> time_units_field() {
    return {{"time_units", "Times", "", 0.0, 1.0, true,
             "Times in seconds, or in beats (the same at 150 BPM, shorter when faster)",
             kTimeUnitsOptions},
            nullptr,
            &P::time_units};
}

template <> const std::vector<Field<PlasmaParams>> &fields<PlasmaParams>() {
    using P = PlasmaParams;
    static const std::vector<Field<P>> f = {
        {{"speed_hz", "Drift", "Hz", 0.0, 2.0, false, "Drift speed of the field"}, &P::speed_hz},
        {{"scale_m", "Scale", "m", 0.1, 10.0, false, "Spatial period"}, &P::scale_m},
        {{"groove_level", "Groove", "", 0.0, 1.0, false, "Level in grooves and drops"},
         &P::groove_level},
        {{"ambient_level", "Ambient", "", 0.0, 1.0, false,
          "Level in intros, breakdowns, builds and outros"},
         &P::ambient_level},
        size_units_field<P>(),
    };
    return f;
}

template <> const std::vector<Field<ShockwaveParams>> &fields<ShockwaveParams>() {
    using P = ShockwaveParams;
    static const std::vector<Field<P>> f = {
        {{"speed_m_per_s", "Speed", "m/s", 0.5, 30.0, false, "Ring speed"}, &P::speed_m_per_s},
        {{"width_m", "Width", "m", 0.02, 2.0, false, "Ring width"}, &P::width_m},
        {{"decay_s", "Decay", "s", 0.02, 2.0, false, "Brightness time constant"}, &P::decay_s},
        size_units_field<P>(),
        time_units_field<P>(),
        {{"hold_s", "Hold", "s", 0.0, 0.2, false, "Full brightness this long before the decay"},
         &P::hold_s},
    };
    return f;
}

template <> const std::vector<Field<ConveyorParams>> &fields<ConveyorParams>() {
    using P = ConveyorParams;
    static const std::vector<Field<P>> f = {
        {{"segment_pixels", "Segment", "px", 1.0, 100.0, true, "Segment length: one step per note"},
         nullptr,
         &P::segment_pixels},
        {{"period_segments", "Spacing", "", 2.0, 20.0, true, "Segments per lit one"},
         nullptr,
         &P::period_segments},
        {{"hue_per_semitone_deg", "Hue/semi", "deg", 0.0, 90.0, false, "Hue per semitone"},
         &P::hue_per_semitone_deg},
        {{"hue_offset_deg", "Hue base", "deg", 0.0, 360.0, false, "Hue of MIDI 0 (C-1)"},
         &P::hue_offset_deg},
        {{"release_s", "Release", "s", 0.0, 1.0, false, "Fade after the note ends"}, &P::release_s},
        {{"segment_units", "Segments", "", 0.0, 1.0, true,
          "Segment length in pixels, or as a share of the longest strip (one length on every "
          "strip)",
          "Pixels|Share of the longest strip"},
         nullptr,
         &P::segment_units},
        {{"segment_share", "Share", "", 0.01, 0.5, false,
          "Segment length as a share of the longest strip"},
         &P::segment_share},
    };
    return f;
}

template <> const std::vector<Field<SparkleParams>> &fields<SparkleParams>() {
    using P = SparkleParams;
    static const std::vector<Field<P>> f = {
        {{"density", "Density", "", 0.0, 0.2, false, "Share of pixels lit per hat"}, &P::density},
        {{"decay_s", "Decay", "s", 0.01, 1.0, false, "Sparkle time constant"}, &P::decay_s},
    };
    return f;
}

template <> const std::vector<Field<ShimmerParams>> &fields<ShimmerParams>() {
    using P = ShimmerParams;
    static const std::vector<Field<P>> f = {
        {{"level", "Level", "", 0.0, 1.0, false, "Shimmer level"}, &P::level},
        {{"rate_hz", "Rate", "Hz", 0.0, 20.0, false, "Twinkle rate of each pixel"}, &P::rate_hz},
        {{"density", "Density", "", 0.0, 0.2, false, "Share of pixels that shimmer"}, &P::density},
        {{"fade_s", "Fade in", "s", 0.0, 0.5, false, "Fade-in time constant after a note ends"},
         &P::fade_s},
    };
    return f;
}

template <> const std::vector<Field<BuildParams>> &fields<BuildParams>() {
    using P = BuildParams;
    static const std::vector<Field<P>> f = {
        {{"wavelength_m", "Spacing", "m", 0.05, 5.0, false, "Ring spacing"}, &P::wavelength_m},
        {{"start_speed_hz", "Speed", "Hz", 0.0, 5.0, false, "Rings per second at the build start"},
         &P::start_speed_hz},
        {{"speed_ramp", "Ramp", "x", 0.0, 10.0, false, "Extra speed at the end, as a multiple"},
         &P::speed_ramp},
        {{"start_level", "Start", "", 0.0, 1.0, false, "Level at the build start"},
         &P::start_level},
        {{"end_level", "End", "", 0.0, 1.0, false, "Level at the build end"}, &P::end_level},
        size_units_field<P>(),
    };
    return f;
}

template <> const std::vector<Field<DropBurstParams>> &fields<DropBurstParams>() {
    using P = DropBurstParams;
    static const std::vector<Field<P>> f = {
        {{"speed_m_per_s", "Speed", "m/s", 0.5, 30.0, false, "Burst speed"}, &P::speed_m_per_s},
        {{"decay_s", "Decay", "s", 0.05, 3.0, false, "Burst time constant"}, &P::decay_s},
        {{"duration_s", "Duration", "s", 0.1, 5.0, false, "Burst duration after the drop starts"},
         &P::duration_s},
        size_units_field<P>(),
        time_units_field<P>(),
        {{"hold_s", "Hold", "s", 0.0, 0.2, false, "Full brightness this long before the decay"},
         &P::hold_s},
        {{"colour", "Colour", "", 0.0, 1.0, true, "White, or the palette's first colour",
          "White|Palette"},
         nullptr,
         &P::colour},
    };
    return f;
}

// The mapping, wings and clock settings shared by the pattern effects.
template <typename P> Field<P> mapping_field() {
    return {{"mapping", "Mapping", "", 0.0, kMappingCount - 1.0, true,
             "How pixels map to the pattern: along each strip, across the rig, from its centre, "
             "by strip, at random, by hexagon ring (each hexagon about the centre at once), "
             "round the centre, or along each strip in lengths of the longest (one speed and "
             "size on every strip)",
             kMappingOptions},
            nullptr,
            &P::mapping};
}

template <typename P> Field<P> wings_field() {
    return {{"wings", "Wings", "", 1.0, 4.0, true, "Mirrored copies of the pattern"},
            nullptr,
            &P::wings};
}

template <typename P> Field<P> clock_field() {
    return {{"clock", "Clock", "", 0.0, kClockCount - 1.0, true,
             "What drives the motion: free (rate in Hz), or locked to the 16th, beat, bar, "
             "phrase, bass note or kick",
             kClockOptions},
            nullptr,
            &P::clock};
}

template <> const std::vector<Field<ChaseParams>> &fields<ChaseParams>() {
    using P = ChaseParams;
    static const std::vector<Field<P>> f = {
        mapping_field<P>(),
        wings_field<P>(),
        clock_field<P>(),
        {{"rate", "Rate", "x", 0.0, 8.0, false, "Passes per clock division (Hz when free)"},
         &P::rate},
        {{"count", "Comets", "", 1.0, 16.0, true, "Comets, evenly spaced"}, nullptr, &P::count},
        {{"tail", "Tail", "", 0.01, 1.0, false, "Tail length, as a share of the mapping"},
         &P::tail},
        {{"bounce", "Motion", "", 0.0, 1.0, true, "Loop round, or bounce there and back",
          "Loop|Bounce"},
         nullptr,
         &P::bounce},
        {{"level", "Level", "", 0.0, 1.0, false, "Comet brightness"}, &P::level},
    };
    return f;
}

template <> const std::vector<Field<WaveParams>> &fields<WaveParams>() {
    using P = WaveParams;
    static const std::vector<Field<P>> f = {
        mapping_field<P>(),
        wings_field<P>(),
        clock_field<P>(),
        {{"rate", "Rate", "x", -8.0, 8.0, false,
          "Cycles per clock division (Hz when free); negative runs the other way"},
         &P::rate},
        {{"shape", "Shape", "", 0.0, 4.0, true, "Waveform", "Sine|Triangle|Ramp|Square|Bump"},
         nullptr,
         &P::shape},
        {{"spread", "Spread", "", 0.0, 16.0, false, "Cycles across the mapping"}, &P::spread},
        {{"width", "Width", "", 0.01, 1.0, false, "Square duty, or bump width"}, &P::width},
        {{"level", "Level", "", 0.0, 1.0, false, "Wave brightness"}, &P::level},
        {{"colour_spread", "Colours", "", 0.0, 2.0, false, "Palette span across the mapping"},
         &P::colour_spread},
        {{"turn_offset", "Turn offset", "", -4.0, 4.0, false,
          "Cycles added per turn round the centre, each strip by where it lies: strips round the "
          "piece pulse in turn"},
         &P::turn_offset},
        {{"radial_from", "Radial from", "", 0.0, 1.0, true,
          "With the radial mapping: from the rig's centre, or from each strip's own centre",
          "Rig centre|Each strip's centre"},
         nullptr,
         &P::radial_from},
    };
    return f;
}

template <> const std::vector<Field<StrobeParams>> &fields<StrobeParams>() {
    using P = StrobeParams;
    static const std::vector<Field<P>> f = {
        {{"trigger", "Trigger", "", 0.0, 4.0, true, "What fires the flashes",
          "Drop|Build end|Kick|Beat|Bar"},
         nullptr,
         &P::trigger},
        {{"flashes", "Flashes", "", 1.0, 8.0, true, "Flashes on successive 16ths"},
         nullptr,
         &P::flashes},
        {{"every", "Every", "", 1.0, 16.0, true, "Kicks, beats or bars: every nth"},
         nullptr,
         &P::every},
        {{"decay_s", "Decay", "s", 0.01, 0.5, false, "Flash time constant"}, &P::decay_s},
        {{"level", "Level", "", 0.0, 1.0, false, "Flash brightness"}, &P::level},
        {{"colour", "Colour", "", 0.0, 1.0, true, "White, or the palette", "White|Palette"},
         nullptr,
         &P::colour},
    };
    return f;
}

template <> const std::vector<Field<StutterParams>> &fields<StutterParams>() {
    using P = StutterParams;
    static const std::vector<Field<P>> f = {
        {{"mode", "Mode", "", 0.0, 5.0, true,
          "Open and close on the grid, with the bassline's gate, duck after each kick, or go dark "
          "before the drop (at the end of the build section, of a run of builds taken as one, or "
          "over the labelled or detected pre-drop, else as joined builds)",
          "Grid|Bass gate|Kick duck|Pre-drop gap|Pre-drop gap, joined builds|Pre-drop gap, "
          "detected"},
         nullptr,
         &P::mode},
        {{"division", "Grid", "", 0.0, 2.0, true, "Grid division", "16th|8th|Beat"},
         nullptr,
         &P::division},
        {{"duty", "Duty", "", 0.05, 1.0, false,
          "Grid: share of each division open; kick duck: share of a beat to reopen"},
         &P::duty},
        {{"depth", "Depth", "", 0.0, 1.0, false, "How far the gate closes"}, &P::depth},
        {{"release_s", "Release", "s", 0.0, 0.2, false, "Closing fade"}, &P::release_s},
        {{"gap_beats", "Gap", "beats", 0.25, 8.0, false,
          "Pre-drop gap: dark for the build's last beats"},
         &P::gap_beats},
    };
    return f;
}

template <> const std::vector<Field<NoiseParams>> &fields<NoiseParams>() {
    using P = NoiseParams;
    static const std::vector<Field<P>> f = {
        {{"scale_m", "Scale", "m", 0.05, 10.0, false, "Size of the noise features"}, &P::scale_m},
        {{"speed_hz", "Speed", "Hz", 0.0, 2.0, false, "How fast the field evolves"}, &P::speed_hz},
        {{"octaves", "Detail", "", 1.0, 4.0, true, "Octaves of finer noise"}, nullptr, &P::octaves},
        {{"contrast", "Contrast", "x", 0.5, 4.0, false, "Contrast of the field"}, &P::contrast},
        {{"level", "Level", "", 0.0, 1.0, false, "Field brightness"}, &P::level},
        {{"colour_spread", "Colours", "", 0.0, 2.0, false, "Palette span over the field"},
         &P::colour_spread},
        {{"brightness_colour", "Timbre", "", 0.0, 1.0, false,
          "Palette shift with the residual's brightness (spectral centroid)"},
         &P::brightness_colour},
        size_units_field<P>(),
    };
    return f;
}

template <> const std::vector<Field<FireParams>> &fields<FireParams>() {
    using P = FireParams;
    static const std::vector<Field<P>> f = {
        mapping_field<P>(),
        {{"height", "Height", "", 0.0, 1.0, false, "Share of the mapping the flames reach"},
         &P::height},
        {{"riser_boost", "Riser", "", 0.0, 2.0, false,
          "Extra height at the top of a build's riser"},
         &P::riser_boost},
        {{"speed_m_per_s", "Rise", "m/s", 0.0, 5.0, false, "How fast the flicker rises"},
         &P::speed_m_per_s},
        {{"scale_m", "Scale", "m", 0.02, 2.0, false, "Size of the flicker"}, &P::scale_m},
        {{"flicker", "Flicker", "", 0.0, 1.0, false, "How much the flames flicker"}, &P::flicker},
        {{"level", "Level", "", 0.0, 1.0, false, "Flame brightness"}, &P::level},
        {{"colours", "Colours", "", 0.0, 1.0, true, "Fire colours, or the palette", "Fire|Palette"},
         nullptr,
         &P::colours},
        size_units_field<P>(),
    };
    return f;
}

template <> const std::vector<Field<BurstsParams>> &fields<BurstsParams>() {
    using P = BurstsParams;
    static const std::vector<Field<P>> f = {
        {{"trigger", "Trigger", "", 0.0, 4.0, true, "What sets off a burst",
          "Kick|Hat|Beat|Bar|Bass note"},
         nullptr,
         &P::trigger},
        {{"every", "Every", "", 1.0, 16.0, true, "Every nth trigger"}, nullptr, &P::every},
        {{"keep", "Overlap", "", 1.0, 6.0, true, "Bursts alive at once (grid triggers and kicks)"},
         nullptr,
         &P::keep},
        {{"speed_m_per_s", "Speed", "m/s", 0.2, 20.0, false, "Ring speed"}, &P::speed_m_per_s},
        {{"width_m", "Width", "m", 0.02, 1.0, false, "Ring width"}, &P::width_m},
        {{"decay_s", "Decay", "s", 0.05, 3.0, false, "Burst time constant"}, &P::decay_s},
        {{"sparks", "Sparks", "", 0.0, 0.95, false, "Break the rings into sparks"}, &P::sparks},
        {{"level", "Level", "", 0.0, 1.0, false, "Burst brightness"}, &P::level},
        size_units_field<P>(),
        time_units_field<P>(),
        {{"hold_s", "Hold", "s", 0.0, 0.2, false, "Full brightness this long before the decay"},
         &P::hold_s},
    };
    return f;
}

template <> const std::vector<Field<SpiralParams>> &fields<SpiralParams>() {
    using P = SpiralParams;
    static const std::vector<Field<P>> f = {
        {{"arms", "Arms", "", 1.0, 12.0, true, "Spiral arms"}, nullptr, &P::arms},
        {{"twist", "Twist", "", -4.0, 4.0, false, "Turns across the radius"}, &P::twist},
        clock_field<P>(),
        {{"rate", "Rate", "x", -4.0, 4.0, false, "Turns per clock division (Hz when free)"},
         &P::rate},
        {{"width", "Width", "", 0.02, 1.0, false, "Arm width, as a share of the gap"}, &P::width},
        {{"level", "Level", "", 0.0, 1.0, false, "Spiral brightness"}, &P::level},
        {{"colour_spread", "Colours", "", 0.0, 2.0, false, "Palette span from centre to edge"},
         &P::colour_spread},
    };
    return f;
}

template <> const std::vector<Field<BassBarsParams>> &fields<BassBarsParams>() {
    using P = BassBarsParams;
    static const std::vector<Field<P>> f = {
        mapping_field<P>(),
        {{"low_midi", "Low", "MIDI", 12.0, 72.0, true, "The pitch at the start of the mapping"},
         nullptr,
         &P::low_midi},
        {{"high_midi", "High", "MIDI", 13.0, 84.0, true, "The pitch at the end of the mapping"},
         nullptr,
         &P::high_midi},
        {{"mode", "Mode", "", 0.0, 1.0, true, "A marker at the pitch, or a bar up to it",
          "Marker|Bar"},
         nullptr,
         &P::mode},
        {{"width", "Width", "", 0.01, 0.5, false, "Marker width, as a share of the mapping"},
         &P::width},
        {{"release_s", "Release", "s", 0.0, 1.0, false, "Fade after the note ends"}, &P::release_s},
        {{"level", "Level", "", 0.0, 1.0, false, "Brightness"}, &P::level},
        {{"colours", "Colours", "", 0.0, 1.0, true, "Hue from pitch, or the palette",
          "Pitch|Palette"},
         nullptr,
         &P::colours},
        {{"wrap", "Wrap", "", 0.0, 1.0, true,
          "The pitch along the mapping, or its pitch class only, one octave round (for Around)",
          "Off|Octave"},
         nullptr,
         &P::wrap},
    };
    return f;
}

// Which way the rig's hexagon points, for the hexagon effects.
template <typename P> Field<P> corners_field() {
    return {{"corners", "Corners", "", 0.0, 2.0, true,
             "Which way the hexagon's corners point: from the rig's shape (taller than wide: up "
             "and down), up and down, or sideways",
             kHexCornerOptions},
            nullptr,
            &P::corners};
}

template <> const std::vector<Field<HexPulseParams>> &fields<HexPulseParams>() {
    using P = HexPulseParams;
    static const std::vector<Field<P>> f = {
        {{"trigger", "Trigger", "", 0.0, 4.0, true, "What sends a hexagon out",
          "Kick|Beat|Bar|Bass note|Hat"},
         nullptr,
         &P::trigger},
        {{"every", "Every", "", 1.0, 16.0, true, "Every nth trigger"}, nullptr, &P::every},
        {{"direction", "Direction", "", 0.0, 1.0, true, "Out from the centre, or in from the edge",
          "Out|In"},
         nullptr,
         &P::direction},
        {{"travel_beats", "Travel", "beats", 0.125, 8.0, false,
          "Beats a hexagon takes from the centre to the edge"},
         &P::travel_beats},
        {{"width", "Width", "", 0.02, 0.5, false, "Width, as a share of centre to edge"},
         &P::width},
        {{"decay_s", "Decay", "s", 0.05, 3.0, false, "Pulse time constant"}, &P::decay_s},
        {{"keep", "Overlap", "", 1.0, 6.0, true, "Pulses alive at once (grid triggers and kicks)"},
         nullptr,
         &P::keep},
        {{"level", "Level", "", 0.0, 1.0, false, "Pulse brightness"}, &P::level},
        {{"colours", "Colours", "", 0.0, 1.0, true,
          "A palette step per pulse, or the palette from centre to edge", "Per pulse|By ring"},
         nullptr,
         &P::colours},
        corners_field<P>(),
        time_units_field<P>(),
        {{"start", "Start", "", 0.0, 1.0, true,
          "Where a hexagon starts: the centre, or the rig's innermost pixels (lit on the hit)",
          "Centre|First pixels"},
         nullptr,
         &P::start},
        {{"hold_s", "Hold", "s", 0.0, 0.2, false, "Full brightness this long before the decay"},
         &P::hold_s},
    };
    return f;
}

template <> const std::vector<Field<CubeParams>> &fields<CubeParams>() {
    using P = CubeParams;
    static const std::vector<Field<P>> f = {
        {{"flip", "Flip", "", 0.0, 4.0, true,
          "When the cube flips between seen from above and from below",
          "Beat|Bar|2 bars|Phrase|Kick"},
         nullptr,
         &P::flip},
        {{"fade_s", "Fade", "s", 0.0, 1.0, false, "Crossfade at a flip"}, &P::fade_s},
        {{"shade", "Shade", "", 0.0, 1.0, false,
          "How much darker the side faces are (1: the darkest black)"},
         &P::shade},
        {{"edges", "Edges", "", 0.0, 1.0, false, "Brightness of the Y of edges"}, &P::edges},
        {{"edge_width", "Edge width", "", 0.0, 0.2, false,
          "Width of the edges, as a share of centre to edge"},
         &P::edge_width},
        {{"level", "Level", "", 0.0, 1.0, false, "Face brightness"}, &P::level},
        {{"colour_spread", "Colours", "", 0.0, 1.0, false,
          "Palette span over the faces (0: one colour, shaded)"},
         &P::colour_spread},
        corners_field<P>(),
    };
    return f;
}

template <> const std::vector<Field<SectorsParams>> &fields<SectorsParams>() {
    using P = SectorsParams;
    static const std::vector<Field<P>> f = {
        {{"mode", "Mode", "", 0.0, 3.0, true,
          "A chase round, alternating halves, a fill round, or a seeded slice each step",
          "Chase|Alternate|Fill|Random"},
         nullptr,
         &P::mode},
        {{"count", "Slices", "", 3.0, 12.0, true, "Slices round the centre"}, nullptr, &P::count},
        {{"align", "Align", "", 0.0, 1.0, true,
          "Slices centred on the corners, or on the flat sides", "Corners|Sides"},
         nullptr,
         &P::align},
        clock_field<P>(),
        {{"rate", "Rate", "x", 0.0, 4.0, false, "Steps per clock division (Hz when free)"},
         &P::rate},
        {{"tail", "Tail", "steps", 0.5, 12.0, false, "Steps a slice takes to fade"}, &P::tail},
        {{"level", "Level", "", 0.0, 1.0, false, "Slice brightness"}, &P::level},
        {{"colour_spread", "Colours", "", 0.0, 2.0, false, "Palette span round the slices"},
         &P::colour_spread},
        corners_field<P>(),
    };
    return f;
}

template <> const std::vector<Field<InterferenceParams>> &fields<InterferenceParams>() {
    using P = InterferenceParams;
    static const std::vector<Field<P>> f = {
        {{"scale_m", "Scale", "m", 0.03, 3.0, false, "Spacing of the lattice"}, &P::scale_m},
        clock_field<P>(),
        {{"rate", "Rate", "x", -4.0, 4.0, false,
          "Lattice spacings it slides per clock division (Hz when free)"},
         &P::rate},
        {{"contrast", "Contrast", "x", 0.5, 6.0, false, "Contrast of the lattice"}, &P::contrast},
        {{"kick_pump", "Kick", "", 0.0, 2.0, false,
          "Extra contrast on each kick, fading over half a beat"},
         &P::kick_pump},
        {{"level", "Level", "", 0.0, 1.0, false, "Brightness"}, &P::level},
        {{"colour_spread", "Colours", "", 0.0, 2.0, false, "Palette span over the lattice"},
         &P::colour_spread},
        corners_field<P>(),
        size_units_field<P>(),
    };
    return f;
}

template <> const std::vector<Field<PitchClockParams>> &fields<PitchClockParams>() {
    using P = PitchClockParams;
    static const std::vector<Field<P>> f = {
        {{"low_midi", "Lowest", "MIDI", 0.0, 96.0, true, "Where the lowest octave starts"},
         nullptr,
         &P::low_midi},
        {{"ring_order", "Low notes", "", 0.0, 1.0, true, "Which ring the lowest octave takes",
          "Inside|Outside"},
         nullptr,
         &P::ring_order},
        {{"width", "Width", "turns", 0.01, 0.25, false, "Half-width of the marker"}, &P::width},
        {{"top_pitch", "At the top", "", 0.0, 11.0, true,
          "The pitch class at the top corner (0 = C, 11 = B)"},
         nullptr,
         &P::top_pitch},
        {{"spokes", "Spokes", "", 0.0, 1.0, true, "Light the spoke nearest the note", "Off|On"},
         nullptr,
         &P::spokes},
        {{"release_s", "Release", "s", 0.0, 1.0, false, "Fade after the note ends"}, &P::release_s},
        {{"colours", "Colour", "", 0.0, 1.0, true, "Hue from pitch, or the palette round the clock",
          "Pitch hue|Palette"},
         nullptr,
         &P::colours},
        {{"confidence", "Doubt", "", 0.0, 1.0, false,
          "How much a note the bass tracker doubts is dimmed"},
         &P::confidence},
        {{"level", "Level", "", 0.0, 1.0, false, "Brightness"}, &P::level},
        {{"trail", "Trail", "", 0.0, 7.0, true, "Earlier notes shown, each at half the level"},
         nullptr,
         &P::trail},
    };
    return f;
}

template <> const std::vector<Field<ArmNotesParams>> &fields<ArmNotesParams>() {
    using P = ArmNotesParams;
    static const std::vector<Field<P>> f = {
        {{"arm_mode", "Arms", "", 0.0, 3.0, true,
          "Which arm a note lights: by pitch class (modulo the arms), by its rank among the "
          "recent notes' pitches spread round the arms, every arm, or the next arm on each note "
          "whatever its pitch",
          "Pitch class|Scale step|All arms|Each note in turn"},
         nullptr,
         &P::arm_mode},
        {{"step", "Step", "arms", 1.0, 11.0, true,
          "Each note in turn: how many arms on the next note lands (1 crawls round, 5 jumps "
          "across)"},
         nullptr,
         &P::step},
        {{"arms_per_note", "Arms a note", "", 1.0, 6.0, true,
          "Arms each note lights, spread evenly round the piece"},
         nullptr,
         &P::arms_per_note},
        {{"top_pitch", "First arm", "", 0.0, 11.0, true,
          "Pitch class on the first arm round from the top (0 = C)"},
         nullptr,
         &P::top_pitch},
        {{"per_16th", "Reach", "", 0.05, 2.0, false,
          "Share of the arm lit per 16th the note is held: 1 reaches its gate ratio"},
         &P::per_16th},
        {{"release", "Release", "x", 0.1, 8.0, false,
          "Fade after the note ends, in multiples of its decay time"},
         &P::release},
        {{"slide_16ths", "Slide", "16ths", 0.25, 4.0, false,
          "How long a slide takes to cross from the previous note's arm"},
         &P::slide_16ths},
        {{"trail", "Trail", "", 0.0, 7.0, true, "Earlier notes kept on their arms, dimmer by age"},
         nullptr,
         &P::trail},
        {{"colours", "Colour", "", 0.0, 2.0, true,
          "Hue from pitch, a palette step per arm, or the palette by pitch class",
          "Pitch hue|Palette|Palette by pitch"},
         nullptr,
         &P::colours},
        {{"confidence", "Doubt", "", 0.0, 1.0, false,
          "How much a note the bass tracker doubts is dimmed"},
         &P::confidence},
        {{"level", "Level", "", 0.0, 1.0, false, "Brightness"}, &P::level},
    };
    return f;
}

template <> const std::vector<Field<NoteArcsParams>> &fields<NoteArcsParams>() {
    using P = NoteArcsParams;
    static const std::vector<Field<P>> f = {
        {{"ring_mode", "Rings", "", 0.0, 2.0, true,
          "Which ring a note draws on: the next each note, by its 16th in the beat, or the outer",
          "Cycle|By slot|Outer only"},
         nullptr,
         &P::ring_mode},
        {{"arc_per_16th", "Length", "turns", 0.02, 0.5, false,
          "Arc drawn per 16th the note is held (a sixth: one side)"},
         &P::arc_per_16th},
        {{"direction", "Direction", "", 0.0, 2.0, true, "Which way the arcs run",
          "Clockwise|Anticlockwise|Alternate per bar"},
         nullptr,
         &P::direction},
        {{"release_s", "Release", "s", 0.0, 1.0, false, "Fade after the note ends"}, &P::release_s},
        {{"breathe", "Long notes", "", 0.0, 1.0, false,
          "Depth of a 2 Hz swell once a note has run two 16ths"},
         &P::breathe},
        {{"history", "Notes shown", "", 1.0, 8.0, true, "Past notes drawn, each on its own ring"},
         nullptr,
         &P::history},
        {{"colours", "Colour", "", 0.0, 1.0, true, "Hue from pitch, or a palette step per corner",
          "Pitch hue|Palette"},
         nullptr,
         &P::colours},
        {{"confidence", "Doubt", "", 0.0, 1.0, false,
          "How much a note the bass tracker doubts is dimmed"},
         &P::confidence},
        {{"level", "Level", "", 0.0, 1.0, false, "Brightness"}, &P::level},
    };
    return f;
}

template <> const std::vector<Field<SpokeKickParams>> &fields<SpokeKickParams>() {
    using P = SpokeKickParams;
    static const std::vector<Field<P>> f = {
        {{"trigger", "Trigger", "", 0.0, kHitTriggerCount - 1.0, true,
          "What sends the light out: the kick, or the beat when the kick detector misses one",
          kHitTriggerOptions},
         nullptr,
         &P::trigger},
        {{"every", "Every", "", 1.0, 16.0, true, "Every nth trigger"}, nullptr, &P::every},
        {{"travel_beats", "Travel", "beats", 0.125, 4.0, false,
          "Beats the light takes from a spoke's inner end to its corner"},
         &P::travel_beats},
        {{"overshoot", "Overshoot", "", 0.0, 0.3, false, "How far it runs past and settles back"},
         &P::overshoot},
        {{"tail", "Tail", "", 0.05, 1.0, false, "Tail length, as a share of the spoke"}, &P::tail},
        {{"hold_s", "Hold", "s", 0.0, 0.2, false, "Full brightness on the hit before the decay"},
         &P::hold_s},
        {{"decay_beats", "Decay", "beats", 0.1, 4.0, false, "Brightness time constant"},
         &P::decay_beats},
        {{"rings", "Rings", "", 0.0, 1.0, true, "Flash each ring as the light passes it",
          "Off|Flash as it passes"},
         nullptr,
         &P::rings},
        {{"colours", "Colour", "", 0.0, 1.0, true, "A palette step per hit, or white",
          "Palette|White"},
         nullptr,
         &P::colours},
        {{"level", "Level", "", 0.0, 1.0, false, "Brightness"}, &P::level},
    };
    return f;
}

template <> const std::vector<Field<CornerSparksParams>> &fields<CornerSparksParams>() {
    using P = CornerSparksParams;
    static const std::vector<Field<P>> f = {
        {{"trigger", "Trigger", "", 0.0, kHitTriggerCount - 1.0, true, "What lights the sparks",
          kHitTriggerOptions},
         nullptr,
         &P::trigger},
        {{"span", "Size", "px", 1.0, 8.0, true, "Pixels lit either side of a site"},
         nullptr,
         &P::span},
        {{"count", "Corners", "", 1.0, 6.0, true, "Sites lit per event"}, nullptr, &P::count},
        {{"keep", "Echoes", "", 1.0, 4.0, true, "Recent events drawn, fading"}, nullptr, &P::keep},
        {{"decay_s", "Decay", "s", 0.02, 0.5, false, "Spark time constant"}, &P::decay_s},
        {{"sites", "Where", "", 0.0, 2.0, true, "Where sparks may land",
          "Ring corners|Spoke ends|Both"},
         nullptr,
         &P::sites},
        {{"colour_spread", "Colours", "", 0.0, 2.0, false, "Palette span over the sites"},
         &P::colour_spread},
        {{"level", "Level", "", 0.0, 1.0, false, "Brightness"}, &P::level},
    };
    return f;
}

template <> const std::vector<Field<PolarNoiseParams>> &fields<PolarNoiseParams>() {
    using P = PolarNoiseParams;
    static const std::vector<Field<P>> f = {
        {{"rings_scale", "Rings", "", 0.25, 8.0, false,
          "Noise periods from the centre to the edge"},
         &P::rings_scale},
        {{"lobes", "Lobes", "", 1.0, 12.0, false, "Noise periods round the circle"}, &P::lobes},
        clock_field<P>(),
        {{"flow", "Flow", "", -2.0, 2.0, false,
          "Radii the field flows per clock division (Hz when free); negative: inwards"},
         &P::flow},
        {{"octaves", "Detail", "", 1.0, 4.0, true, "Octaves of finer noise"}, nullptr, &P::octaves},
        {{"contrast", "Contrast", "x", 0.5, 4.0, false, "Contrast of the field"}, &P::contrast},
        {{"floor", "Floor", "", 0.0, 0.5, false, "The darkest the field goes"}, &P::floor},
        {{"brightness_colour", "Timbre", "", 0.0, 1.0, false,
          "Palette shift with the residual's brightness (spectral centroid)"},
         &P::brightness_colour},
        {{"colour_spread", "Colours", "", 0.0, 2.0, false, "Palette span over the field"},
         &P::colour_spread},
        {{"level", "Level", "", 0.0, 1.0, false, "Field brightness"}, &P::level},
    };
    return f;
}

template <> const std::vector<Field<PhraseFillParams>> &fields<PhraseFillParams>() {
    using P = PhraseFillParams;
    static const std::vector<Field<P>> f = {
        {{"order", "Order", "", 0.0, 3.0, true, "What fills, in which order",
          "By side|Inner to outer|Spokes, then rings|Random pixels"},
         nullptr,
         &P::order},
        {{"steps", "Steps", "", 4.0, 128.0, true, "Steps the fill takes a phrase"},
         nullptr,
         &P::steps},
        {{"hold_level", "Held", "", 0.0, 1.0, false, "Brightness of what is already filled"},
         &P::hold_level},
        {{"head_level", "Newest", "", 0.0, 1.0, false, "Brightness of what was just filled"},
         &P::head_level},
        {{"head_decay_beats", "Newest fades", "beats", 0.1, 4.0, false,
          "How long the newest takes to fade to the held level"},
         &P::head_decay_beats},
        {{"clear_beats", "Clear", "beats", 0.0, 4.0, false,
          "Fade to black over the phrase's last beats"},
         &P::clear_beats},
        {{"colour_spread", "Colours", "", 0.0, 2.0, false, "Palette span along the fill"},
         &P::colour_spread},
        {{"level", "Level", "", 0.0, 1.0, false, "Brightness"}, &P::level},
    };
    return f;
}

template <> const std::vector<Field<RingAutomatonParams>> &fields<RingAutomatonParams>() {
    using P = RingAutomatonParams;
    static const std::vector<Field<P>> f = {
        {{"rule", "Rule", "", 0.0, 255.0, true,
          "The cellular automaton's rule (Wolfram's number: 90, 150, 30...)"},
         nullptr,
         &P::rule},
        {{"generations", "Steps a phrase", "", 8.0, 256.0, true, "Generations each phrase"},
         nullptr,
         &P::generations},
        {{"seed_mode", "Seed", "", 0.0, 2.0, true, "The cells alive at the phrase's start",
          "Corners|Random|One cell"},
         nullptr,
         &P::seed_mode},
        {{"density", "Density", "", 0.02, 0.5, false, "Random seed: share of cells alive"},
         &P::density},
        {{"spokes", "Spokes", "", 0.0, 1.0, true,
          "Spokes dark, or each showing the cell at its corner", "Off|Carry their corner's cell"},
         nullptr,
         &P::spokes},
        {{"crossfade", "Crossfade", "", 0.0, 1.0, false,
          "Share of a step spent fading into the next generation"},
         &P::crossfade},
        {{"colour_spread", "Colours", "", 0.0, 2.0, false, "Palette span over the rings"},
         &P::colour_spread},
        {{"level", "Level", "", 0.0, 1.0, false, "Brightness"}, &P::level},
    };
    return f;
}

} // namespace

BlendMode default_blend(EffectType type) {
    return type == EffectType::stutter ? BlendMode::multiply : BlendMode::add;
}

std::string effect_option_name(const EffectParamInfo &info, int value) {
    if (info.options == nullptr || value < 0) {
        return {};
    }
    const std::string all = info.options;
    size_t from = 0;
    for (int k = 0; k < value; ++k) {
        from = all.find('|', from);
        if (from == std::string::npos) {
            return {};
        }
        ++from;
    }
    const size_t to = all.find('|', from);
    return all.substr(from, to == std::string::npos ? std::string::npos : to - from);
}

EffectSpec default_spec(EffectType type) {
    switch (type) {
    case EffectType::plasma:
        return {PlasmaParams{}};
    case EffectType::shockwave:
        return {ShockwaveParams{}};
    case EffectType::conveyor:
        return {ConveyorParams{}};
    case EffectType::sparkle:
        return {SparkleParams{}};
    case EffectType::shimmer:
        return {ShimmerParams{}};
    case EffectType::build:
        return {BuildParams{}};
    case EffectType::drop_burst:
        return {DropBurstParams{}};
    case EffectType::chase:
        return {ChaseParams{}};
    case EffectType::wave:
        return {WaveParams{}};
    case EffectType::strobe:
        return {StrobeParams{}};
    case EffectType::stutter:
        return {StutterParams{}};
    case EffectType::noise:
        return {NoiseParams{}};
    case EffectType::fire:
        return {FireParams{}};
    case EffectType::bursts:
        return {BurstsParams{}};
    case EffectType::spiral:
        return {SpiralParams{}};
    case EffectType::bass_bars:
        return {BassBarsParams{}};
    case EffectType::hex_pulse:
        return {HexPulseParams{}};
    case EffectType::cube:
        return {CubeParams{}};
    case EffectType::sectors:
        return {SectorsParams{}};
    case EffectType::interference:
        return {InterferenceParams{}};
    case EffectType::pitch_clock:
        return {PitchClockParams{}};
    case EffectType::note_arcs:
        return {NoteArcsParams{}};
    case EffectType::spoke_kick:
        return {SpokeKickParams{}};
    case EffectType::corner_sparks:
        return {CornerSparksParams{}};
    case EffectType::polar_noise:
        return {PolarNoiseParams{}};
    case EffectType::phrase_fill:
        return {PhraseFillParams{}};
    case EffectType::ring_automaton:
        return {RingAutomatonParams{}};
    case EffectType::arm_notes:
        return {ArmNotesParams{}};
    }
    return {PlasmaParams{}};
}

std::shared_ptr<const Effect> make_effect(const EffectSpec &spec) {
    return std::visit(
        [](const auto &p) -> std::shared_ptr<const Effect> {
            using P = std::decay_t<decltype(p)>;
            if constexpr (std::is_same_v<P, PlasmaParams>) {
                return make_plasma(p);
            } else if constexpr (std::is_same_v<P, ShockwaveParams>) {
                return make_shockwave(p);
            } else if constexpr (std::is_same_v<P, ConveyorParams>) {
                return make_conveyor(p);
            } else if constexpr (std::is_same_v<P, SparkleParams>) {
                return make_sparkle(p);
            } else if constexpr (std::is_same_v<P, ShimmerParams>) {
                return make_shimmer(p);
            } else if constexpr (std::is_same_v<P, BuildParams>) {
                return make_build(p);
            } else if constexpr (std::is_same_v<P, DropBurstParams>) {
                return make_drop_burst(p);
            } else if constexpr (std::is_same_v<P, ChaseParams>) {
                return make_chase(p);
            } else if constexpr (std::is_same_v<P, WaveParams>) {
                return make_wave(p);
            } else if constexpr (std::is_same_v<P, StrobeParams>) {
                return make_strobe(p);
            } else if constexpr (std::is_same_v<P, StutterParams>) {
                return make_stutter(p);
            } else if constexpr (std::is_same_v<P, NoiseParams>) {
                return make_noise(p);
            } else if constexpr (std::is_same_v<P, FireParams>) {
                return make_fire(p);
            } else if constexpr (std::is_same_v<P, BurstsParams>) {
                return make_bursts(p);
            } else if constexpr (std::is_same_v<P, SpiralParams>) {
                return make_spiral(p);
            } else if constexpr (std::is_same_v<P, BassBarsParams>) {
                return make_bass_bars(p);
            } else if constexpr (std::is_same_v<P, HexPulseParams>) {
                return make_hex_pulse(p);
            } else if constexpr (std::is_same_v<P, CubeParams>) {
                return make_cube(p);
            } else if constexpr (std::is_same_v<P, SectorsParams>) {
                return make_sectors(p);
            } else if constexpr (std::is_same_v<P, InterferenceParams>) {
                return make_interference(p);
            } else if constexpr (std::is_same_v<P, PitchClockParams>) {
                return make_pitch_clock(p);
            } else if constexpr (std::is_same_v<P, NoteArcsParams>) {
                return make_note_arcs(p);
            } else if constexpr (std::is_same_v<P, SpokeKickParams>) {
                return make_spoke_kick(p);
            } else if constexpr (std::is_same_v<P, CornerSparksParams>) {
                return make_corner_sparks(p);
            } else if constexpr (std::is_same_v<P, PolarNoiseParams>) {
                return make_polar_noise(p);
            } else if constexpr (std::is_same_v<P, PhraseFillParams>) {
                return make_phrase_fill(p);
            } else if constexpr (std::is_same_v<P, ArmNotesParams>) {
                return make_arm_notes(p);
            } else {
                return make_ring_automaton(p);
            }
        },
        spec.params);
}

Layer make_layer(const EffectSpec &spec, BlendMode blend, float opacity) {
    return {make_effect(spec), blend, opacity, true, spec};
}

const char *effect_type_id(EffectType type) {
    switch (type) {
    case EffectType::plasma:
        return "plasma";
    case EffectType::shockwave:
        return "shockwave";
    case EffectType::conveyor:
        return "conveyor";
    case EffectType::sparkle:
        return "sparkle";
    case EffectType::shimmer:
        return "shimmer";
    case EffectType::build:
        return "build";
    case EffectType::drop_burst:
        return "drop_burst";
    case EffectType::chase:
        return "chase";
    case EffectType::wave:
        return "wave";
    case EffectType::strobe:
        return "strobe";
    case EffectType::stutter:
        return "stutter";
    case EffectType::noise:
        return "noise";
    case EffectType::fire:
        return "fire";
    case EffectType::bursts:
        return "bursts";
    case EffectType::spiral:
        return "spiral";
    case EffectType::bass_bars:
        return "bass_bars";
    case EffectType::hex_pulse:
        return "hex_pulse";
    case EffectType::cube:
        return "cube";
    case EffectType::sectors:
        return "sectors";
    case EffectType::interference:
        return "interference";
    case EffectType::pitch_clock:
        return "pitch_clock";
    case EffectType::note_arcs:
        return "note_arcs";
    case EffectType::spoke_kick:
        return "spoke_kick";
    case EffectType::corner_sparks:
        return "corner_sparks";
    case EffectType::polar_noise:
        return "polar_noise";
    case EffectType::phrase_fill:
        return "phrase_fill";
    case EffectType::ring_automaton:
        return "ring_automaton";
    case EffectType::arm_notes:
        return "arm_notes";
    }
    return "plasma";
}

std::optional<EffectType> effect_type_from_id(const std::string &id) {
    for (const EffectType t : kEffectTypes) {
        if (id == effect_type_id(t)) {
            return t;
        }
    }
    return std::nullopt;
}

std::vector<EffectParamInfo> effect_param_infos(EffectType type) {
    return std::visit(
        [](const auto &p) {
            using P = std::decay_t<decltype(p)>;
            std::vector<EffectParamInfo> out;
            for (const Field<P> &f : fields<P>()) {
                out.push_back(f.info);
            }
            return out;
        },
        default_spec(type).params);
}

double effect_param(const EffectSpec &spec, size_t index) {
    return std::visit(
        [index](const auto &p) -> double {
            using P = std::decay_t<decltype(p)>;
            const std::vector<Field<P>> &f = fields<P>();
            if (index >= f.size()) {
                return 0.0;
            }
            return f[index].real != nullptr ? p.*(f[index].real)
                                            : static_cast<double>(p.*(f[index].whole));
        },
        spec.params);
}

void set_effect_param(EffectSpec &spec, size_t index, double value) {
    std::visit(
        [index, value](auto &p) {
            using P = std::decay_t<decltype(p)>;
            const std::vector<Field<P>> &f = fields<P>();
            if (index >= f.size() || !std::isfinite(value)) {
                return;
            }
            const double v = std::clamp(value, f[index].info.min, f[index].info.max);
            if (f[index].real != nullptr) {
                p.*(f[index].real) = v;
            } else {
                p.*(f[index].whole) = static_cast<int>(std::lround(v));
            }
        },
        spec.params);
}

const char *blend_mode_id(BlendMode mode) {
    switch (mode) {
    case BlendMode::add:
        return "add";
    case BlendMode::max:
        return "max";
    case BlendMode::alpha:
        return "alpha";
    case BlendMode::multiply:
        return "multiply";
    case BlendMode::screen:
        return "screen";
    }
    return "add";
}

std::optional<BlendMode> blend_mode_from_id(const std::string &id) {
    for (const BlendMode m : kBlendModes) {
        if (id == blend_mode_id(m)) {
            return m;
        }
    }
    return std::nullopt;
}

} // namespace psyight
