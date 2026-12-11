#pragma once

// The card game session's transport over the client's plugin WebSockets (sdk/hailstone_plugin.h ws_open .. ws_error,
// docs/plugins.md "WebSocket connections"; needs the `net` permission and a client that has ws_open, which
// available() checks). A thin pass-through: no logic, no OS calls. TLS and the certificate check are the system's,
// done by the client.
//
// Every connection goes to the relay address given to configure(): open() ignores the host and port the session
// passes. On a server with a relay the gateway connection and the second connection both go to the one relay address
// (the server's own client patch does the same); the session's "loopback reply means the gateway's endpoint" option
// stays on, so the second connection is asked for at the gateway's address too.
//
// The relay address is passed in full, query included, and never logged or shown.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>

#include "lon_session.h"

namespace lon {

class WsTransport final : public session::Transport {
public:
    // Whether the client offers WebSockets to plugins (HAILSTONE_HOST_HAS(host, ws_open) and its companions).
    static bool available();

    // The relay address, as lon_announce.h parse_relay accepted it.
    void configure(std::string relay_url) { relay_ = std::move(relay_url); }
    // The last ws_open returned 0 (the client logs why).
    bool open_refused() const { return open_refused_; }
    // The last reason ws_error gave, for /lon status and /lon debug.
    const std::string& last_error() const { return last_error_; }

    std::int32_t open(const std::string& address, std::uint16_t port) override;
    session::LinkState state(std::int32_t handle) override;
    std::int64_t send(std::int32_t handle, std::span<const std::byte> data) override;
    std::int64_t recv(std::int32_t handle, std::span<std::byte> out) override;
    std::string error(std::int32_t handle) override;
    void close(std::int32_t handle) override;

private:
    std::string relay_;
    bool open_refused_ = false;
    std::string last_error_;
};

} // namespace lon
