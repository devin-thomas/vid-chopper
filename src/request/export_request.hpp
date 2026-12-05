#pragma once

#include "core/types.hpp"
#include "request/chapter_config.hpp"
#include "request/settings_resolution.hpp"

#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace vidchopper {

enum class ChapterSourceKind : u8 {
    Inline = 0,
    File = 1,
    Embedded = 2,
};

// ChapterFile v1 text carried in the request itself; parsed and validated like a file, never written out.
struct InlineChapterSource {
    std::string document;
    ChapterFileFormat format {ChapterFileFormat::Json};

    [[nodiscard]] auto operator==(const InlineChapterSource&) const -> bool = default;
};

struct FileChapterSource {
    Path path;

    [[nodiscard]] auto operator==(const FileChapterSource&) const -> bool = default;
};

struct EmbeddedChapterSource {
    [[nodiscard]] auto operator==(const EmbeddedChapterSource&) const -> bool = default;
};

using ChapterSourceRequest = std::variant<InlineChapterSource, FileChapterSource, EmbeddedChapterSource>;

[[nodiscard]] inline auto chapter_source_kind(
    const ChapterSourceRequest& chapter_source) noexcept -> ChapterSourceKind {
    if (std::holds_alternative<InlineChapterSource>(chapter_source)) {
        return ChapterSourceKind::Inline;
    }
    if (std::holds_alternative<FileChapterSource>(chapter_source)) {
        return ChapterSourceKind::File;
    }
    return ChapterSourceKind::Embedded;
}

// One Source with exactly one ChapterSource.
struct JobRequest {
    Path source_path;
    ChapterSourceRequest chapter_source {EmbeddedChapterSource {}};
    std::optional<Path> output_directory;
    SettingsOverrides settings;

    [[nodiscard]] auto operator==(const JobRequest&) const -> bool = default;
};

struct ExportRequest {
    std::vector<JobRequest> jobs;

    [[nodiscard]] auto operator==(const ExportRequest&) const -> bool = default;
};

// The existing directory pairing forms: one Source or a Source directory, with one ChapterFile, a ChapterFile
// directory, or embedded chapters. Expands to an ExportRequest.
struct BatchRequest {
    Path source_path;
    std::optional<Path> chapter_source_path;
    bool use_embedded_chapters {false};
    std::optional<Path> output_directory;
    SettingsOverrides settings;

    [[nodiscard]] auto operator==(const BatchRequest&) const -> bool = default;
};

} // namespace vidchopper
