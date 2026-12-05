#include "services/output_reservation.hpp"

#include "core/path_utils.hpp"
#include "services/reservation_registry.hpp"
#include "services/safe_filesystem.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace vidchopper {

struct OutputReservationSet::Impl {
    struct Claim {
        Path planned;
        Path resolved;
    };
    struct CreatedDirectory {
        Path path;
        EntryIdentity identity;
    };

    OwnerLease lease;
    std::vector<Claim> claims;
    // Planned path text to its position in `claims`, so a batch of thousands of outputs is looked up in constant time.
    std::unordered_map<std::string, size_t> claim_index;
    // Directories whose registry holds entries of this set.
    std::vector<Path> registered_directories;
    std::vector<CreatedDirectory> created_directories;

    Impl() = default;
    Impl(const Impl&) = delete;
    auto operator=(const Impl&) -> Impl& = delete;
    ~Impl() {
        release();
    }

    auto release() -> void {
        // A registry that cannot be updated here keeps entries of this process only until its last reservation set
        // is gone: the liveness lock then ends, and the next reservation in that directory removes the entries.
        for (const Path& directory : registered_directories) {
            static_cast<void>(registry_release(directory, lease.identity()));
        }
        registered_directories.clear();
        claims.clear();
        claim_index.clear();
        lease = OwnerLease {};
        // Only directories this set created, deepest first, and only while empty: rmdir never recurses.
        for (auto iterator = created_directories.rbegin(); iterator != created_directories.rend(); ++iterator) {
            static_cast<void>(remove_owned_directory(iterator->path, iterator->identity));
        }
        created_directories.clear();
    }
};

namespace {

[[nodiscard]] auto path_key(const Path& path) -> std::string {
    return folded_name(path.lexically_normal());
}

// Creates the missing directories of `directory` one level at a time, remembering exactly which ones this call
// created. Returns an explanation when a component exists as something other than a directory.
[[nodiscard]] auto ensure_directory(const Path& directory, OutputReservationSet::Impl& impl) -> std::string {
    auto missing = std::vector<Path> {};
    auto current = directory;
    while (!current.empty()) {
        auto detail = std::string {};
        const EntryState state = entry_state(current, detail);
        if (state == EntryState::Unknown) {
            return detail;
        }
        if (state == EntryState::Present) {
            auto error = std::error_code {};
            if (!std::filesystem::is_directory(current, error)) {
                return std::format("'{}' exists and is not a directory.", path_to_utf8(current));
            }
            break;
        }
        missing.push_back(current);
        const Path parent = current.parent_path();
        if (parent == current) {
            break;
        }
        current = parent;
    }
    for (auto iterator = missing.rbegin(); iterator != missing.rend(); ++iterator) {
        auto error = std::error_code {};
        if (std::filesystem::create_directory(*iterator, error)) {
            impl.created_directories.push_back({.path = *iterator, .identity = entry_identity(*iterator)});
        } else if (error) {
            return std::format("Could not create '{}': {}", path_to_utf8(*iterator), error.message());
        }
    }
    return {};
}

// Without creating anything: looks for a non-directory anywhere on the existing part of the parent chain.
[[nodiscard]] auto probe_directory(const Path& parent) -> std::string {
    auto probe = parent;
    while (!probe.empty()) {
        auto detail = std::string {};
        const EntryState state = entry_state(probe, detail);
        if (state == EntryState::Present) {
            auto error = std::error_code {};
            if (!std::filesystem::is_directory(probe, error)) {
                return std::format("'{}' exists and is not a directory.", path_to_utf8(probe));
            }
            return {};
        }
        if (state == EntryState::Unknown) {
            return detail;
        }
        const Path next = probe.parent_path();
        if (next == probe) {
            break;
        }
        probe = next;
    }
    return {};
}

struct InputKey {
    Path original;
    std::string key;
};

// What one destination directory turned out to be, worked out once however many outputs it receives.
struct ParentInfo {
    std::string blocked;
    CollisionReason blocked_reason {CollisionReason::Inaccessible};
    Path canonical;
    std::string key;
};

struct Analysis {
    std::vector<OutputCollision> collisions;
    std::vector<std::string> errors;
    std::unique_ptr<OutputReservationSet::Impl> impl;
};

[[nodiscard]] auto canonical_or_lexical(const Path& path) -> Path {
    auto error = std::error_code {};
    Path canonical = std::filesystem::weakly_canonical(path, error);
    return error ? path.lexically_normal() : canonical;
}

// An output that passed the checks that need no lock and waits for its reservation and its existence check.
struct Pending {
    size_t slot {0};
    Path resolved;
    std::string name;
};

// The pending outputs that share one destination directory, reserved together in one registry change.
struct DirectoryGroup {
    Path directory;
    std::vector<size_t> pending;
};

[[nodiscard]] auto analyze(const std::vector<PlannedArtifact>& artifacts,
    const std::vector<Path>& protected_inputs,
    const bool acquire,
    const std::string_view owner_id) -> Analysis {
    auto analysis = Analysis {};
    analysis.impl = std::make_unique<OutputReservationSet::Impl>();
    auto inputs = std::vector<InputKey> {};
    inputs.reserve(protected_inputs.size());
    for (const Path& input : protected_inputs) {
        inputs.push_back({.original = input, .key = path_key(canonical_or_lexical(input))});
    }
    auto seen = std::unordered_map<std::string, Path> {};
    seen.reserve(artifacts.size());
    auto parents = std::unordered_map<std::string, ParentInfo> {};
    // One slot per artifact, so collisions are reported in the order the artifacts were planned.
    auto slots = std::vector<std::optional<OutputCollision>>(artifacts.size());
    auto pending = std::vector<Pending> {};
    pending.reserve(artifacts.size());

    // Checks that need no lock.
    for (size_t index = 0; index < artifacts.size(); ++index) {
        const PlannedArtifact& artifact = artifacts[index];
        const auto collide = [&](const CollisionReason reason, std::string detail, std::optional<Path> other = {}) {
            slots[index] = OutputCollision {
                .artifact = artifact,
                .reason = reason,
                .detail = std::move(detail),
                .conflicting_path = std::move(other),
            };
        };
        if (artifact.path.filename().empty()) {
            analysis.errors.push_back(
                std::format("Planned output '{}' has no file name.", path_to_utf8(artifact.path)));
            continue;
        }

        const Path parent = artifact.path.has_parent_path() ? artifact.path.parent_path() : Path {"."};
        auto parent_entry = parents.find(path_to_utf8(parent));
        if (parent_entry == parents.end()) {
            auto info = ParentInfo {};
            info.blocked = acquire ? ensure_directory(parent, *analysis.impl) : probe_directory(parent);
            if (!info.blocked.empty()) {
                info.blocked_reason = info.blocked.find("is not a directory") != std::string::npos
                    ? CollisionReason::ParentNotDirectory
                    : CollisionReason::Inaccessible;
            }
            info.canonical = canonical_or_lexical(parent);
            info.key = path_key(info.canonical);
            parent_entry = parents.emplace(path_to_utf8(parent), std::move(info)).first;
        }
        const ParentInfo& parent_info = parent_entry->second;
        if (!parent_info.blocked.empty()) {
            collide(parent_info.blocked_reason, parent_info.blocked);
            continue;
        }

        const Path resolved = parent_info.canonical / artifact.path.filename();
        const std::string key = path_key(resolved);

        if (const auto earlier = seen.find(key); earlier != seen.end()) {
            collide(CollisionReason::DuplicatePlannedPath,
                std::format("'{}' is also planned as '{}' (names are compared ignoring case and symbolic links).",
                    path_to_utf8(artifact.path),
                    path_to_utf8(earlier->second)),
                earlier->second);
            continue;
        }
        seen.emplace(key, artifact.path);

        const auto alias = std::ranges::find_if(inputs, [&key](const InputKey& input) { return input.key == key; });
        if (alias != inputs.end()) {
            collide(CollisionReason::InputAlias,
                std::format("'{}' is the same path as the input '{}'.",
                    path_to_utf8(artifact.path),
                    path_to_utf8(alias->original)),
                alias->original);
            continue;
        }
        pending.push_back({.slot = index, .resolved = resolved, .name = folded_name(resolved.filename())});
    }

    // Reservations: one registry change per destination directory, however many outputs go there.
    auto reserved = std::vector<bool>(pending.size(), !acquire);
    if (acquire && !pending.empty()) {
        auto detail = std::string {};
        analysis.impl->lease = OwnerLease::acquire(detail);
        if (!analysis.impl->lease.valid()) {
            for (const Pending& item : pending) {
                slots[item.slot] = OutputCollision {
                    .artifact = artifacts[item.slot],
                    .reason = CollisionReason::Inaccessible,
                    .detail =
                        std::format("Could not reserve '{}': {}", path_to_utf8(artifacts[item.slot].path), detail),
                };
            }
        } else {
            auto groups = std::vector<DirectoryGroup> {};
            auto group_of = std::unordered_map<std::string, size_t> {};
            for (size_t index = 0; index < pending.size(); ++index) {
                const Path directory = pending[index].resolved.parent_path();
                auto [position, inserted] = group_of.emplace(path_key(directory), groups.size());
                if (inserted) {
                    groups.push_back({.directory = directory, .pending = {}});
                }
                groups[position->second].pending.push_back(index);
            }
            for (const DirectoryGroup& group : groups) {
                auto names = std::vector<std::string> {};
                names.reserve(group.pending.size());
                for (const size_t index : group.pending) {
                    names.push_back(pending[index].name);
                }
                const RegistryReservation outcome =
                    registry_reserve(group.directory, analysis.impl->lease.identity(), owner_id, names);
                auto any = false;
                for (size_t position = 0; position < group.pending.size(); ++position) {
                    const size_t index = group.pending[position];
                    const PlannedArtifact& artifact = artifacts[pending[index].slot];
                    if (!outcome.failure.empty()) {
                        slots[pending[index].slot] = OutputCollision {
                            .artifact = artifact,
                            .reason = CollisionReason::Inaccessible,
                            .detail =
                                std::format("Could not reserve '{}': {}", path_to_utf8(artifact.path), outcome.failure),
                        };
                    } else if (outcome.reserved[position]) {
                        reserved[index] = true;
                        any = true;
                        analysis.impl->claim_index.emplace(path_to_utf8(artifact.path), analysis.impl->claims.size());
                        analysis.impl->claims.push_back(
                            {.planned = artifact.path, .resolved = pending[index].resolved});
                    } else {
                        slots[pending[index].slot] = OutputCollision {
                            .artifact = artifact,
                            .reason = CollisionReason::ReservedByOtherRun,
                            .detail = std::format(
                                "'{}' is reserved by another run that is still active.", path_to_utf8(artifact.path)),
                        };
                    }
                }
                if (any) {
                    analysis.impl->registered_directories.push_back(group.directory);
                }
            }
        }
    }

    // Checked after the reservation is held: whoever published before it was taken is visible now.
    for (size_t index = 0; index < pending.size(); ++index) {
        if (!reserved[index]) {
            continue;
        }
        const Pending& item = pending[index];
        const PlannedArtifact& artifact = artifacts[item.slot];
        const auto collide = [&](const CollisionReason reason, std::string text, std::optional<Path> other = {}) {
            slots[item.slot] = OutputCollision {
                .artifact = artifact,
                .reason = reason,
                .detail = std::move(text),
                .conflicting_path = std::move(other),
            };
        };
        auto detail = std::string {};
        const EntryState state = entry_state(item.resolved, detail);
        if (state == EntryState::Unknown) {
            collide(CollisionReason::Inaccessible, detail);
        } else if (state == EntryState::Present) {
            auto hard_link_of = std::optional<Path> {};
            for (const InputKey& input : inputs) {
                auto error = std::error_code {};
                if (std::filesystem::equivalent(item.resolved, input.original, error) && !error) {
                    hard_link_of = input.original;
                    break;
                }
            }
            if (hard_link_of.has_value()) {
                collide(CollisionReason::InputAlias,
                    std::format("'{}' is another name for the input '{}'.",
                        path_to_utf8(artifact.path),
                        path_to_utf8(*hard_link_of)),
                    hard_link_of);
            } else {
                collide(CollisionReason::TargetExists,
                    std::format("'{}' already exists and is left unchanged.", path_to_utf8(artifact.path)));
            }
        }
    }

    for (std::optional<OutputCollision>& slot : slots) {
        if (slot.has_value()) {
            analysis.collisions.push_back(std::move(*slot));
        }
    }
    return analysis;
}

} // namespace

auto artifact_kind_name(const ArtifactKind kind) noexcept -> std::string_view {
    switch (kind) {
    case ArtifactKind::Media:
        return "media";
    case ArtifactKind::JobManifestJson:
        return "job-manifest-json";
    case ArtifactKind::JobManifestCsv:
        return "job-manifest-csv";
    case ArtifactKind::AggregateJson:
        return "aggregate-json";
    case ArtifactKind::AggregateCsv:
        return "aggregate-csv";
    case ArtifactKind::ChapterFile:
        return "chapter-file";
    }
    return "unknown";
}

auto collision_reason_name(const CollisionReason reason) noexcept -> std::string_view {
    switch (reason) {
    case CollisionReason::TargetExists:
        return "target-exists";
    case CollisionReason::InputAlias:
        return "input-alias";
    case CollisionReason::DuplicatePlannedPath:
        return "duplicate-planned-path";
    case CollisionReason::ReservedByOtherRun:
        return "reserved-by-other-run";
    case CollisionReason::ParentNotDirectory:
        return "parent-not-directory";
    case CollisionReason::Inaccessible:
        return "inaccessible";
    case CollisionReason::LatePublication:
        return "late-publication";
    }
    return "unknown";
}

OutputReservationSet::OutputReservationSet() noexcept = default;

OutputReservationSet::OutputReservationSet(std::unique_ptr<Impl> impl) noexcept
    : impl_ {std::move(impl)} {
}

OutputReservationSet::OutputReservationSet(OutputReservationSet&&) noexcept = default;

auto OutputReservationSet::operator=(OutputReservationSet&& other) noexcept -> OutputReservationSet& {
    if (this != &other) {
        release();
        impl_ = std::move(other.impl_);
    }
    return *this;
}

OutputReservationSet::~OutputReservationSet() = default;

auto OutputReservationSet::covers(const Path& planned_path) const -> bool {
    return !resolved_path(planned_path).empty();
}

auto OutputReservationSet::resolved_path(const Path& planned_path) const -> Path {
    if (impl_ == nullptr) {
        return {};
    }
    const auto found = impl_->claim_index.find(path_to_utf8(planned_path));
    return found == impl_->claim_index.end() ? Path {} : impl_->claims[found->second].resolved;
}

auto OutputReservationSet::size() const noexcept -> size_t {
    return impl_ == nullptr ? size_t {0} : impl_->claims.size();
}

auto OutputReservationSet::release() -> void {
    if (impl_ != nullptr) {
        impl_->release();
    }
}

auto ReservationOutcome::ok() const noexcept -> bool {
    return collisions.empty() && errors.empty();
}

auto reserve_outputs(const std::vector<PlannedArtifact>& artifacts,
    const std::vector<Path>& protected_inputs,
    const std::string_view owner_id) -> ReservationOutcome {
    Analysis analysis = analyze(artifacts, protected_inputs, true, owner_id);
    auto outcome =
        ReservationOutcome {.collisions = std::move(analysis.collisions), .errors = std::move(analysis.errors)};
    if (outcome.ok()) {
        outcome.reservations = OutputReservationSet {std::move(analysis.impl)};
    }
    // Otherwise the analysis releases everything it reserved or created when it goes out of scope: all or none.
    return outcome;
}

auto inspect_outputs(const std::vector<PlannedArtifact>& artifacts,
    const std::vector<Path>& protected_inputs) -> std::vector<OutputCollision> {
    Analysis analysis = analyze(artifacts, protected_inputs, false, {});
    return std::move(analysis.collisions);
}

} // namespace vidchopper
