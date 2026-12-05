#include "request/diagnostics.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace vidchopper {

namespace {

constexpr auto truncation_suffix = std::string_view {"..."};

[[nodiscard]] auto is_utf8_continuation(const char character) -> bool {
    return (static_cast<unsigned char>(character) & 0xC0U) == 0x80U;
}

auto bound_message(std::string& message, const size_t max_bytes) -> void {
    if (message.size() <= max_bytes) {
        return;
    }

    const size_t suffix_bytes = (std::min)(truncation_suffix.size(), max_bytes);
    auto keep = max_bytes - suffix_bytes;
    while (keep > 0 && is_utf8_continuation(message[keep])) {
        --keep;
    }
    message.resize(keep);
    message.append(truncation_suffix.substr(0, suffix_bytes));
}

} // namespace

auto unbounded_diagnostics() noexcept -> DiagnosticBounds {
    return DiagnosticBounds {
        .max_entries = (std::numeric_limits<size_t>::max)(),
        .max_message_bytes = (std::numeric_limits<size_t>::max)(),
    };
}

auto RequestDiagnostics::empty() const noexcept -> bool {
    return entries.empty() && omitted_count == 0;
}

auto RequestDiagnostics::has_code(const RequestErrorCode code) const noexcept -> bool {
    return std::ranges::any_of(entries, [code](const RequestDiagnostic& entry) -> bool { return entry.code == code; });
}

auto add_diagnostic(
    RequestDiagnostics& diagnostics, RequestDiagnostic diagnostic, const DiagnosticBounds& bounds) -> void {
    if (diagnostics.entries.size() >= bounds.max_entries) {
        ++diagnostics.omitted_count;
        return;
    }

    bound_message(diagnostic.message, bounds.max_message_bytes);
    diagnostics.entries.push_back(std::move(diagnostic));
}

} // namespace vidchopper
