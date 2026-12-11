#pragma once

// A scripted card game server for the session tests: gateway and main server in one object, speaking through the
// session's Transport interface, in process and without a clock. It builds what it sends with lon::msg's encoders and
// decodes what the client sends, so the tests can check both sides.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "lon_messages.h"
#include "lon_session.h"
#include "lon_wire.h"

namespace lon::test {

using wire::InstanceId;

// Points in the flow where the server can drop the connection or go silent.
enum class Stage {
    gateway_connect, // the gateway connection is refused / never completes
    gateway_reply,   // the gateway request is answered by a close / not at all
    server_connect,  // the main server connection is refused / never completes
    login_reply,     // the login is answered by a close / not at all
    sync_start,      // after the login result, instead of / no sync Start
    sync_parts,      // when the client asks for the second part
    ready,           // after the sync Complete
};

inline constexpr std::int32_t kUnknownClassId = 999;

struct FakeBehaviour {
    std::string gateway_host = "127.0.0.1";
    std::uint16_t gateway_port = 15782;
    std::string server_host = "127.0.0.1";
    std::int32_t server_port = 15783; // what the gateway answers; may be made invalid
    // Behind a relay: only the gateway endpoint listens. Its first connection is the gateway, every later one the main
    // server; server_host and server_port are only what the gateway answers, nothing listens there.
    bool relay = false;
    bool gateway_refuses = false;
    std::int32_t gateway_error_type = 5;

    std::string username = "example";
    std::string password = "example-password";
    std::string session_id = "example-session";
    std::int32_t account_id = 4242;
    std::int32_t login_failure_code = 2;

    std::vector<InstanceId> collection;
    std::vector<InstanceId> non_tradable;
    std::size_t sync_parts = 4;
    std::int32_t mod_id = 7;
    std::optional<std::int32_t> announced_count; // what Start claims, when not the real count
    std::optional<std::int32_t> announced_archetypes;

    std::optional<Stage> drop_at;
    std::optional<Stage> silent_at;
    bool one_byte_reads = false;
    bool unknown_between = false;      // an unknown message before every message the server sends
    bool delivery_before_sync = false; // a delivery right after the login result, before Start
    bool delivery_mid_sync = false;    // a delivery between the first and second sync parts
    // Like the real server's trace: no Start until the client's first ping after the login; every client ping is
    // answered with a ping; after the first Update, StartInstances (collection type 0), every part and Complete are
    // pushed at once without waiting for more Updates; Start carries the account ID in its count field.
    bool real_order = false;

    std::vector<InstanceId> pack_contents; // delivered for every product opened
    std::string pack_source = "Example Booster Pack";
    std::int32_t delivery_mod_id = 100;
    // A redeem request (441) is answered with the request itself, its response and error code set as here; first an
    // answer for another archetype when that is set; not at all when answer_redeem is false.
    bool answer_redeem = true;
    bool redeem_response = true;
    std::int32_t redeem_error = 0;
    std::optional<std::int32_t> redeem_other_archetype;
};

class FakeServer : public session::Transport {
public:
    explicit FakeServer(FakeBehaviour behaviour) : b_(std::move(behaviour)) {}

    // Transport
    std::int32_t open(const std::string& address, std::uint16_t port) override;
    session::LinkState state(std::int32_t handle) override;
    std::int64_t send(std::int32_t handle, std::span<const std::byte> data) override;
    std::int64_t recv(std::int32_t handle, std::span<std::byte> out) override;
    std::string error(std::int32_t handle) override;
    void close(std::int32_t handle) override;

    FakeBehaviour& behaviour() { return b_; }

    // The most recent connection of each kind (0 when none).
    std::int32_t gateway_handle() const { return gateway_handle_; }
    std::int32_t server_handle() const { return server_handle_; }
    bool closed_by_client(std::int32_t handle) const;
    std::size_t open_count() const;

    // Raw bytes to the client, or a message framed for it; drop() closes the connection from the server's side.
    void push_raw(std::int32_t handle, std::span<const std::byte> bytes);
    void push_message(std::int32_t handle, std::span<const std::byte> object);
    void drop(std::int32_t handle);
    // An encoded message of an unknown class (three headers and a few fields).
    static std::vector<std::byte> unknown_message();

    // Every connection the client opened (address, port), in order.
    std::vector<std::pair<std::string, std::uint16_t>> opens;

    // What the client sent.
    std::optional<msg::GatewayConnectionServer> gateway_request;
    std::optional<msg::LoginPassword> login_password;
    std::optional<msg::LoginSessionId> login_session_id;
    std::vector<msg::SyncBulkFulfillment> bulk_requests;
    std::vector<msg::RedeemItemGrant> redeem_requests; // each came with the store's routing (else bad_routing)
    std::vector<std::int32_t> server_classes; // class IDs the main server received, in order
    std::size_t updates = 0;
    std::size_t pings = 0;
    bool bad_routing = false;
    bool bad_message = false;

private:
    enum class Kind { gateway, server, other };
    struct Conn {
        Kind kind = Kind::other;
        session::LinkState state = session::LinkState::connecting;
        bool closed_by_client = false;
        std::deque<std::byte> to_client;
        wire::FrameSplitter from_client;
        std::string error;
    };

    Conn* find(std::int32_t handle);
    void send_to(std::int32_t handle, const std::optional<std::vector<std::byte>>& object);
    void on_gateway(std::int32_t handle, std::span<const std::byte> payload);
    void on_server(std::int32_t handle, std::span<const std::byte> payload);
    void on_update(std::int32_t handle);
    // Sends the next of StartInstances, the parts and Complete; false when nothing more follows (or a stage stopped it).
    bool send_next_sync_piece(std::int32_t handle);
    void send_delivery(std::int32_t handle, std::int32_t delivery_id, const std::vector<InstanceId>& cards);
    bool stage_hit(std::int32_t handle, Stage stage); // true when the stage drops or silences
    void send_start(std::int32_t handle);
    void push_whole_sync(std::int32_t handle);
    bool start_pending_ = false; // real_order: logged in, waiting for the first ping

    FakeBehaviour b_;
    std::map<std::int32_t, Conn> conns_;
    std::int32_t next_handle_ = 1;
    std::int32_t gateway_handle_ = 0;
    std::int32_t server_handle_ = 0;
    std::size_t sync_step_ = 0;
    std::int32_t next_delivery_id_ = 500;
    std::int32_t next_serial_ = 900'000;
};

} // namespace lon::test
