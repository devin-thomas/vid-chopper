#include "mcp/plan_store.hpp"

#include "core/path_utils.hpp"
#include "core/string_utils.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <random>
#include <set>
#include <system_error>
#include <utility>

namespace vidchopper::mcp {

namespace {

constexpr auto maximum_listed_changes = size_t {20};

[[nodiscard]] auto path_key(const Path& path) -> std::string {
    return to_lower_copy(path_to_utf8(path.lexically_normal()));
}

[[nodiscard]] auto random_hex(const size_t bytes) -> std::string {
    auto device = std::random_device {};
    auto text = std::string {};
    text.reserve(bytes * 2);
    for (auto index = size_t {0}; index < bytes; ++index) {
        text += std::format("{:02x}", static_cast<unsigned>(device() & 0xFFU));
    }
    return text;
}

// Returns a reason when something already occupies `path`, or nothing when it is free.
[[nodiscard]] auto occupied_reason(const Path& path) -> std::optional<std::string> {
    auto error = std::error_code {};
    const std::filesystem::file_status status = std::filesystem::symlink_status(path, error);
    if (error) {
        if (error == std::errc::no_such_file_or_directory) {
            return std::nullopt;
        }
        return "path_unreadable";
    }
    if (status.type() == std::filesystem::file_type::not_found) {
        return std::nullopt;
    }
    return status.type() == std::filesystem::file_type::directory ? "exists_as_directory" : "exists";
}

} // namespace

PlanStore::PlanStore(const size_t capacity)
    : capacity_ {capacity == 0 ? size_t {1} : capacity} {
}

auto PlanStore::add(StoredPlan plan) -> std::string {
    plan.id = "plan_" + random_hex(16);
    auto stored = std::make_shared<const StoredPlan>(std::move(plan));
    const std::lock_guard<std::mutex> lock {mutex_};
    plans_.push_back(stored);
    while (plans_.size() > capacity_) {
        plans_.pop_front();
    }
    return stored->id;
}

auto PlanStore::find(const std::string_view id) const -> std::shared_ptr<const StoredPlan> {
    const std::lock_guard<std::mutex> lock {mutex_};
    const auto match = std::ranges::find_if(
        plans_, [id](const std::shared_ptr<const StoredPlan>& plan) -> bool { return plan->id == id; });
    return match == plans_.end() ? nullptr : *match;
}

auto PlanStore::size() const -> size_t {
    const std::lock_guard<std::mutex> lock {mutex_};
    return plans_.size();
}

auto find_plan_collisions(const std::vector<ResolvedExportJob>& jobs,
    const std::vector<ResolvedJobIdentity>& identities,
    const std::optional<Path>& aggregate_json_path,
    const std::optional<Path>& aggregate_csv_path) -> std::vector<PlanCollision> {
    auto collisions = std::vector<PlanCollision> {};
    auto source_keys = std::set<std::string> {};
    auto chapter_file_keys = std::set<std::string> {};
    for (const ResolvedExportJob& job : jobs) {
        source_keys.insert(path_key(job.metadata.source_path));
        if (job.chapter_source_path.has_value()) {
            chapter_file_keys.insert(path_key(*job.chapter_source_path));
        }
    }

    for (auto job_index = size_t {0}; job_index < jobs.size(); ++job_index) {
        const ResolvedExportJob& job = jobs[job_index];
        const size_t request_index = job_index < identities.size() ? identities[job_index].job_index : job_index;

        auto directory_error = std::error_code {};
        if (!std::filesystem::is_directory(job.output_directory, directory_error)) {
            if (const std::optional<std::string> directory_reason = occupied_reason(job.output_directory);
                directory_reason.has_value()) {
                collisions.push_back(PlanCollision {
                    .path = job.output_directory,
                    .reason = *directory_reason == "path_unreadable" ? "path_unreadable"
                                                                     : "output_directory_is_not_a_directory",
                    .job_index = request_index,
                });
                continue;
            }
        }

        for (const PlannedExportSegment& segment : job.segments) {
            const std::string key = path_key(segment.output_path);
            auto reason = occupied_reason(segment.output_path);
            if (source_keys.contains(key)) {
                reason = "is_source_video";
            } else if (chapter_file_keys.contains(key)) {
                reason = "is_chapter_file";
            }
            if (reason.has_value()) {
                collisions.push_back(PlanCollision {
                    .path = segment.output_path,
                    .reason = *reason,
                    .job_index = request_index,
                    .segment_index = segment.chapter_index,
                });
            }
        }
    }

    for (const std::optional<Path>* const aggregate : {&aggregate_json_path, &aggregate_csv_path}) {
        if (!aggregate->has_value()) {
            continue;
        }
        if (const std::optional<std::string> reason = occupied_reason(**aggregate); reason.has_value()) {
            collisions.push_back(PlanCollision {.path = **aggregate, .reason = *reason});
        }
    }
    if (aggregate_json_path.has_value() && aggregate_csv_path.has_value()
        && path_key(*aggregate_json_path) == path_key(*aggregate_csv_path)) {
        collisions.push_back(PlanCollision {.path = *aggregate_csv_path, .reason = "duplicate_aggregate_path"});
    }
    return collisions;
}

auto collisions_json(const std::vector<PlanCollision>& collisions) -> Json {
    auto entries = Json::array();
    for (const PlanCollision& collision : collisions) {
        if (entries.size() >= maximum_listed_collisions) {
            break;
        }
        auto entry = Json::object();
        entry["path"] = path_to_utf8(collision.path);
        entry["reason"] = collision.reason;
        if (collision.job_index.has_value()) {
            entry["job_index"] = *collision.job_index;
        }
        if (collision.segment_index.has_value()) {
            entry["chapter_index"] = *collision.segment_index;
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

auto describe_plan_changes(const StoredPlan& plan) -> std::vector<std::string> {
    auto changes = std::vector<std::string> {};
    const auto note = [&changes](std::string text) -> void {
        if (changes.size() < maximum_listed_changes) {
            changes.push_back(std::move(text));
        }
    };

    for (const ResolvedJobIdentity& identity : plan.resolution.identities) {
        const FileStamp source = stamp_of(identity.source.path);
        if (!source.exists) {
            note(std::format("Source {} no longer exists.", path_to_utf8(identity.source.path)));
        } else if (source.size_bytes != identity.source.size_bytes
            || source.modified_ticks != identity.source.modified_ticks) {
            note(std::format("Source {} changed on disk.", path_to_utf8(identity.source.path)));
        }
        if (identity.chapter_source.path.has_value()) {
            const FileStamp chapter_file = stamp_of(*identity.chapter_source.path);
            if (!chapter_file.exists) {
                note(std::format("ChapterFile {} no longer exists.", path_to_utf8(*identity.chapter_source.path)));
            } else if (chapter_file.size_bytes != identity.chapter_source.size_bytes
                || chapter_file.modified_ticks != identity.chapter_source.modified_ticks) {
                note(std::format("ChapterFile {} changed on disk.", path_to_utf8(*identity.chapter_source.path)));
            }
        }
    }

    if (!plan.settings_path.empty() && stamp_of(plan.settings_path) != plan.settings_stamp) {
        note(std::format("The CLI settings file {} changed.", path_to_utf8(plan.settings_path)));
    }

    const std::vector<PlanCollision> collisions = find_plan_collisions(
        plan.resolution.jobs, plan.resolution.identities, plan.aggregate_json_path, plan.aggregate_csv_path);
    for (const PlanCollision& collision : collisions) {
        note(std::format("Planned path {} is now taken ({}).", path_to_utf8(collision.path), collision.reason));
    }
    return changes;
}

} // namespace vidchopper::mcp
