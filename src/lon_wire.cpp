#include "lon_wire.h"

#include <cstddef>
#include <limits>
#include <string>

namespace lon::wire {

namespace {

constexpr unsigned kValueBits = 32;
constexpr std::uint32_t kByteMask = 0xff;

std::string number(std::int64_t value) { return std::to_string(value); }

} // namespace

// --- Reader ---

void Reader::fail(std::string_view reason) {
    if (error_.empty()) error_ = reason.empty() ? std::string("malformed data") : std::string(reason);
}

bool Reader::need(std::size_t n, std::string_view what) {
    if (!ok()) return false;
    if (n > in_.remaining()) {
        fail(std::string(what) + " runs past the end of the data (at byte " + number(static_cast<std::int64_t>(position())) +
             ")");
        return false;
    }
    return true;
}

std::int32_t Reader::compact() {
    if (!need(kCompactMinBytes, "compact integer")) return 0;
    const std::uint8_t first = in_.le<std::uint8_t>();
    const std::size_t extra = static_cast<std::size_t>(first >> kCompactExtraCountShift);
    if (extra > kCompactMaxExtraBytes) {
        fail("compact integer with more than four extra bytes");
        return 0;
    }
    if (!need(extra, "compact integer")) return 0;
    std::uint32_t magnitude = static_cast<std::uint32_t>(first & kCompactNibbleMask);
    for (std::size_t i = 0; i < extra; ++i) {
        const std::uint32_t byte = in_.le<std::uint8_t>();
        const unsigned shift = kCompactNibbleBits + static_cast<unsigned>(i) * kBitsPerByte;
        // With four extra bytes the last one lands at bit 28: only its low nibble fits in 32 bits.
        if (shift + kBitsPerByte > kValueBits && (byte >> (kValueBits - shift)) != 0) {
            fail("compact integer wider than 32 bits");
            return 0;
        }
        magnitude |= byte << shift;
    }
    if ((first & kCompactComplementFlag) != 0) magnitude = ~magnitude;
    return static_cast<std::int32_t>(magnitude); // two's complement, defined in C++20
}

std::string Reader::string() {
    const std::int32_t length = compact();
    if (!ok()) return {};
    if (length < 0 || static_cast<std::uint32_t>(length) > kMaxStringLength) {
        fail("string length " + number(length) + " out of range");
        return {};
    }
    const auto size = static_cast<std::size_t>(length);
    if (!need(size + kStringTerminatorBytes, "string")) return {};
    const auto bytes = in_.bytes(size);
    std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (in_.le<std::uint8_t>() != 0) {
        fail("string not followed by its NUL");
        return {};
    }
    return text;
}

Header Reader::header() {
    Header h;
    h.class_id = compact();
    h.version = compact();
    if (!ok()) return {};
    return h;
}

std::int32_t Reader::expect_headers(std::int32_t class_id, std::size_t levels) {
    if (!ok()) return 0;
    if (levels == 0 || levels > kMaxHeaderLevels) {
        fail("header level count " + number(static_cast<std::int64_t>(levels)) + " out of range");
        return 0;
    }
    Header first;
    for (std::size_t i = 0; i < levels; ++i) {
        const Header h = header();
        if (!ok()) return 0;
        if (h.class_id != class_id) {
            fail("expected class " + number(class_id) + ", found " + number(h.class_id));
            return 0;
        }
        if (i == 0) {
            first = h;
        } else if (h.version != first.version) {
            fail("header levels of class " + number(class_id) + " disagree on the version");
            return 0;
        }
    }
    return first.version;
}

std::size_t Reader::list_count(std::size_t min_element_bytes, std::int32_t cap) {
    const std::int32_t count = compact();
    if (!ok()) return 0;
    if (count < 0) {
        fail("negative list count " + number(count));
        return 0;
    }
    if (count > cap) {
        fail("list count " + number(count) + " over the limit of " + number(cap));
        return 0;
    }
    const auto n = static_cast<std::size_t>(count);
    if (min_element_bytes != 0 && n > in_.remaining() / min_element_bytes) {
        fail("list count " + number(count) + " larger than the data that remains");
        return 0;
    }
    return n;
}

InstanceId Reader::instance_id() {
    expect_headers(kInstanceIdClass, 1);
    InstanceId id;
    id.archetype = compact();
    id.sub_id = compact();
    id.serial = compact();
    if (!ok()) return {};
    return id;
}

std::vector<InstanceId> Reader::instance_id_list() {
    const std::size_t count = list_count(kInstanceIdMinBytes);
    std::vector<InstanceId> ids;
    if (!ok()) return ids;
    ids.reserve(count); // bounded by list_count against the remaining bytes
    for (std::size_t i = 0; i < count && ok(); ++i) ids.push_back(instance_id());
    if (!ok()) ids.clear();
    return ids;
}

// --- Writer ---

void Writer::compact(std::int32_t value) {
    const bool complemented = value < 0;
    const auto bits = static_cast<std::uint32_t>(value);
    const std::uint32_t magnitude = complemented ? ~bits : bits;
    std::uint8_t extra[kCompactMaxExtraBytes] = {};
    std::size_t extra_count = 0;
    for (std::uint32_t rest = magnitude >> kCompactNibbleBits; rest != 0 && extra_count < kCompactMaxExtraBytes;
         rest >>= kBitsPerByte) {
        extra[extra_count++] = static_cast<std::uint8_t>(rest & kByteMask);
    }
    const auto first = static_cast<std::uint8_t>((magnitude & kCompactNibbleMask) |
                                                 (complemented ? kCompactComplementFlag : 0u) |
                                                 (static_cast<std::uint32_t>(extra_count) << kCompactExtraCountShift));
    out_.le(first);
    for (std::size_t i = 0; i < extra_count; ++i) out_.le(extra[i]);
}

bool Writer::string(std::string_view text) {
    if (text.size() > kMaxStringLength) return false;
    compact(static_cast<std::int32_t>(text.size()));
    out_.bytes({reinterpret_cast<const std::byte*>(text.data()), text.size()});
    out_.zeros(kStringTerminatorBytes);
    return true;
}

void Writer::header(Header value) {
    compact(value.class_id);
    compact(value.version);
}

bool Writer::headers(Header value, std::size_t levels) {
    if (levels == 0 || levels > kMaxHeaderLevels) return false;
    for (std::size_t i = 0; i < levels; ++i) header(value);
    return true;
}

void Writer::instance_id(const InstanceId& id) {
    header({kInstanceIdClass, kInstanceIdVersion});
    compact(id.archetype);
    compact(id.sub_id);
    compact(id.serial);
}

bool Writer::instance_id_list(std::span<const InstanceId> ids) {
    if (ids.size() > static_cast<std::size_t>(kMaxListCount)) return false;
    compact(static_cast<std::int32_t>(ids.size()));
    for (const InstanceId& id : ids) instance_id(id);
    return true;
}

// --- Frames ---

std::optional<std::vector<std::byte>> encode_frame(std::span<const std::byte> payload, std::size_t max_payload) {
    if (payload.size() < kMinFramePayloadBytes || payload.size() > max_payload ||
        payload.size() > std::numeric_limits<std::uint32_t>::max()) {
        return std::nullopt;
    }
    hailstone::ByteWriter out;
    out.reserve(kFrameLengthBytes + payload.size());
    out.be(static_cast<std::uint32_t>(payload.size()));
    out.bytes(payload);
    return out.take();
}

std::optional<std::size_t> FrameSplitter::pending_length() {
    if (broken() || buffered() < kFrameLengthBytes) return std::nullopt;
    hailstone::ByteReader prefix(buffer_.data() + start_, kFrameLengthBytes);
    const std::size_t length = prefix.be<std::uint32_t>();
    if (length < kMinFramePayloadBytes || length > max_payload_) {
        error_ = "frame length " + number(static_cast<std::int64_t>(length)) + " outside " +
                 number(static_cast<std::int64_t>(kMinFramePayloadBytes)) + ".." +
                 number(static_cast<std::int64_t>(max_payload_));
        return std::nullopt;
    }
    return length;
}

bool FrameSplitter::feed(std::span<const std::byte> chunk) {
    if (broken()) return false;
    buffer_.insert(buffer_.end(), chunk.begin(), chunk.end());
    (void)pending_length(); // refuse a bad length as soon as its prefix is in, before its payload is buffered
    return !broken();
}

std::optional<std::vector<std::byte>> FrameSplitter::next() {
    const std::optional<std::size_t> length = pending_length();
    if (!length || buffered() - kFrameLengthBytes < *length) return std::nullopt;
    const auto begin = buffer_.begin() + static_cast<std::ptrdiff_t>(start_ + kFrameLengthBytes);
    std::vector<std::byte> payload(begin, begin + static_cast<std::ptrdiff_t>(*length));
    start_ += kFrameLengthBytes + *length;
    if (start_ == buffer_.size()) {
        buffer_.clear();
        start_ = 0;
    } else if (start_ > buffer_.size() / 2) { // drop the consumed front once it is most of the buffer
        buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(start_));
        start_ = 0;
    }
    return payload;
}

} // namespace lon::wire
