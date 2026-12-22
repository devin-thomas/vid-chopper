// What ffprobe prints about a file somebody else made, through planning an export of its embedded chapters.

#include "core/path_utils.hpp"
#include "fuzz_support.hpp"
#include "services/export_planner.hpp"
#include "services/manifest_writer.hpp"
#include "services/probe_service.hpp"

#include <nlohmann/json.hpp>

using namespace vidchopper;

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* const data, const size_t size) -> int {
    const ProbeResult probe = parse_probe_output(path_from_utf8("ffprobe"),
        path_from_utf8("/videos/event.mp4"),
        ProcessResult {.state = ProcessExitState::Success, .standard_output = fuzz_support::text_of(data, size)});
    if (!probe.ok()) {
        fuzz_support::require(!probe.error_message.empty(), "a refused probe says why");
        return 0;
    }
    fuzz_support::require(probe.metadata.duration_ms > 0, "an accepted probe has a duration");
    fuzz_support::require(probe.metadata.streams.size() <= maximum_probe_streams, "the stream list is bounded");
    const OutputPlanResult plan = plan_outputs({OutputPlanInput {
        .metadata = probe.metadata,
        .uses_embedded_chapters = true,
        .chapters = probe.metadata.embedded_chapters,
    }});
    for (const ResolvedExportJob& job : plan.jobs) {
        fuzz_support::require(
            nlohmann::json::accept(render_job_manifest_json(job, nullptr)), "the manifest is valid JSON");
    }
    return 0;
}
