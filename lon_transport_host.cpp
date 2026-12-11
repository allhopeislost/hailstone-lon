#include "lon_transport_host.h"

#include <array>

#include "hailstone_plugin.h"

namespace lon {

namespace {

// tcp_state's answers (hailstone_plugin.h, tcp_state).
constexpr std::int32_t kTcpConnected = 1;
constexpr std::int32_t kTcpConnecting = 0;
// tcp_send / tcp_recv once closed.
constexpr std::int64_t kTcpClosed = -1;
constexpr std::size_t kErrorBufferBytes = 256;

bool has_sockets() {
    return host && host->tcp_open && host->tcp_state && host->tcp_send && host->tcp_recv && host->tcp_close &&
           host->tcp_error;
}

} // namespace

std::int32_t HostTransport::open(const std::string& address, std::uint16_t port) {
    if (!has_sockets()) return 0;
    return host->tcp_open(host->host, address.c_str(), port);
}

session::LinkState HostTransport::state(std::int32_t handle) {
    if (!has_sockets()) return session::LinkState::closed;
    const std::int32_t s = host->tcp_state(host->host, handle);
    if (s == kTcpConnected) return session::LinkState::connected;
    if (s == kTcpConnecting) return session::LinkState::connecting;
    return session::LinkState::closed;
}

std::int64_t HostTransport::send(std::int32_t handle, std::span<const std::byte> data) {
    if (!has_sockets()) return kTcpClosed;
    return host->tcp_send(host->host, handle, data.data(), data.size());
}

std::int64_t HostTransport::recv(std::int32_t handle, std::span<std::byte> out) {
    if (!has_sockets()) return kTcpClosed;
    return host->tcp_recv(host->host, handle, out.data(), out.size());
}

std::string HostTransport::error(std::int32_t handle) {
    if (!has_sockets()) return "the client offers no connections";
    std::array<char, kErrorBufferBytes> buffer{};
    // Writes at most the buffer, NUL-terminated, and returns the full length (as eqstr does).
    const int n = host->tcp_error(host->host, handle, buffer.data(), buffer.size());
    if (n <= 0) return "the connection closed";
    buffer.back() = '\0';
    return std::string(buffer.data());
}

void HostTransport::close(std::int32_t handle) {
    if (has_sockets()) host->tcp_close(host->host, handle);
}

} // namespace lon
