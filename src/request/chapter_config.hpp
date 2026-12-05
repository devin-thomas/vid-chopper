#pragma once

#include "core/models.hpp"
#include "core/types.hpp"
#include "request/diagnostics.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vidchopper {

enum class ChapterFileFormat : u8 {
    Json = 0,
    Yaml = 1,
};

struct ChapterConfig {
    u32 schema_version {1};
    std::vector<ChapterSegment> chapters {};
    ExportSettings settings {};

    [[nodiscard]] auto operator==(const ChapterConfig&) const -> bool = default;
};

struct ChapterConfigLoadResult {
    bool success {false};
    ChapterConfig config {};
    std::string error_message {};
    RequestDiagnostics diagnostics {};
    std::string document_digest {};

    [[nodiscard]] auto ok() const noexcept -> bool;
    [[nodiscard]] auto operator==(const ChapterConfigLoadResult&) const -> bool = default;
};

[[nodiscard]] auto chapter_file_format_for_path(const Path& path) -> std::optional<ChapterFileFormat>;

// Parses and validates ChapterFile v1 text that is already in memory. `origin` names the document in
// diagnostics, such as a file path or "inline chapters". `document_digest` is an FNV-1a 64 change-detection
// hash of the exact document text, not a security digest.
[[nodiscard]] auto parse_chapter_config(std::string_view document,
    ChapterFileFormat format,
    std::string_view origin,
    u64 source_duration_ms,
    const ExportSettings& base_settings,
    const DiagnosticBounds& bounds = {}) -> ChapterConfigLoadResult;

[[nodiscard]] auto load_chapter_config(const Path& config_path,
    u64 source_duration_ms,
    const ExportSettings& base_settings,
    const DiagnosticBounds& bounds = {}) -> ChapterConfigLoadResult;

} // namespace vidchopper
