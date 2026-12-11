#include "lon_announce.h"

#include <exception>

#include "hailstone_byte_io.h"

namespace lon::announce {

namespace {

inline constexpr std::size_t kU16Bytes = 2;
inline constexpr std::size_t kU32Bytes = 4;
inline constexpr std::size_t kNulBytes = 1;

bool starts_with(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

bool is_host_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-';
}

std::string text_of(std::span<const std::byte> bytes) {
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

// The NMSU and NMSW blocks, from `r` positioned at kFixedBytes. Never fails: a broken block only means no links or no
// relay, as in the patch.
void read_optional_blocks(hailstone::ByteReader& r, Announcement& out) {
    if (r.remaining() < kU32Bytes || r.le<std::uint32_t>() != kLinksMagic) return;

    std::array<std::string, kLinkCount> links;
    for (std::size_t i = 0; i < kLinkCount; ++i) {
        if (r.remaining() < kU16Bytes) return; // block invalid: no links, no relay
        const std::size_t length = r.le<std::uint16_t>();
        if (length > kMaxLinkLength || length > r.remaining()) return;
        links[i] = text_of(r.bytes(length));
    }
    for (std::size_t i = 0; i < kLinkCount; ++i) {
        if (starts_with(links[i], kHttpPrefix) || starts_with(links[i], kHttpsPrefix)) out.links[i] = links[i];
    }

    if (r.remaining() < kU32Bytes || r.le<std::uint32_t>() != kRelayMagic) return;
    if (r.remaining() < kU16Bytes) return;
    const std::size_t length = r.le<std::uint16_t>();
    if (length == 0 || length > kMaxRelayLength || r.remaining() < length + kNulBytes) return;
    const std::string relay = text_of(r.bytes(length));
    if (r.le<std::uint8_t>() != 0) return;
    out.relay = parse_relay(relay); // a NUL inside fails its character rules
}

bool is_path_char(char c) {
    const auto u = static_cast<unsigned char>(c);
    if (u < '!' || u > '~') return false;
    for (char bad : std::string_view("\"'<>\\^`{|}#")) {
        if (c == bad) return false;
    }
    return true;
}

Result unusable(std::string reason) {
    Result result;
    result.reason = std::move(reason);
    return result;
}

} // namespace

std::optional<RelayAddress> parse_relay(std::string_view url) {
    if (url.size() < kMinRelayLength || url.size() > kMaxRelayLength || !starts_with(url, kRelayPrefix))
        return std::nullopt;
    std::string_view rest = url.substr(kRelayPrefix.size());
    const std::size_t slash = rest.find('/');
    const std::string_view authority = rest.substr(0, slash);
    const std::string_view path = slash == std::string_view::npos ? std::string_view("/") : rest.substr(slash);

    RelayAddress out;
    const std::size_t colon = authority.find(':');
    const std::string_view host = authority.substr(0, colon);
    if (host.empty() || host.size() > kMaxRelayHostLength || host.front() == '.' || host.front() == '-')
        return std::nullopt;
    for (char c : host) {
        if (!is_host_char(c)) return std::nullopt;
    }
    if (colon != std::string_view::npos) {
        const std::string_view digits = authority.substr(colon + 1);
        if (digits.empty() || digits.size() > kMaxRelayPortDigits) return std::nullopt;
        std::uint32_t port = 0;
        for (char c : digits) {
            if (c < '0' || c > '9') return std::nullopt;
            port = port * 10u + static_cast<std::uint32_t>(c - '0');
        }
        if (port == 0 || port > kMaxPort) return std::nullopt;
        out.port = static_cast<std::uint16_t>(port);
    }
    if (path.size() > kMaxRelayPathLength) return std::nullopt;
    for (char c : path) {
        if (!is_path_char(c)) return std::nullopt;
    }
    out.host = std::string(host);
    out.path = std::string(path);
    out.url = std::string(url);
    return out;
}

std::string to_display(const RelayAddress& relay) {
    std::string out = std::string(kRelayPrefix) + relay.host + ":" + std::to_string(relay.port);
    const std::size_t query = relay.path.find('?');
    out += relay.path.substr(0, query);
    if (query != std::string::npos) out += "?(query not shown)";
    return out;
}

bool is_usable_host(std::string_view host) {
    if (host.empty() || host.size() > kHostBytes) return false;
    if (host.front() == '-' || host.front() == '.') return false;
    for (char c : host) {
        if (!is_host_char(c)) return false;
    }
    return true;
}

void wipe_secret(Announcement& announcement) {
    for (char& c : announcement.session_id) c = '\0';
    announcement.session_id.clear();
}

Result decode(std::span<const std::byte> data) {
    if (data.size() < kFixedBytes) return unusable("the announcement is too short");
    Announcement a;
    try {
        hailstone::ByteReader r(data);
        r.seek(kSessionIdOffset);
        a.session_id = r.fixed_string(kSessionIdBytes);
        r.seek(kHostOffset);
        std::string host = r.fixed_string(kHostBytes);
        r.seek(kPortOffset);
        const std::uint32_t port = r.le<std::uint32_t>();
        r.seek(kFlagsOffset);
        a.flags = r.le<std::uint32_t>() & kFlagsMask;
        r.seek(kFixedBytes);
        read_optional_blocks(r, a);

        if (a.session_id.empty()) {
            wipe_secret(a);
            return unusable("the announcement holds no session ID");
        }
        if (!is_usable_host(host)) {
            wipe_secret(a);
            return unusable("the announced host is empty or not a host name or IPv4 address");
        }
        if (port == 0 || port > kMaxPort) {
            wipe_secret(a);
            return unusable("the announced port " + std::to_string(port) + " is not 1..65535");
        }
        a.host = std::move(host);
        a.port = static_cast<std::uint16_t>(port);
        Result result;
        result.announcement = std::move(a);
        return result;
    } catch (const std::exception&) {
        // Every read above is checked first; this only keeps a mistake from escaping.
        wipe_secret(a);
        return unusable("the announcement could not be read");
    }
}

} // namespace lon::announce
