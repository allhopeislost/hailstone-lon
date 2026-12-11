// The card game's serialization format (lon_wire.h): compact integers, strings, headers, instance IDs, lists, frames.
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lon_wire.h"

using namespace lon::wire;

namespace {

std::vector<std::byte> bytes(std::initializer_list<int> values) {
    std::vector<std::byte> out;
    for (int v : values) out.push_back(static_cast<std::byte>(v));
    return out;
}

std::vector<std::byte> concat(std::vector<std::byte> a, const std::vector<std::byte>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

std::vector<std::byte> encode_compact(std::int32_t value) {
    Writer w;
    w.compact(value);
    return w.take();
}

// `read` must succeed on the whole of `full` and end exactly at its end, and must fail on every shorter prefix.
template <typename Read> void check_every_truncation(const std::vector<std::byte>& full, Read read) {
    for (std::size_t n = 0; n < full.size(); ++n) {
        INFO("prefix of " << n << " of " << full.size() << " bytes");
        Reader r(std::span<const std::byte>(full.data(), n));
        read(r);
        CHECK_FALSE(r.ok());
    }
    Reader r(full);
    read(r);
    CHECK(r.ok());
    CHECK(r.at_end());
}

struct CompactVector {
    std::int32_t value;
    std::vector<std::byte> encoded;
};

} // namespace

TEST_CASE("Lon wire: compact integers, known encodings") {
    constexpr std::int32_t kMax = std::numeric_limits<std::int32_t>::max();
    constexpr std::int32_t kMin = std::numeric_limits<std::int32_t>::min();
    const std::vector<CompactVector> vectors = {
        {0, bytes({0x00})},
        {1, bytes({0x01})},
        {15, bytes({0x0f})},                    // the largest value without extra bytes
        {16, bytes({0x20, 0x01})},              // the nibble boundary
        {4095, bytes({0x2f, 0xff})},            // the largest with one extra byte
        {4096, bytes({0x40, 0x00, 0x01})},      // the smallest with two
        {-1, bytes({0x10})},                    // stored as ~(-1) = 0 with the complement flag
        {-16, bytes({0x1f})},
        {-17, bytes({0x30, 0x01})},
        {350, bytes({0x2e, 0x15})},             // the instance ID class, as default.cln holds it
        {9445, bytes({0x45, 0x4e, 0x02})},      // default.cln's entry count
        {900001, bytes({0x41, 0xba, 0xdb})},    // default.cln's first archetype
        {kMax, bytes({0x8f, 0xff, 0xff, 0xff, 0x07})},
        {kMin, bytes({0x9f, 0xff, 0xff, 0xff, 0x07})},
    };
    for (const CompactVector& v : vectors) {
        INFO("value " << v.value);
        CHECK(encode_compact(v.value) == v.encoded);
        Reader r(v.encoded);
        CHECK(r.compact() == v.value);
        CHECK(r.ok());
        CHECK(r.at_end());
        check_every_truncation(v.encoded, [](Reader& in) { (void)in.compact(); });
    }
}

TEST_CASE("Lon wire: compact integers round-trip") {
    constexpr unsigned kBits = 31;
    std::vector<std::int32_t> values = {std::numeric_limits<std::int32_t>::max(),
                                        std::numeric_limits<std::int32_t>::min()};
    for (unsigned shift = 0; shift < kBits; ++shift) {
        const std::int32_t power = static_cast<std::int32_t>(std::int64_t{1} << shift);
        for (std::int32_t v : {power, power - 1, power + 1, -power, -power - 1, -power + 1}) values.push_back(v);
    }
    for (std::int32_t v : values) {
        INFO("value " << v);
        const std::vector<std::byte> encoded = encode_compact(v);
        CHECK(encoded.size() >= kCompactMinBytes);
        CHECK(encoded.size() <= kCompactMaxBytes);
        Reader r(encoded);
        CHECK(r.compact() == v);
        CHECK(r.ok());
        CHECK(r.at_end());
    }
}

TEST_CASE("Lon wire: malformed compact integers") {
    { // five extra bytes: the writer never makes them
        const std::vector<std::byte> data = bytes({0xa0, 0x00, 0x00, 0x00, 0x00, 0x00});
        Reader r(data);
        CHECK(r.compact() == 0);
        CHECK_FALSE(r.ok());
    }
    { // seven extra bytes, the most the first byte can claim
        const std::vector<std::byte> data = bytes({0xe0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
        Reader r(data);
        (void)r.compact();
        CHECK_FALSE(r.ok());
    }
    { // four extra bytes whose last one reaches past bit 31
        const std::vector<std::byte> data = bytes({0x80, 0x00, 0x00, 0x00, 0x10});
        Reader r(data);
        (void)r.compact();
        CHECK_FALSE(r.ok());
    }
    { // four extra bytes, last one inside 32 bits
        const std::vector<std::byte> data = bytes({0x80, 0x00, 0x00, 0x00, 0x0f});
        Reader r(data);
        (void)r.compact();
        CHECK(r.ok());
        CHECK(r.at_end());
    }
    { // a failed reader stays failed, keeps its first reason and returns defaults
        const std::vector<std::byte> data = bytes({0x20});
        Reader r(data);
        (void)r.compact();
        REQUIRE_FALSE(r.ok());
        const std::string first = r.error();
        CHECK(r.compact() == 0);
        CHECK(r.string().empty());
        CHECK(r.header() == Header{});
        CHECK(r.error() == first);
    }
}

TEST_CASE("Lon wire: strings") {
    const std::vector<std::byte> empty = bytes({0x00, 0x00});
    const std::vector<std::byte> word = bytes({0x07, 'd', 'e', 'f', 'a', 'u', 'l', 't', 0x00});
    {
        Writer w;
        CHECK(w.string(""));
        CHECK(w.data() == empty);
    }
    {
        Writer w;
        CHECK(w.string("default"));
        CHECK(w.data() == word);
    }
    {
        const std::vector<std::byte> data = concat(word, empty);
        Reader r(data);
        CHECK(r.string() == "default");
        CHECK(r.string().empty());
        CHECK(r.ok());
        CHECK(r.at_end());
    }
    { // a length past the nibble boundary
        const std::string text(20, 'x');
        Writer w;
        CHECK(w.string(text));
        Reader r(w.data());
        CHECK(r.string() == text);
        CHECK(r.at_end());
    }
    check_every_truncation(word, [](Reader& in) { (void)in.string(); });
    check_every_truncation(empty, [](Reader& in) { (void)in.string(); });

    { // the byte after the text must be the NUL
        const std::vector<std::byte> data = bytes({0x07, 'd', 'e', 'f', 'a', 'u', 'l', 't', 'X'});
        Reader r(data);
        (void)r.string();
        CHECK_FALSE(r.ok());
    }
    { // negative length
        const std::vector<std::byte> data = bytes({0x10, 0x00});
        Reader r(data);
        (void)r.string();
        CHECK_FALSE(r.ok());
    }
    { // a length over the game's cap, refused before looking for that many bytes
        Writer w;
        w.compact(static_cast<std::int32_t>(kMaxStringLength + 1));
        Reader r(w.data());
        (void)r.string();
        CHECK_FALSE(r.ok());
    }
    { // a length within the cap but longer than the data
        Writer w;
        w.compact(1000);
        w.string("short");
        Reader r(w.data());
        (void)r.string();
        CHECK_FALSE(r.ok());
    }
}

TEST_CASE("Lon wire: object headers") {
    {
        Writer w;
        w.header({kInstanceIdClass, kInstanceIdVersion});
        CHECK(w.data() == bytes({0x2e, 0x15, 0x01}));
    }
    {
        Writer w;
        REQUIRE(w.headers({83, 3}, 3));
        Reader r(w.data());
        CHECK(r.expect_headers(83, 3) == 3);
        CHECK(r.ok());
        CHECK(r.at_end());
        check_every_truncation(w.data(), [](Reader& in) { (void)in.expect_headers(83, 3); });
    }
    {
        Writer w;
        CHECK_FALSE(w.headers({83, 3}, 0));
        CHECK_FALSE(w.headers({83, 3}, kMaxHeaderLevels + 1));
        CHECK(w.size() == 0);
    }
    { // wrong class on the second level
        Writer w;
        w.header({83, 3});
        w.header({84, 3});
        Reader r(w.data());
        (void)r.expect_headers(83, 2);
        CHECK_FALSE(r.ok());
    }
    { // levels that disagree on the version
        Writer w;
        w.header({83, 3});
        w.header({83, 2});
        Reader r(w.data());
        (void)r.expect_headers(83, 2);
        CHECK_FALSE(r.ok());
    }
    {
        const std::vector<std::byte> one = bytes({0x2e, 0x15, 0x01});
        Reader zero(one);
        (void)zero.expect_headers(kInstanceIdClass, 0);
        CHECK_FALSE(zero.ok());
        Reader many(one);
        (void)many.expect_headers(kInstanceIdClass, kMaxHeaderLevels + 1);
        CHECK_FALSE(many.ok());
    }
}

TEST_CASE("Lon wire: instance IDs and lists") {
    const InstanceId first{900001, 0, 1};
    // As default.cln holds it.
    const std::vector<std::byte> first_encoded = bytes({0x2e, 0x15, 0x01, 0x41, 0xba, 0xdb, 0x00, 0x01});
    {
        Writer w;
        w.instance_id(first);
        CHECK(w.data() == first_encoded);
        Reader r(w.data());
        CHECK(r.instance_id() == first);
        CHECK(r.at_end());
        check_every_truncation(first_encoded, [](Reader& in) { (void)in.instance_id(); });
    }
    { // negative and large fields survive
        const InstanceId odd{-5, std::numeric_limits<std::int32_t>::max(), std::numeric_limits<std::int32_t>::min()};
        Writer w;
        w.instance_id(odd);
        Reader r(w.data());
        CHECK(r.instance_id() == odd);
        CHECK(r.at_end());
    }
    { // another class where an instance ID belongs
        Writer w;
        w.header({kInstanceIdClass + 1, kInstanceIdVersion});
        w.compact(1);
        w.compact(0);
        w.compact(1);
        Reader r(w.data());
        (void)r.instance_id();
        CHECK_FALSE(r.ok());
    }

    const std::vector<InstanceId> ids = {first, {900001, 0, 16}, {1300001, 0, 2}};
    {
        Writer w;
        REQUIRE(w.instance_id_list(ids));
        Reader r(w.data());
        CHECK(r.instance_id_list() == ids);
        CHECK(r.at_end());
        check_every_truncation(w.data(), [](Reader& in) { (void)in.instance_id_list(); });
    }
    {
        Writer w;
        REQUIRE(w.instance_id_list({}));
        CHECK(w.data() == bytes({0x00}));
        Reader r(w.data());
        CHECK(r.instance_id_list().empty());
        CHECK(r.ok());
        CHECK(r.at_end());
    }
    { // a count larger than the elements that follow
        Writer w;
        w.compact(1000);
        w.instance_id(first);
        Reader r(w.data());
        CHECK(r.instance_id_list().empty());
        CHECK_FALSE(r.ok());
    }
    { // a count over the cap, refused before any allocation
        Writer w;
        w.compact(kMaxListCount + 1);
        Reader r(w.data());
        CHECK(r.instance_id_list().empty());
        CHECK_FALSE(r.ok());
    }
    { // the largest count, with no elements behind it
        Writer w;
        w.compact(std::numeric_limits<std::int32_t>::max());
        Reader r(w.data());
        (void)r.instance_id_list();
        CHECK_FALSE(r.ok());
    }
    { // a negative count
        Writer w;
        w.compact(-1);
        Reader r(w.data());
        (void)r.instance_id_list();
        CHECK_FALSE(r.ok());
    }
    { // list_count against the remaining bytes, element size given
        Writer w;
        w.compact(3);
        w.compact(0);
        w.compact(0);
        Reader exact(w.data());
        CHECK(exact.list_count(kCompactMinBytes, 10) == 0); // two bytes remain for three one-byte elements
        CHECK_FALSE(exact.ok());
        Reader capped(w.data());
        (void)capped.list_count(kCompactMinBytes, 2);
        CHECK_FALSE(capped.ok());
    }
}

TEST_CASE("Lon wire: frame encoding") {
    const std::vector<std::byte> payload = bytes({0x2e, 0x15, 0x01});
    const std::optional<std::vector<std::byte>> frame = encode_frame(payload);
    REQUIRE(frame);
    CHECK(*frame == bytes({0x00, 0x00, 0x00, 0x03, 0x2e, 0x15, 0x01}));
    CHECK_FALSE(encode_frame(bytes({0x00})));          // too small to hold a header
    CHECK_FALSE(encode_frame(payload, payload.size() - 1)); // over the given limit
    CHECK(encode_frame(payload, payload.size()));
}

TEST_CASE("Lon wire: frame splitter") {
    const std::vector<std::byte> a = bytes({0x2e, 0x15, 0x01});
    std::vector<std::byte> b;
    for (int i = 0; i < 300; ++i) b.push_back(static_cast<std::byte>(i & 0xff)); // a length needing two prefix bytes
    const std::vector<std::byte> stream = concat(*encode_frame(a), *encode_frame(b));

    { // one byte at a time
        FrameSplitter s;
        std::vector<std::vector<std::byte>> got;
        for (std::byte byte : stream) {
            CHECK(s.feed(std::span<const std::byte>(&byte, 1)));
            while (auto payload = s.next()) got.push_back(*payload);
        }
        REQUIRE(got.size() == 2);
        CHECK(got[0] == a);
        CHECK(got[1] == b);
        CHECK(s.buffered() == 0);
        CHECK_FALSE(s.broken());
    }
    { // all at once
        FrameSplitter s;
        CHECK(s.feed(stream));
        const auto first = s.next();
        const auto second = s.next();
        REQUIRE(first);
        REQUIRE(second);
        CHECK(*first == a);
        CHECK(*second == b);
        CHECK_FALSE(s.next());
        CHECK(s.buffered() == 0);
    }
    { // split at every point
        for (std::size_t cut = 0; cut <= stream.size(); ++cut) {
            INFO("cut at " << cut);
            FrameSplitter s;
            std::vector<std::vector<std::byte>> got;
            CHECK(s.feed(std::span<const std::byte>(stream.data(), cut)));
            while (auto payload = s.next()) got.push_back(*payload);
            CHECK(s.feed(std::span<const std::byte>(stream.data() + cut, stream.size() - cut)));
            while (auto payload = s.next()) got.push_back(*payload);
            REQUIRE(got.size() == 2);
            CHECK(got[0] == a);
            CHECK(got[1] == b);
        }
    }
    { // an incomplete frame stays buffered
        FrameSplitter s;
        CHECK(s.feed(std::span<const std::byte>(stream.data(), 5)));
        CHECK_FALSE(s.next());
        CHECK(s.buffered() == 5);
    }
    { // oversized: refused once the prefix is complete, and the stream stays broken
        constexpr std::size_t kSmallLimit = 16;
        FrameSplitter s(kSmallLimit);
        CHECK(s.feed(bytes({0x00, 0x00, 0x00})));
        CHECK_FALSE(s.broken());
        CHECK_FALSE(s.feed(bytes({0x11})));
        CHECK(s.broken());
        CHECK_FALSE(s.error().empty());
        CHECK_FALSE(s.next());
        CHECK_FALSE(s.feed(bytes({0x2e, 0x15, 0x01})));
    }
    { // over the default limit
        FrameSplitter s;
        CHECK_FALSE(s.feed(bytes({0x01, 0x00, 0x00, 0x01})));
        CHECK(s.broken());
    }
    { // the largest length a prefix can hold
        FrameSplitter s;
        CHECK_FALSE(s.feed(bytes({0xff, 0xff, 0xff, 0xff})));
        CHECK(s.broken());
    }
    { // empty frame
        FrameSplitter s;
        CHECK_FALSE(s.feed(bytes({0x00, 0x00, 0x00, 0x00})));
        CHECK(s.broken());
    }
    { // a bad second frame breaks the stream after the good first one was taken
        FrameSplitter s;
        CHECK(s.feed(*encode_frame(a)));
        CHECK(s.next() == a);
        CHECK_FALSE(s.feed(bytes({0x00, 0x00, 0x00, 0x01})));
        CHECK(s.broken());
    }
}
