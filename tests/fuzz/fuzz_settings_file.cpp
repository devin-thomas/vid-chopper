// The settings INI files of the command line and the window. A zero byte separates the window's file from the command
// line's, as with --use-gui-config.

#include "core/command_builder.hpp"
#include "core/path_utils.hpp"
#include "fuzz_support.hpp"
#include "request/settings_resolution.hpp"

#include <format>

#include <sys/mman.h>
#include <unistd.h>

using namespace vidchopper;

namespace {

// A file that exists only in memory, readable through its /proc path.
class MemoryFile final {
public:
    explicit MemoryFile(const std::string_view text)
        : descriptor_ {::memfd_create("settings", 0)} {
        fuzz_support::require(descriptor_ >= 0, "a memory file can be created");
        fuzz_support::require(
            ::write(descriptor_, text.data(), text.size()) == static_cast<ssize_t>(text.size()), "it can be written");
    }
    MemoryFile(const MemoryFile&) = delete;
    auto operator=(const MemoryFile&) -> MemoryFile& = delete;
    ~MemoryFile() {
        ::close(descriptor_);
    }

    [[nodiscard]] auto path() const -> Path {
        return path_from_utf8(std::format("/proc/self/fd/{}", descriptor_));
    }

private:
    int descriptor_ {-1};
};

} // namespace

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* const data, const size_t size) -> int {
    const std::string text = fuzz_support::text_of(data, size);
    const size_t separator = text.find('\0');
    const auto cli = MemoryFile {std::string_view {text}.substr(0, separator)};
    const auto gui = MemoryFile {
        separator == std::string::npos ? std::string_view {} : std::string_view {text}.substr(separator + 1)};
    const CliResolvedSettings loaded = load_cli_settings(CliSettingsPaths {
        .cli_settings_path = cli.path(),
        .gui_settings_path = gui.path(),
        .use_gui_config = true,
    });
    const ExportSettings& settings = loaded.export_settings;
    fuzz_support::require(loaded.loaded_cli_settings && loaded.loaded_gui_settings, "both files are read");
    fuzz_support::require(settings.x264_crf <= 51 && settings.nvenc_cq <= 51, "quality values stay in range");
    fuzz_support::require(settings.overwrite_mode <= OverwriteMode::Skip, "the overwrite mode is a known one");

    const auto metadata = VideoMetadata {
        .source_path = path_from_utf8("/videos/event.mkv"), .duration_ms = 60000, .source_extension = ".mkv"};
    const auto chapter = ChapterSegment {.name = "Opening", .end_ms = 60000};
    const Path output = output_path_for(metadata, chapter, 0, path_from_utf8("/videos/clips"), settings);
    fuzz_support::require(output.parent_path() == path_from_utf8("/videos/clips"), "a clip stays in its folder");
    fuzz_support::require(!build_ffmpeg_command(metadata, chapter, output, settings, EncoderEnvironment {}).empty(),
        "a command is built");
    return 0;
}
