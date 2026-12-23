#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace fuzz_support {

// A broken promise about parsed data ends the run like a sanitizer finding does, so libFuzzer keeps the input.
inline auto require(const bool condition, const std::string_view promise) -> void {
    if (!condition) {
        std::fprintf(stderr, "BROKEN PROMISE: %.*s\n", static_cast<int>(promise.size()), promise.data());
        std::abort();
    }
}

[[nodiscard]] inline auto text_of(const std::uint8_t* const data, const size_t size) -> std::string {
    return std::string {reinterpret_cast<const char*>(data), size};
}

} // namespace fuzz_support
