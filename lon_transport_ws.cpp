#include "lon_transport_ws.h"

#include <array>

#include "hailstone_plugin.h"

namespace lon {

namespace {

// ws_state's answers (hailstone_plugin.h, ws_state).
constexpr std::int32_t kWsConnected = 1;
constexpr std::int32_t kWsConnecting = 0;
// ws_send / ws_recv once closed.
constexpr std::int64_t kWsClosed = -1;
constexpr std::size_t kErrorBufferBytes = 256;

} // namespace

bool WsTransport::available() {
    // Added later in ABI 4: an older client's table ends before these.
    return HAILSTONE_HOST_HAS(host, ws_open) && HAILSTONE_HOST_HAS(host, ws_state) &&
           HAILSTONE_HOST_HAS(host, ws_send) && HAILSTONE_HOST_HAS(host, ws_recv) &&
           HAILSTONE_HOST_HAS(host, ws_close) && HAILSTONE_HOST_HAS(host, ws_error);
}

std::int32_t WsTransport::open(const std::string& address, std::uint16_t port) {
    (void)address; // every connection goes to the relay address (see the header)
    (void)port;
    open_refused_ = false;
    if (relay_.empty() || !available()) {
        open_refused_ = true;
        return 0;
    }
    const std::int32_t handle = host->ws_open(host->host, relay_.c_str());
    open_refused_ = handle <= 0;
    return handle;
}

session::LinkState WsTransport::state(std::int32_t handle) {
    if (!available()) return session::LinkState::closed;
    const std::int32_t s = host->ws_state(host->host, handle);
    if (s == kWsConnected) return session::LinkState::connected;
    if (s == kWsConnecting) return session::LinkState::connecting;
    return session::LinkState::closed;
}

std::int64_t WsTransport::send(std::int32_t handle, std::span<const std::byte> data) {
    if (!available()) return kWsClosed;
    return host->ws_send(host->host, handle, data.data(), data.size());
}

std::int64_t WsTransport::recv(std::int32_t handle, std::span<std::byte> out) {
    if (!available()) return kWsClosed;
    return host->ws_recv(host->host, handle, out.data(), out.size());
}

std::string WsTransport::error(std::int32_t handle) {
    if (!available()) return "the client offers no WebSockets to plugins";
    std::array<char, kErrorBufferBytes> buffer{};
    // Writes at most the buffer, NUL-terminated, and returns the full length (as eqstr does).
    const int n = host->ws_error(host->host, handle, buffer.data(), buffer.size());
    if (n <= 0) return "the relay connection closed (see the client's log)";
    buffer.back() = '\0';
    last_error_ = buffer.data();
    return last_error_;
}

void WsTransport::close(std::int32_t handle) {
    if (available()) host->ws_close(host->host, handle);
}

} // namespace lon
