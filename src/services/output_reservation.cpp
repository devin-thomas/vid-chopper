#include "services/output_reservation.hpp"

#include "core/path_utils.hpp"
#include "services/safe_filesystem.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <Windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <filesystem>
#include <format>
#include <map>
#include <set>
#include <string>
#include <system_error>
#include <utility>

namespace vidchopper {

namespace {

#ifdef _WIN32
using LockHandle = HANDLE;
inline const auto no_lock = INVALID_HANDLE_VALUE;
#else
using LockHandle = int;
inline constexpr auto no_lock = -1;
#endif

enum class LockOutcome : u8 {
    Acquired = 0,
    Busy = 1,
    Failed = 2,
};

struct LockResult {
    LockOutcome outcome {LockOutcome::Failed};
    LockHandle handle {no_lock};
    std::string detail;
};

// 64-bit FNV-1a, only to build a short, stable lock file name from a folded file name.
[[nodiscard]] auto fnv1a_hex(const std::string_view text) -> std::string {
    auto hash = u64 {14695981039346656037ULL};
    for (const char character : text) {
        hash ^= static_cast<u8>(character);
        hash *= 1099511628211ULL;
    }
    return std::format("{:016x}", hash);
}

[[nodiscard]] auto lock_path_for(const Path& directory, const Path& file_name) -> Path {
    return directory / (".vidchopper-reserve-" + fnv1a_hex(folded_name(file_name)) + ".lock");
}

#ifdef _WIN32

// A share-nothing handle: while this process holds it no other process can open the file, and Windows deletes
// the file when the last handle closes, including when the process dies. CreateFileW: a dwShareMode of zero
// refuses every other open until the handle is closed (ERROR_SHARING_VIOLATION).
[[nodiscard]] auto acquire_lock_file(const Path& lock_path, const std::string_view owner) -> LockResult {
    const HANDLE handle = CreateFileW(lock_path.c_str(),
        GENERIC_READ | GENERIC_WRITE | DELETE,
        0,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD error_code = GetLastError();
        if (error_code == ERROR_SHARING_VIOLATION || error_code == ERROR_LOCK_VIOLATION) {
            return LockResult {.outcome = LockOutcome::Busy};
        }
        return LockResult {.detail = std::format("Windows error {}", error_code)};
    }
    auto written = DWORD {0};
    static_cast<void>(WriteFile(handle, owner.data(), static_cast<DWORD>(owner.size()), &written, nullptr));
    return LockResult {.outcome = LockOutcome::Acquired, .handle = handle};
}

auto release_lock_file(const Path&, const LockHandle handle) -> void {
    if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
    }
}

#else

// flock(2): an exclusive advisory lock held on the open file description, released when the descriptor closes,
// including when the process dies. LOCK_NB makes a held lock fail with EWOULDBLOCK instead of waiting. A
// releasing run unlinks the file while still holding the lock, so a waiter that locked the old inode checks that
// the path still names the inode it holds and retries otherwise.
[[nodiscard]] auto acquire_lock_file(const Path& lock_path, const std::string_view owner) -> LockResult {
    for (auto attempt = 0; attempt < 8; ++attempt) {
        const int descriptor = ::open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (descriptor < 0) {
            return LockResult {.detail = std::format("open: {}", std::strerror(errno))};
        }
        if (::flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
            const int error_number = errno;
            static_cast<void>(::close(descriptor));
            if (error_number == EWOULDBLOCK || error_number == EAGAIN) {
                return LockResult {.outcome = LockOutcome::Busy};
            }
            return LockResult {.detail = std::format("flock: {}", std::strerror(error_number))};
        }
        struct stat held {};
        struct stat named {};
        if (::fstat(descriptor, &held) == 0 && ::lstat(lock_path.c_str(), &named) == 0 && held.st_dev == named.st_dev
            && held.st_ino == named.st_ino) {
            // Owner text is diagnostic only; a failed write does not weaken the lock.
            [[maybe_unused]] const int truncated = ::ftruncate(descriptor, 0);
            [[maybe_unused]] const ssize_t written = ::write(descriptor, owner.data(), owner.size());
            return LockResult {.outcome = LockOutcome::Acquired, .handle = descriptor};
        }
        static_cast<void>(::close(descriptor));
    }
    return LockResult {.detail = "the lock file kept being replaced while locking it"};
}

auto release_lock_file(const Path& lock_path, const LockHandle descriptor) -> void {
    if (descriptor >= 0) {
        static_cast<void>(::unlink(lock_path.c_str()));
        static_cast<void>(::close(descriptor));
    }
}

#endif

} // namespace

struct OutputReservationSet::Impl {
    struct Claim {
        Path planned;
        Path resolved;
        Path lock_path;
        LockHandle lock {no_lock};
    };
    struct CreatedDirectory {
        Path path;
        EntryIdentity identity;
    };

    std::vector<Claim> claims;
    std::vector<CreatedDirectory> created_directories;

    Impl() = default;
    Impl(const Impl&) = delete;
    auto operator=(const Impl&) -> Impl& = delete;
    ~Impl() {
        release();
    }

    auto release() -> void {
        for (Claim& claim : claims) {
            release_lock_file(claim.lock_path, claim.lock);
            claim.lock = no_lock;
        }
        claims.clear();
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

// A lock file whose lock nobody holds belongs to a run that died: its owner is gone, so it is provably abandoned.
// Locking it here proves that; a live holder makes the attempt fail and the file is left alone.
auto sweep_abandoned_lock_files(const Path& directory) -> void {
    auto error = std::error_code {};
    auto stale = std::vector<Path> {};
    for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
        if (entry.path().filename().string().starts_with(".vidchopper-reserve-")
            && entry.path().extension() == ".lock") {
            stale.push_back(entry.path());
        }
    }
    for (const Path& lock_path : stale) {
        const LockResult lock = acquire_lock_file(lock_path, {});
        if (lock.outcome == LockOutcome::Acquired) {
            release_lock_file(lock_path, lock.handle);
        }
    }
}

struct InputKey {
    Path original;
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
    auto seen = std::map<std::string, Path> {};
    auto swept = std::set<std::string> {};
    const auto owner_text = std::format("{}\n", owner_id);

    for (const PlannedArtifact& artifact : artifacts) {
        const auto collide = [&](const CollisionReason reason, std::string detail, std::optional<Path> other = {}) {
            analysis.collisions.push_back(OutputCollision {
                .artifact = artifact,
                .reason = reason,
                .detail = std::move(detail),
                .conflicting_path = std::move(other),
            });
        };
        if (artifact.path.filename().empty()) {
            analysis.errors.push_back(
                std::format("Planned output '{}' has no file name.", path_to_utf8(artifact.path)));
            continue;
        }

        const Path parent = artifact.path.has_parent_path() ? artifact.path.parent_path() : Path {"."};
        if (acquire) {
            if (const std::string directory_error = ensure_directory(parent, *analysis.impl);
                !directory_error.empty()) {
                collide(directory_error.find("is not a directory") != std::string::npos
                        ? CollisionReason::ParentNotDirectory
                        : CollisionReason::Inaccessible,
                    directory_error);
                continue;
            }
        } else {
            // Read-only: look for a non-directory anywhere on the existing part of the parent chain.
            auto probe = parent;
            auto blocked = std::string {};
            while (!probe.empty()) {
                auto detail = std::string {};
                const EntryState state = entry_state(probe, detail);
                if (state == EntryState::Present) {
                    auto error = std::error_code {};
                    if (!std::filesystem::is_directory(probe, error)) {
                        blocked = std::format("'{}' exists and is not a directory.", path_to_utf8(probe));
                    }
                    break;
                }
                if (state == EntryState::Unknown) {
                    blocked = detail;
                    break;
                }
                const Path next = probe.parent_path();
                if (next == probe) {
                    break;
                }
                probe = next;
            }
            if (!blocked.empty()) {
                collide(blocked.find("is not a directory") != std::string::npos ? CollisionReason::ParentNotDirectory
                                                                                : CollisionReason::Inaccessible,
                    blocked);
                continue;
            }
        }

        const Path resolved = canonical_or_lexical(parent) / artifact.path.filename();
        const std::string key = path_key(resolved);
        if (acquire && swept.insert(path_key(resolved.parent_path())).second) {
            sweep_abandoned_lock_files(resolved.parent_path());
        }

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

        if (acquire) {
            const Path lock_path = lock_path_for(resolved.parent_path(), resolved.filename());
            const LockResult lock = acquire_lock_file(lock_path, owner_text);
            if (lock.outcome == LockOutcome::Busy) {
                collide(CollisionReason::ReservedByOtherRun,
                    std::format("'{}' is reserved by another run that is still active.", path_to_utf8(artifact.path)));
                continue;
            }
            if (lock.outcome == LockOutcome::Failed) {
                collide(CollisionReason::Inaccessible,
                    std::format("Could not reserve '{}': {}", path_to_utf8(artifact.path), lock.detail));
                continue;
            }
            analysis.impl->claims.push_back({
                .planned = artifact.path,
                .resolved = resolved,
                .lock_path = lock_path,
                .lock = lock.handle,
            });
        }

        // Checked after the lock is held: whoever published before we locked is visible now.
        auto detail = std::string {};
        const EntryState state = entry_state(resolved, detail);
        if (state == EntryState::Unknown) {
            collide(CollisionReason::Inaccessible, detail);
        } else if (state == EntryState::Present) {
            auto hard_link_of = std::optional<Path> {};
            for (const InputKey& input : inputs) {
                auto error = std::error_code {};
                if (std::filesystem::equivalent(resolved, input.original, error) && !error) {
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
    for (const Impl::Claim& claim : impl_->claims) {
        if (claim.planned == planned_path) {
            return claim.resolved;
        }
    }
    return {};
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
    // Otherwise the analysis releases everything it locked or created when it goes out of scope: all or none.
    return outcome;
}

auto inspect_outputs(const std::vector<PlannedArtifact>& artifacts,
    const std::vector<Path>& protected_inputs) -> std::vector<OutputCollision> {
    Analysis analysis = analyze(artifacts, protected_inputs, false, {});
    return std::move(analysis.collisions);
}

} // namespace vidchopper
