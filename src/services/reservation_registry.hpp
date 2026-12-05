#pragma once

#include "core/types.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace vidchopper {

// The cross-process bookkeeping behind output reservations.
//
// Every destination directory has one small registry file, `.vidchopper-reserve-registry`, listing the file names
// that live reservation sets of any process have claimed there. Whoever changes the registry holds an exclusive
// operating-system lock on it for the few milliseconds the change takes, then closes it: a reservation set costs no
// open handle per output and none per directory.
//
// Which entries belong to a live run is decided by one liveness lock per process, not per output or directory. The
// first reservation set of a process takes it; it is held until the last set is released, and the registry records
// where it is. Any other process proves an owner is gone by finding that lock free or its file missing, which the
// operating system arranges when the process dies by any means (flock on POSIX; a share-nothing, delete-on-close
// handle on Windows). An owner that cannot be inspected (no permission to look) is treated as alive.

// Names one reservation set: the process that holds it, where that process's liveness lock is, and which set of
// that process it is.
struct SetIdentity {
    std::string token;
    std::string lock_path;
    u64 set {0};
};

// A reference on this process's liveness lock. Taking the first one creates the lock; dropping the last releases
// it. Move-only.
class OwnerLease final {
public:
    OwnerLease() noexcept = default;
    OwnerLease(const OwnerLease&) = delete;
    auto operator=(const OwnerLease&) -> OwnerLease& = delete;
    OwnerLease(OwnerLease&& other) noexcept;
    auto operator=(OwnerLease&& other) noexcept -> OwnerLease&;
    ~OwnerLease();

    // An empty lease (valid() is false) and an explanation in `detail` when the lock could not be created.
    [[nodiscard]] static auto acquire(std::string& detail) -> OwnerLease;

    [[nodiscard]] auto valid() const noexcept -> bool;
    [[nodiscard]] auto identity() const noexcept -> const SetIdentity&;

private:
    auto drop() noexcept -> void;

    SetIdentity identity_;
    bool held_ {false};
};

struct RegistryReservation {
    // Empty on success. Otherwise the registry could not be read or written, and nothing was added.
    std::string failure;
    // One flag per requested name: true when the name now belongs to this set, false when a live run holds it.
    std::vector<bool> reserved;
};

// Adds `names` (case-folded file names, unique) to the registry of `directory` for the set, except the names a
// live run of any process already holds. Entries of owners that are gone are removed on the way. Creates the
// registry when it is missing.
[[nodiscard]] auto registry_reserve(const Path& directory,
    const SetIdentity& set,
    std::string_view label,
    const std::vector<std::string>& names) -> RegistryReservation;

// Removes the set's entries from the registry of `directory`, and the registry itself when no live entry remains.
// Returns an explanation when the registry could not be updated; empty otherwise (including when it is gone).
[[nodiscard]] auto registry_release(const Path& directory, const SetIdentity& set) -> std::string;

} // namespace vidchopper
