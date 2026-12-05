#pragma once

#include "core/types.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vidchopper {

enum class ArtifactKind : u8 {
    Media = 0,
    JobManifestJson = 1,
    JobManifestCsv = 2,
    AggregateJson = 3,
    AggregateCsv = 4,
    ChapterFile = 5,
};

[[nodiscard]] auto artifact_kind_name(ArtifactKind kind) noexcept -> std::string_view;

// One file a run intends to create.
struct PlannedArtifact {
    Path path;
    ArtifactKind kind {ArtifactKind::Media};
    size_t job_index {0};
    std::optional<u16> chapter_index;

    [[nodiscard]] auto operator==(const PlannedArtifact&) const -> bool = default;
};

enum class CollisionReason : u8 {
    // Something already exists at the path: a file, a directory or a symbolic link.
    TargetExists = 0,
    // The path is, or is another name for, a Source or ChapterFile the run reads.
    InputAlias = 1,
    // Two artifacts of the run map to the same path, ignoring case and symbolic-link aliases.
    DuplicatePlannedPath = 2,
    // Another run, in this or another process, reserved the path.
    ReservedByOtherRun = 3,
    // A parent of the path exists as something other than a directory.
    ParentNotDirectory = 4,
    // The destination could not be inspected, created or locked.
    Inaccessible = 5,
    // The path appeared between the preflight and publication. The new entry was left untouched.
    LatePublication = 6,
};

[[nodiscard]] auto collision_reason_name(CollisionReason reason) noexcept -> std::string_view;

// A structured refusal to create an output. Never resolved by renaming, skipping or replacing.
struct OutputCollision {
    PlannedArtifact artifact;
    CollisionReason reason {CollisionReason::TargetExists};
    std::string detail;
    // The other path involved: the earlier duplicate, or the input this path aliases.
    std::optional<Path> conflicting_path;

    [[nodiscard]] auto operator==(const OutputCollision&) const -> bool = default;
};

// Cross-process claims on output paths. Holding a reservation means no other cooperating VidChopper run holds
// the same destination. The claims are entries in a hidden registry file, `.vidchopper-reserve-registry`, in each
// destination directory, and an entry counts only while the process that made it is alive: every process holds one
// operating-system lock for as long as it has reservations (see services/reservation_registry.hpp), so a crashed
// run never leaves a path busy. A set therefore costs one open handle per process however many outputs and
// directories it covers, and a registry file is held open only for the milliseconds a change takes. Reservations
// make collisions visible early; the no-replace publication at the end is what guarantees nothing existing is
// replaced.
class OutputReservationSet final {
public:
    struct Impl;

    OutputReservationSet() noexcept;
    // Adopts reservations acquired by reserve_outputs.
    explicit OutputReservationSet(std::unique_ptr<Impl> impl) noexcept;
    OutputReservationSet(const OutputReservationSet&) = delete;
    auto operator=(const OutputReservationSet&) -> OutputReservationSet& = delete;
    OutputReservationSet(OutputReservationSet&&) noexcept;
    auto operator=(OutputReservationSet&&) noexcept -> OutputReservationSet&;
    ~OutputReservationSet();

    [[nodiscard]] auto covers(const Path& planned_path) const -> bool;
    // The path to create: the canonical parent directory with the planned file name. Empty when not reserved.
    [[nodiscard]] auto resolved_path(const Path& planned_path) const -> Path;
    [[nodiscard]] auto size() const noexcept -> size_t;
    // Drops every reservation and removes only the registry entries and empty directories this set created. A
    // registry file is deleted when its last entry goes.
    auto release() -> void;

private:
    std::unique_ptr<Impl> impl_;
};

struct ReservationOutcome {
    OutputReservationSet reservations;
    std::vector<OutputCollision> collisions;
    std::vector<std::string> errors;

    [[nodiscard]] auto ok() const noexcept -> bool;
};

// Atomically reserves every artifact path, or none. Creates missing destination directories (removed again when
// empty and unused). `protected_inputs` are files the run reads; no output may alias one. `owner_id` is recorded
// in the registry for diagnostics.
[[nodiscard]] auto reserve_outputs(const std::vector<PlannedArtifact>& artifacts,
    const std::vector<Path>& protected_inputs,
    std::string_view owner_id) -> ReservationOutcome;

// The same checks as reserve_outputs without creating or locking anything, for plans and dry runs. A path another
// run has merely reserved is not detected here.
[[nodiscard]] auto inspect_outputs(const std::vector<PlannedArtifact>& artifacts,
    const std::vector<Path>& protected_inputs) -> std::vector<OutputCollision>;

} // namespace vidchopper
