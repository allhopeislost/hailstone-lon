#include "lon_fake_server.h"

#include <algorithm>
#include <set>
#include <utility>

namespace lon::test {

namespace {

inline constexpr std::int32_t kUnknownVersion = 1;
inline constexpr std::int32_t kUnknownField = 12345;
inline constexpr std::int32_t kLoginResultsVersionSent = 5; // before the zlib restrictions blob
inline constexpr std::int32_t kStartUnknown4 = 0;
inline constexpr std::int32_t kSyncCompleteDeliveryId = 0;
inline constexpr std::int32_t kServerId = 1;
inline constexpr std::int32_t kRealCollectionType = 0; // what the real server's StartInstances carries

std::int32_t distinct_archetypes(std::span<const InstanceId> ids) {
    std::set<std::int32_t> seen;
    for (const InstanceId& id : ids) seen.insert(id.archetype);
    return static_cast<std::int32_t>(seen.size());
}

} // namespace

FakeServer::Conn* FakeServer::find(std::int32_t handle) {
    auto it = conns_.find(handle);
    return it == conns_.end() ? nullptr : &it->second;
}

std::int32_t FakeServer::open(const std::string& address, std::uint16_t port) {
    const std::int32_t handle = next_handle_++;
    Conn& c = conns_[handle];
    opens.emplace_back(address, port);
    const bool at_gateway = address == b_.gateway_host && port == b_.gateway_port;
    if (at_gateway && b_.relay && gateway_handle_ != 0) {
        c.kind = Kind::server;
        server_handle_ = handle;
    } else if (at_gateway) {
        c.kind = Kind::gateway;
        gateway_handle_ = handle;
    } else if (!b_.relay && address == b_.server_host && static_cast<std::int32_t>(port) == b_.server_port) {
        c.kind = Kind::server;
        server_handle_ = handle;
    }
    return handle;
}

session::LinkState FakeServer::state(std::int32_t handle) {
    Conn* c = find(handle);
    if (!c) return session::LinkState::closed;
    if (c->state != session::LinkState::connecting) return c->state;
    if (c->kind == Kind::other) {
        c->state = session::LinkState::closed;
        c->error = "connection refused";
        return c->state;
    }
    const Stage stage = c->kind == Kind::gateway ? Stage::gateway_connect : Stage::server_connect;
    if (b_.drop_at == stage) {
        c->state = session::LinkState::closed;
        c->error = "connection refused";
    } else if (b_.silent_at != stage) {
        c->state = session::LinkState::connected;
    }
    return c->state;
}

std::int64_t FakeServer::send(std::int32_t handle, std::span<const std::byte> data) {
    Conn* c = find(handle);
    if (!c || c->state != session::LinkState::connected) return -1;
    if (!c->from_client.feed(data)) {
        bad_message = true;
        return static_cast<std::int64_t>(data.size());
    }
    const Kind kind = c->kind;
    // Bounded: every payload is at least a header, so there are at most data.size() of them.
    for (std::size_t i = 0; i <= data.size(); ++i) {
        c = find(handle);
        if (!c || c->state != session::LinkState::connected) break;
        std::optional<std::vector<std::byte>> payload = c->from_client.next();
        if (!payload) break;
        if (kind == Kind::gateway) {
            on_gateway(handle, *payload);
        } else {
            on_server(handle, *payload);
        }
    }
    return static_cast<std::int64_t>(data.size());
}

std::int64_t FakeServer::recv(std::int32_t handle, std::span<std::byte> out) {
    Conn* c = find(handle);
    if (!c) return -1;
    if (!c->to_client.empty() && !out.empty()) {
        std::size_t n = std::min(out.size(), c->to_client.size());
        if (b_.one_byte_reads) n = 1;
        for (std::size_t i = 0; i < n; ++i) {
            out[i] = c->to_client.front();
            c->to_client.pop_front();
        }
        return static_cast<std::int64_t>(n);
    }
    return c->state == session::LinkState::closed ? -1 : 0;
}

std::string FakeServer::error(std::int32_t handle) {
    Conn* c = find(handle);
    return c ? c->error : std::string("no such connection");
}

void FakeServer::close(std::int32_t handle) {
    Conn* c = find(handle);
    if (!c) return;
    c->state = session::LinkState::closed;
    c->closed_by_client = true;
    c->to_client.clear();
}

bool FakeServer::closed_by_client(std::int32_t handle) const {
    auto it = conns_.find(handle);
    return it != conns_.end() && it->second.closed_by_client;
}

std::size_t FakeServer::open_count() const {
    return static_cast<std::size_t>(std::count_if(conns_.begin(), conns_.end(), [](const auto& entry) {
        return entry.second.state != session::LinkState::closed;
    }));
}

void FakeServer::push_raw(std::int32_t handle, std::span<const std::byte> bytes) {
    Conn* c = find(handle);
    if (!c) return;
    c->to_client.insert(c->to_client.end(), bytes.begin(), bytes.end());
}

void FakeServer::push_message(std::int32_t handle, std::span<const std::byte> object) {
    std::optional<std::vector<std::byte>> frame = wire::encode_frame(object);
    if (!frame) {
        bad_message = true;
        return;
    }
    push_raw(handle, *frame);
}

void FakeServer::drop(std::int32_t handle) {
    Conn* c = find(handle);
    if (!c) return;
    c->state = session::LinkState::closed;
    c->error = "connection reset by peer";
}

std::vector<std::byte> FakeServer::unknown_message() {
    wire::Writer w;
    w.headers(wire::Header{kUnknownClassId, kUnknownVersion}, msg::kCommandHeaderLevels);
    w.compact(kUnknownField);
    w.string("unknown");
    return w.take();
}

void FakeServer::send_to(std::int32_t handle, const std::optional<std::vector<std::byte>>& object) {
    if (!object) {
        bad_message = true;
        return;
    }
    if (b_.unknown_between) push_message(handle, unknown_message());
    push_message(handle, *object);
}

bool FakeServer::stage_hit(std::int32_t handle, Stage stage) {
    if (b_.drop_at == stage) {
        drop(handle);
        return true;
    }
    return b_.silent_at == stage;
}

void FakeServer::on_gateway(std::int32_t handle, std::span<const std::byte> payload) {
    msg::Result<msg::GatewayConnectionServer> request = msg::decode_gateway_connection_server(payload);
    if (!request) {
        bad_message = true;
        return;
    }
    gateway_request = *request.value;
    if (stage_hit(handle, Stage::gateway_reply)) return;
    msg::GatewayConnectionServer answer = *request.value;
    if (b_.gateway_refuses) {
        answer.success = false;
        answer.error_type = b_.gateway_error_type;
    } else {
        answer.success = true;
        answer.host = b_.server_host;
        answer.port = b_.server_port;
    }
    send_to(handle, msg::encode(answer));
}

void FakeServer::on_server(std::int32_t handle, std::span<const std::byte> payload) {
    msg::Result<msg::Routed> routed = msg::split_routing(payload);
    const msg::Routing ecomm_routing{msg::kRoutingECommService, 0, 0};
    const bool ecomm = routed && routed.value->routing == ecomm_routing;
    if (!routed || (routed.value->routing != msg::Routing{} && !ecomm)) {
        bad_routing = true;
        return;
    }
    const std::span<const std::byte> object = routed.value->object;
    msg::Result<msg::Envelope> envelope = msg::peek(object);
    if (!envelope) {
        bad_message = true;
        return;
    }
    // The store's routing for the redeem request, and for nothing else.
    if ((envelope.value->class_id == msg::kClassRedeemItemGrant) != ecomm) {
        bad_routing = true;
        return;
    }
    server_classes.push_back(envelope.value->class_id);
    bool login_ok = false;
    switch (envelope.value->class_id) {
    case msg::kClassLoginPassword: {
        msg::Result<msg::LoginPassword> login = msg::decode_login_password(object);
        if (!login) {
            bad_message = true;
            return;
        }
        login_password = *login.value;
        login_ok = login.value->username == b_.username && login.value->password == b_.password;
        break;
    }
    case msg::kClassLoginSessionId: {
        msg::Result<msg::LoginSessionId> login = msg::decode_login_session_id(object);
        if (!login) {
            bad_message = true;
            return;
        }
        login_session_id = *login.value;
        login_ok = login.value->session_id == b_.session_id;
        break;
    }
    case msg::kClassSyncUpdate:
        if (!msg::decode_sync_update(object)) {
            bad_message = true;
            return;
        }
        ++updates;
        on_update(handle);
        return;
    case msg::kClassPing:
        if (!msg::decode_ping(object)) bad_message = true;
        ++pings;
        if (b_.real_order) {
            // As in the trace: Start first (on the first ping), then the ping back.
            if (start_pending_) {
                start_pending_ = false;
                send_start(handle);
            }
            send_to(handle, msg::encode(msg::Ping{}));
        }
        return;
    case msg::kClassSyncBulkFulfillment: {
        msg::Result<msg::SyncBulkFulfillment> bulk = msg::decode_sync_bulk_fulfillment(object);
        if (!bulk) {
            bad_message = true;
            return;
        }
        bulk_requests.push_back(*bulk.value);
        for (const InstanceId& product : bulk.value->instances) {
            msg::SyncRemoveInstances removal;
            removal.instances.push_back(product);
            send_to(handle, msg::encode(removal));
            std::vector<InstanceId> cards = b_.pack_contents;
            for (InstanceId& card : cards) card.serial = next_serial_++;
            send_delivery(handle, next_delivery_id_++, cards);
        }
        return;
    }
    case msg::kClassRedeemItemGrant: {
        msg::Result<msg::RedeemItemGrant> request = msg::decode_redeem_item_grant(object);
        if (!request) {
            bad_message = true;
            return;
        }
        redeem_requests.push_back(*request.value);
        msg::RedeemItemGrant answer = *request.value;
        answer.response = b_.redeem_response;
        answer.error_code = b_.redeem_error;
        if (b_.redeem_other_archetype) {
            msg::RedeemItemGrant other = answer;
            other.item_grant_archetype_id = *b_.redeem_other_archetype;
            send_to(handle, msg::encode(other));
        }
        if (b_.answer_redeem) send_to(handle, msg::encode(answer));
        return;
    }
    default:
        bad_message = true;
        return;
    }

    // A login request.
    if (stage_hit(handle, Stage::login_reply)) return;
    msg::LoginResults results;
    results.version = kLoginResultsVersionSent;
    results.succeeded = login_ok;
    results.explanation = login_ok ? 0 : b_.login_failure_code;
    results.account_id = login_ok ? b_.account_id : 0;
    results.server_id = kServerId;
    send_to(handle, msg::encode(results));
    if (!login_ok) return;
    if (b_.delivery_before_sync) {
        std::vector<InstanceId> cards = b_.pack_contents;
        for (InstanceId& card : cards) card.serial = next_serial_++;
        send_delivery(handle, next_delivery_id_++, cards);
    }
    if (stage_hit(handle, Stage::sync_start)) return;
    if (b_.real_order) {
        start_pending_ = true; // Start follows the client's first ping
        return;
    }
    send_start(handle);
}

void FakeServer::send_start(std::int32_t handle) {
    msg::SyncStart start;
    start.instance_count = b_.announced_count.value_or(static_cast<std::int32_t>(b_.collection.size()));
    // The real server's Start holds the account ID where the game reads the instance count.
    if (b_.real_order && !b_.announced_count) start.instance_count = b_.account_id;
    start.collection_mod_id = b_.mod_id;
    start.account_id = b_.account_id;
    start.unknown_4 = kStartUnknown4;
    sync_step_ = 0;
    send_to(handle, msg::encode(start));
}

void FakeServer::on_update(std::int32_t handle) {
    if (!b_.real_order) {
        send_next_sync_piece(handle);
        return;
    }
    if (sync_step_ != 0) return; // the real server does not wait for the later Updates
    // Everything at once: StartInstances, every part, Complete (bounded by the number of pieces).
    const std::size_t pieces = std::max<std::size_t>(1, b_.sync_parts) + 2;
    for (std::size_t i = 0; i < pieces; ++i) {
        if (!send_next_sync_piece(handle)) return;
    }
}

bool FakeServer::send_next_sync_piece(std::int32_t handle) {
    const std::size_t parts = std::max<std::size_t>(1, b_.sync_parts);
    const std::size_t total = b_.collection.size();
    const std::size_t chunk = (total + parts - 1) / parts;
    if (sync_step_ == 0) {
        msg::SyncStartInstances start;
        start.account_id = b_.account_id;
        start.collection_type = b_.real_order ? kRealCollectionType : session::kCollectionTypeOnline;
        start.archetype_count = b_.announced_archetypes.value_or(distinct_archetypes(b_.collection));
        start.collection_mod_id = b_.mod_id;
        ++sync_step_;
        send_to(handle, msg::encode(start));
        return true;
    }
    if (sync_step_ <= parts) {
        const std::size_t index = sync_step_ - 1;
        if (index == 1) {
            if (stage_hit(handle, Stage::sync_parts)) return false;
            if (b_.delivery_mid_sync) {
                std::vector<InstanceId> cards = b_.pack_contents;
                for (InstanceId& card : cards) card.serial = next_serial_++;
                send_delivery(handle, next_delivery_id_++, cards);
            }
        }
        const std::size_t first = std::min(total, index * chunk);
        const std::size_t last = std::min(total, first + chunk);
        msg::SyncSendInstances part;
        part.instances.assign(b_.collection.begin() + static_cast<std::ptrdiff_t>(first),
                              b_.collection.begin() + static_cast<std::ptrdiff_t>(last));
        for (const InstanceId& id : b_.non_tradable) {
            if (std::find(part.instances.begin(), part.instances.end(), id) != part.instances.end()) {
                part.non_tradable_instances.push_back(id);
            }
        }
        part.base_archetype_id = part.instances.empty() ? 0 : part.instances.front().archetype;
        part.archetype_count = distinct_archetypes(part.instances);
        ++sync_step_;
        send_to(handle, msg::encode(part));
        return true;
    }
    if (sync_step_ == parts + 1) {
        msg::SyncComplete complete;
        complete.delivery_id = kSyncCompleteDeliveryId;
        ++sync_step_;
        send_to(handle, msg::encode(complete));
        stage_hit(handle, Stage::ready);
    }
    return false;
}

void FakeServer::send_delivery(std::int32_t handle, std::int32_t delivery_id, const std::vector<InstanceId>& cards) {
    msg::SyncStartDelivery delivery;
    delivery.archetype_count = distinct_archetypes(cards);
    delivery.collection_mod_id = b_.delivery_mod_id;
    delivery.delivery_id = delivery_id;
    delivery.transaction_id = delivery_id;
    delivery.transaction_source = b_.pack_source;
    delivery.instances = cards;
    if (!cards.empty()) delivery.non_tradable_instances.push_back(cards.front());
    send_to(handle, msg::encode(delivery));
    msg::SyncComplete complete;
    complete.delivery_id = delivery_id;
    send_to(handle, msg::encode(complete));
}

} // namespace lon::test
