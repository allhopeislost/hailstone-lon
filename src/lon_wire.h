#pragma once

// The card game's serialization format: the encoding its network messages and its saved collection file share. Pure:
// no file, network or host access here.
//
// Every rule below was checked against the game's library (LegendsOfNorrath.dll, addresses in the comments) or against
// a real collection file decoding exactly to its end; anything not checked is left out.
//
// Reading never throws and never reads past the data: the first problem puts the Reader into a failed state that keeps
// the reason, and every later read returns a default value without moving. Callers read a whole object and check ok()
// once at the end.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "hailstone_byte_io.h"

namespace lon::wire {

// --- Compact integer (reader 0x10097620, writer 0x100978c0) ---
// A signed 32-bit value v is stored as m = (v < 0 ? ~v : v), a magnitude of at most 31 bits. The first byte holds
// m's low nibble, a "complemented" flag and how many bytes follow; the bytes that follow hold m >> 4, low byte first.
inline constexpr unsigned kCompactNibbleBits = 4;
inline constexpr std::uint8_t kCompactNibbleMask = 0x0f;
inline constexpr std::uint8_t kCompactComplementFlag = 0x10;
inline constexpr unsigned kCompactExtraCountShift = 5;
inline constexpr unsigned kBitsPerByte = 8;
// The writer never emits more than four extra bytes; with four, the last one carries only m's top nibble.
inline constexpr std::size_t kCompactMaxExtraBytes = 4;
inline constexpr std::size_t kCompactMinBytes = 1;
inline constexpr std::size_t kCompactMaxBytes = kCompactMinBytes + kCompactMaxExtraBytes;

// --- String (reader 0x10097a00, writer 0x100979c0) ---
// Compact length (the bytes, not counting the terminator), the bytes, then one NUL.
inline constexpr std::size_t kStringTerminatorBytes = 1;
// The game's reader refuses longer strings (0x10097a00).
inline constexpr std::uint32_t kMaxStringLength = 0x1400000;
inline constexpr std::size_t kStringMinBytes = kCompactMinBytes + kStringTerminatorBytes;

// --- Object header (reader 0x10176ca0, writer 0x10176c40) ---
// Compact class ID, then compact version. A class that derives from another serializable class writes one header per
// level, and each level writes the most-derived class's ID and version (the writer and reader ask the object through
// virtual calls). How many levels a given message family has is the caller's knowledge.
struct Header {
    std::int32_t class_id = 0;
    std::int32_t version = 0;
    bool operator==(const Header&) const = default;
};
inline constexpr std::size_t kHeaderMinBytes = 2 * kCompactMinBytes;
// No message family is known to have more levels than this; a larger request is a programming error.
inline constexpr std::size_t kMaxHeaderLevels = 8;

// --- Lists ---
// A compact count, then the elements (0x10077790 for a list of instance IDs). The game treats a count <= 0 as empty; this
// reader refuses a negative count, which no writer produces. Counts are also checked against the bytes that remain
// (count * smallest element size) before anything is allocated.
inline constexpr std::int32_t kMaxListCount = 1'000'000; // our cap; a whole collection is about 150 000 instances

// --- InstanceID: one owned copy of a card or product (class 350, version 1; 0x1012b930, 0x1012b980, reader 0x1012b820)
// One header level, then archetype, sub ID and serial, each a compact integer. The reader has no version gate.
inline constexpr std::int32_t kInstanceIdClass = 350;
inline constexpr std::int32_t kInstanceIdVersion = 1;
inline constexpr std::size_t kInstanceIdFields = 3;
inline constexpr std::size_t kInstanceIdMinBytes = kHeaderMinBytes + kInstanceIdFields * kCompactMinBytes;

struct InstanceId {
    std::int32_t archetype = 0;
    std::int32_t sub_id = 0;
    std::int32_t serial = 0;
    bool operator==(const InstanceId&) const = default;
};

// --- Frame (receive 0x101740e0, send 0x101751b0) ---
// A 4-byte big-endian payload length, then the payload (one serialized object). The length does not count itself.
inline constexpr std::size_t kFrameLengthBytes = 4;
// Our cap. A frame must hold at least a header, so an empty payload is refused too.
inline constexpr std::size_t kMaxFramePayloadBytes = 16u * 1024u * 1024u;
inline constexpr std::size_t kMinFramePayloadBytes = kHeaderMinBytes;

class Reader {
public:
    explicit Reader(std::span<const std::byte> data) : in_(data) {}

    bool ok() const { return error_.empty(); }
    const std::string& error() const { return error_; }
    std::size_t position() const { return in_.position(); }
    std::size_t remaining() const { return in_.remaining(); }
    bool at_end() const { return in_.empty(); }

    // Puts the reader into the failed state (the first reason is kept).
    void fail(std::string_view reason);

    std::int32_t compact();
    std::string string();
    Header header();
    // Reads `levels` headers; each must name `class_id` and all must carry the same version, which is returned
    // (0 on failure).
    std::int32_t expect_headers(std::int32_t class_id, std::size_t levels);
    // A list count: not negative, at most `cap`, and count * min_element_bytes no more than what remains.
    std::size_t list_count(std::size_t min_element_bytes, std::int32_t cap = kMaxListCount);

    InstanceId instance_id();
    std::vector<InstanceId> instance_id_list();

private:
    bool need(std::size_t n, std::string_view what);

    hailstone::ByteReader in_;
    std::string error_;
};

class Writer {
public:
    void compact(std::int32_t value);
    // False (and nothing written) when the string is longer than kMaxStringLength.
    bool string(std::string_view text);
    void header(Header value);
    // False (and nothing written) for 0 levels or more than kMaxHeaderLevels.
    bool headers(Header value, std::size_t levels);
    void instance_id(const InstanceId& id);
    // False (and nothing written) when the list holds more than kMaxListCount entries.
    bool instance_id_list(std::span<const InstanceId> ids);

    std::size_t size() const { return out_.size(); }
    const std::vector<std::byte>& data() const { return out_.data(); }
    std::vector<std::byte> take() { return out_.take(); }

private:
    hailstone::ByteWriter out_;
};

// The length prefix and the payload; empty when the payload is smaller than kMinFramePayloadBytes or larger than
// `max_payload`.
std::optional<std::vector<std::byte>> encode_frame(std::span<const std::byte> payload,
                                                   std::size_t max_payload = kMaxFramePayloadBytes);

// Cuts a TCP byte stream into whole frame payloads. Feed it every chunk as it arrives, then take payloads with next()
// until it returns nothing. A length outside [kMinFramePayloadBytes, max_payload] breaks the stream for good: nothing
// after it can be trusted to be a frame boundary.
class FrameSplitter {
public:
    explicit FrameSplitter(std::size_t max_payload = kMaxFramePayloadBytes) : max_payload_(max_payload) {}

    // False when the stream is (or now becomes) broken.
    bool feed(std::span<const std::byte> chunk);
    std::optional<std::vector<std::byte>> next();

    bool broken() const { return !error_.empty(); }
    const std::string& error() const { return error_; }
    // Bytes received but not yet returned as a payload.
    std::size_t buffered() const { return buffer_.size() - start_; }

private:
    // The payload length of the frame at start_, once its prefix is in; checks it against the limits.
    std::optional<std::size_t> pending_length();

    std::size_t max_payload_;
    std::vector<std::byte> buffer_;
    std::size_t start_ = 0;
    std::string error_;
};

} // namespace lon::wire
