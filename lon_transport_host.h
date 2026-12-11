#pragma once

// The card game session's transport over the client's plugin sockets (sdk/hailstone_plugin.h tcp_open .. tcp_error,
// docs/plugins.md "Connections"; needs the `net` permission). A thin pass-through: no logic, no OS calls.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "lon_session.h"

namespace lon {

class HostTransport final : public session::Transport {
public:
    std::int32_t open(const std::string& address, std::uint16_t port) override;
    session::LinkState state(std::int32_t handle) override;
    std::int64_t send(std::int32_t handle, std::span<const std::byte> data) override;
    std::int64_t recv(std::int32_t handle, std::span<std::byte> out) override;
    std::string error(std::int32_t handle) override;
    void close(std::int32_t handle) override;
};

} // namespace lon
