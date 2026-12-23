// The configuration files of the agent clients VidChopper registers itself with, which hold other people's settings.
// The first byte picks JSON, TOML or an install manifest.

#include "acquisition/config_text.hpp"
#include "acquisition/install_manifest.hpp"
#include "fuzz_support.hpp"

#include <algorithm>

using namespace vidchopper;

namespace {

using OrderedJson = nlohmann::ordered_json;

// True when every byte of `original` that is not white space is still in `edited`, in order. The blank inside an empty
// object is laid out again when the object gets its first member.
[[nodiscard]] auto keeps_the_text(const std::string_view original, const std::string_view edited) -> bool {
    constexpr auto blank = std::string_view {" \t\r\n"};
    auto position = original.find_first_not_of(blank);
    for (const char character : edited) {
        if (position != std::string_view::npos && original[position] == character) {
            position = original.find_first_not_of(blank, position + 1);
        }
    }
    return position == std::string_view::npos;
}

auto check_json(const std::string& text) -> void {
    const auto parents = std::vector<std::string> {"mcpServers"};
    const auto value =
        OrderedJson {{"command", "/opt/VidChopper/VidChopperMCP"}, {"args", OrderedJson::array({"--x"})}};
    const std::string_view name {"vidchopper"};
    const JsonMemberLookup before = json_lookup_member(text, parents, name);
    fuzz_support::require(before.valid || !before.error.empty(), "an unreadable JSON file says where");
    static_cast<void>(parse_json_tolerant(text));

    const TextEditResult inserted = json_insert_member(text, parents, name, value);
    fuzz_support::require(inserted.ok == (before.valid && !before.parent_not_object && !before.member_exists),
        "only a safe insert is done");
    if (inserted.ok) {
        const JsonMemberLookup after = json_lookup_member(inserted.text, parents, name);
        fuzz_support::require(after.valid && after.member_exists, "an inserted entry can be found");
        const std::optional<nlohmann::json> read = parse_json_tolerant(after.value_text);
        fuzz_support::require(read.has_value() && *read == nlohmann::json(value), "an inserted entry reads back equal");
        fuzz_support::require(before.parent_exists ? keeps_the_text(text, inserted.text) : true, "nothing is lost");
        const TextEditResult removed = json_remove_member(inserted.text, parents, name);
        fuzz_support::require(removed.ok, "an inserted entry can be removed");
        const JsonMemberLookup gone = json_lookup_member(removed.text, parents, name);
        fuzz_support::require(gone.valid && !gone.member_exists, "a removed entry is gone and the file is still valid");
        static_cast<void>(unified_diff(text, inserted.text, "a", "b"));
    }
    if (before.member_exists) {
        const TextEditResult removed = json_remove_member(text, parents, name);
        fuzz_support::require(removed.ok, "an entry that exists can be removed");
        fuzz_support::require(
            json_lookup_member(removed.text, parents, name).valid, "the file is valid after a removal");
    }
}

auto check_toml(const std::string& text) -> void {
    const std::string_view name {"vidchopper"};
    const std::string_view command {"/opt/Vid Chopper/VidChopperMCP"};
    const auto args = std::vector<std::string> {"--log-level", "it's \"quoted\"\n"};
    const TomlServerLookup before = toml_lookup_server(text, name);
    if (before.found || before.malformed || before.unsupported_shape) {
        static_cast<void>(toml_remove_server(text, name));
        return;
    }
    const TextEditResult appended = toml_append_server(text, name, command, args);
    if (!appended.ok) {
        return;
    }
    fuzz_support::require(appended.text.starts_with(text), "an appended table leaves the file above it alone");
    const TomlServerLookup after = toml_lookup_server(appended.text, name);
    fuzz_support::require(after.found && !after.unsupported_shape, "an appended server can be found");
    fuzz_support::require(after.command == command && after.args == args, "an appended server reads back equal");
    const TextEditResult removed = toml_remove_server(appended.text, name);
    fuzz_support::require(removed.ok, "an appended server can be removed");
    fuzz_support::require(!toml_lookup_server(removed.text, name).found, "a removed server is gone");
    fuzz_support::require(removed.text.starts_with(text.substr(0, text.find_last_not_of("\r\n \t") + 1)),
        "a removal leaves the rest of the file alone");
}

} // namespace

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* const data, const size_t size) -> int {
    if (size == 0) {
        return 0;
    }
    const std::string text = fuzz_support::text_of(data + 1, size - 1);
    switch (data[0] % 3) {
    case 0:
        check_json(text);
        break;
    case 1:
        check_toml(text);
        break;
    case 2:
        if (const ManifestParse parsed = parse_install_manifest(text); parsed.manifest.has_value()) {
            const ManifestParse again = parse_install_manifest(
                install_manifest_json(*parsed.manifest).dump(2, ' ', false, OrderedJson::error_handler_t::replace));
            fuzz_support::require(again.manifest == parsed.manifest, "an install manifest survives being written");
        } else {
            fuzz_support::require(!parsed.error.empty(), "a refused install manifest says why");
        }
        static_cast<void>(parse_mcp_descriptor(text));
        break;
    }
    return 0;
}
