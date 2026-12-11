#include "lon_session.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace lon::session {

namespace {

inline constexpr std::int32_t kMinPort = 1;
inline constexpr std::int32_t kMaxPort = std::numeric_limits<std::uint16_t>::max();

// Overwrites the bytes through a volatile pointer so the stores are not optimised away, then empties the container.
void wipe(std::string& text) {
    volatile char* p = text.data();
    for (std::size_t i = 0; i < text.size(); ++i) p[i] = '\0';
    text.clear();
    text.shrink_to_fit();
}

void wipe(std::vector<std::byte>& data) {
    volatile std::byte* p = data.data();
    for (std::size_t i = 0; i < data.size(); ++i) p[i] = std::byte{0};
    data.clear();
    data.shrink_to_fit();
}

InstanceKey key_of(const InstanceId& id) { return InstanceKey{id.sub_id, id.serial}; }

std::string with_detail(std::string_view what, std::string_view detail) {
    std::string out(what);
    if (!detail.empty()) {
        out += ": ";
        out += detail;
    }
    return out;
}

} // namespace

// --- Collection ---

bool Collection::holds(const InstanceId& id) const { return tradable(id).has_value(); }

std::optional<bool> Collection::tradable(const InstanceId& id) const {
    auto a = archetypes_.find(id.archetype);
    if (a == archetypes_.end()) return std::nullopt;
    auto i = a->second.find(key_of(id));
    if (i == a->second.end()) return std::nullopt;
    return i->second;
}

void Collection::clear() {
    archetypes_.clear();
    instances_ = 0;
    mod_id_ = 0;
}

Collection::Add Collection::add(const InstanceId& id, const Limits& limits) {
    auto a = archetypes_.find(id.archetype);
    if (a == archetypes_.end()) {
        if (archetypes_.size() >= limits.max_archetypes || instances_ >= limits.max_instances) return Add::full;
        a = archetypes_.emplace(id.archetype, ArchetypeInstances{}).first;
    } else if (a->second.contains(key_of(id))) {
        return Add::already_held;
    } else if (instances_ >= limits.max_instances) {
        return Add::full;
    }
    a->second.emplace(key_of(id), true);
    ++instances_;
    return Add::added;
}

bool Collection::mark_non_tradable(const InstanceId& id) {
    auto a = archetypes_.find(id.archetype);
    if (a == archetypes_.end()) return false;
    auto i = a->second.find(key_of(id));
    if (i == a->second.end()) return false;
    i->second = false;
    return true;
}

bool Collection::remove(const InstanceId& id) {
    auto a = archetypes_.find(id.archetype);
    if (a == archetypes_.end()) return false;
    if (a->second.erase(key_of(id)) == 0) return false;
    --instances_;
    if (a->second.empty()) archetypes_.erase(a);
    return true;
}

// --- Loopback hosts ---

bool is_loopback_host(std::string_view host) {
    constexpr std::string_view kLocalhost = "localhost";
    if (host.size() == kLocalhost.size()) {
        bool same = true;
        for (std::size_t i = 0; i < host.size(); ++i) {
            char c = host[i];
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (c != kLocalhost[i]) same = false;
        }
        if (same) return true;
    }
    // Dotted IPv4 text: exactly four decimal parts of one to three digits, each at most 255, the first 127.
    constexpr std::size_t kParts = 4;
    constexpr std::size_t kMaxDigits = 3;
    constexpr int kMaxOctet = 255;
    constexpr int kLoopbackFirstOctet = 127;
    constexpr int kDecimalBase = 10;
    std::size_t part = 0;
    std::size_t digits = 0;
    int value = 0;
    int first = -1;
    for (char c : host) {
        if (c == '.') {
            if (digits == 0 || part + 1 >= kParts) return false;
            if (part == 0) first = value;
            ++part;
            digits = 0;
            value = 0;
        } else if (c >= '0' && c <= '9') {
            if (++digits > kMaxDigits) return false;
            value = value * kDecimalBase + (c - '0');
            if (value > kMaxOctet) return false;
        } else {
            return false;
        }
    }
    return part + 1 == kParts && digits > 0 && first == kLoopbackFirstOctet;
}

// --- Names ---

const char* to_string(Phase phase) {
    switch (phase) {
    case Phase::idle: return "idle";
    case Phase::connecting: return "connecting";
    case Phase::logging_in: return "logging in";
    case Phase::syncing: return "syncing";
    case Phase::ready: return "ready";
    case Phase::failed: return "failed";
    }
    return "unknown";
}

const char* to_string(OpenResult result) {
    switch (result) {
    case OpenResult::sent: return "sent";
    case OpenResult::not_ready: return "the collection is not ready";
    case OpenResult::empty: return "nothing to open";
    case OpenResult::too_many: return "too many products at once";
    case OpenResult::duplicate: return "the same product twice";
    case OpenResult::not_held: return "a product the collection does not hold";
    case OpenResult::send_failed: return "the request could not be sent";
    }
    return "unknown";
}

// --- Session: life cycle ---

Session::~Session() {
    end_links();
    wipe_secret();
}

bool Session::start(Config config, Millis now) {
    if (active()) {
        wipe(config.secret);
        return false;
    }
    end_links();
    wipe_secret();
    config_ = std::move(config);
    wipe(config.secret); // a moved-from string is usually empty, but nothing promises it
    reason_.clear();
    account_id_ = 0;
    collection_.clear();
    synced_ = false;
    sync_active_ = false;
    sync_target_ = SyncTarget::none;
    pending_mod_id_ = 0;
    archetypes_received_ = 0;
    archetypes_total_ = 0;
    pending_delivery_id_.reset();
    pending_delivery_mod_id_ = 0;
    skipped_count_ = 0;
    skipped_ids_.clear();
    events_.clear(); // events of an earlier run are not this run's
    last_rx_ = now;
    next_ping_ = 0;
    started_at_ = now;
    now_ = now;
    logged_in_at_.reset();
    pings_sent_ = 0;
    pings_received_ = 0;
    trace_.clear();
    trace_total_ = 0;

    if (config_.gateway_host.empty() || config_.gateway_port == 0) {
        enter(Step::gateway_connecting, now);
        fail("no gateway address given");
        return false;
    }
    if (config_.secret.empty()) {
        enter(Step::gateway_connecting, now);
        fail(config_.method == LoginMethod::password ? "no password given" : "no session ID given");
        return false;
    }
    return open_link(config_.gateway_host, config_.gateway_port, now, Step::gateway_connecting);
}

void Session::close() {
    end_links();
    wipe_secret();
    step_ = Step::idle; // an ended (failed) session becomes idle too
    reason_.clear();
}

void Session::end_links() {
    if (handle_ > 0) transport_.close(handle_);
    handle_ = 0;
    splitter_ = wire::FrameSplitter{};
}

void Session::wipe_secret() { wipe(config_.secret); }

void Session::enter(Step step, Millis now) {
    step_ = step;
    step_since_ = now;
}

void Session::fail(std::string reason) {
    if (step_ == Step::failed) return;
    end_links();
    wipe_secret();
    step_ = Step::failed;
    reason_ = reason;
    Event e;
    e.kind = EventKind::failed;
    e.text = std::move(reason);
    events_.push_back(std::move(e)); // always queued, even over kMaxPendingEvents: it is the last one
}

bool Session::push_event(Event event) {
    if (events_.size() >= kMaxPendingEvents) {
        fail("too many events waiting: the caller does not drain them");
        return false;
    }
    events_.push_back(std::move(event));
    return true;
}

std::optional<Event> Session::next_event() {
    if (events_.empty()) return std::nullopt;
    Event e = std::move(events_.front());
    events_.pop_front();
    return e;
}

Status Session::status() const {
    Status s;
    switch (step_) {
    case Step::idle: s.phase = Phase::idle; break;
    case Step::gateway_connecting:
    case Step::gateway_waiting:
    case Step::server_connecting: s.phase = Phase::connecting; break;
    case Step::login_waiting: s.phase = Phase::logging_in; break;
    case Step::logged_in: s.phase = synced_ ? Phase::ready : Phase::syncing; break;
    case Step::failed: s.phase = Phase::failed; break;
    }
    s.reason = reason_;
    s.archetypes_received = archetypes_received_;
    s.archetypes_total = archetypes_total_;
    s.instances = collection_.instance_count();
    s.logged_in_at = logged_in_at_;
    s.pings_sent = pings_sent_;
    s.pings_received = pings_received_;
    return s;
}

std::string Session::debug_line() const {
    std::string out = "lon session: ";
    out += to_string(status().phase);
    out += ", skipped ";
    out += std::to_string(skipped_count_);
    if (!skipped_ids_.empty()) {
        out += " (classes";
        for (std::int32_t id : skipped_ids_) {
            out += ' ';
            out += std::to_string(id);
        }
        out += ')';
    }
    return out;
}

// --- Session: links ---

bool Session::open_link(const std::string& host, std::uint16_t port, Millis now, Step next) {
    end_links();
    handle_ = transport_.open(host, port);
    enter(next, now);
    if (handle_ <= 0) {
        handle_ = 0;
        fail(next == Step::gateway_connecting ? "could not start a connection to the gateway"
                                              : "could not start a connection to the card game server");
        return false;
    }
    return true;
}

void Session::pulse(Millis now) {
    if (!active()) return;
    now_ = now;
    if (step_ == Step::gateway_connecting || step_ == Step::server_connecting) poll_connecting(now);
    if (!active()) return;
    if (step_ != Step::gateway_connecting && step_ != Step::server_connecting) read_and_handle(now);
    if (!active()) return;
    check_timers(now);
}

void Session::poll_connecting(Millis now) {
    const bool gateway = step_ == Step::gateway_connecting;
    switch (transport_.state(handle_)) {
    case LinkState::connecting:
        return; // the timeout is checked in check_timers
    case LinkState::closed:
        fail(with_detail(gateway ? "could not connect to the gateway" : "could not connect to the card game server",
                         transport_.error(handle_)));
        return;
    case LinkState::connected:
        break;
    }
    last_rx_ = now;
    if (gateway) {
        if (send_gateway_request()) enter(Step::gateway_waiting, now);
    } else {
        if (send_login()) enter(Step::login_waiting, now);
    }
}

void Session::read_and_handle(Millis now) {
    const std::int32_t link = handle_;
    const bool gateway = step_ == Step::gateway_waiting;
    if (recv_buffer_.size() != kRecvChunkBytes) recv_buffer_.resize(kRecvChunkBytes);

    bool peer_closed = false;
    for (std::size_t i = 0; i < kMaxReadsPerPulse; ++i) {
        if (splitter_.buffered() >= kMaxBufferedBytes) break;
        const std::int64_t n = transport_.recv(link, recv_buffer_);
        if (n < 0) {
            peer_closed = true;
            break;
        }
        if (n == 0) break;
        if (static_cast<std::uint64_t>(n) > recv_buffer_.size()) {
            fail("the transport returned more bytes than asked for");
            return;
        }
        last_rx_ = now;
        if (!splitter_.feed(std::span<const std::byte>(recv_buffer_.data(), static_cast<std::size_t>(n)))) {
            fail(with_detail(gateway ? "bad frame from the gateway" : "bad frame from the card game server",
                             splitter_.error()));
            return;
        }
    }

    std::size_t handled = 0;
    for (; handled < kMaxFramesPerPulse; ++handled) {
        if (!active() || handle_ != link) return; // failed, or moved on to another connection
        std::optional<std::vector<std::byte>> payload = splitter_.next();
        if (!payload) break;
        record(TraceDirection::down, *payload, *payload);
        if (gateway) {
            handle_gateway_frame(*payload, now);
        } else {
            handle_server_frame(*payload, now);
        }
    }
    if (!active() || handle_ != link) return;
    // With frames still waiting (the per-pulse cap) the close is seen again on the next pulse, after them.
    if (peer_closed && handled < kMaxFramesPerPulse) {
        fail(with_detail(gateway ? "the gateway closed the connection" : "the card game server closed the connection",
                         transport_.error(link)));
    }
}

void Session::check_timers(Millis now) {
    const Millis waited = now - step_since_;
    switch (step_) {
    case Step::gateway_connecting:
        if (waited >= kConnectTimeoutMs) fail("the gateway did not accept the connection in time");
        return;
    case Step::server_connecting:
        if (waited >= kConnectTimeoutMs) fail("the card game server did not accept the connection in time");
        return;
    case Step::gateway_waiting:
        if (waited >= kLoginTimeoutMs) fail("the gateway did not answer in time");
        return;
    case Step::login_waiting:
        if (waited >= kLoginTimeoutMs) fail("the card game server did not answer the login in time");
        return;
    case Step::logged_in:
        if (now - last_rx_ >= kSilenceTimeoutMs) {
            fail("the card game server went silent");
            return;
        }
        if (now >= next_ping_) {
            if (!send_ping()) return;
            next_ping_ += kPingIntervalMs;
            if (next_ping_ <= now) next_ping_ = now + kPingIntervalMs; // far behind: no burst of pings
        }
        return;
    case Step::idle:
    case Step::failed:
        return;
    }
}

// --- Session: sending ---

bool Session::send_payload(std::span<const std::byte> object, bool routed) {
    std::vector<std::byte> routed_bytes;
    std::span<const std::byte> payload = object;
    if (routed) {
        routed_bytes = msg::add_routing(msg::Routing{}, object);
        payload = routed_bytes;
    }
    std::optional<std::vector<std::byte>> frame = wire::encode_frame(payload);
    wipe(routed_bytes);
    if (!frame) {
        fail("a message to send was too large");
        return false;
    }
    // Recorded before the send: an answer can only be read later, so the trace keeps the order of the wire.
    record(TraceDirection::up, std::span<const std::byte>(frame->data() + wire::kFrameLengthBytes,
                                                          frame->size() - wire::kFrameLengthBytes),
           object);
    const std::int64_t sent = transport_.send(handle_, *frame);
    const bool ok = sent >= 0 && static_cast<std::uint64_t>(sent) == frame->size();
    wipe(*frame);
    if (!ok) {
        fail(with_detail("the connection dropped while sending", transport_.error(handle_)));
        return false;
    }
    return true;
}

bool Session::send_gateway_request() {
    msg::GatewayConnectionServer request;
    if (config_.method == LoginMethod::session_id) request.session_id = config_.secret;
    request.username = config_.username;
    request.error_type = kGatewayRequestErrorType;
    std::optional<std::vector<std::byte>> object = msg::encode(request);
    wipe(request.session_id);
    if (!object) {
        fail("the gateway request could not be encoded (a field is too long)");
        return false;
    }
    const bool ok = send_payload(*object, false); // the gateway request carries no routing prefix (0x101751b0)
    wipe(*object);
    return ok;
}

bool Session::send_login() {
    std::optional<std::vector<std::byte>> object;
    // Sorted by key, as the game's map writes them.
    const std::vector<msg::IntPair> pairs{
        {kLoginPairUnknownKey, kLoginPairUnknownValue},
        {kLoginPairCardIndexKey, config_.card_index_value},
        {kLoginPairActionIndexKey, config_.action_index_value},
    };
    if (config_.method == LoginMethod::password) {
        msg::LoginPassword login;
        login.username = config_.username;
        login.password = config_.secret;
        login.unknown_3 = pairs;
        login.platform = config_.platform;
        login.login_client = config_.login_client;
        login.locale = config_.locale;
        object = msg::encode(login);
        wipe(login.password);
    } else {
        msg::LoginSessionId login;
        login.session_id = config_.secret;
        login.unknown_2 = pairs;
        login.platform = config_.platform;
        login.is_parent_session_id = config_.parent_session_id;
        login.login_client = config_.login_client;
        login.locale = config_.locale;
        object = msg::encode(login);
        wipe(login.session_id);
    }
    if (!object) {
        fail("the login request could not be encoded (a field is too long)");
        return false;
    }
    const bool ok = send_payload(*object, true);
    wipe(*object);
    wipe_secret();
    return ok;
}

bool Session::send_update() {
    std::optional<std::vector<std::byte>> object = msg::encode(msg::SyncUpdate{});
    if (!object) {
        fail("the sync answer could not be encoded");
        return false;
    }
    return send_payload(*object, true);
}

bool Session::send_ping() {
    std::optional<std::vector<std::byte>> object = msg::encode(msg::Ping{});
    if (!object) {
        fail("the ping could not be encoded");
        return false;
    }
    if (!send_payload(*object, true)) return false;
    ++pings_sent_;
    return true;
}

void Session::record(TraceDirection direction, std::span<const std::byte> payload,
                     std::span<const std::byte> object) {
    TraceEntry e;
    e.direction = direction;
    const msg::Result<msg::Envelope> envelope = msg::peek(object);
    if (envelope) {
        e.class_id = envelope.value->class_id;
        e.version = envelope.value->version;
    }
    e.length = static_cast<std::uint32_t>(
        std::min<std::size_t>(payload.size(), std::numeric_limits<std::uint32_t>::max()));
    e.at_ms = now_ - started_at_;
    if (trace_.size() >= kTraceCapacity) trace_.pop_front();
    trace_.push_back(e);
    ++trace_total_;
}

OpenResult Session::open(std::span<const InstanceId> instances) {
    if (!active() || step_ != Step::logged_in || !synced_) return OpenResult::not_ready;
    if (instances.empty()) return OpenResult::empty;
    if (instances.size() > kMaxOpenInstances) return OpenResult::too_many;
    for (std::size_t i = 0; i < instances.size(); ++i) {
        if (!collection_.holds(instances[i])) return OpenResult::not_held;
        for (std::size_t j = 0; j < i; ++j) {
            if (instances[j] == instances[i]) return OpenResult::duplicate;
        }
    }
    msg::SyncBulkFulfillment request;
    request.instances.assign(instances.begin(), instances.end());
    std::optional<std::vector<std::byte>> object = msg::encode(request);
    if (!object) return OpenResult::send_failed;
    if (!send_payload(*object, true)) return OpenResult::send_failed;
    return OpenResult::sent;
}

// --- Session: receiving ---

void Session::skip(std::int32_t class_id) {
    ++skipped_count_;
    if (skipped_ids_.size() < kMaxSkippedClassIds &&
        std::find(skipped_ids_.begin(), skipped_ids_.end(), class_id) == skipped_ids_.end()) {
        skipped_ids_.push_back(class_id);
    }
}

void Session::handle_gateway_frame(std::span<const std::byte> payload, Millis now) {
    msg::Result<msg::Envelope> envelope = msg::peek(payload);
    if (!envelope) {
        fail(with_detail("undecodable message from the gateway", envelope.error));
        return;
    }
    if (envelope.value->class_id != msg::kClassGatewayConnectionServer) {
        skip(envelope.value->class_id);
        return;
    }
    msg::Result<msg::GatewayConnectionServer> answer = msg::decode_gateway_connection_server(payload);
    if (!answer) {
        fail(with_detail("undecodable gateway answer", answer.error));
        return;
    }
    const msg::GatewayConnectionServer& a = *answer.value;
    if (!a.success) {
        fail("the gateway refused (error type " + std::to_string(a.error_type) + ")");
        return;
    }
    if (config_.loopback_reply_means_gateway && is_loopback_host(a.host)) {
        // The server sits behind a relay: connect again to the endpoint the gateway was reached on; the reply's port
        // names the relay's local side and is ignored.
        const std::string host = config_.gateway_host;
        open_link(host, config_.gateway_port, now, Step::server_connecting);
        return;
    }
    if (a.host.empty() || a.port < kMinPort || a.port > kMaxPort) {
        fail("the gateway gave an unusable server address (port " + std::to_string(a.port) + ")");
        return;
    }
    const std::string host = a.host;
    open_link(host, static_cast<std::uint16_t>(a.port), now, Step::server_connecting);
}

void Session::handle_server_frame(std::span<const std::byte> payload, Millis now) {
    msg::Result<msg::Envelope> envelope = msg::peek(payload);
    if (!envelope) {
        fail(with_detail("undecodable message from the card game server", envelope.error));
        return;
    }
    const std::int32_t id = envelope.value->class_id;
    const bool logged_in = step_ == Step::logged_in;
    switch (id) {
    case msg::kClassLoginResults:
        if (step_ == Step::login_waiting) {
            on_login_results(payload, now);
            return;
        }
        break;
    case msg::kClassPing:
        if (logged_in) {
            // Decoded only to check it; the game answers nothing (0x10171a60), and any byte resets our timer.
            msg::Result<msg::Ping> ping = msg::decode_ping(payload);
            if (!ping) {
                fail(with_detail("undecodable ping", ping.error));
                return;
            }
            ++pings_received_;
            return;
        }
        break;
    case msg::kClassSyncStart:
        if (logged_in) {
            on_sync_start(payload);
            return;
        }
        break;
    case msg::kClassSyncStartInstances:
        if (logged_in) {
            on_sync_start_instances(payload);
            return;
        }
        break;
    case msg::kClassSyncSendInstances:
        if (logged_in) {
            on_sync_send_instances(payload);
            return;
        }
        break;
    case msg::kClassSyncComplete:
        if (logged_in) {
            on_sync_complete(payload);
            return;
        }
        break;
    case msg::kClassSyncStartDelivery:
        if (logged_in) {
            on_start_delivery(payload);
            return;
        }
        break;
    case msg::kClassSyncRemoveInstances:
        if (logged_in) {
            on_remove_instances(payload);
            return;
        }
        break;
    default:
        break;
    }
    skip(id);
}

void Session::on_login_results(std::span<const std::byte> payload, Millis now) {
    msg::Result<msg::LoginResults> results = msg::decode_login_results(payload);
    if (!results) {
        fail(with_detail("undecodable login answer", results.error));
        return;
    }
    const msg::LoginResults& r = *results.value;
    if (!r.succeeded) {
        if (r.version >= msg::kLoginResultsFirstExplanationCode) {
            fail("the login was refused (code " + std::to_string(r.explanation) + ")");
        } else {
            fail(with_detail("the login was refused", r.explanation_text));
        }
        return;
    }
    account_id_ = r.account_id;
    enter(Step::logged_in, now);
    last_rx_ = now;
    logged_in_at_ = now;
    // The first ping goes out at once (0x104a6e50 calls the ping slot directly): at the end of this pulse, after the
    // frames that came with the login result, as the game's event loop does. Then every kPingIntervalMs.
    next_ping_ = now + kFirstPingDelayMs;
    Event e;
    e.kind = EventKind::logged_in;
    push_event(std::move(e));
}

void Session::on_sync_start(std::span<const std::byte> payload) {
    msg::Result<msg::SyncStart> start = msg::decode_sync_start(payload);
    if (!start) {
        fail(with_detail("undecodable sync start", start.error));
        return;
    }
    // Start's numbers are only compared with a saved collection (0x101b32f0), and a real server puts a value that is
    // no instance count in the count field, so they are not checked here: the instance cap holds as instances arrive.
    sync_target_ = SyncTarget::online; // Start opens the online collection (0x101b32f0)
    send_update(); // no saved collection to compare with: always ask for all of it
}

void Session::on_sync_start_instances(std::span<const std::byte> payload) {
    msg::Result<msg::SyncStartInstances> start = msg::decode_sync_start_instances(payload);
    if (!start) {
        fail(with_detail("undecodable sync start instances", start.error));
        return;
    }
    const msg::SyncStartInstances& s = *start.value;
    if (s.archetype_count < 0 || static_cast<std::uint64_t>(s.archetype_count) > config_.limits.max_archetypes) {
        fail("the server announced " + std::to_string(s.archetype_count) +
             " archetypes, more than this session holds");
        return;
    }
    sync_active_ = true;
    if (s.collection_type != kCollectionTypeTrade) {
        // Any type but trade is the account's own collection (0x101b2a60); a real server sends 0.
        sync_target_ = SyncTarget::online;
        collection_.clear(); // a full sync replaces what is held
        pending_mod_id_ = s.collection_mod_id;
        archetypes_received_ = 0;
        archetypes_total_ = s.archetype_count;
    } else {
        sync_target_ = SyncTarget::other; // the trade collection: answered, not kept
    }
    send_update();
}

bool Session::add_instances(std::span<const InstanceId> tradable_list, std::span<const InstanceId> non_tradable_list,
                            std::vector<OwnedInstance>* listed) {
    for (const InstanceId& id : tradable_list) {
        if (collection_.add(id, config_.limits) == Collection::Add::full) {
            fail("the collection grew past " + std::to_string(config_.limits.max_instances) + " instances or " +
                 std::to_string(config_.limits.max_archetypes) + " archetypes");
            return false;
        }
        if (listed) listed->push_back(OwnedInstance{id, true});
    }
    for (const InstanceId& id : non_tradable_list) {
        if (!collection_.mark_non_tradable(id)) continue;
        if (!listed) continue;
        for (OwnedInstance& o : *listed) {
            if (o.id == id) o.tradable = false;
        }
    }
    return true;
}

void Session::on_sync_send_instances(std::span<const std::byte> payload) {
    msg::Result<msg::SyncSendInstances> part = msg::decode_sync_send_instances(payload);
    if (!part) {
        fail(with_detail("undecodable sync part", part.error));
        return;
    }
    const msg::SyncSendInstances& p = *part.value;
    if (p.archetype_count < 0) {
        fail("the server sent a sync part with a negative count");
        return;
    }
    if (sync_target_ == SyncTarget::online) {
        if (!add_instances(p.instances, p.non_tradable_instances, nullptr)) return;
        archetypes_received_ = archetypes_received_ > std::numeric_limits<std::int32_t>::max() - p.archetype_count
                                   ? std::numeric_limits<std::int32_t>::max()
                                   : archetypes_received_ + p.archetype_count;
    }
    send_update(); // the game answers every part (0x101b39d0)
}

void Session::on_sync_complete(std::span<const std::byte> payload) {
    msg::Result<msg::SyncComplete> complete = msg::decode_sync_complete(payload);
    if (!complete) {
        fail(with_detail("undecodable sync complete", complete.error));
        return;
    }
    if (pending_delivery_id_ && *pending_delivery_id_ == complete.value->delivery_id) {
        collection_.mod_id_ = pending_delivery_mod_id_;
        pending_delivery_id_.reset();
        return;
    }
    if (!sync_active_) {
        skip(msg::kClassSyncComplete);
        return;
    }
    sync_active_ = false;
    if (sync_target_ != SyncTarget::online) return;
    collection_.mod_id_ = pending_mod_id_;
    if (!synced_) {
        synced_ = true;
        Event e;
        e.kind = EventKind::sync_finished;
        push_event(std::move(e));
    }
}

void Session::on_start_delivery(std::span<const std::byte> payload) {
    msg::Result<msg::SyncStartDelivery> delivery = msg::decode_sync_start_delivery(payload);
    if (!delivery) {
        fail(with_detail("undecodable delivery", delivery.error));
        return;
    }
    msg::SyncStartDelivery& d = *delivery.value;
    // Deliveries always go to the online collection (0x101b4c50); one that arrives before the sync is applied too, and
    // a full sync that starts later replaces it with the server's own list.
    Event e;
    e.kind = EventKind::delivery;
    e.text = std::move(d.transaction_source);
    e.delivery_id = d.delivery_id;
    e.silent = d.silent;
    if (!add_instances(d.instances, d.non_tradable_instances, &e.instances)) return;
    pending_delivery_id_ = d.delivery_id;
    pending_delivery_mod_id_ = d.collection_mod_id;
    push_event(std::move(e));
}

void Session::on_remove_instances(std::span<const std::byte> payload) {
    msg::Result<msg::SyncRemoveInstances> removal = msg::decode_sync_remove_instances(payload);
    if (!removal) {
        fail(with_detail("undecodable removal", removal.error));
        return;
    }
    Event e;
    e.kind = EventKind::instances_removed;
    for (const InstanceId& id : removal.value->instances) {
        const std::optional<bool> tradable = collection_.tradable(id);
        if (!tradable) continue;
        collection_.remove(id);
        e.instances.push_back(OwnedInstance{id, *tradable});
    }
    if (!e.instances.empty()) push_event(std::move(e));
}

} // namespace lon::session
