#include "request/settings_resolution.hpp"
#include "test_support.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace vidchopper;

namespace {

auto write_text(const Path& path, const std::string& text) -> void {
    std::filesystem::create_directories(path.parent_path());
    auto stream = std::ofstream {path};
    stream << text;
}

[[nodiscard]] auto entry_count(const Path& directory) -> size_t {
    auto count = size_t {0};
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator {directory}) {
        static_cast<void>(entry);
        ++count;
    }
    return count;
}

} // namespace

auto main() -> int {
    const Path root = std::filesystem::temp_directory_path() / "vidchopper-request-settings-tests";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    const auto defaults = ExportSettings {};
    const auto overrides = SettingsOverrides {
        .crf = 21,
        .cq = 30,
        .threads = 4,
        .preset = "fast",
        .stop_on_first_error = true,
        .verify_output_durations = false,
        .encoder_kind = EncoderKind::X264,
    };
    const ExportSettings applied = apply_settings_overrides(defaults, overrides);
    test_support::expect_eq(applied.x264_crf, u8 {21}, "crf override");
    test_support::expect_eq(applied.nvenc_cq, u8 {30}, "cq override");
    test_support::expect_eq(applied.ffmpeg_threads, u8 {4}, "thread override");
    test_support::expect_eq(applied.x264_preset, std::string {"fast"}, "x264 preset override");
    test_support::expect_eq(applied.nvenc_preset, std::string {"fast"}, "nvenc preset override");
    test_support::expect_true(applied.stop_on_first_error, "stop-on-first-error override");
    test_support::expect_true(!applied.verify_output_durations, "verification override");
    test_support::expect_eq(applied.encoder_kind, EncoderKind::X264, "encoder override");

    const ExportSettings untouched = apply_settings_overrides(defaults, SettingsOverrides {});
    test_support::expect_true(untouched == defaults, "empty overrides should change nothing");

    auto stop_enabled = ExportSettings {};
    stop_enabled.stop_on_first_error = true;
    const ExportSettings still_stopping = apply_settings_overrides(stop_enabled, SettingsOverrides {});
    test_support::expect_true(still_stopping.stop_on_first_error, "an absent override keeps the stored value");

    test_support::expect_true(validate_settings_overrides(overrides).empty(), "supported overrides are accepted");
    const std::vector<std::string> problems = validate_settings_overrides(SettingsOverrides {
        .crf = 52,
        .cq = 99,
        .preset = "fast\tslow",
        .encoder_kind = static_cast<EncoderKind>(9),
    });
    const auto expected_problems = size_t {4};
    test_support::expect_eq(problems.size(), expected_problems, "each unsupported value gets one problem");

    const Path settings_file = root / "config" / "VidChopperCLI.ini";
    const auto request = SettingsResolutionRequest {
        .executable_path = root / "bin" / "VidChopperCLI",
        .config_options = ConfigPathOptions {.explicit_path = settings_file},
    };
    const auto entries_before = entry_count(root);
    const SettingsResolution missing = resolve_settings(request);
    test_support::expect_true(missing.ok(), "an explicit settings path resolves");
    test_support::expect_true(!missing.loaded.loaded_cli_settings, "a missing settings file is not loaded");
    test_support::expect_eq(missing.loaded.export_settings.overwrite_mode, OverwriteMode::Overwrite, "CLI default");
    test_support::expect_eq(entry_count(root), entries_before, "resolving settings must not create anything");
    test_support::expect_true(!std::filesystem::exists(settings_file.parent_path()), "no settings directory appears");

    write_text(settings_file, "x264_crf=25\nstop_on_first_error=true\n");
    const std::string stored_before = "x264_crf=25\nstop_on_first_error=true\n";
    const SettingsResolution stored = resolve_settings(request);
    test_support::expect_true(stored.loaded.loaded_cli_settings, "an existing settings file is read");
    test_support::expect_eq(stored.loaded.export_settings.x264_crf, u8 {25}, "stored crf");
    test_support::expect_true(stored.loaded.export_settings.stop_on_first_error, "stored stop-on-first-error");
    {
        // Closed before the folder is removed: Windows cannot delete a file that is still open.
        auto reread = std::ifstream {settings_file};
        auto stored_after = std::string {std::istreambuf_iterator<char> {reread}, std::istreambuf_iterator<char> {}};
        test_support::expect_eq(stored_after, stored_before, "reading settings must not rewrite the file");
    }

    const auto conflicting = SettingsResolutionRequest {
        .executable_path = root / "bin" / "VidChopperCLI",
        .config_options = ConfigPathOptions {.explicit_path = settings_file, .portable = true},
    };
    test_support::expect_true(!resolve_settings(conflicting).ok(), "conflicting config options are reported");

    std::filesystem::remove_all(root);
    return 0;
}
