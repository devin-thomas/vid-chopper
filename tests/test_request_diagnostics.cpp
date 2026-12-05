#include "request/diagnostics.hpp"
#include "test_support.hpp"

#include <string>
#include <utility>

using namespace vidchopper;

namespace {

[[nodiscard]] auto make_diagnostic(const RequestErrorCode code, std::string message) -> RequestDiagnostic {
    return RequestDiagnostic {.code = code, .message = std::move(message)};
}

} // namespace

auto main() -> int {
    const auto bounds = DiagnosticBounds {.max_entries = 3, .max_message_bytes = 16};
    auto diagnostics = RequestDiagnostics {};
    test_support::expect_true(diagnostics.empty(), "a new list should be empty");

    for (auto index = 0; index < 5; ++index) {
        add_diagnostic(diagnostics, make_diagnostic(RequestErrorCode::BatchPairing, "pairing problem"), bounds);
    }
    const auto expected_entries = size_t {3};
    const auto expected_omitted = size_t {2};
    test_support::expect_eq(diagnostics.entries.size(), expected_entries, "entries should stop at the bound");
    test_support::expect_eq(diagnostics.omitted_count, expected_omitted, "extra entries should be counted");
    test_support::expect_true(!diagnostics.empty(), "a list with entries is not empty");
    test_support::expect_true(diagnostics.has_code(RequestErrorCode::BatchPairing), "the added code should be found");
    test_support::expect_true(!diagnostics.has_code(RequestErrorCode::ProbeFailed), "other codes are not present");

    auto truncated = RequestDiagnostics {};
    const std::string long_message(40, 'x');
    add_diagnostic(truncated, make_diagnostic(RequestErrorCode::InvalidArgument, long_message), bounds);
    const auto expected_message = std::string {"xxxxxxxxxxxxx..."};
    test_support::expect_eq(truncated.entries.front().message, expected_message, "long messages should be cut");

    auto multibyte = RequestDiagnostics {};
    auto accented = std::string {};
    for (auto index = 0; index < 20; ++index) {
        accented += "\xC3\xA9";
    }
    add_diagnostic(multibyte, make_diagnostic(RequestErrorCode::InvalidArgument, accented), bounds);
    const std::string& cut = multibyte.entries.front().message;
    const auto maximum_bytes = size_t {16};
    test_support::expect_true(cut.size() <= maximum_bytes, "a cut message should respect the byte bound");
    test_support::expect_true(cut.ends_with("..."), "a cut message should end with an ellipsis");
    const std::string without_ellipsis = cut.substr(0, cut.size() - 3);
    test_support::expect_eq(without_ellipsis.size() % 2, size_t {0}, "two-byte characters should stay whole");

    auto unbounded = RequestDiagnostics {};
    for (auto index = 0; index < 500; ++index) {
        add_diagnostic(
            unbounded, make_diagnostic(RequestErrorCode::InvalidArgument, long_message), unbounded_diagnostics());
    }
    const auto expected_unbounded = size_t {500};
    test_support::expect_eq(unbounded.entries.size(), expected_unbounded, "unbounded lists should keep every entry");
    test_support::expect_eq(unbounded.omitted_count, size_t {0}, "unbounded lists should omit nothing");
    return 0;
}
