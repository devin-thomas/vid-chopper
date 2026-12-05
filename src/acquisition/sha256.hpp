#pragma once

#include "core/types.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace vidchopper {

// SHA-256 as 64 lowercase hexadecimal characters (FIPS 180-4).
[[nodiscard]] auto sha256_hex(std::string_view bytes) -> std::string;

// SHA-256 of a regular file read in chunks, or nothing when it cannot be read.
[[nodiscard]] auto sha256_hex_of_file(const Path& path) -> std::optional<std::string>;

} // namespace vidchopper
