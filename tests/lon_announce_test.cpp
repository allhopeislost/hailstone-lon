// The game server's card service announcement, opcode 0x141c (lon_announce.h).
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "lon_announce.h"

using namespace lon::announce;

namespace {

// Bytes laid out by hand, little-endian, so the test does not share code with the decoder.
struct Packet {
    std::vector<std::byte> b;

    Packet& u8(unsigned v) {
        b.push_back(static_cast<std::byte>(v & 0xffu));
        return *this;
    }
    Packet& u16(unsigned v) { return u8(v).u8(v >> 8); }
    Packet& u32(std::uint32_t v) { return u8(v).u8(v >> 8).u8(v >> 16).u8(v >> 24); }
    Packet& text(std::string_view t) {
        for (char c : t) u8(static_cast<unsigned char>(c));
        return *this;
    }
    // `t` then zeros up to `width` bytes (t may fill the field, with no NUL).
    Packet& fixed(std::string_view t, std::size_t width) {
        text(t);
        for (std::size_t i = t.size(); i < width; ++i) u8(0);
        return *this;
    }
    Packet& magic(const char (&m)[5]) { return text(std::string_view(m, 4)); }
};

constexpr std::string_view kSecret = "0123456789abcdef0123456789abcdef0123"; // 36 characters, a made-up value

Packet fixed_part(std::string_view session, std::string_view host, std::uint32_t port, std::uint32_t flags) {
    Packet p;
    p.fixed(session, kSessionIdBytes).fixed(host, kHostBytes).u32(port).u32(flags);
    return p;
}

Packet four_links(Packet p) {
    p.magic("NMSU");
    p.u16(19).text("https://example.org");
    p.u16(0);
    p.u16(10).text("ftp://nope");
    p.u16(18).text("http://example.org");
    return p;
}

void check_no_secret(const Result& r) { CHECK(r.reason.find(kSecret) == std::string::npos); }

} // namespace

TEST_CASE("announce: the fixed part alone") {
    Packet p = fixed_part("session-1", "cards.example.org", 15780, 0xffu);
    REQUIRE(p.b.size() == kFixedBytes);
    const Result r = decode(p.b);
    REQUIRE(r.announcement);
    CHECK(r.announcement->session_id == "session-1");
    CHECK(r.announcement->host == "cards.example.org");
    CHECK(r.announcement->port == 15780);
    CHECK(r.announcement->flags == 0x1fu); // low five bits kept
    CHECK_FALSE(r.announcement->relay);
    for (const std::string& link : r.announcement->links) CHECK(link.empty());
}

TEST_CASE("announce: the magic values are the ASCII texts") {
    CHECK(kLinksMagic == (std::uint32_t{'N'} | std::uint32_t{'M'} << 8 | std::uint32_t{'S'} << 16 |
                          std::uint32_t{'U'} << 24));
    CHECK(kRelayMagic == (std::uint32_t{'N'} | std::uint32_t{'M'} << 8 | std::uint32_t{'S'} << 16 |
                          std::uint32_t{'W'} << 24));
}

TEST_CASE("announce: texts that fill their field have no NUL") {
    const std::string host(kHostBytes, 'h');
    const Result r = decode(fixed_part(kSecret, host, 1, 0).b);
    REQUIRE(r.announcement);
    CHECK(r.announcement->session_id == kSecret);
    CHECK(r.announcement->host == host);
}

TEST_CASE("announce: a text ends at its first NUL") {
    Packet p;
    p.text("abc").u8(0).text("hidden").fixed("", kSessionIdBytes - 10);
    p.text("10.0.0.7").u8(0).text("junk").fixed("", kHostBytes - 13).u32(80).u32(0);
    const Result r = decode(p.b);
    REQUIRE(r.announcement);
    CHECK(r.announcement->session_id == "abc");
    CHECK(r.announcement->host == "10.0.0.7");
}

TEST_CASE("announce: links and relay") {
    Packet p = four_links(fixed_part("s", "cards.example.org", 15780, 1));
    p.magic("NMSW").u16(23).text("wss://relay.example.org").u8(0);
    p.text("trailing bytes are ignored");
    const Result r = decode(p.b);
    REQUIRE(r.announcement);
    CHECK(r.announcement->links[0] == "https://example.org");
    CHECK(r.announcement->links[1].empty());
    CHECK(r.announcement->links[2].empty()); // not http(s): dropped alone
    CHECK(r.announcement->links[3] == "http://example.org");
    REQUIRE(r.announcement->relay);
    CHECK(r.announcement->relay->url == "wss://relay.example.org");
    CHECK(r.announcement->relay->host == "relay.example.org");
    CHECK(r.announcement->relay->port == kRelayDefaultPort);
    CHECK(r.announcement->relay->path == "/");
}

TEST_CASE("announce: a broken link block drops every link and the relay, not the announcement") {
    SUBCASE("a length past the end") {
        Packet p = fixed_part("s", "h", 1, 0);
        p.magic("NMSU").u16(19).text("https://example.org").u16(200).text("short");
        const Result r = decode(p.b);
        REQUIRE(r.announcement);
        for (const std::string& link : r.announcement->links) CHECK(link.empty());
    }
    SUBCASE("a length above 255") {
        Packet p = fixed_part("s", "h", 1, 0);
        p.magic("NMSU").u16(19).text("https://example.org").u16(256);
        for (int i = 0; i < 256; ++i) p.u8('a');
        p.u16(0).u16(0);
        p.magic("NMSW").u16(23).text("wss://relay.example.org").u8(0);
        const Result r = decode(p.b);
        REQUIRE(r.announcement);
        CHECK(r.announcement->links[0].empty());
        CHECK_FALSE(r.announcement->relay);
    }
    SUBCASE("a missing length field") {
        Packet p = fixed_part("s", "h", 1, 0);
        p.magic("NMSU").u16(0).u16(0).u8(1);
        const Result r = decode(p.b);
        REQUIRE(r.announcement);
        CHECK_FALSE(r.announcement->relay);
    }
    SUBCASE("bad magic") {
        Packet p = fixed_part("s", "h", 1, 0);
        p.magic("NMSX").u16(19).text("https://example.org").u16(0).u16(0).u16(0);
        const Result r = decode(p.b);
        REQUIRE(r.announcement);
        CHECK(r.announcement->links[0].empty());
    }
    SUBCASE("a relay without links") {
        Packet p = fixed_part("s", "h", 1, 0);
        p.magic("NMSW").u16(23).text("wss://relay.example.org").u8(0);
        const Result r = decode(p.b);
        REQUIRE(r.announcement);
        CHECK_FALSE(r.announcement->relay);
    }
}

TEST_CASE("announce: an unusable relay address is ignored") {
    auto relay_of = [](Packet p) {
        const Result r = decode(p.b);
        REQUIRE(r.announcement);
        return r.announcement->relay.has_value();
    };
    const Packet base = four_links(fixed_part("s", "h", 1, 0));
    Packet no_nul = base;
    no_nul.magic("NMSW").u16(23).text("wss://relay.example.org").u8('x');
    CHECK_FALSE(relay_of(no_nul));
    Packet past_end = base;
    past_end.magic("NMSW").u16(40).text("wss://relay.example.org");
    CHECK_FALSE(relay_of(past_end));
    Packet empty = base;
    empty.magic("NMSW").u16(0).u8(0);
    CHECK_FALSE(relay_of(empty));
    Packet not_wss = base;
    not_wss.magic("NMSW").u16(19).text("https://example.org").u8(0);
    CHECK_FALSE(relay_of(not_wss));
    Packet inner_nul = base;
    inner_nul.magic("NMSW").u16(8).text("wss://").u8(0).u8('a').u8(0);
    CHECK_FALSE(relay_of(inner_nul));
    Packet cut = base;
    cut.magic("NMSW").u8(5);
    CHECK_FALSE(relay_of(cut));
}

TEST_CASE("announce: unusable announcements") {
    SUBCASE("every length below the fixed part") {
        const Packet full = fixed_part(kSecret, "h", 1, 0);
        for (std::size_t n = 0; n < kFixedBytes; ++n) {
            const Result r = decode(std::span<const std::byte>(full.b.data(), n));
            CHECK_FALSE(r.announcement);
            CHECK_FALSE(r.reason.empty());
        }
    }
    SUBCASE("no session ID") {
        const Result r = decode(fixed_part("", "h", 1, 0).b);
        CHECK_FALSE(r.announcement);
    }
    SUBCASE("port 0 and above 65535") {
        for (std::uint32_t port : {0u, 65536u, 0x10050u, 0xffffffffu}) {
            const Result r = decode(fixed_part(kSecret, "h", port, 0).b);
            CHECK_FALSE(r.announcement);
            check_no_secret(r);
        }
        CHECK(decode(fixed_part(kSecret, "h", 65535, 0).b).announcement);
    }
    SUBCASE("bad hosts") {
        for (std::string_view host : {"", "-x", ".x", "a b", "a/b", "a:1", "[::1]", "h\xc3\xa9", "a_b"}) {
            INFO(host);
            const Result r = decode(fixed_part(kSecret, host, 1, 0).b);
            CHECK_FALSE(r.announcement);
            check_no_secret(r);
        }
    }
}

TEST_CASE("announce: host rule") {
    CHECK(is_usable_host("cards.example.org"));
    CHECK(is_usable_host("10.0.0.7"));
    CHECK(is_usable_host("A-1"));
    CHECK_FALSE(is_usable_host(std::string(kHostBytes + 1, 'a')));
}

TEST_CASE("announce: wiping the secret") {
    Result r = decode(fixed_part(kSecret, "h", 1, 0).b);
    REQUIRE(r.announcement);
    wipe_secret(*r.announcement);
    CHECK(r.announcement->session_id.empty());
}

TEST_CASE("announce: random garbage never crashes") {
    std::uint32_t state = 12345;
    for (int round = 0; round < 500; ++round) {
        std::vector<std::byte> data(static_cast<std::size_t>(round % 300));
        for (std::byte& b : data) {
            state = state * 1103515245u + 12345u;
            b = static_cast<std::byte>(state >> 24);
        }
        const Result r = decode(data);
        CHECK((r.announcement.has_value() || !r.reason.empty()));
    }
}

TEST_CASE("announce: relay address rules (0x100b4e50)") {
    auto ok = [](std::string_view url) { return parse_relay(url).has_value(); };
    const std::optional<RelayAddress> full = parse_relay("wss://relay.example.org:8443/lon/relay?x=1");
    REQUIRE(full);
    CHECK(full->host == "relay.example.org");
    CHECK(full->port == 8443);
    CHECK(full->path == "/lon/relay?x=1");
    CHECK(to_display(*full) == "wss://relay.example.org:8443/lon/relay?(query not shown)");
    CHECK(to_display(*parse_relay("wss://a.org")) == "wss://a.org:443/");

    CHECK(ok("wss://a"));                         // 7 characters, the shortest
    CHECK(ok("wss://a.org:65535/"));
    CHECK(ok("wss://a.org/" + std::string(kMaxRelayPathLength - 1, 'p')));
    CHECK_FALSE(ok("wss://a.org/" + std::string(kMaxRelayPathLength, 'p')));
    // The host: the longest that fits the whole-address cap passes, one more does not.
    CHECK(kMaxRelayHostLength == 249);
    CHECK(ok("wss://" + std::string(kMaxRelayHostLength, 'h')));
    CHECK_FALSE(ok("wss://" + std::string(kMaxRelayHostLength + 1, 'h')));
    // The whole address: 255 passes, 256 does not, with the host and the path each within their own caps.
    const std::string host48(48, 'h');
    const std::string longest = "wss://" + host48 + ":443/" + std::string(196, 'p');
    REQUIRE(longest.size() == kMaxRelayLength);
    CHECK(ok(longest));
    CHECK_FALSE(ok(longest + "p"));
    const std::string longest_host = "wss://" + std::string(kMaxRelayHostLength, 'h');
    CHECK_FALSE(ok(longest_host + "/")); // 256: refused by the whole-address cap alone
    CHECK_FALSE(ok("wss://"));
    CHECK_FALSE(ok("ws://a.org/"));
    CHECK_FALSE(ok("WSS://a.org/"));
    CHECK_FALSE(ok("https://a.org/"));
    CHECK_FALSE(ok("wss://.a.org/"));
    CHECK_FALSE(ok("wss://-a.org/"));
    CHECK_FALSE(ok("wss://user@a.org/"));
    CHECK_FALSE(ok("wss://[::1]/"));
    CHECK_FALSE(ok("wss://a_b.org/"));
    CHECK_FALSE(ok("wss://a.org:/"));
    CHECK_FALSE(ok("wss://a.org:0/"));
    CHECK_FALSE(ok("wss://a.org:65536/"));
    CHECK_FALSE(ok("wss://a.org:008443/"));
    CHECK_FALSE(ok("wss://a.org:44a/"));
    CHECK_FALSE(ok("wss://a.org?x"));
    for (std::string_view bad : {" ", "\"", "'", "<", ">", "\\", "^", "`", "{", "|", "}", "#", "\x7f", "\x01"}) {
        INFO(bad);
        CHECK_FALSE(ok("wss://a.org/p" + std::string(bad)));
    }
    CHECK_FALSE(ok(std::string("wss://a.org/p\0q", 15)));
    CHECK_FALSE(ok("wss://a.org/" + std::string(250, 'p')));
}
