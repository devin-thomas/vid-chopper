#include "acquisition/sha256.hpp"
#include "acquisition_test_support.hpp"

#include <string>

using namespace vidchopper;

// The vectors are FIPS 180-4 / NIST CAVP examples.
auto main() -> int {
    const auto empty = std::string {"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"};
    test_support::expect_eq(sha256_hex(""), empty, "empty input");

    const auto abc = std::string {"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"};
    test_support::expect_eq(sha256_hex("abc"), abc, "abc");

    // 56 bytes: the padding spills into a second block.
    const auto two_blocks = std::string {"248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"};
    test_support::expect_eq(
        sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"), two_blocks, "two block message");

    // One million 'a', fed through the file reader in chunks.
    acq_test::TempDir directory {"sha"};
    const Path file = directory.path() / "million.bin";
    acq_test::write_file(file, std::string(1000000, 'a'));
    const auto million = std::string {"cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"};
    test_support::expect_eq(sha256_hex_of_file(file).value_or(""), million, "one million a through the file reader");

    test_support::expect_true(
        !sha256_hex_of_file(directory.path() / "missing").has_value(), "missing file has no hash");
    return 0;
}
