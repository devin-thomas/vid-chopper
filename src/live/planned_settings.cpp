#include "live/planned_settings.hpp"

#include "core/types.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>

namespace vidchopper::live {

namespace {

constexpr auto texts = std::to_array<std::pair<std::string_view, std::string ExportSettings::*>>({
    {"naming_pattern", &ExportSettings::naming_pattern},
    {"x264_preset", &ExportSettings::x264_preset},
    {"nvenc_preset", &ExportSettings::nvenc_preset},
    {"video_toolbox_preset", &ExportSettings::video_toolbox_preset},
});

constexpr auto switches = std::to_array<std::pair<std::string_view, bool ExportSettings::*>>({
    {"auto_detect_gpu", &ExportSettings::auto_detect_gpu},
    {"sanitize_file_names", &ExportSettings::sanitize_file_names},
    {"write_json_manifest", &ExportSettings::write_json_manifest},
    {"write_csv_manifest", &ExportSettings::write_csv_manifest},
    {"copy_source_metadata", &ExportSettings::copy_source_metadata},
    {"stop_on_first_error", &ExportSettings::stop_on_first_error},
    {"verify_output_durations", &ExportSettings::verify_output_durations},
});

struct SmallNumber {
    std::string_view name;
    u8 ExportSettings::*member;
    u8 smallest;
    u8 largest;
};

constexpr auto numbers = std::to_array<SmallNumber>({
    {"index_padding", &ExportSettings::index_padding, 1, 6},
    {"crf", &ExportSettings::x264_crf, 0, 51},
    {"cq", &ExportSettings::nvenc_cq, 0, 51},
    {"video_toolbox_quality", &ExportSettings::video_toolbox_quality, 0, 100},
    {"threads", &ExportSettings::ffmpeg_threads, 0, 255},
});

template <typename Mode>
[[nodiscard]] auto read_mode(const Json& planned, const char* const name, const Mode largest, Mode& mode) -> bool {
    const auto found = planned.find(name);
    if (found == planned.end() || !found->is_number_unsigned() || found->get<u64>() > static_cast<u64>(largest)) {
        return false;
    }
    mode = static_cast<Mode>(found->get<u8>());
    return true;
}

} // namespace

auto planned_settings_json(const ExportSettings& settings) -> Json {
    auto json = Json {
        {"encoder", static_cast<u8>(settings.encoder_kind)},
        {"audio", static_cast<u8>(settings.audio_mode)},
        {"container", static_cast<u8>(settings.container_mode)},
        {"seek", static_cast<u8>(settings.seek_mode)},
        {"aac_bitrate_kbps", settings.aac_bitrate_kbps},
    };
    for (const auto& [name, member] : texts) {
        json[std::string {name}] = settings.*member;
    }
    for (const auto& [name, member] : switches) {
        json[std::string {name}] = settings.*member;
    }
    for (const SmallNumber& number : numbers) {
        json[std::string {number.name}] = settings.*number.member;
    }
    return json;
}

auto apply_planned_settings(const Json& planned, ExportSettings& settings) -> bool {
    if (!planned.is_object()) {
        return false;
    }
    auto changed = ExportSettings {settings};
    if (!read_mode(planned, "encoder", EncoderKind::HevcVideoToolbox, changed.encoder_kind)
        || !read_mode(planned, "audio", AudioMode::Aac, changed.audio_mode)
        || !read_mode(planned, "container", ContainerMode::Mkv, changed.container_mode)
        || !read_mode(planned, "seek", SeekMode::Fast, changed.seek_mode)) {
        return false;
    }
    const auto bitrate = planned.find("aac_bitrate_kbps");
    if (bitrate == planned.end() || !bitrate->is_number_unsigned() || bitrate->get<u64>() > 512) {
        return false;
    }
    changed.aac_bitrate_kbps = bitrate->get<u16>();
    const bool texts_read = std::ranges::all_of(texts, [&](const auto& text) {
        const auto found = planned.find(std::string {text.first});
        if (found == planned.end() || !found->is_string()) {
            return false;
        }
        changed.*text.second = found->template get<std::string>();
        return true;
    });
    const bool switches_read = std::ranges::all_of(switches, [&](const auto& option) {
        const auto found = planned.find(std::string {option.first});
        if (found == planned.end() || !found->is_boolean()) {
            return false;
        }
        changed.*option.second = found->template get<bool>();
        return true;
    });
    const bool numbers_read = std::ranges::all_of(numbers, [&](const SmallNumber& number) {
        const auto found = planned.find(std::string {number.name});
        if (found == planned.end() || !found->is_number_unsigned() || found->get<u64>() < number.smallest
            || found->get<u64>() > number.largest) {
            return false;
        }
        changed.*number.member = found->get<u8>();
        return true;
    });
    if (!texts_read || !switches_read || !numbers_read) {
        return false;
    }
    settings = std::move(changed);
    return true;
}

} // namespace vidchopper::live
