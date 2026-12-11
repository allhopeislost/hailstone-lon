#pragma once

// The /lon command's text: parsing what the player typed into an action, and formatting the chat lines the plugin
// shows (status, pack list, deliveries, diagnostics, help) and its settings file. Pure: no host, file or network
// access, so all of it is unit tested.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "lon_carddata.h"
#include "lon_session.h"

namespace lon::text {

// --- The command line ---
// `window`: "/lon" alone, which opens the card window (and connects); `status` is "/lon status".
// `collection`: "/lon collection [text]", `value` the text to look for (may be empty).
// `card`: "/lon card <name or number>", `value` what was typed (not empty). `debug_card`: "/lon debug card <number>",
// `value` the number's digits (at most kMaxArchetypeDigits).
// `redeem`: "/lon redeem <name or number>", `value` what was typed (not empty); it only asks for the confirmation.
// `redeem_confirm`: "/lon redeem confirm" (any letter case), which sends it.
enum class Action {
    window, status, packs, collection, card, open, redeem, redeem_confirm, set, help, close, debug, debug_card,
    invalid,
};

struct Command {
    Action action = Action::invalid;
    std::size_t index = 0;  // open: 1-based position in the pack list
    std::size_t count = 1;  // open: how many
    std::string key;        // set: kKeyClientDir or kKeyTransport
    std::string value;      // set: "" clears client_dir; transport: "auto", "relay" or "tcp"
    std::string error;      // invalid: what was wrong, as a chat line
};

// The game's own menu opens at most four products at a time (lon_session.h, kMaxOpenInstances).
inline constexpr std::size_t kMaxOpenPerCommand = 4;
inline constexpr std::string_view kKeyClientDir = "client_dir";
inline constexpr std::string_view kKeyTransport = "transport";

// Which way the plugin reaches the card service: auto (the server's wss:// relay when it offers one, else raw TCP),
// or one of the two forced.
enum class TransportMode { automatic, relay, tcp };
const char* to_string(TransportMode mode);
std::optional<TransportMode> transport_mode_from(std::string_view text);

// The transports the plugin can have. `websocket` (the relay) needs the client's WebSocket host functions for plugins
// (added later in ABI 4); the glue says whether this client has them.
enum class TransportKind { tcp, websocket };

struct TransportChoice {
    std::optional<TransportKind> kind; // empty: nothing is tried
    std::string refusal;               // when empty: why, as a chat line
};

// The one place the transport is chosen. A server that offers a relay is not tried over raw TCP unless the player
// set `transport tcp`: such a server's TCP port may well be closed, and that costs a 10 s wait.
TransportChoice choose_transport(TransportMode mode, bool relay_offered, bool websocket_available);
// What choose_transport gives now, as one short line for /lon status and /lon debug, with the transport's last error
// text when there is one.
std::string transport_line(TransportMode mode, bool relay_offered, bool websocket_available,
                           std::string_view last_error = {});
inline constexpr std::string_view kRelayNeedsWebSocket =
    "The card service is reached through its wss:// relay, which needs a Hailstone version with WebSocket support "
    "for plugins; this client does not have it. /lon set transport tcp tries raw TCP instead.";
inline constexpr std::size_t kMaxPathBytes = 4096;
// Digits accepted in an index or count; more is refused rather than overflowing.
inline constexpr std::size_t kMaxNumberDigits = 6;
// An archetype number (a positive 32-bit value has at most 10 digits).
inline constexpr std::size_t kMaxArchetypeDigits = 10;

// `args` is what followed "/lon" (may be empty). Sub-commands ignore letter case.
Command parse_command(std::string_view args);

// "" when the text may be a folder setting; else why not (control characters, too long).
std::string check_path_text(std::string_view path);

// --- Chat text ---
inline constexpr std::size_t kMaxShownTextBytes = 160;
// Long lists show this many entries, then "... and N more".
inline constexpr std::size_t kMaxListLines = 12;

// Text from the server or the card files made safe for one chat line: control characters (the chat's colour codes
// among them) become '?', and it is cut to `max_bytes` without splitting a UTF-8 sequence.
std::string printable(std::string_view text, std::size_t max_bytes = kMaxShownTextBytes);

// The card's name, or "archetype N" without card data or a record. A foil printing without a record of its own takes
// its base card's name.
std::string card_name(const cards::CardDb* db, std::int32_t archetype);
// The name with its rarity number and markers: "[foil]" for a foil printing, "[loot]" for a loot card, "[redeemed]"
// for a loot card's redeemed twin (lon_redeem.h).
std::string card_label(const cards::CardDb* db, std::int32_t archetype);
// The card's rarity (property 76, an archetype number), a foil printing without a record taking its base card's; 0
// when there is none.
std::int32_t rarity_of(const cards::CardDb& db, std::int32_t archetype);
// A loot card that can be redeemed: product type 7 (lon_redeem.h). Its redeemed twin (product type 8) is not.
bool is_loot(const cards::CardDb& db, std::int32_t archetype);
// A loot card's redeemed twin: product type 8 (lon_redeem.h).
bool is_redeemed(const cards::CardDb& db, std::int32_t archetype);
// "pack", "deck", "pass", "product", or "card" for none.
const char* kind_name(cards::ProductType kind);

// --- Products ---
struct ProductEntry {
    std::int32_t archetype = 0;
    std::string name;
    cards::ProductType kind = cards::ProductType::none;
    std::size_t count = 0;
    bool operator==(const ProductEntry&) const = default;
};

// The owned archetypes whose product type is pack or deck, sorted by name then archetype ID.
std::vector<ProductEntry> unopened_products(const session::Archetypes& owned, const cards::CardDb& db);
std::size_t total_count(std::span<const ProductEntry> entries);
std::vector<std::string> pack_lines(std::span<const ProductEntry> entries, std::size_t max_lines = kMaxListLines);

// Up to `count` owned instances of `archetype`, in the collection's order; fewer when it holds fewer.
std::vector<wire::InstanceId> pick_instances(const session::Archetypes& owned, std::int32_t archetype,
                                             std::size_t count);

// --- Deliveries ---
// One line naming the source, then one line per archetype (in the order first listed) with how many came.
std::vector<std::string> delivery_lines(std::string_view source, std::span<const session::OwnedInstance> instances,
                                        const cards::CardDb* db, std::size_t max_lines = kMaxListLines);

// --- Status and diagnostics ---
enum class Service { not_announced, usable, unusable };

struct StatusFacts {
    Service service = Service::not_announced;
    std::string host;           // usable: the announced host
    std::uint16_t port = 0;
    bool relay_offered = false;
    std::string announce_reason; // unusable: why
    std::string transport;       // transport_line()
    session::Status session;
    std::optional<std::size_t> unopened; // product instances, when card data is loaded
    std::string folder;                  // finddir::describe: the Legends of Norrath folder in use ("": no line)
    std::string card_data;               // a short description of the card data's state
    session::Millis now = 0;             // the time the session was pulsed with, for "logged in N s ago"
};
inline constexpr session::Millis kMillisPerSecond = 1'000;
std::vector<std::string> status_lines(const StatusFacts& facts);

struct DebugFacts {
    bool seen = false;           // a usable announcement is held
    std::string host;
    std::uint16_t port = 0;
    std::uint32_t flags = 0;
    std::string relay;           // announce::to_display of the relay address; "" when none
    std::string announce_reason; // the last unusable announcement's reason, if any
    std::string transport;       // transport_line()
    std::string session_line;    // session::Session::debug_line()
    std::string last_failure;
    std::string folder; // finddir::describe ("": no line)
    std::string card_data;
    std::vector<session::TraceEntry> trace; // session::Session::trace(), oldest first
    std::uint64_t trace_total = 0;
};
// /lon debug shows at most this many trace entries, the newest.
inline constexpr std::size_t kMaxTraceLines = 32;
// One trace entry: "+1234 ms up 0x19b v7 len 100" (class in hex, as the server's patch log writes it).
std::string trace_line(const session::TraceEntry& entry);
std::vector<std::string> debug_lines(const DebugFacts& facts);

std::vector<std::string> help_lines();

// --- Settings file: lines "client_dir=<path>" and "transport=auto|relay|tcp" ---
inline constexpr std::size_t kMaxSettingsFileBytes = 64u * 1024u;
inline constexpr std::size_t kMaxSettingsLines = 1000;
struct Settings {
    std::string client_dir;
    TransportMode transport = TransportMode::automatic;
    bool operator==(const Settings&) const = default;
};
std::string settings_file_text(const Settings& settings);
// A value that is missing or not acceptable keeps its default.
Settings parse_settings(std::string_view file_text);

} // namespace lon::text
