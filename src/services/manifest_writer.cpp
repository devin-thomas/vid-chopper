#include "services/manifest_writer.hpp"

#include "core/path_utils.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <system_error>

namespace vidchopper {

namespace {

using Json = nlohmann::json;

inline constexpr auto stderr_tail_limit = size_t {512};

[[nodiscard]] auto text_tail(const std::string& value, const size_t limit) -> std::string {
    if (value.size() <= limit) {
        return value;
    }
    auto begin = value.size() - limit;
    while (begin < value.size() && (static_cast<unsigned char>(value[begin]) & 0xC0U) == 0x80U) {
        ++begin;
    }
    return value.substr(begin);
}

// File names on Linux and FFmpeg's messages can hold bytes that are not UTF-8. They are written as U+FFFD: the strict
// default throws, which lost the manifest of an export that had finished.
[[nodiscard]] auto manifest_text(const Json& value) -> std::string {
    return value.dump(2, ' ', false, Json::error_handler_t::replace);
}

[[nodiscard]] auto segment_error_text(const RenderedSegment& rendered) -> std::string {
    if (!rendered.verification_error.empty()) {
        return rendered.verification_error;
    }
    if (!rendered.publication_error.empty()) {
        return rendered.publication_error;
    }
    if (!rendered.process.error_message.empty()) {
        return rendered.process.error_message;
    }
    if (!rendered.ok() && !rendered.process.standard_error.empty()) {
        return text_tail(rendered.process.standard_error, stderr_tail_limit);
    }
    return {};
}

[[nodiscard]] auto csv_escape(const std::string& value) -> std::string {
    auto escaped = std::string {"\""};
    for (const char character : value) {
        if (character == '\"') {
            escaped += "\"\"";
        } else {
            escaped.push_back(character);
        }
    }
    escaped.push_back('\"');
    return escaped;
}

[[nodiscard]] auto publication_state_name(const PublicationState state) -> std::string {
    switch (state) {
    case PublicationState::NotApplicable:
        return "not-applicable";
    case PublicationState::Published:
        return "published";
    case PublicationState::Collision:
        return "collision";
    case PublicationState::NotPublished:
        return "not-published";
    case PublicationState::Failed:
        return "failed";
    }
    return "unknown";
}

[[nodiscard]] auto publication_json(const RenderedSegment& rendered) -> Json {
    auto value = Json {{"state", publication_state_name(rendered.publication)}};
    if (!rendered.publication_method.empty()) {
        value["method"] = rendered.publication_method;
    }
    if (rendered.collision.has_value()) {
        value["collision"] = {{"reason", std::string {collision_reason_name(rendered.collision->reason)}},
            {"path", path_to_utf8(rendered.collision->artifact.path)}};
    }
    return value;
}

[[nodiscard]] auto segment_json(const PlannedExportSegment& planned, const RenderedSegment* rendered) -> Json {
    auto value = Json {
        {"index", planned.chapter_index + 1},
        {"name", planned.chapter.name},
        {"startMs", planned.chapter.start_ms},
        {"endMs", planned.chapter.end_ms},
        {"durationMs", planned.chapter.end_ms - planned.chapter.start_ms},
        {"outputPath", path_to_utf8(planned.output_path)},
        {"plannedCommand", planned.command},
    };
    if (rendered != nullptr) {
        value["processState"] = process_exit_state_name(rendered->process.state);
        value["processExitCode"] = rendered->process.exit_code;
        value["durationVerified"] = rendered->duration_verified;
        value["actualDurationMs"] = rendered->actual_duration_ms;
        value["skipped"] = rendered->skipped;
        value["overwroteExisting"] = rendered->overwrote_existing;
        if (rendered->publication != PublicationState::NotApplicable) {
            value["publication"] = publication_json(*rendered);
        }
        const std::string error = segment_error_text(*rendered);
        if (!error.empty()) {
            value["error"] = error;
        }
        if (!rendered->ok() && !rendered->process.standard_error.empty()) {
            value["stderrTail"] = text_tail(rendered->process.standard_error, stderr_tail_limit);
        }
    } else {
        value["processState"] = "planned";
        value["skipped"] = false;
        value["overwroteExisting"] = false;
    }
    return value;
}

[[nodiscard]] auto job_json(const ResolvedExportJob& job,
    const ExportJobResult* result,
    const ManifestExecutionInfo* execution = nullptr) -> Json {
    auto value = Json {
        {"schemaVersion", 1},
        {"timestampEpochMs",
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                .count()},
        {"source", path_to_utf8(job.metadata.source_path)},
        {"chapterSource",
            job.uses_embedded_chapters
                ? Json {"embedded"}
                : Json {job.chapter_source_path.has_value() ? path_to_utf8(*job.chapter_source_path) : "unspecified"}},
        {"outputDirectory", path_to_utf8(job.output_directory)},
        {"settings",
            {{"x264Crf", job.settings.x264_crf},
                {"nvencCq", job.settings.nvenc_cq},
                {"x264Preset", job.settings.x264_preset},
                {"nvencPreset", job.settings.nvenc_preset},
                {"threads", job.settings.ffmpeg_threads},
                {"overwriteMode", static_cast<u8>(job.settings.overwrite_mode)}}},
    };
    if (execution != nullptr) {
        // Additive metadata for create-only runs; schemaVersion stays 1 and no existing field changes.
        value["executionId"] = execution->execution_id;
        value["jobNumber"] = execution->job_index + 1;
        value["executionPolicy"] = "create-only";
    }
    auto segments = Json::array();
    for (const PlannedExportSegment& planned : job.segments) {
        const RenderedSegment* rendered = nullptr;
        if (result != nullptr) {
            for (const RenderedSegment& candidate : result->segments) {
                if (candidate.chapter_index == planned.chapter_index) {
                    rendered = &candidate;
                    break;
                }
            }
        }
        segments.push_back(segment_json(planned, rendered));
    }
    value["segments"] = std::move(segments);
    value["jobStatus"] = result == nullptr ? "planned" : (result->ok() ? "success" : "failed");
    if (result != nullptr && !result->error_message.empty()) {
        value["error"] = result->error_message;
    }
    return value;
}

auto atomic_write(const Path& target, const std::string& text, std::vector<std::string>& errors) -> bool {
    auto error = std::error_code {};
    const Path parent = target.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, error);
        if (error) {
            errors.push_back("Could not create manifest directory '" + path_to_utf8(parent) + "': " + error.message());
            return false;
        }
    }

    Path temporary = target;
    temporary += ".tmp";
    auto stream = std::ofstream {temporary, std::ios::binary | std::ios::trunc};
    if (!stream.is_open()) {
        errors.push_back("Could not open manifest temporary file '" + path_to_utf8(temporary) + "'.");
        return false;
    }
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
    stream.flush();
    if (!stream.good()) {
        stream.close();
        std::filesystem::remove(temporary, error);
        errors.push_back("Could not completely write manifest temporary file '" + path_to_utf8(temporary) + "'.");
        return false;
    }
    stream.close();
    if (stream.fail()) {
        std::filesystem::remove(temporary, error);
        errors.push_back("Could not close manifest temporary file '" + path_to_utf8(temporary) + "'.");
        return false;
    }

    error.clear();
    const auto written_size = std::filesystem::file_size(temporary, error);
    if (error || written_size != text.size()) {
        const std::string detail = error ? error.message() : "written size did not match the requested content";
        std::filesystem::remove(temporary, error);
        errors.push_back(
            "Could not verify complete manifest temporary file '" + path_to_utf8(temporary) + "': " + detail);
        return false;
    }

    error.clear();
    std::filesystem::remove(target, error);
    error.clear();
    std::filesystem::rename(temporary, target, error);
    if (error) {
        auto cleanup_error = std::error_code {};
        std::filesystem::remove(temporary, cleanup_error);
        errors.push_back("Could not replace manifest '" + path_to_utf8(target) + "': " + error.message());
        return false;
    }
    return true;
}

[[nodiscard]] auto job_csv(const ResolvedExportJob& job, const ExportJobResult* result) -> std::string {
    auto text = std::string {"index,name,start_ms,end_ms,output_path,process_state,skipped,error\n"};
    for (const PlannedExportSegment& planned : job.segments) {
        const RenderedSegment* rendered = nullptr;
        if (result != nullptr) {
            for (const RenderedSegment& candidate : result->segments) {
                if (candidate.chapter_index == planned.chapter_index) {
                    rendered = &candidate;
                    break;
                }
            }
        }
        const std::string state = rendered == nullptr ? "planned" : process_exit_state_name(rendered->process.state);
        const std::string error = rendered == nullptr ? "" : segment_error_text(*rendered);
        text += std::to_string(planned.chapter_index + 1) + "," + csv_escape(planned.chapter.name) + ","
            + std::to_string(planned.chapter.start_ms) + "," + std::to_string(planned.chapter.end_ms) + ","
            + csv_escape(path_to_utf8(planned.output_path)) + "," + csv_escape(state) + ","
            + (rendered != nullptr && rendered->skipped ? "true" : "false") + "," + csv_escape(error) + "\n";
    }
    return text;
}

[[nodiscard]] auto aggregate_csv(
    const std::vector<ResolvedExportJob>& jobs, const ExportRunResult& run_result) -> std::string {
    auto text = std::string {"source,index,name,start_ms,end_ms,output_path,process_state,skipped,error\n"};
    for (size_t job_index = 0; job_index < jobs.size(); ++job_index) {
        const ResolvedExportJob& job = jobs[job_index];
        const ExportJobResult* result = job_index < run_result.jobs.size() ? &run_result.jobs[job_index] : nullptr;
        for (const PlannedExportSegment& planned : job.segments) {
            const RenderedSegment* rendered = nullptr;
            if (result != nullptr) {
                for (const RenderedSegment& candidate : result->segments) {
                    if (candidate.chapter_index == planned.chapter_index) {
                        rendered = &candidate;
                        break;
                    }
                }
            }
            const std::string state =
                rendered == nullptr ? "planned" : process_exit_state_name(rendered->process.state);
            const std::string error = rendered == nullptr ? "" : segment_error_text(*rendered);
            text += csv_escape(path_to_utf8(job.metadata.source_path)) + "," + std::to_string(planned.chapter_index + 1)
                + "," + csv_escape(planned.chapter.name) + "," + std::to_string(planned.chapter.start_ms) + ","
                + std::to_string(planned.chapter.end_ms) + "," + csv_escape(path_to_utf8(planned.output_path)) + ","
                + csv_escape(state) + "," + (rendered != nullptr && rendered->skipped ? "true" : "false") + ","
                + csv_escape(error) + "\n";
        }
    }
    return text;
}

[[nodiscard]] auto aggregate_json(const std::vector<ResolvedExportJob>& jobs,
    const ExportRunResult& run_result,
    const std::string* execution_id) -> Json {
    auto aggregate = Json {
        {"schemaVersion", 1},
        {"jobCount", jobs.size()},
        {"successful", run_result.ok()},
        {"jobs", Json::array()},
    };
    if (execution_id != nullptr) {
        aggregate["executionId"] = *execution_id;
        aggregate["executionPolicy"] = "create-only";
    }
    for (size_t index = 0; index < jobs.size(); ++index) {
        const ExportJobResult* job_result = index < run_result.jobs.size() ? &run_result.jobs[index] : nullptr;
        const auto execution = execution_id == nullptr
            ? std::optional<ManifestExecutionInfo> {}
            : std::optional<ManifestExecutionInfo> {ManifestExecutionInfo {*execution_id, index}};
        aggregate["jobs"].push_back(job_json(jobs[index], job_result, execution.has_value() ? &*execution : nullptr));
    }
    return aggregate;
}

} // namespace

auto render_job_manifest_json(const ResolvedExportJob& job,
    const ExportJobResult* result,
    const ManifestExecutionInfo* execution) -> std::string {
    return manifest_text(job_json(job, result, execution));
}

auto render_job_manifest_csv(const ResolvedExportJob& job, const ExportJobResult* result) -> std::string {
    return job_csv(job, result);
}

auto render_aggregate_manifest_json(const std::vector<ResolvedExportJob>& jobs,
    const ExportRunResult& run_result,
    const std::string* execution_id) -> std::string {
    return manifest_text(aggregate_json(jobs, run_result, execution_id));
}

auto render_aggregate_manifest_csv(
    const std::vector<ResolvedExportJob>& jobs, const ExportRunResult& run_result) -> std::string {
    return aggregate_csv(jobs, run_result);
}

auto ManifestJobWriteResult::ok() const noexcept -> bool {
    return success && errors.empty();
}

auto ManifestWriteResult::ok() const noexcept -> bool {
    return success && errors.empty();
}

auto write_manifests(const std::vector<ResolvedExportJob>& planned_jobs,
    const ExportRunResult& run_result,
    const std::optional<Path>& aggregate_json_path,
    const std::optional<Path>& aggregate_csv_path) -> ManifestWriteResult {
    auto result = ManifestWriteResult {.success = true};
    result.jobs.reserve(planned_jobs.size());
    for (size_t index = 0; index < planned_jobs.size(); ++index) {
        const ResolvedExportJob& job = planned_jobs[index];
        const ExportJobResult* export_job = index < run_result.jobs.size() ? &run_result.jobs[index] : nullptr;
        auto manifest_job = ManifestJobWriteResult {
            .job_index = index,
            .source_path = job.metadata.source_path,
            .success = true,
        };
        if (export_job != nullptr) {
            for (const RenderedSegment& segment : export_job->segments) {
                if (segment.ok() && !segment.skipped) {
                    manifest_job.preserved_media_paths.push_back(segment.output_path);
                    result.preserved_media_paths.push_back(segment.output_path);
                }
            }
        }
        if (job.settings.write_json_manifest) {
            const Path target = job.output_directory / "vidchopper-manifest.json";
            if (atomic_write(target, manifest_text(job_json(job, export_job)), manifest_job.errors)) {
                manifest_job.written_paths.push_back(target);
                result.written_paths.push_back(target);
            }
        }
        if (job.settings.write_csv_manifest) {
            const Path target = job.output_directory / "vidchopper-manifest.csv";
            if (atomic_write(target, job_csv(job, export_job), manifest_job.errors)) {
                manifest_job.written_paths.push_back(target);
                result.written_paths.push_back(target);
            }
        }
        manifest_job.success = manifest_job.errors.empty();
        for (const std::string& error : manifest_job.errors) {
            result.errors.push_back("Manifest failure for job " + std::to_string(index + 1) + " ('"
                + path_to_utf8(job.metadata.source_path) + "'): " + error);
        }
        result.jobs.push_back(std::move(manifest_job));
    }
    if (aggregate_json_path.has_value()) {
        if (atomic_write(*aggregate_json_path,
                manifest_text(aggregate_json(planned_jobs, run_result, nullptr)),
                result.errors)) {
            result.written_paths.push_back(*aggregate_json_path);
        }
    }
    if (aggregate_csv_path.has_value()
        && atomic_write(*aggregate_csv_path, aggregate_csv(planned_jobs, run_result), result.errors)) {
        result.written_paths.push_back(*aggregate_csv_path);
    }
    result.success = result.errors.empty();
    return result;
}

} // namespace vidchopper
