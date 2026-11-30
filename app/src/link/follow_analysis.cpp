#include "link/follow_analysis.h"

#include "audio/audio_file.h"
#include "io/labels.h"
#include "io/section_marks.h"
#include "io/stems.h"

#include <chrono>

namespace psyight {

Result<FollowAnalysis> analyse_for_follow(const std::filesystem::path &file) {
    const auto start = std::chrono::steady_clock::now();
    Result<AudioBuffer> audio = decode_audio_file(file);
    if (!audio) {
        return audio.error();
    }
    const int sr = audio.value().sample_rate_hz;
    const std::vector<float> mono = mono_mix(audio.value());
    TrackAnalysisOptions options;
    options.source =
        analysis_stems_exist(stem_paths_for(file)) ? AnalysisSource::stems : AnalysisSource::mix;
    Labels labels;
    bool labelled = false;
    if (std::filesystem::exists(labels_path_for(file))) {
        if (Result<Labels> l = load_labels(labels_path_for(file)); l) {
            labels = std::move(l.value());
            labelled = true;
            options.grid = analysis_grid(labels.grid, sr);
        }
    }
    Result<TrackAnalysis> analysis = analyse_track(mono, sr, file, options);
    if (!analysis && options.source == AnalysisSource::stems) {
        options.source = AnalysisSource::mix;
        analysis = analyse_track(mono, sr, file, options);
    }
    if (!analysis) {
        return analysis.error();
    }
    FollowAnalysis out;
    out.path = file;
    auto shared = std::make_shared<const TrackAnalysis>(std::move(analysis.value()));
    out.grid = shared->grid;
    if (labelled && labels.sections_edited && !labels.sections.empty()) {
        out.sections = std::make_shared<const SectionTimeline>(section_timeline(
            *shared, out.grid, engine_sections(labels.sections, shared->duration_s),
            events_from_labels(labels.events)));
    }
    out.analysis = std::move(shared);
    out.elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return out;
}

} // namespace psyight
