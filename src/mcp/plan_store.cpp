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

auto find_plan_collisions(const std::vector<ResolvedExportJob>& jobs,
    const std::vector<ResolvedJobIdentity>& identities,
    const std::optional<Path>& aggregate_json_path,
    const std::optional<Path>& aggregate_csv_path) -> PlanPreflight {
    auto report = PlanPreflight {};
    const AdmissionResult admission = preflight_create_only_export(jobs,
        CreateOnlyOptions {
            .aggregate_json_path = aggregate_json_path,
            .aggregate_csv_path = aggregate_csv_path,
        });
    report.errors = admission.errors;
    constexpr auto maximum_detail_bytes = size_t {512};
    for (const OutputCollision& collision : admission.collisions) {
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
        report.collisions.push_back(std::move(entry));
    }
    return report;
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

    const PlanPreflight preflight = find_plan_collisions(
        plan.resolution.jobs, plan.resolution.identities, plan.aggregate_json_path, plan.aggregate_csv_path);
    for (const PlanCollision& collision : preflight.collisions) {
        note(std::format("Planned path {} is now taken ({}).", path_to_utf8(collision.path), collision.reason));
    }
    return changes;
}

} // namespace vidchopper::mcp
