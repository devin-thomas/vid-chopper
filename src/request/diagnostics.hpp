#pragma once

#include "core/types.hpp"

#include <optional>
#include <string>
#include <vector>

namespace vidchopper {

enum class RequestErrorCode : u8 {
    InvalidArgument = 0,
    InvalidChapterSource = 1,
    InvalidSettings = 2,
    BatchPairing = 3,
    SourceUnavailable = 4,
    ProbeFailed = 5,
    EmbeddedChaptersMissing = 6,
    OutputPlanRejected = 7,
};

struct DiagnosticBounds {
    size_t max_entries {32};
    size_t max_message_bytes {1024};

    [[nodiscard]] auto operator==(const DiagnosticBounds&) const -> bool = default;
};

[[nodiscard]] auto unbounded_diagnostics() noexcept -> DiagnosticBounds;

struct RequestDiagnostic {
    RequestErrorCode code {RequestErrorCode::InvalidArgument};
    std::string message;
    std::optional<size_t> job_index;
    std::optional<u16> chapter_index;

    [[nodiscard]] auto operator==(const RequestDiagnostic&) const -> bool = default;
};

struct RequestDiagnostics {
    std::vector<RequestDiagnostic> entries;
    size_t omitted_count {0};

    [[nodiscard]] auto empty() const noexcept -> bool;
    [[nodiscard]] auto has_code(RequestErrorCode code) const noexcept -> bool;
    [[nodiscard]] auto operator==(const RequestDiagnostics&) const -> bool = default;
};

auto add_diagnostic(
    RequestDiagnostics& diagnostics, RequestDiagnostic diagnostic, const DiagnosticBounds& bounds) -> void;

} // namespace vidchopper
