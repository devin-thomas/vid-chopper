#include "mcp/plan_store.hpp"

#include "core/path_utils.hpp"
#include "services/create_only_export.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <random>
#include <system_error>
#include <utility>

namespace vidchopper::mcp {

namespace {

constexpr auto maximum_listed_changes = size_t {20};

[[nodiscard]] auto random_hex(const size_t bytes) -> std::string {
    auto device = std::random_device {};
    auto text = std::string {};
    text.reserve(bytes * 2);
    for (auto index = size_t {0}; index < bytes; ++index) {
        text += std::format("{:02x}", static_cast<unsigned>(device() & 0xFFU));
    }
    return text;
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

auto to_plan_collisions(const std::vector<OutputCollision>& collisions,
    const std::vector<ResolvedJobIdentity>& identities) -> std::vector<PlanCollision> {
    auto converted = std::vector<PlanCollision> {};
    constexpr auto maximum_detail_bytes = size_t {512};
    for (const OutputCollision& collision : collisions) {
        auto entry = PlanCollision {
            .path = collision.artifact.path,
            .reason = std::string {collision_reason_name(collision.reason)},
            .detail = collision.detail.substr(0, maximum_detail_bytes),
        };
        const ArtifactKind kind = collision.artifact.kind;
        if (kind == ArtifactKind::Media || kind == ArtifactKind::JobManifestJson
            || kind == ArtifactKind::JobManifestCsv) {
            const size_t job_index = collision.artifact.job_index;
            const bool known_job = job_index < identities.size();
            entry.job_index = known_job ? identities[job_index].job_index : job_index;
        }
        if (collision.artifact.chapter_index.has_value()) {
            entry.segment_index = *collision.artifact.chapter_index;
        }
        converted.push_back(std::move(entry));
    }
    return converted;
}

auto find_plan_collisions(const std::vector<ResolvedExportJob>& jobs,
    const std::vector<ResolvedJobIdentity>& identities,
    const std::optional<Path>& aggregate_json_path,
    const std::optional<Path>& aggregate_csv_path) -> PlanPreflight {
    const AdmissionResult admission = preflight_create_only_export(jobs,
        CreateOnlyOptions {
            .aggregate_json_path = aggregate_json_path,
            .aggregate_csv_path = aggregate_csv_path,
        });
    return PlanPreflight {
        .collisions = to_plan_collisions(admission.collisions, identities),
        .errors = admission.errors,
    };
}

auto collision_failure(const std::vector<PlanCollision>& collisions) -> ToolOutcome {
    auto details = Json::object();
    details["collisions"] = collisions_json(collisions);
    details["collision_count"] = collisions.size();
    return tool_failure(error_code::output_collision,
        std::format("{} planned output path(s) already exist, are in use or would replace an input; the first is {}. "
                    "Nothing was created or changed.",
            collisions.size(),
            path_to_utf8(collisions.front().path)),
        true,
        "Choose a different output_directory (a new folder) and try again, unless the user named this exact folder: "
        "then tell the user which paths are taken and stop. Never delete or overwrite existing files.",
        std::move(details));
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
        if (!collision.detail.empty()) {
            entry["detail"] = collision.detail;
        }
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

auto inspect_plan_changes(const StoredPlan& plan, const bool include_outputs) -> std::vector<PlanChange> {
    auto changes = std::vector<PlanChange> {};
    const auto note = [&changes](const PlanChangeKind kind, std::string text) -> void {
        if (changes.size() < maximum_listed_changes) {
            changes.push_back(PlanChange {.kind = kind, .text = std::move(text)});
        }
    };

    for (const ResolvedJobIdentity& identity : plan.resolution.identities) {
        const FileStamp source = stamp_of(identity.source.path);
        if (!source.exists) {
            note(
                PlanChangeKind::Source, std::format("Source {} no longer exists.", path_to_utf8(identity.source.path)));
        } else if (source.size_bytes != identity.source.size_bytes
            || source.modified_ticks != identity.source.modified_ticks) {
            note(PlanChangeKind::Source, std::format("Source {} changed on disk.", path_to_utf8(identity.source.path)));
        }
        if (identity.chapter_source.path.has_value()) {
            const FileStamp chapter_file = stamp_of(*identity.chapter_source.path);
            if (!chapter_file.exists) {
                note(PlanChangeKind::ChapterFile,
                    std::format("ChapterFile {} no longer exists.", path_to_utf8(*identity.chapter_source.path)));
            } else if (chapter_file.size_bytes != identity.chapter_source.size_bytes
                || chapter_file.modified_ticks != identity.chapter_source.modified_ticks) {
                note(PlanChangeKind::ChapterFile,
                    std::format("ChapterFile {} changed on disk.", path_to_utf8(*identity.chapter_source.path)));
            }
        }
    }

    if (!plan.settings_path.empty() && stamp_of(plan.settings_path) != plan.settings_stamp) {
        note(PlanChangeKind::Settings,
            std::format("The CLI settings file {} changed.", path_to_utf8(plan.settings_path)));
    }

    if (include_outputs) {
        const PlanPreflight preflight = find_plan_collisions(
            plan.resolution.jobs, plan.resolution.identities, plan.aggregate_json_path, plan.aggregate_csv_path);
        for (const PlanCollision& collision : preflight.collisions) {
            note(PlanChangeKind::Output,
                std::format("Planned path {} is now taken ({}).", path_to_utf8(collision.path), collision.reason));
        }
    }
    return changes;
}

auto describe_plan_changes(const StoredPlan& plan) -> std::vector<std::string> {
    auto sentences = std::vector<std::string> {};
    for (PlanChange& change : inspect_plan_changes(plan)) {
        sentences.push_back(std::move(change.text));
    }
    return sentences;
}

} // namespace vidchopper::mcp
