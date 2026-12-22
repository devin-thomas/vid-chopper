// ChapterFiles, JSON and YAML. The first byte picks the format, the rest is the document.

#include "core/path_utils.hpp"
#include "fuzz_support.hpp"
#include "request/chapter_config.hpp"
#include "services/export_planner.hpp"
#include "services/manifest_writer.hpp"

#include <nlohmann/json.hpp>

using namespace vidchopper;

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* const data, const size_t size) -> int {
    if (size == 0) {
        return 0;
    }
    constexpr auto duration_ms = u64 {21600000};
    const auto format = (data[0] & 1U) == 0 ? ChapterFileFormat::Json : ChapterFileFormat::Yaml;
    const std::string document = fuzz_support::text_of(data + 1, size - 1);
    const ChapterConfigLoadResult loaded =
        parse_chapter_config(document, format, "fuzz", duration_ms, ExportSettings {});
    fuzz_support::require(loaded.ok() == loaded.diagnostics.empty(), "a refused ChapterFile says why");
    if (!loaded.ok()) {
        return 0;
    }

    auto previous_end = u64 {0};
    for (const ChapterSegment& chapter : loaded.config.chapters) {
        fuzz_support::require(chapter.start_ms >= previous_end, "accepted chapters are in order");
        fuzz_support::require(chapter.end_ms > chapter.start_ms, "accepted chapters have a length");
        fuzz_support::require(chapter.end_ms <= duration_ms, "accepted chapters fit the source");
        previous_end = chapter.end_ms;
    }

    const Path source = path_from_utf8("/videos/event.mp4");
    const OutputPlanResult plan = plan_outputs({OutputPlanInput {
        .metadata = VideoMetadata {.source_path = source, .duration_ms = duration_ms, .source_extension = ".mp4"},
        .chapters = loaded.config.chapters,
        .settings = loaded.config.settings,
    }});
    for (const ResolvedExportJob& job : plan.jobs) {
        for (const PlannedExportSegment& segment : job.segments) {
            fuzz_support::require(segment.output_path.parent_path().parent_path() == source.parent_path(),
                "clips stay beside the source");
        }
        const std::string manifest = render_job_manifest_json(job, nullptr);
        fuzz_support::require(nlohmann::json::accept(manifest), "the manifest is valid JSON");
        static_cast<void>(render_job_manifest_csv(job, nullptr));
    }
    return 0;
}
