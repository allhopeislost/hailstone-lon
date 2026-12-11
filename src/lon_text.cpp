#include "lon_text.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <map>
#include <utility>

#include "lon_redeem.h"

namespace lon::text {

namespace {

constexpr char kReplacement = '?';
constexpr unsigned char kFirstPrintable = 0x20;
constexpr unsigned char kDelete = 0x7f;
constexpr unsigned char kUtf8ContinuationMask = 0xc0;
constexpr unsigned char kUtf8Continuation = 0x80;
constexpr std::size_t kMaxTokens = 4;
constexpr std::string_view kSpaces = " \t";
constexpr std::string_view kSettingsClientDir = "client_dir=";
constexpr std::string_view kSettingsTransport = "transport=";

bool is_space(char c) { return c == ' ' || c == '\t'; }

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lowered(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = lower(c);
    return out;
}

std::string_view trim(std::string_view text) {
    const std::size_t first = text.find_first_not_of(kSpaces);
    if (first == std::string_view::npos) return {};
    const std::size_t last = text.find_last_not_of(kSpaces);
    return text.substr(first, last - first + 1);
}

// The first word of `text` and what follows it (trimmed).
std::pair<std::string_view, std::string_view> split_word(std::string_view text) {
    text = trim(text);
    std::size_t end = 0;
    while (end < text.size() && !is_space(text[end])) ++end;
    return {text.substr(0, end), trim(text.substr(end))};
}

std::optional<std::size_t> parse_number(std::string_view token) {
    if (token.empty() || token.size() > kMaxNumberDigits) return std::nullopt;
    for (char c : token) {
        if (c < '0' || c > '9') return std::nullopt;
    }
    std::size_t value = 0;
    const auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), value);
    if (ec != std::errc() || ptr != token.data() + token.size()) return std::nullopt;
    return value;
}

Command invalid(std::string error) {
    Command c;
    c.action = Action::invalid;
    c.error = std::move(error);
    return c;
}

Command simple(Action action) {
    Command c;
    c.action = action;
    return c;
}

Command parse_open(std::string_view rest) {
    std::vector<std::string_view> tokens;
    while (!rest.empty() && tokens.size() <= kMaxTokens) {
        auto [word, after] = split_word(rest);
        tokens.push_back(word);
        rest = after;
    }
    if (tokens.empty() || tokens.size() > 2) return invalid("Usage: /lon open <index> [count]");
    const std::optional<std::size_t> index = parse_number(tokens[0]);
    if (!index || *index == 0) return invalid("The index is a number from /lon packs.");
    std::size_t count = 1;
    if (tokens.size() == 2) {
        const std::optional<std::size_t> n = parse_number(tokens[1]);
        if (!n || *n == 0)
            return invalid("The count is a number from 1 to " + std::to_string(kMaxOpenPerCommand) + ".");
        if (*n > kMaxOpenPerCommand)
            return invalid("At most " + std::to_string(kMaxOpenPerCommand) + " can be opened at a time.");
        count = *n;
    }
    Command c = simple(Action::open);
    c.index = *index;
    c.count = count;
    return c;
}

Command parse_set(std::string_view rest) {
    auto [key, value] = split_word(rest);
    if (key.empty()) return invalid("Usage: /lon set client_dir <path> or /lon set transport auto|relay|tcp");
    const std::string name = lowered(key);
    if (name == kKeyTransport) {
        const std::optional<TransportMode> mode = transport_mode_from(lowered(value));
        if (!mode) return invalid("transport is auto, relay or tcp; not changed.");
        Command c = simple(Action::set);
        c.key = std::string(kKeyTransport);
        c.value = to_string(*mode);
        return c;
    }
    if (name != kKeyClientDir) return invalid("Unknown setting; the settings are client_dir and transport.");
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
    if (std::string err = check_path_text(value); !err.empty()) return invalid("client_dir " + err + "; not changed.");
    Command c = simple(Action::set);
    c.key = std::string(kKeyClientDir);
    c.value = std::string(value);
    return c;
}

std::string with_more(std::size_t more) { return "... and " + std::to_string(more) + " more"; }

bool is_unopened_product(cards::ProductType kind) {
    return kind == cards::ProductType::pack || kind == cards::ProductType::deck;
}

std::string hex(std::uint32_t value) {
    char buffer[16];
    std::snprintf(buffer, sizeof buffer, "0x%02x", static_cast<unsigned>(value));
    return buffer;
}

} // namespace

const char* kind_name(cards::ProductType kind) {
    switch (kind) {
    case cards::ProductType::pack: return "pack";
    case cards::ProductType::deck: return "deck";
    case cards::ProductType::pass: return "pass";
    case cards::ProductType::other: return "product";
    case cards::ProductType::none: break;
    }
    return "card";
}

const char* to_string(TransportMode mode) {
    switch (mode) {
    case TransportMode::automatic: return "auto";
    case TransportMode::relay: return "relay";
    case TransportMode::tcp: return "tcp";
    }
    return "auto";
}

std::optional<TransportMode> transport_mode_from(std::string_view text) {
    for (TransportMode m : {TransportMode::automatic, TransportMode::relay, TransportMode::tcp}) {
        if (text == to_string(m)) return m;
    }
    return std::nullopt;
}

TransportChoice choose_transport(TransportMode mode, bool relay_offered, bool websocket_available) {
    TransportChoice choice;
    switch (mode) {
    case TransportMode::tcp: choice.kind = TransportKind::tcp; return choice;
    case TransportMode::relay:
        if (!relay_offered) {
            choice.refusal = "transport is relay, but the server offers no usable wss:// relay address. "
                             "/lon set transport auto or tcp tries raw TCP.";
            return choice;
        }
        break;
    case TransportMode::automatic:
        if (!relay_offered) {
            choice.kind = TransportKind::tcp;
            return choice;
        }
        break;
    }
    if (websocket_available) choice.kind = TransportKind::websocket;
    else choice.refusal = std::string(kRelayNeedsWebSocket);
    return choice;
}

std::string transport_line(TransportMode mode, bool relay_offered, bool websocket_available,
                           std::string_view last_error) {
    const std::string setting = std::string(" (setting ") + to_string(mode) + ")";
    const TransportChoice choice = choose_transport(mode, relay_offered, websocket_available);
    if (!choice.kind) {
        return relay_offered ? "none: the relay needs WebSocket support for plugins, which this client lacks" + setting
                             : "none: no relay offered" + setting;
    }
    std::string line = (*choice.kind == TransportKind::tcp ? "raw TCP" : "relay over WebSocket") + setting;
    if (!last_error.empty()) line += "; last error: " + printable(last_error);
    return line;
}

Command parse_command(std::string_view args) {
    auto [word, rest] = split_word(args);
    const std::string verb = lowered(word);
    if (verb.empty()) return simple(Action::window);
    if (verb == "status") {
        if (!rest.empty()) return invalid("Usage: /lon status");
        return simple(Action::status);
    }
    if (verb == "open") return parse_open(rest);
    if (verb == "collection") {
        Command c = simple(Action::collection);
        c.value = std::string(rest); // (made printable and cut where it is used)
        return c;
    }
    if (verb == "card") {
        if (rest.empty()) return invalid("Usage: /lon card <name or number>");
        Command c = simple(Action::card);
        c.value = std::string(rest); // (made printable and cut where it is used)
        return c;
    }
    if (verb == "redeem") {
        if (rest.empty()) return invalid("Usage: /lon redeem <name or number>, then /lon redeem confirm");
        if (lowered(rest) == "confirm") return simple(Action::redeem_confirm);
        Command c = simple(Action::redeem);
        c.value = std::string(rest); // (made printable and cut where it is used)
        return c;
    }
    if (verb == "debug" && !rest.empty()) {
        auto [what, number] = split_word(rest);
        const bool digits = !number.empty() && number.size() <= kMaxArchetypeDigits &&
                            number.find_first_not_of("0123456789") == std::string_view::npos;
        if (lowered(what) != "card" || !digits) return invalid("Usage: /lon debug or /lon debug card <number>");
        Command c = simple(Action::debug_card);
        c.value = std::string(number);
        return c;
    }
    if (verb == "set") return parse_set(rest);
    Action action = Action::invalid;
    if (verb == "packs") action = Action::packs;
    else if (verb == "help") action = Action::help;
    else if (verb == "close") action = Action::close;
    else if (verb == "debug") action = Action::debug;
    if (action == Action::invalid) return invalid("Unknown /lon command; /lon help lists them.");
    if (!rest.empty()) return invalid("/lon " + verb + " takes nothing after it.");
    return simple(action);
}

std::string check_path_text(std::string_view path) {
    if (path.size() > kMaxPathBytes) return "is too long";
    for (char c : path) {
        const auto u = static_cast<unsigned char>(c);
        if (u < kFirstPrintable || u == kDelete) return "may not contain control characters";
    }
    return {};
}

std::string printable(std::string_view text, std::size_t max_bytes) {
    std::size_t length = std::min(text.size(), max_bytes);
    if (length < text.size()) {
        // Do not cut inside a UTF-8 sequence: back off over continuation bytes.
        while (length > 0 &&
               (static_cast<unsigned char>(text[length]) & kUtf8ContinuationMask) == kUtf8Continuation)
            --length;
    }
    std::string out(text.substr(0, length));
    for (char& c : out) {
        const auto u = static_cast<unsigned char>(c);
        if (u < kFirstPrintable || u == kDelete) c = kReplacement;
    }
    return out;
}

std::string card_name(const cards::CardDb* db, std::int32_t archetype) {
    if (db) {
        if (const cards::Card* card = db->find(archetype); card && !card->name.empty()) return printable(card->name);
        const cards::FoilInfo foil = db->foil_info(archetype);
        if (foil.base) {
            if (const cards::Card* base = db->find(*foil.base); base && !base->name.empty())
                return printable(base->name);
        }
    }
    return "archetype " + std::to_string(archetype);
}

std::int32_t rarity_of(const cards::CardDb& db, std::int32_t archetype) {
    if (const cards::Card* card = db.find(archetype)) return card->rarity;
    if (const std::optional<std::int32_t> base = db.foil_info(archetype).base) {
        if (const cards::Card* b = db.find(*base)) return b->rarity;
    }
    return 0;
}

bool is_loot(const cards::CardDb& db, std::int32_t archetype) { return redeem::is_loot_card(db, archetype); }

bool is_redeemed(const cards::CardDb& db, std::int32_t archetype) { return redeem::is_redeemed(db, archetype); }

std::string card_label(const cards::CardDb* db, std::int32_t archetype) {
    std::string out = card_name(db, archetype);
    bool foil = cards::has_foil_digit(archetype);
    bool loot = false;
    bool redeemed = false;
    if (db) {
        foil = db->foil_info(archetype).foil;
        loot = is_loot(*db, archetype);
        redeemed = is_redeemed(*db, archetype);
        const std::int32_t rarity = rarity_of(*db, archetype);
        if (rarity != 0) out += " (rarity " + std::to_string(rarity) + ")";
    }
    if (loot) out += " [loot]";
    else if (redeemed) out += " [redeemed]";
    else if (foil) out += " [foil]";
    return out;
}

std::vector<ProductEntry> unopened_products(const session::Archetypes& owned, const cards::CardDb& db) {
    std::vector<ProductEntry> out;
    for (const auto& [archetype, instances] : owned) {
        if (instances.empty()) continue;
        const cards::Card* card = db.find(archetype);
        if (!card || !is_unopened_product(card->product)) continue;
        out.push_back(ProductEntry{archetype, card_name(&db, archetype), card->product, instances.size()});
    }
    std::sort(out.begin(), out.end(), [](const ProductEntry& a, const ProductEntry& b) {
        if (a.name != b.name) return a.name < b.name;
        return a.archetype < b.archetype;
    });
    return out;
}

std::size_t total_count(std::span<const ProductEntry> entries) {
    std::size_t total = 0;
    for (const ProductEntry& e : entries) total += e.count;
    return total;
}

std::vector<std::string> pack_lines(std::span<const ProductEntry> entries, std::size_t max_lines) {
    std::vector<std::string> out;
    if (entries.empty()) {
        out.emplace_back("No unopened packs or decks.");
        return out;
    }
    out.push_back("Unopened products (" + std::to_string(total_count(entries)) + "); open one with /lon open <index>:");
    const std::size_t shown = std::min(entries.size(), max_lines);
    for (std::size_t i = 0; i < shown; ++i) {
        const ProductEntry& e = entries[i];
        out.push_back("  " + std::to_string(i + 1) + ". " + e.name + " (" + kind_name(e.kind) + ") x" +
                      std::to_string(e.count));
    }
    if (shown < entries.size()) out.push_back("  " + with_more(entries.size() - shown));
    return out;
}

std::vector<wire::InstanceId> pick_instances(const session::Archetypes& owned, std::int32_t archetype,
                                             std::size_t count) {
    std::vector<wire::InstanceId> out;
    const auto it = owned.find(archetype);
    if (it == owned.end()) return out;
    for (const auto& [key, tradable] : it->second) {
        if (out.size() >= count) break;
        out.push_back(wire::InstanceId{archetype, key.sub_id, key.serial});
    }
    return out;
}

std::vector<std::string> delivery_lines(std::string_view source, std::span<const session::OwnedInstance> instances,
                                        const cards::CardDb* db, std::size_t max_lines) {
    std::vector<std::string> out;
    const std::string from = source.empty() ? std::string("the server") : printable(source);
    out.push_back("Received " + std::to_string(instances.size()) + (instances.size() == 1 ? " item" : " items") +
                  " from " + from + ":");
    // Count per archetype, in the order each first appears.
    std::vector<std::int32_t> order;
    std::map<std::int32_t, std::size_t> counts;
    for (const session::OwnedInstance& inst : instances) {
        if (counts[inst.id.archetype]++ == 0) order.push_back(inst.id.archetype);
    }
    const std::size_t shown = std::min(order.size(), max_lines);
    for (std::size_t i = 0; i < shown; ++i) {
        const std::size_t n = counts[order[i]];
        out.push_back("  " + (n > 1 ? std::to_string(n) + "x " : std::string()) + card_label(db, order[i]));
    }
    if (shown < order.size()) out.push_back("  " + with_more(order.size() - shown));
    return out;
}

std::vector<std::string> status_lines(const StatusFacts& facts) {
    std::vector<std::string> out;
    switch (facts.service) {
    case Service::not_announced:
        out.emplace_back("Card service: not announced by this server on this login.");
        break;
    case Service::usable:
        out.push_back("Card service: " + facts.host + ":" + std::to_string(facts.port) +
                      (facts.relay_offered ? ", and a wss:// relay" : ""));
        break;
    case Service::unusable:
        out.push_back("Card service: the server's announcement is unusable: " + printable(facts.announce_reason));
        break;
    }
    std::string state = std::string("Connection: ") + session::to_string(facts.session.phase);
    if (facts.session.phase == session::Phase::failed && !facts.session.reason.empty())
        state += " (" + printable(facts.session.reason) + ")";
    out.push_back(std::move(state));
    if (!facts.transport.empty()) out.push_back("Transport: " + printable(facts.transport, kMaxShownTextBytes * 2));
    if (facts.session.phase == session::Phase::syncing) {
        out.push_back("Collection: receiving, " + std::to_string(facts.session.archetypes_received) + " of " +
                      std::to_string(facts.session.archetypes_total) + " card kinds");
        if (facts.session.logged_in_at) {
            const session::Millis ago = std::max<session::Millis>(0, facts.now - *facts.session.logged_in_at);
            out.push_back("Logged in " + std::to_string(ago / kMillisPerSecond) + " s ago; pings sent " +
                          std::to_string(facts.session.pings_sent) + ", received " +
                          std::to_string(facts.session.pings_received));
        }
    } else if (facts.session.phase == session::Phase::ready) {
        if (facts.unopened) {
            const std::size_t products = std::min(*facts.unopened, facts.session.instances);
            out.push_back("Collection: " + std::to_string(facts.session.instances - products) + " cards, " +
                          std::to_string(products) + " unopened packs and decks");
        } else {
            out.push_back("Collection: " + std::to_string(facts.session.instances) +
                          " items (packs cannot be told apart without card data)");
        }
    }
    if (!facts.folder.empty()) out.push_back(facts.folder);
    out.push_back("Card data: " + facts.card_data);
    return out;
}

std::vector<std::string> debug_lines(const DebugFacts& facts) {
    std::vector<std::string> out;
    if (facts.seen) {
        out.push_back("announcement: yes, host " + facts.host + ", port " + std::to_string(facts.port) + ", flags " +
                      hex(facts.flags));
        out.push_back("relay: " + (facts.relay.empty() ? std::string("none offered") : printable(facts.relay)));
    } else {
        out.emplace_back("announcement: no");
    }
    if (!facts.announce_reason.empty())
        out.push_back("last unusable announcement: " + printable(facts.announce_reason));
    if (!facts.transport.empty())
        out.push_back("transport: " + printable(facts.transport, kMaxShownTextBytes * 2));
    out.push_back(printable(facts.session_line, kMaxShownTextBytes * 2));
    out.push_back("last failure: " +
                  (facts.last_failure.empty() ? std::string("none") : printable(facts.last_failure)));
    if (!facts.folder.empty()) out.push_back(facts.folder);
    out.push_back("card data: " + facts.card_data);
    if (!facts.trace.empty()) {
        const std::size_t shown = std::min(facts.trace.size(), kMaxTraceLines);
        out.push_back("trace: last " + std::to_string(shown) + " of " + std::to_string(facts.trace_total) +
                      " messages, newest last");
        for (std::size_t i = facts.trace.size() - shown; i < facts.trace.size(); ++i)
            out.push_back(trace_line(facts.trace[i]));
    }
    return out;
}

std::string trace_line(const session::TraceEntry& entry) {
    return "+" + std::to_string(entry.at_ms) + " ms " +
           (entry.direction == session::TraceDirection::up ? "up " : "down ") +
           hex(static_cast<std::uint32_t>(entry.class_id)) + " v" + std::to_string(entry.version) + " len " +
           std::to_string(entry.length);
}

std::vector<std::string> help_lines() {
    return {
        "/lon - the card window: your packs and the cards you opened (connects when needed)",
        "/lon status - the card service, the connection and your collection (connects when needed)",
        "/lon packs - your unopened packs and decks, numbered",
        "/lon collection [text] - how many cards you have, and the first ones whose name, keywords or rules text "
        "have that text",
        "/lon card <name or number> - a card's type, numbers, keywords, rules text and flavor text",
        "/lon open <index> [count] - open that pack (count up to " + std::to_string(kMaxOpenPerCommand) + ")",
        "/lon redeem <name or number> - redeem an EverQuest loot card you own; /lon redeem confirm sends it",
        "/lon set client_dir <path> - the Legends of Norrath folder, for card names (empty: find it in the "
        "EverQuest folder again)",
        "/lon set transport auto|relay|tcp - how to reach the card service (auto: the relay when offered, else TCP)",
        "/lon close - end the connection",
        "/lon debug - diagnostics; /lon debug card <number> - a card's raw properties",
    };
}

std::string settings_file_text(const Settings& settings) {
    return std::string(kSettingsClientDir) + settings.client_dir + "\n" + std::string(kSettingsTransport) +
           to_string(settings.transport) + "\n";
}

Settings parse_settings(std::string_view file_text) {
    file_text = file_text.substr(0, std::min(file_text.size(), kMaxSettingsFileBytes));
    Settings found;
    for (std::size_t line_no = 0; line_no < kMaxSettingsLines && !file_text.empty(); ++line_no) {
        const std::size_t end = file_text.find('\n');
        std::string_view line = file_text.substr(0, end);
        file_text = end == std::string_view::npos ? std::string_view() : file_text.substr(end + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.substr(0, kSettingsClientDir.size()) == kSettingsClientDir) {
            const std::string_view value = line.substr(kSettingsClientDir.size());
            found.client_dir = check_path_text(value).empty() ? std::string(value) : std::string();
        } else if (line.substr(0, kSettingsTransport.size()) == kSettingsTransport) {
            found.transport = transport_mode_from(line.substr(kSettingsTransport.size()))
                                  .value_or(TransportMode::automatic);
        }
    }
    return found;
}

} // namespace lon::text
