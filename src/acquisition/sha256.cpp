#include "acquisition/sha256.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <fstream>

namespace vidchopper {

namespace {

constexpr auto round_constants = std::to_array<u32>({
    0x428a2f98,
    0x71374491,
    0xb5c0fbcf,
    0xe9b5dba5,
    0x3956c25b,
    0x59f111f1,
    0x923f82a4,
    0xab1c5ed5,
    0xd807aa98,
    0x12835b01,
    0x243185be,
    0x550c7dc3,
    0x72be5d74,
    0x80deb1fe,
    0x9bdc06a7,
    0xc19bf174,
    0xe49b69c1,
    0xefbe4786,
    0x0fc19dc6,
    0x240ca1cc,
    0x2de92c6f,
    0x4a7484aa,
    0x5cb0a9dc,
    0x76f988da,
    0x983e5152,
    0xa831c66d,
    0xb00327c8,
    0xbf597fc7,
    0xc6e00bf3,
    0xd5a79147,
    0x06ca6351,
    0x14292967,
    0x27b70a85,
    0x2e1b2138,
    0x4d2c6dfc,
    0x53380d13,
    0x650a7354,
    0x766a0abb,
    0x81c2c92e,
    0x92722c85,
    0xa2bfe8a1,
    0xa81a664b,
    0xc24b8b70,
    0xc76c51a3,
    0xd192e819,
    0xd6990624,
    0xf40e3585,
    0x106aa070,
    0x19a4c116,
    0x1e376c08,
    0x2748774c,
    0x34b0bcb5,
    0x391c0cb3,
    0x4ed8aa4a,
    0x5b9cca4f,
    0x682e6ff3,
    0x748f82ee,
    0x78a5636f,
    0x84c87814,
    0x8cc70208,
    0x90befffa,
    0xa4506ceb,
    0xbef9a3f7,
    0xc67178f2,
});

class Sha256 final {
public:
    auto update(const std::string_view bytes) -> void {
        for (const char byte : bytes) {
            block_[block_size_++] = static_cast<unsigned char>(byte);
            if (block_size_ == block_.size()) {
                compress();
                block_size_ = 0;
            }
        }
        total_bytes_ += bytes.size();
    }

    [[nodiscard]] auto finish() -> std::string {
        const u64 total_bits = total_bytes_ * 8;
        block_[block_size_++] = 0x80;
        if (block_size_ > 56) {
            while (block_size_ < block_.size()) {
                block_[block_size_++] = 0;
            }
            compress();
            block_size_ = 0;
        }
        while (block_size_ < 56) {
            block_[block_size_++] = 0;
        }
        for (auto shift = 56; shift >= 0; shift -= 8) {
            block_[block_size_++] = static_cast<unsigned char>((total_bits >> shift) & 0xff);
        }
        compress();

        constexpr auto digits = std::string_view {"0123456789abcdef"};
        auto text = std::string {};
        text.reserve(64);
        for (const u32 word : state_) {
            for (auto shift = 28; shift >= 0; shift -= 4) {
                text.push_back(digits[(word >> shift) & 0xf]);
            }
        }
        return text;
    }

private:
    auto compress() -> void {
        auto schedule = std::array<u32, 64> {};
        for (auto index = size_t {0}; index < 16; ++index) {
            schedule[index] = (static_cast<u32>(block_[index * 4]) << 24)
                | (static_cast<u32>(block_[index * 4 + 1]) << 16) | (static_cast<u32>(block_[index * 4 + 2]) << 8)
                | static_cast<u32>(block_[index * 4 + 3]);
        }
        for (auto index = size_t {16}; index < 64; ++index) {
            const u32 s0 =
                std::rotr(schedule[index - 15], 7) ^ std::rotr(schedule[index - 15], 18) ^ (schedule[index - 15] >> 3);
            const u32 s1 =
                std::rotr(schedule[index - 2], 17) ^ std::rotr(schedule[index - 2], 19) ^ (schedule[index - 2] >> 10);
            schedule[index] = schedule[index - 16] + s0 + schedule[index - 7] + s1;
        }
        auto working = state_;
        for (auto index = size_t {0}; index < 64; ++index) {
            const u32 sum1 = std::rotr(working[4], 6) ^ std::rotr(working[4], 11) ^ std::rotr(working[4], 25);
            const u32 choice = (working[4] & working[5]) ^ (~working[4] & working[6]);
            const u32 first = working[7] + sum1 + choice + round_constants[index] + schedule[index];
            const u32 sum0 = std::rotr(working[0], 2) ^ std::rotr(working[0], 13) ^ std::rotr(working[0], 22);
            const u32 majority = (working[0] & working[1]) ^ (working[0] & working[2]) ^ (working[1] & working[2]);
            const u32 second = sum0 + majority;
            working[7] = working[6];
            working[6] = working[5];
            working[5] = working[4];
            working[4] = working[3] + first;
            working[3] = working[2];
            working[2] = working[1];
            working[1] = working[0];
            working[0] = first + second;
        }
        for (auto index = size_t {0}; index < state_.size(); ++index) {
            state_[index] += working[index];
        }
    }

    std::array<u32, 8> state_ {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::array<unsigned char, 64> block_ {};
    size_t block_size_ {0};
    u64 total_bytes_ {0};
};

} // namespace

auto sha256_hex(const std::string_view bytes) -> std::string {
    auto hash = Sha256 {};
    hash.update(bytes);
    return hash.finish();
}

auto sha256_hex_of_file(const Path& path) -> std::optional<std::string> {
    auto stream = std::ifstream {path, std::ios::binary};
    if (!stream) {
        return std::nullopt;
    }
    auto hash = Sha256 {};
    auto buffer = std::array<char, 64 * 1024> {};
    while (stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || stream.gcount() > 0) {
        hash.update(std::string_view {buffer.data(), static_cast<size_t>(stream.gcount())});
    }
    if (stream.bad()) {
        return std::nullopt;
    }
    return hash.finish();
}

} // namespace vidchopper
