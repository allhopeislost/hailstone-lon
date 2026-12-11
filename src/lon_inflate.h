#pragma once

// A thin wrapper over the system's zlib: inflates one complete zlib stream (header, deflate data, Adler-32 trailer)
// into memory, never producing more than a caller-given number of bytes. Pure: no file access.
//
// Used for the card game's record stores (one zlib stream per record) and for the compressed files in its Qt resource
// bundles. Malformed input, a stream that ends early, bytes after the stream's end, or output over the limit all end in
// an error result; nothing throws.

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace lon::inflate {

// zlib takes the input length as a 32-bit count; longer input is refused rather than fed in pieces.
inline constexpr std::size_t kMaxInputBytes = 0xffffffffu;

struct Result {
    std::optional<std::vector<std::byte>> bytes; // set on success
    std::string error;                           // when `bytes` is empty: why
};

// Inflates `input`, which must hold exactly one zlib stream and nothing after it. Fails when the stream would produce
// more than `max_output` bytes.
Result zlib_stream(std::span<const std::byte> input, std::size_t max_output);

} // namespace lon::inflate
