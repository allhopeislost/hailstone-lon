#pragma once

// Whole message payloads (the bytes inside one frame) for logging in, syncing the collection and opening products.
// Pure encode/decode on top of lon::wire: no sockets, no state.
//
// Every rule below was checked against the game's library (LegendsOfNorrath.dll, addresses in the comments). A
// message class keeps its class ID in vtable slot 6, its version in slot 8, its reader in slot 9 and its writer in
// slot 10. Each reader first reads its own header, then calls its base class's reader (which reads the next header
// and so on), then reads its own fields; the writer mirrors this. Fields are gated on the version in the first
// (most-derived) header. Base levels carry the same class ID and, from every writer, the same version; these
// decoders refuse levels that disagree on the version, which the game itself would not check.
//
// The layouts were checked against the game's library and in sessions with a real card game service (gateway,
// session login, ping, collection sync, opening a product and its delivery). The byte vectors in the tests are
// written out by hand.
//
// Decoding never throws and never reads past the data. Every decoder needs the payload to end exactly after the last
// field (stricter than the game, which ignores trailing bytes). Versions below kMinVersion or above the newest
// version checked for that class are refused. Booleans are compact integers: the game reads any non-zero value as
// true and writes 0 or 1, so only 0 and 1 survive a decode/encode round trip.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lon_wire.h"

namespace lon::msg {

using wire::InstanceId;

// --- Class IDs (vtable slot 6 of each class) ---
inline constexpr std::int32_t kClassLoginResults = 81;            // 0x1015b7b0
inline constexpr std::int32_t kClassSyncStart = 83;               // 0x101b1540
inline constexpr std::int32_t kClassSyncStartInstances = 84;      // 0x101b2250
inline constexpr std::int32_t kClassSyncSendInstances = 85;       // 0x101b05e0
inline constexpr std::int32_t kClassSyncComplete = 86;            // 0x101aed10
inline constexpr std::int32_t kClassSyncUpdate = 87;              // 0x101b2760
inline constexpr std::int32_t kClassPing = 112;                   // 0x101719d0
inline constexpr std::int32_t kClassSyncStartDelivery = 141;      // 0x101b1da0
inline constexpr std::int32_t kClassSyncRemoveInstances = 143;    // 0x101afb20
inline constexpr std::int32_t kClassSyncBulkFulfillment = 313;    // 0x101af1b0
inline constexpr std::int32_t kClassLoginPassword = 410;          // 0x1015ccc0
inline constexpr std::int32_t kClassLoginSessionId = 411;         // 0x1015d7b0
inline constexpr std::int32_t kClassGatewayConnectionServer = 414; // 0x10117550
inline constexpr std::int32_t kClassRedeemItemGrant = 441;        // 0x100b5530
inline constexpr std::int32_t kClassPropertySet = 23;             // 0x101925a0

// --- Newest versions checked (vtable slot 8 of each class: what the game writes) ---
inline constexpr std::int32_t kMinVersion = 1;
inline constexpr std::int32_t kVersionLoginResults = 6;         // 0x1015b800
inline constexpr std::int32_t kVersionSyncStart = 3;            // 0x101b1590
inline constexpr std::int32_t kVersionSyncStartInstances = 2;   // 0x101b22a0
inline constexpr std::int32_t kVersionSyncSendInstances = 2;    // 0x101b0630
inline constexpr std::int32_t kVersionSyncComplete = 2;         // 0x101aed60
inline constexpr std::int32_t kVersionSyncUpdate = 1;           // 0x101b27b0
inline constexpr std::int32_t kVersionPing = 1;                 // 0x10171a20
inline constexpr std::int32_t kVersionSyncStartDelivery = 6;    // 0x101b1df0
inline constexpr std::int32_t kVersionSyncRemoveInstances = 1;  // 0x101afb70
inline constexpr std::int32_t kVersionSyncBulkFulfillment = 1;  // 0x101af200
inline constexpr std::int32_t kVersionLoginPassword = 7;        // 0x1015cd10
inline constexpr std::int32_t kVersionLoginSessionId = 7;       // 0x1015d800
inline constexpr std::int32_t kVersionGatewayConnectionServer = 1; // 0x101175a0
inline constexpr std::int32_t kVersionRedeemItemGrant = 3;      // 0x100b5580
inline constexpr std::int32_t kVersionPropertySet = 1;          // 0x101925f0

// --- Header levels ---
// Login, gateway and synchronization commands: the class, its family (LoginCommand 0x10157000, GatewayCommand
// 0x101173a0, SynchronizationCommand 0x101ae7d0) and NetworkCommand (0x1016c670). The ping reads one header and
// does not call its base's reader (0x10171bc0).
inline constexpr std::size_t kCommandHeaderLevels = 3;
inline constexpr std::size_t kPingHeaderLevels = 1;
// The store's commands (ECommCommand): the class, then ECommCommand's own level (reader 0x100b4930, writer
// 0x100b4970), which carries the account ID right after its header. It does not call NetworkCommand's reader.
inline constexpr std::size_t kECommHeaderLevels = 2;
// A property set (class 23): one header (its reader 0x10192b90, writer 0x10191e30), a count, then the pairs.
inline constexpr std::size_t kPropertySetHeaderLevels = 1;

// --- Routing prefix (send 0x10173dc0) ---
// Every message the client sends on the main server connection starts with three big-endian 32-bit values that the
// command fills through its vtable slot 21; the frame length counts them. The base command (0x1016c600) gives
// (1000000000, 0, 0); the game, trade and guild command families give 1000000001, 1000000002 and 1000000003 as the
// first value and an ID of their own (a game or trade ID) as the third (0x100fedb0, 0x101b9b60, 0x1011f500). So the
// first value picks the server-side service and the third the object within it; the second is 0 everywhere seen.
// The gateway request is sent without it (0x101751b0), and nothing the client receives carries it (0x101740e0).
inline constexpr std::size_t kRoutingBytes = 12;
inline constexpr std::uint32_t kRoutingDefaultService = 1'000'000'000;
// The store's commands give 1000000004 (ECommCommand's slot 21, 0x100b47c0), with 0 and 0 after it.
inline constexpr std::uint32_t kRoutingECommService = 1'000'000'004;

struct Routing {
    std::uint32_t service = kRoutingDefaultService;
    std::uint32_t unknown_2 = 0;
    std::uint32_t target_id = 0;
    bool operator==(const Routing&) const = default;
};

// Each part as returned to the caller: on failure `value` is empty and `error` says why.
template <typename T> struct Result {
    std::optional<T> value;
    std::string error;
    explicit operator bool() const { return value.has_value(); }
};

// The routing prefix followed by `object` (an encoded message).
std::vector<std::byte> add_routing(const Routing& routing, std::span<const std::byte> object);

struct Routed {
    Routing routing;
    std::span<const std::byte> object; // points into the payload given to split_routing
};
// Splits a client-to-main-server payload into its prefix and the message after it.
Result<Routed> split_routing(std::span<const std::byte> payload);

// --- Envelope: what a message is, without decoding it (the receiver peeks the class ID the same way, 0x101740e0) ---
struct Envelope {
    std::int32_t class_id = 0;
    std::int32_t version = 0;
    bool operator==(const Envelope&) const = default;
};
// Reads the first header of a message (without a routing prefix). Says nothing about whether the rest is valid.
Result<Envelope> peek(std::span<const std::byte> object);

// --- Gateway: GatewayCommand_GetConnectionServer (414, v1; reader 0x101179c0, writer 0x10117a80) ---
// The same class goes both ways (sent at 0x101751b0 with the first two fields set, answered by the gateway with the
// rest; the answer is acted on at 0x101176e0). Field names from the class's text dump (0x10117890).
struct GatewayConnectionServer {
    std::int32_t version = kVersionGatewayConnectionServer;
    std::string session_id;
    std::string username;
    std::string host;
    std::int32_t port = 0;
    bool success = false;
    std::int32_t error_type = 0; // shown to the player when success is false
    bool operator==(const GatewayConnectionServer&) const = default;
};

// --- Login requests ---
// A (key, value) pair of the integer map both login requests carry from version 2 (reader 0x101598b0: count, then
// count pairs of compact integers; writer 0x10159230). The login dialog fills key 1 with 1745 and keys 2 and 4 from
// two other services (0x1045b690); what they mean is not known. The game keeps them in a sorted map, so it writes
// them sorted by key; these codecs keep the order as given.
struct IntPair {
    std::int32_t key = 0;
    std::int32_t value = 0;
    bool operator==(const IntPair&) const = default;
};
inline constexpr std::int32_t kMaxIntPairs = 4096; // our cap

// LoginCommand_SendPassword (410, v7; reader 0x1015cd40, writer 0x1015caf0). Names from the text dump (0x1015c8c0)
// and the login dialog (0x1045b690). The version a field first appears in is in brackets.
struct LoginPassword {
    std::int32_t version = kVersionLoginPassword;
    std::string username;                // [1]
    std::string password;                // [1] plain text
    std::vector<IntPair> unknown_3;      // [2]
    std::string platform;                // [2] operating system name
    std::string match_challenge_key;     // [3]
    bool unknown_6 = false;              // [4] the dump leaves it out; the constructor clears it
    std::string login_client;            // [5]
    std::string locale;                  // [5]
    std::string character_name;          // [6]
    std::int32_t unknown_10 = 0;         // only in version 6 itself; read and thrown away
    std::string character_id;            // [7]
    std::string ticket;                  // [7]
    bool operator==(const LoginPassword&) const = default;
};

// LoginCommand_SendSessionID (411, v7; reader 0x1015d830, writer 0x1015d600). Names from the text dump (0x1015d3d0).
struct LoginSessionId {
    std::int32_t version = kVersionLoginSessionId;
    std::string session_id;              // [1]
    std::vector<IntPair> unknown_2;      // [2]
    std::string platform;                // [2]
    std::string match_challenge_key;     // [3]
    bool is_parent_session_id = false;   // [4]
    std::string login_client;            // [5]
    std::string locale;                  // [5]
    std::string character_name;          // [6]
    std::int32_t unknown_9 = 0;          // only in version 6 itself; read and thrown away
    std::string character_id;            // [7]
    std::string ticket;                  // [7]
    bool operator==(const LoginSessionId&) const = default;
};

// --- Login result: LoginCommand_Results (81, v6; reader 0x1015bc20, writer 0x1015b8f0, text dump 0x1015b630) ---
// Before version 3 the explanation is a string the game reads and drops (it sets the code to 0); from version 3 it
// is an integer code. From version 6 the account restrictions follow as a zlib stream: the inflated size, the
// stream's size, then the stream itself (no terminator). It is kept here as raw bytes, not inflated.
inline constexpr std::int32_t kLoginResultsFirstExplanationCode = 3;
inline constexpr std::size_t kMaxRestrictionsBytes = wire::kMaxFramePayloadBytes; // our cap

struct LoginResults {
    std::int32_t version = kVersionLoginResults;
    bool succeeded = false;                          // [1]
    std::string explanation_text;                    // [1] only before version 3
    std::int32_t explanation = 0;                    // [3] replaces explanation_text
    std::int32_t account_id = 0;                     // [1]
    bool use_explanation = false;                    // [2]
    std::int32_t server_id = 0;                      // [4]
    std::string session_id;                          // [5]
    std::int32_t restrictions_inflated_size = 0;     // [6]
    std::vector<std::byte> restrictions_compressed;  // [6]
    bool operator==(const LoginResults&) const = default;
};

// --- Ping: NetworkCommand_Ping (112, v1, one header; reader 0x10171bc0, writer 0x10171c00) ---
struct Ping {
    std::int32_t version = kVersionPing;
    std::int32_t spoof_value = 0; // the name the game's text dump gives it
    bool operator==(const Ping&) const = default;
};

// --- Collection sync (SynchronizationCommand_*, three headers, no family fields) ---

// Update (87, v1; reader 0x101b28d0, writer 0x101b2910): no fields.
struct SyncUpdate {
    std::int32_t version = kVersionSyncUpdate;
    bool operator==(const SyncUpdate&) const = default;
};

// Complete (86, v2; reader 0x101aef00, writer 0x101aef60).
struct SyncComplete {
    std::int32_t version = kVersionSyncComplete;
    std::int32_t delivery_id = 0; // [2]
    bool operator==(const SyncComplete&) const = default;
};

// Start (83, v3; reader 0x101b1780, writer 0x101b1810). Version 1 has no fields. Its handler (0x101b15b0, into
// 0x101b32f0) opens the collection of account_id and compares its instance count with instance_count and its mod ID
// with collection_mod_id; unknown_4 is not passed on.
struct SyncStart {
    std::int32_t version = kVersionSyncStart;
    std::int32_t instance_count = 0;     // [2]
    std::int32_t collection_mod_id = 0;  // [2]
    std::int32_t account_id = 0;         // [2]
    std::int32_t unknown_4 = 0;          // [3]
    bool operator==(const SyncStart&) const = default;
};

// StartInstances (84, v2; reader 0x101b2530, writer 0x101b25c0 names the fields).
struct SyncStartInstances {
    std::int32_t version = kVersionSyncStartInstances;
    std::int32_t account_id = 0;         // [1]
    std::int32_t collection_type = 0;    // [1]
    std::int32_t archetype_count = 0;    // [1]
    std::int32_t collection_mod_id = 0;  // [2]
    bool operator==(const SyncStartInstances&) const = default;
};

// SendInstances (85, v2; reader 0x101b0c00, writer 0x101b04b0 names the fields).
struct SyncSendInstances {
    std::int32_t version = kVersionSyncSendInstances;
    std::int32_t base_archetype_id = 0;              // [1]
    std::int32_t archetype_count = 0;                // [1]
    std::vector<InstanceId> instances;               // [1]
    std::vector<InstanceId> non_tradable_instances;  // [2]
    std::int32_t delivery_id = 0;                    // [2]
    bool operator==(const SyncSendInstances&) const = default;
};

// StartDelivery (141, v6; reader 0x101b2100, writer 0x101b1bf0 names the fields).
struct SyncStartDelivery {
    std::int32_t version = kVersionSyncStartDelivery;
    std::int32_t archetype_count = 0;                // [1]
    std::int32_t collection_mod_id = 0;              // [2]
    bool silent = false;                             // [3]
    std::int32_t delivery_id = 0;                    // [4]
    std::int32_t transaction_id = 0;                 // [4]
    std::string transaction_source;                  // [4]
    std::int32_t transaction_source_id = 0;          // [4]
    std::int32_t transaction_source_id_2 = 0;        // [4]
    std::vector<InstanceId> instances;               // [5]
    std::vector<InstanceId> non_tradable_instances;  // [6]
    bool operator==(const SyncStartDelivery&) const = default;
};

// RemoveInstances (143, v1; reader 0x101afdf0, writer 0x101afa60).
struct SyncRemoveInstances {
    std::int32_t version = kVersionSyncRemoveInstances;
    std::vector<InstanceId> instances;
    bool operator==(const SyncRemoveInstances&) const = default;
};

// ProcessBulkFulfillment (313, v1; reader 0x101af460, writer 0x101af0f0): the products to open.
struct SyncBulkFulfillment {
    std::int32_t version = kVersionSyncBulkFulfillment;
    std::vector<InstanceId> instances;
    bool operator==(const SyncBulkFulfillment&) const = default;
};

// --- Redeeming a loot card: ECommCommand_RedeemItemGrant (441, v3, two headers; reader 0x100b5a90, writer 0x100b5b80,
// text dump 0x100b5830 names the fields, constructor 0x100b5490) ---
// The same class goes both ways: the client sends it (0x1049b2c0, the confirm dialog's send) on the main connection
// with the routing prefix (kRoutingECommService, 0, 0), and the server's answer comes back as this class; its receive
// slot (15, 0x100b56c0) passes `response` and `error_code` on (client event 0xa3) to the confirm dialog, which closes
// on response == 1 and otherwise shows error_code as a message (0x1049a9c0).
// This layout is checked against the game's library only, NOT yet against a live server (docs/development.md
// "Redeeming a loot card").
//
// After the two headers: the account ID (ECommCommand's field, filled from the logged-in account, 0x100b46b0), then
// the fields below. `properties` is a nullable object: a compact 0 and a property set (class 23: header, count,
// key/value pairs), or a compact 1 for none (reader 0x1000dd90: any value but 0 means none). The constructor always
// makes an empty set, and the confirm dialog adds values only for a shipping address (physical items) or a quantity
// (one "choose" card), neither of which this plugin sends; so the request carries a present, empty set. An answer
// with entries in its set is refused (their value objects are not read here).
//
// tradable_state (from version 3; the constructor sets -1) is the flag of the collection stack the player clicked
// (sprite +0x6b, read by 0x103ab7a0, set by 0x103ab7b0 from 0x103c72d0): the collection (WACMCollectionController
// vf13 0x103c9590) shows an archetype that can be traded as two stacks, the tradable copies with the flag 1 and the
// non-tradable ones with 0 (0x10035450 says which archetypes split: all but product types 6 and 8; loot cards are 7).
// The detail dialog keeps it at +0x54 and the confirm dialog copies it into the command (0x103a68a0, 0x100b56b0).
inline constexpr std::int32_t kTradableStateUnset = -1;      // the constructor's value; the game never sends it
inline constexpr std::int32_t kTradableStateNonTradable = 0;
inline constexpr std::int32_t kTradableStateTradable = 1;
inline constexpr std::int32_t kRedeemGateAlternate = 2;       // 0x100b5a90
inline constexpr std::int32_t kRedeemGateTradableState = 3;
// Property-set entries an answer may carry: only an empty set is read.
inline constexpr std::int32_t kMaxRedeemProperties = 0;

// The answer's error codes the game turns into messages (message IDs, 0x1046c940); lon_redeem.h words them.
inline constexpr std::int32_t kRedeemErrorUnknown = 0x66;
inline constexpr std::int32_t kRedeemErrorNotOwned = 0x67;
inline constexpr std::int32_t kRedeemErrorRequirements = 0x68;
inline constexpr std::int32_t kRedeemErrorInvalidData = 0x69;
inline constexpr std::int32_t kRedeemErrorTooManyUnclaimed = 0x74;
inline constexpr std::int32_t kRedeemErrorTimeout = 0x76;
inline constexpr std::int32_t kRedeemErrorNoChoice = 0x78;
inline constexpr std::int32_t kRedeemErrorNotAvailableYet = 0x7a;
inline constexpr std::int32_t kRedeemErrorBlocked = 0x98;

struct RedeemItemGrant {
    std::int32_t version = kVersionRedeemItemGrant;
    std::int32_t account_id = 0;                          // ECommCommand's level
    std::int32_t item_grant_archetype_id = 0;             // [1] the loot card
    bool has_properties = true;                           // [1] a present (empty) property set
    bool response = false;                                // [1] the client sends false; true in a success answer
    std::int32_t error_code = 0;                          // [1]
    bool is_conversion = false;                           // [1] the dialogs send false
    std::int32_t alternate_item_grant_archetype_id = 0;   // [2] the chosen item of a "choose" card; 0 otherwise
    std::int32_t tradable_state = kTradableStateUnset;    // [3]
    bool operator==(const RedeemItemGrant&) const = default;
};

// --- Codecs ---
// encode() writes the message at its `version` (only the fields that version has) and gives nothing for a version
// outside kMinVersion..newest, a string longer than wire::kMaxStringLength or a list longer than its cap. decode_*()
// reads one whole message (without a routing prefix).
std::optional<std::vector<std::byte>> encode(const GatewayConnectionServer& m);
std::optional<std::vector<std::byte>> encode(const LoginPassword& m);
std::optional<std::vector<std::byte>> encode(const LoginSessionId& m);
std::optional<std::vector<std::byte>> encode(const LoginResults& m);
std::optional<std::vector<std::byte>> encode(const Ping& m);
std::optional<std::vector<std::byte>> encode(const SyncUpdate& m);
std::optional<std::vector<std::byte>> encode(const SyncComplete& m);
std::optional<std::vector<std::byte>> encode(const SyncStart& m);
std::optional<std::vector<std::byte>> encode(const SyncStartInstances& m);
std::optional<std::vector<std::byte>> encode(const SyncSendInstances& m);
std::optional<std::vector<std::byte>> encode(const SyncStartDelivery& m);
std::optional<std::vector<std::byte>> encode(const SyncRemoveInstances& m);
std::optional<std::vector<std::byte>> encode(const SyncBulkFulfillment& m);
std::optional<std::vector<std::byte>> encode(const RedeemItemGrant& m);

Result<GatewayConnectionServer> decode_gateway_connection_server(std::span<const std::byte> object);
Result<LoginPassword> decode_login_password(std::span<const std::byte> object);
Result<LoginSessionId> decode_login_session_id(std::span<const std::byte> object);
Result<LoginResults> decode_login_results(std::span<const std::byte> object);
Result<Ping> decode_ping(std::span<const std::byte> object);
Result<SyncUpdate> decode_sync_update(std::span<const std::byte> object);
Result<SyncComplete> decode_sync_complete(std::span<const std::byte> object);
Result<SyncStart> decode_sync_start(std::span<const std::byte> object);
Result<SyncStartInstances> decode_sync_start_instances(std::span<const std::byte> object);
Result<SyncSendInstances> decode_sync_send_instances(std::span<const std::byte> object);
Result<SyncStartDelivery> decode_sync_start_delivery(std::span<const std::byte> object);
Result<SyncRemoveInstances> decode_sync_remove_instances(std::span<const std::byte> object);
Result<SyncBulkFulfillment> decode_sync_bulk_fulfillment(std::span<const std::byte> object);
Result<RedeemItemGrant> decode_redeem_item_grant(std::span<const std::byte> object);

} // namespace lon::msg
