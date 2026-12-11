#pragma once

// The game server's announcement of its card game service: EQ application opcode 0x141c, sent by the server on the
// world or zone stream (incoming) without being asked. Pure decoder: no host access.
//
// Layout, checked against the handler of the server's own client patch (dinput8.dll 0x100afee0, reached from its
// packet switch 0x10166950 case 0x141c). Little-endian.
//   0    36 bytes  session ID text (the card game's session login)
//   36  128 bytes  host name or IPv4 text of the card service (raw TCP)
//   164 u32        port (the patch keeps the low 16 bits; 0 means no service)
//   168 u32        menu flags (the patch keeps the low 5 bits)
//   172 u32        optional "NMSU" magic, then four entries of (u16 length, bytes), each length at most 255: link
//                  addresses. An entry past the end or longer than 255 makes the whole block invalid and every link
//                  is dropped. A link not starting with http:// or https:// is dropped alone (0x100b0b70).
//   next u32       optional "NMSW" magic, only after a valid NMSU block, then u16 length (1..255), the text, then a NUL
//                  byte: the card relay's wss:// address. Anything else there means no relay address.
// The patch needs at least the 172 fixed bytes. Fixed texts end at the first NUL or at the field's end. Unknown
// trailing bytes are ignored.
//
// The relay address is kept only when the patch's own address parser (0x100b4e50) would take it (parse_relay below);
// otherwise the patch falls back to raw TCP, and so does this plugin.
//
// Our rules on top (the patch's own checks are looser): the host holds only letters, digits, '.' and '-' and does not
// start with '-' or '.'; the port is 1..65535 as sent (a larger value is refused, not cut to 16 bits); the session ID
// is not empty. Anything else makes the announcement unusable, with a reason.
//
// The session ID is a secret: no reason text produced here contains it, and callers must never log or show it.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace lon::announce {

inline constexpr std::uint16_t kOpcode = 0x141c;

inline constexpr std::size_t kSessionIdOffset = 0;
inline constexpr std::size_t kSessionIdBytes = 36;
inline constexpr std::size_t kHostOffset = 36;
inline constexpr std::size_t kHostBytes = 128;
inline constexpr std::size_t kPortOffset = 164;
inline constexpr std::size_t kFlagsOffset = 168;
inline constexpr std::size_t kFixedBytes = 172;

inline constexpr std::uint32_t kLinksMagic = 0x55534d4e; // "NMSU" as a little-endian u32
inline constexpr std::uint32_t kRelayMagic = 0x57534d4e; // "NMSW" as a little-endian u32
inline constexpr std::size_t kLinkCount = 4;
inline constexpr std::size_t kMaxLinkLength = 255;
inline constexpr std::size_t kMaxRelayLength = 255;
inline constexpr std::uint32_t kFlagsMask = 0x1f;
inline constexpr std::uint32_t kMaxPort = 65535;

inline constexpr std::string_view kHttpPrefix = "http://";
inline constexpr std::string_view kHttpsPrefix = "https://";
inline constexpr std::string_view kRelayPrefix = "wss://";

// --- The relay address (the patch's parser 0x100b4e50) ---
// "wss://" host [":" port] [path]. The host: letters, digits, '.' and '-', not starting with '.' or '-' (no IPv6
// literal, no user name). The patch also caps the host at 253 characters, but with the scheme in front and the
// whole address at most 255 that cap is never reached: the longest host that fits is 249 (kMaxRelayHostLength). The port: 1..65535 in at most five digits, 443 when absent. The path:
// everything from the first '/' ("/" when absent), at most 200 characters from '!' to '~' except " ' < > \ ^ ` { | }
// and '#'. The whole address 7..255 characters.
// The path may hold a query ('?' is allowed). Nothing in the patch or the research shows that it carries a token, so
// the address is not treated as a secret; still, to_display() leaves a query out, as a precaution.
inline constexpr std::uint16_t kRelayDefaultPort = 443;
inline constexpr std::size_t kMaxRelayHostLength = kMaxRelayLength - kRelayPrefix.size();
inline constexpr std::size_t kMaxRelayPortDigits = 5;
inline constexpr std::size_t kMaxRelayPathLength = 200;
inline constexpr std::size_t kMinRelayLength = 7;

struct RelayAddress {
    std::string host;
    std::uint16_t port = kRelayDefaultPort;
    std::string path = "/";   // with any query
    std::string url;          // the whole address as sent
    bool operator==(const RelayAddress&) const = default;
};

std::optional<RelayAddress> parse_relay(std::string_view url);
// "wss://host:port/path", without a query ("?..." shown as "?(query not shown)").
std::string to_display(const RelayAddress& relay);

struct Announcement {
    std::string session_id; // secret
    std::string host;
    std::uint16_t port = 0;
    std::uint32_t flags = 0;                      // already masked with kFlagsMask
    std::array<std::string, kLinkCount> links;    // empty where none was sent or it was dropped
    std::optional<RelayAddress> relay;            // empty when none was sent or parse_relay refused it
};

struct Result {
    std::optional<Announcement> announcement; // set only when usable
    std::string reason;                       // when not usable: why (never contains the session ID)
};

Result decode(std::span<const std::byte> data);

// Letters, digits, '.' and '-', not empty, not starting with '-' or '.', at most kHostBytes long.
bool is_usable_host(std::string_view host);

// Overwrites the session ID in place and clears it.
void wipe_secret(Announcement& announcement);

} // namespace lon::announce
