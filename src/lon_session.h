#pragma once

// The card game session: a state machine that logs in, keeps the account's collection in memory and opens products.
// Pure logic: it owns no socket, reads no clock and calls no host function. The caller gives it a Transport (shaped
// like the client's plugin sockets, sdk/hailstone_plugin.h tcp_*) and calls pulse(now) often with a monotonic time.
//
// The flow, each step checked against the game's library (LegendsOfNorrath.dll):
//   1. Connect to the gateway, send GatewayCommand_GetConnectionServer with the session ID (session login) or the
//      user name (password login) as the game does when its gateway mode connects (0x101751b0). On the answer
//      (0x101176e0) a failure is shown to the player; a success stores host and port, closes the gateway socket
//      (0x10175490 into 0x10174030) and connects there. The game asserts a non-empty host and a non-zero port.
//   2. On the main server, send LoginCommand_SendPassword (login dialog 0x1045b690) or LoginCommand_SendSessionID
//      (session login dialog 0x104a6950), then wait for LoginCommand_Results (acted on at 0x1015b4e0).
//   3. On a successful login result the game sends its first ping at once: the login dialogs' result handlers
//      (0x104a6e50 for a session ID, 0x1045bc20 for a password) call the ping slot 0x1045dda0 directly, which sends
//      a ping (0x1006adc0) and re-arms itself with QTimer::singleShot(10000), so a ping every 10 seconds after that.
//      A real server starts the collection sync only after that first ping (its trace). A ping from the server only
//      resets the game's no-ping counter (0x10171a60 into 0x10068660); the game does not answer it. After 60 seconds
//      without a server ping the game only warns the player; it never drops the connection. We end the session after
//      kSilenceTimeoutMs without any byte from the server instead (our rule, see below).
//   4. Collection sync is pushed by the server; the client only answers (SynchronizationService, 0x101b51e0):
//      Start -> the game compares count and mod ID with its saved collection and answers Complete when they match,
//      else Update (0x101b32f0). There is no saved collection here, so this session always answers Update.
//      StartInstances -> Update (0x101b33c0). SendInstances -> adds the instances, then Update (0x101b39d0).
//      Complete -> the collection is final and takes the pending mod ID (0x101b2c90); no answer.
//      Every reply is to the message itself, not to the order: a real server pushes StartInstances, SendInstances and
//      Complete right after Start without waiting for the Updates, and the game still sends one Update for each.
//   5. StartDelivery adds instances to the online collection at any time (0x101b4c50), Complete then commits its mod
//      ID; RemoveInstances removes instances (0x101b3c50). Neither is answered.
//   6. open() sends SynchronizationCommand_ProcessBulkFulfillment; the result comes back as RemoveInstances plus a
//      delivery.
//   7. redeem() sends ECommCommand_RedeemItemGrant for one loot card (lon_messages.h) and waits for the same class
//      back, one request at a time. The answer only says whether it worked: the game changes nothing in the
//      collection itself (0x1049a9c0 only closes its dialog), so neither does this session; whatever the server
//      changes arrives as sync messages (5.). No answer within kRedeemTimeoutMs, or a connection that ends first,
//      ends the wait with an unknown outcome; nothing is sent again by itself.
//
// Secrets: the password or session ID is never logged, never put into a failure reason, and is overwritten in the
// session's memory as soon as the login request has been handed to the transport.

#include <compare>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "lon_messages.h"
#include "lon_wire.h"

namespace lon::session {

using wire::InstanceId;
using Millis = std::int64_t; // a monotonic time in milliseconds, from the caller

// --- Transport: the client's plugin sockets, as an interface (sdk/hailstone_plugin.h tcp_*, docs/plugins.md
// "Connections"). Nothing in it may block. ---
enum class LinkState {
    connecting, // tcp_state 0: the name is being looked up or the connection is being made
    connected,  // tcp_state 1
    closed,     // tcp_state -1: refused, no answer, dropped or closed by the other side; error() says why
};

class Transport {
public:
    virtual ~Transport() = default;
    // Starts connecting without waiting: a handle above 0, or 0 when no connection can be started.
    virtual std::int32_t open(const std::string& address, std::uint16_t port) = 0;
    virtual LinkState state(std::int32_t handle) = 0;
    // Takes every byte and returns the count, or -1 once closed.
    virtual std::int64_t send(std::int32_t handle, std::span<const std::byte> data) = 0;
    // What has arrived (at most out.size() bytes): the count, 0 for nothing yet, -1 once closed with nothing left.
    virtual std::int64_t recv(std::int32_t handle, std::span<std::byte> out) = 0;
    // Why the connection closed, as text.
    virtual std::string error(std::int32_t handle) = 0;
    virtual void close(std::int32_t handle) = 0;
};

// --- Timing ---
// The game's ping interval (QTimer::singleShot(10000, ...) at 0x1045dda0). The first ping goes out with no delay,
// as soon as the login result is handled.
inline constexpr Millis kPingIntervalMs = 10'000;
inline constexpr Millis kFirstPingDelayMs = 0;
// Our bounds. The client's sockets give up on one address after 10 s and try the next, so allow a few addresses.
inline constexpr Millis kConnectTimeoutMs = 45'000;
// From sending the gateway request or the login request to its answer.
inline constexpr Millis kLoginTimeoutMs = 30'000;
// After the login: no byte from the server for this long ends the session. The game only warns after 60 s without a
// server ping (0x1006adc0); twice that, counting any traffic, is our conservative rule.
inline constexpr Millis kSilenceTimeoutMs = 120'000;
// From sending a redeem request to its answer (our bound; the game's dialog waits without a limit).
inline constexpr Millis kRedeemTimeoutMs = 60'000;
// After a request for a card ends with an unknown outcome, no new request for that card goes out for this long (our
// rule). The answer carries no request number, only the card, so a late answer to the old request could not be told
// from the answer to a new one. The hold ends by time only: it survives close() and start(), since nothing confirms
// that a late answer cannot reach a later connection (a server may route answers by account, and behind a relay the
// plugin cannot see whether the upstream connection ended). The caller's clock must be the same monotonic one.
inline constexpr Millis kRedeemHoldMs = 300'000;

// --- Work per pulse (our bounds) ---
inline constexpr std::size_t kMaxFramesPerPulse = 64;
inline constexpr std::size_t kRecvChunkBytes = 64u * 1024u;
inline constexpr std::size_t kMaxReadsPerPulse = 16;
// Reading stops while this much is buffered; it holds at least one whole frame of the largest size, so a buffer this
// full always yields a frame.
inline constexpr std::size_t kMaxBufferedBytes =
    wire::kMaxFramePayloadBytes + wire::kFrameLengthBytes + kRecvChunkBytes;

// --- Other limits (ours) ---
inline constexpr std::size_t kDefaultMaxInstances = 600'000; // a whole collection is about 150 000 instances
inline constexpr std::size_t kDefaultMaxArchetypes = 200'000;
inline constexpr std::size_t kMaxPendingEvents = 256;
inline constexpr std::size_t kMaxSkippedClassIds = 16;
inline constexpr std::size_t kMaxOpenInstances = 100; // the game's menu opens at most four at a time
// The trace ring: the last messages each way, without payloads.
inline constexpr std::size_t kTraceCapacity = 64;

// --- Gateway request ---
// The request's error type field keeps the value its constructor gives it (0x101174d0); meaning unknown.
inline constexpr std::int32_t kGatewayRequestErrorType = 87;

// --- Login fields the game fills (0x1045b690 for a password, 0x104a6950 for a session ID) ---
// "Standalone" unless the game runs inside another game: then that game's short name (by a game type the host sets,
// 0x104a6950): "EQ2" 2, "EQ" 3, "SWG" 4, "FR" 6. Inside EverQuest the game writes "EQ".
inline constexpr std::string_view kLoginClientStandalone = "Standalone";
inline constexpr std::string_view kLoginClientEverQuest = "EQ";
// The game writes a Windows version name here ("winXP", "winVista", ...); this one is among the values it writes.
inline constexpr std::string_view kDefaultPlatform = "win-unknown-nt";
// The game writes the system locale's name (QLocale::name, language_COUNTRY).
inline constexpr std::string_view kDefaultLocale = "en_US";
// Both login requests carry three keys in their integer map, always, written sorted by key. Key 1 is 1745 (meaning
// unknown). Key 2 is the first number of the card store's "index" record (data/archetypes, index.dat; reader
// 0x10044610, field +0x2c of the store 0x100447e0); key 4 the first number of its "actionIndex" record (reader
// 0x10022050, field +0x14 of the store 0x10022760). The services that hold them are created on first use
// (0x100449d0, 0x100228c0), so the "if present" checks in the dialogs always pass. lon_carddata.h calls that first
// number a flag; it is 0 in the real card index.
inline constexpr std::int32_t kLoginPairUnknownKey = 1;
inline constexpr std::int32_t kLoginPairUnknownValue = 1745;
inline constexpr std::int32_t kLoginPairCardIndexKey = 2;
inline constexpr std::int32_t kLoginPairActionIndexKey = 4;

// --- Collection sync ---
// StartInstances' collection type (0x101b33c0): 1 online, 3 trade, anything else "offline". Only 3 selects another
// collection (0x101b2a60 names it "<account>t"); every other type, 0 among them, is the account's own collection,
// the one Start and deliveries use. A real server sends type 0.
inline constexpr std::int32_t kCollectionTypeOnline = 1;
inline constexpr std::int32_t kCollectionTypeTrade = 3;

enum class LoginMethod { password, session_id };

struct Limits {
    std::size_t max_instances = kDefaultMaxInstances;
    std::size_t max_archetypes = kDefaultMaxArchetypes;
};

struct Config {
    std::string gateway_host;
    std::uint16_t gateway_port = 0;
    LoginMethod method = LoginMethod::password;
    std::string username;  // sent to the gateway and, for a password login, in the login request
    std::string secret;    // the password or the session ID; wiped once sent
    std::string platform{kDefaultPlatform};
    std::string locale{kDefaultLocale};
    std::string login_client{kLoginClientStandalone};
    // Login map keys 2 and 4 (see kLoginPairCardIndexKey): the first number of the card game's index.dat and of its
    // actionIndex record. Always sent; 0 when the caller cannot read them.
    std::int32_t card_index_value = 0;
    std::int32_t action_index_value = 0;
    // Session ID login only: the game sets this when it was started with a "--host=" argument (0x104a6950).
    bool parent_session_id = false;
    // A server behind a relay answers the gateway request with a loopback host (and the relay's local port): it means
    // "connect again to the endpoint you reached the gateway on" (the original client gets there through a local
    // proxy). When set, a loopback host in the reply (is_loopback_host) sends the second connection to gateway_host
    // and gateway_port and the reply's port is ignored. Off: the reply's host and port are used as given.
    bool loopback_reply_means_gateway = false;
    Limits limits;
};

// "localhost" (any letter case) or dotted IPv4 text in 127.0.0.0/8 (four decimal parts, each 0..255).
bool is_loopback_host(std::string_view host);

// --- The collection in memory ---
struct InstanceKey {
    std::int32_t sub_id = 0;
    std::int32_t serial = 0;
    auto operator<=>(const InstanceKey&) const = default;
};
using ArchetypeInstances = std::map<InstanceKey, bool>; // value: tradable
using Archetypes = std::map<std::int32_t, ArchetypeInstances>;

struct OwnedInstance {
    InstanceId id;
    bool tradable = true;
    bool operator==(const OwnedInstance&) const = default;
};

class Collection {
public:
    const Archetypes& archetypes() const { return archetypes_; }
    std::size_t instance_count() const { return instances_; }
    std::size_t archetype_count() const { return archetypes_.size(); }
    std::int32_t mod_id() const { return mod_id_; }
    bool holds(const InstanceId& id) const;
    // Empty when not held.
    std::optional<bool> tradable(const InstanceId& id) const;

private:
    friend class Session;
    enum class Add { added, already_held, full };
    void clear();
    // A new instance starts out tradable; one already held keeps its flag.
    Add add(const InstanceId& id, const Limits& limits);
    // The game marks only archetypes it holds (0x101b39d0); this marks only instances held. True when marked.
    bool mark_non_tradable(const InstanceId& id);
    bool remove(const InstanceId& id);

    Archetypes archetypes_;
    std::size_t instances_ = 0;
    std::int32_t mod_id_ = 0;
};

// --- What the caller sees ---
enum class Phase { idle, connecting, logging_in, syncing, ready, failed };
const char* to_string(Phase phase);

struct Status {
    Phase phase = Phase::idle;
    std::string reason;                 // why it failed
    std::int32_t archetypes_received = 0; // sync progress, as the server counts it
    std::int32_t archetypes_total = 0;
    std::size_t instances = 0;
    std::optional<Millis> logged_in_at; // the caller's time of the login result, once logged in
    std::uint64_t pings_sent = 0;       // since the login
    std::uint64_t pings_received = 0;   // pings from the server, since the login
};

// One message as it went over the wire, without its payload. `length` is the frame's payload length, counted as the
// server's patch log counts it: messages to the main server include the 12-byte routing prefix, the gateway request
// and everything received have none. class_id and version are those of the first header; 0 and 0 for a payload that
// has none readable.
enum class TraceDirection { up, down };
struct TraceEntry {
    TraceDirection direction = TraceDirection::up;
    std::int32_t class_id = 0;
    std::int32_t version = 0;
    std::uint32_t length = 0;
    Millis at_ms = 0; // since start()
    bool operator==(const TraceEntry&) const = default;
};

// redeem_stray: a redeem answer with no request of ours waiting for it, or for another card (a late answer after a
// timeout, or one nobody asked for); archetype, code and `granted` (its response) say what it claimed. It changes
// nothing; it is there to be logged.
enum class EventKind { logged_in, sync_finished, delivery, instances_removed, redeem_finished, redeem_stray, failed };

// How a redeem request ended. granted: the answer's response was true. refused: it was false, `code` the error
// code. unknown: no usable answer (timeout, the connection ended, an answer that could not be read); the card may
// or may not have been used up.
enum class RedeemOutcome { granted, refused, unknown };
const char* to_string(RedeemOutcome outcome);

struct Event {
    EventKind kind = EventKind::failed;
    std::string text;                     // delivery: the transaction source; failed: the reason; redeem unknown: why
    std::vector<OwnedInstance> instances; // delivery: the instances listed; removed: the ones that were held
    std::int32_t delivery_id = 0;
    bool silent = false;                  // delivery: the server's "silent" flag
    // redeem_finished
    std::int32_t archetype = 0;
    RedeemOutcome redeem = RedeemOutcome::unknown;
    std::int32_t code = 0;                // refused: the answer's error code
    bool granted = false;                 // redeem_stray: the answer's response
};

enum class OpenResult { sent, not_ready, empty, too_many, duplicate, not_held, send_failed };
const char* to_string(OpenResult result);

// not_held: the collection holds no copy of that archetype of the kind asked for (tradable or not).
// held: an earlier request for this card ended with an unknown outcome less than kRedeemHoldMs ago.
enum class RedeemStart { sent, not_ready, busy, bad_archetype, not_held, held, send_failed };
const char* to_string(RedeemStart result);

class Session {
public:
    explicit Session(Transport& transport) : transport_(transport) {}
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Starts a new session (idle or ended ones only); false when one is running or the config is unusable (the
    // session then fails with the reason). The secret is moved in and wiped once sent. Events still queued from an
    // earlier run are dropped, except the end of a redeem request (redeem_finished), which the caller must see.
    bool start(Config config, Millis now);
    // Reads what arrived, advances, sends what is due. Never blocks; bounded work per call.
    void pulse(Millis now);
    // Ends the session (running or failed): the phase becomes idle and the failure reason is cleared. Events already
    // queued stay until the next start().
    void close();

    Status status() const;
    std::int32_t account_id() const { return account_id_; }
    const Collection& collection() const { return collection_; }
    std::optional<Event> next_event();
    OpenResult open(std::span<const InstanceId> instances);
    // Asks the server to redeem one copy of the loot card `archetype`: a tradable copy or a non-tradable one (the
    // request's tradable_state, lon_messages.h). Which cards may be redeemed is the caller's rule (lon_redeem.h).
    // One request at a time: its end comes as a redeem_finished event, always exactly once per request sent.
    RedeemStart redeem(std::int32_t archetype, bool tradable_copy);
    // The archetype of the request waiting for its answer.
    std::optional<std::int32_t> redeem_pending() const;
    // Whether `archetype` is held after an unknown outcome (see kRedeemHoldMs), as of the last start() or pulse();
    // redeem_hold_left gives how long it still is (empty when not held).
    bool redeem_held(std::int32_t archetype) const;
    std::optional<Millis> redeem_hold_left(std::int32_t archetype) const;

    // Messages skipped by their frame (classes this session does not handle, or known ones out of place).
    std::uint64_t skipped_count() const { return skipped_count_; }
    const std::vector<std::int32_t>& skipped_class_ids() const { return skipped_ids_; }
    std::string debug_line() const;
    // The last kTraceCapacity messages sent and received since start(), oldest first, and how many there were in all.
    const std::deque<TraceEntry>& trace() const { return trace_; }
    std::uint64_t trace_total() const { return trace_total_; }

private:
    enum class Step {
        idle,
        gateway_connecting,
        gateway_waiting,
        server_connecting,
        login_waiting,
        logged_in,
        failed,
    };
    enum class SyncTarget { none, online, other };

    bool active() const { return step_ != Step::idle && step_ != Step::failed; }
    void fail(std::string reason);
    void end_links();
    void wipe_secret();
    void enter(Step step, Millis now);
    bool push_event(Event event);

    bool open_link(const std::string& host, std::uint16_t port, Millis now, Step next);
    void poll_connecting(Millis now);
    void read_and_handle(Millis now);
    void check_timers(Millis now);

    // Without a routing prefix when `routing` is empty (the gateway request).
    bool send_payload(std::span<const std::byte> object, std::optional<msg::Routing> routing);
    bool send_gateway_request();
    bool send_login();
    bool send_update();
    bool send_ping();

    void handle_gateway_frame(std::span<const std::byte> payload, Millis now);
    void handle_server_frame(std::span<const std::byte> payload, Millis now);
    void skip(std::int32_t class_id);
    void on_login_results(std::span<const std::byte> payload, Millis now);
    void on_sync_start(std::span<const std::byte> payload);
    void on_sync_start_instances(std::span<const std::byte> payload);
    void on_sync_send_instances(std::span<const std::byte> payload);
    void on_sync_complete(std::span<const std::byte> payload);
    void on_start_delivery(std::span<const std::byte> payload);
    void on_remove_instances(std::span<const std::byte> payload);
    void on_redeem_answer(std::span<const std::byte> payload);
    // Ends the waiting request with this outcome (queued directly, past kMaxPendingEvents: one per request).
    void finish_redeem(RedeemOutcome outcome, std::int32_t code, std::string why);
    // Adds a list to the online collection; false (and the session failed) when the collection is full.
    bool add_instances(std::span<const InstanceId> tradable_list, std::span<const InstanceId> non_tradable_list,
                       std::vector<OwnedInstance>* listed);

    Transport& transport_;
    Config config_;
    Step step_ = Step::idle;
    std::string reason_;
    Millis step_since_ = 0;
    Millis last_rx_ = 0;
    Millis next_ping_ = 0;
    std::int32_t handle_ = 0;
    wire::FrameSplitter splitter_;
    std::vector<std::byte> recv_buffer_;

    std::int32_t account_id_ = 0;
    Collection collection_;
    bool synced_ = false;
    bool sync_active_ = false;
    SyncTarget sync_target_ = SyncTarget::none;
    std::int32_t pending_mod_id_ = 0;
    std::int32_t archetypes_received_ = 0;
    std::int32_t archetypes_total_ = 0;
    std::optional<std::int32_t> pending_delivery_id_;
    std::int32_t pending_delivery_mod_id_ = 0;
    struct PendingRedeem {
        std::int32_t archetype = 0;
        Millis since = 0;
    };
    std::optional<PendingRedeem> pending_redeem_;
    std::map<std::int32_t, Millis> redeem_holds_; // card -> when its unknown outcome came; kept across start()
    void stray_redeem(const msg::RedeemItemGrant& answer);

    std::deque<Event> events_;
    std::uint64_t skipped_count_ = 0;
    std::vector<std::int32_t> skipped_ids_;

    void record(TraceDirection direction, std::span<const std::byte> payload, std::span<const std::byte> object);
    Millis started_at_ = 0;
    Millis now_ = 0; // the latest time given to start() or pulse()
    std::optional<Millis> logged_in_at_;
    std::uint64_t pings_sent_ = 0;
    std::uint64_t pings_received_ = 0;
    std::deque<TraceEntry> trace_;
    std::uint64_t trace_total_ = 0;
};

} // namespace lon::session
