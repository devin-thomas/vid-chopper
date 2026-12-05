#pragma once

#include "core/types.hpp"
#include "mcp/json_rpc.hpp"
#include "mcp/tool_context.hpp"
#include "request/export_request.hpp"
#include "request/request_resolver.hpp"

#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vidchopper::mcp {

inline constexpr auto maximum_stored_plans = size_t {16};
inline constexpr auto maximum_listed_collisions = size_t {50};

// One planned path that cannot be created without touching something that already exists.
struct PlanCollision {
    Path path;
    // collision_reason_name of the engine's finding: "target-exists", "input-alias", "duplicate-planned-path",
    // "reserved-by-other-run", "parent-not-directory", "inaccessible" or "late-publication".
    std::string reason;
    // The engine's explanation, bounded.
    std::string detail;
    std::optional<size_t> job_index;
    std::optional<size_t> segment_index;

    [[nodiscard]] auto operator==(const PlanCollision&) const -> bool = default;
};

// A plan the server holds for the life of the process. It is immutable once stored; a later tool reads it by id
// and checks that its inputs still match before acting on it.
struct StoredPlan {
    std::string id;
    ExportRequest request;
    RequestResolution resolution;
    // Where the aggregate manifests would go, if the request asked for them.
    std::optional<Path> aggregate_json_path;
    std::optional<Path> aggregate_csv_path;
    // The CLI settings file at planning time, so a later edit to it makes the plan stale.
    Path settings_path;
    FileStamp settings_stamp;
};

// Process-local, bounded and thread-safe. The oldest plan is evicted when the store is full, and a lookup of an
// evicted or unknown id returns nothing: a plan is never rebuilt from an id.
class PlanStore final {
public:
    explicit PlanStore(size_t capacity = maximum_stored_plans);

    // Assigns an unpredictable opaque id, stores the plan and returns the id.
    [[nodiscard]] auto add(StoredPlan plan) -> std::string;
    [[nodiscard]] auto find(std::string_view id) const -> std::shared_ptr<const StoredPlan>;
    [[nodiscard]] auto size() const -> size_t;
    [[nodiscard]] auto capacity() const noexcept -> size_t {
        return capacity_;
    }

private:
    size_t capacity_ {maximum_stored_plans};
    mutable std::mutex mutex_;
    std::deque<std::shared_ptr<const StoredPlan>> plans_;
};

struct PlanPreflight {
    std::vector<PlanCollision> collisions;
    // Reasons the jobs cannot be run under the create-only policy at all (not planned for it, for example).
    std::vector<std::string> errors;
};

// Every planned path that already exists or would overwrite an input, from the engine's own create-only preflight
// (preflight_create_only_export), so a plan and the start of its run apply the same rules. Read-only: it creates
// and reserves nothing.
[[nodiscard]] auto find_plan_collisions(const std::vector<ResolvedExportJob>& jobs,
    const std::vector<ResolvedJobIdentity>& identities,
    const std::optional<Path>& aggregate_json_path,
    const std::optional<Path>& aggregate_csv_path) -> PlanPreflight;

[[nodiscard]] auto collisions_json(const std::vector<PlanCollision>& collisions) -> Json;

// What changed since the plan was made, one sentence each; empty when the plan is still current. Checks the
// source videos, file ChapterSources, the CLI settings file and whether any planned output now exists.
[[nodiscard]] auto describe_plan_changes(const StoredPlan& plan) -> std::vector<std::string>;

} // namespace vidchopper::mcp
