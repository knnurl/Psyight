// A matched file's analysis for follow mode (case A, docs/PLAN_FOLLOW_MODE.md decision 6): the
// whole-track analysis exactly as file mode makes it when the file is opened (gui/session.cpp):
// from its Demucs stems when they exist, on the labelled grid when it has a labels file, with
// the sections edited by hand when the labels say so. Not real-time: a worker thread runs it.
// Measured (psyight_follow_check --analyse and --kick-test, Release, this laptop): 6.0 to 8.1 s
// for a 6 to 7 minute file from the mix; 22 to 26 s with Demucs stems (OculusDrift, Hall of
// Purity), 59 s for a 17 minute one with stems (Hagios).
#pragma once

#include "analysis/track_analysis.h"
#include "core/result.h"
#include "engine/inputs.h"

#include <filesystem>
#include <memory>

namespace psyight {

struct FollowAnalysis {
    std::filesystem::path path;
    std::shared_ptr<const TrackAnalysis> analysis;
    Grid grid;                                       // The grid file mode's show uses.
    std::shared_ptr<const SectionTimeline> sections; // Edited sections; null: the detection.
    double elapsed_ms = 0.0;                         // Decode and analysis, measured.
};

Result<FollowAnalysis> analyse_for_follow(const std::filesystem::path &file);

} // namespace psyight
