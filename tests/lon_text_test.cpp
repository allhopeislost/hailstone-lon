// The /lon command's parsing and the chat lines it shows (lon_text.h).
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "lon_text.h"

using namespace lon;
using namespace lon::text;

namespace {

constexpr std::int32_t kPackId = 1001;
constexpr std::int32_t kDeckId = 1002;
constexpr std::int32_t kCardId = 2001;
constexpr std::int32_t kLootId = 2002;
constexpr std::int32_t kFoilOfCard = kCardId + cards::kFoilOffset; // digit for 100 000 is 3

cards::CardRecord record(std::int32_t id, const std::string& name, std::int32_t product, std::int32_t rarity) {
    cards::CardRecord r;
    r.id = id;
    r.has_properties = true;
    r.properties[cards::kKeyName] = name;
    if (product != 0) r.properties[cards::kKeyProductType] = product;
    if (rarity != 0) r.properties[cards::kKeyRarity] = rarity;
    return r;
}

cards::CardDb make_db() {
    cards::CardDb db;
    db.add(record(kPackId, "Booster Pack", cards::kProductPack, 0));
    db.add(record(kDeckId, "Starter Deck", cards::kProductDeck, 0));
    db.add(record(kCardId, "Some Hero", 0, 3));
    cards::CardRecord loot = record(kLootId, "Loot Thing", cards::kProductFoilA, 0);
    loot.properties[cards::kKeyLootGame] = 70001;
    db.add(loot);
    return db;
}

void own(session::Archetypes& owned, std::int32_t archetype, std::int32_t copies) {
    for (std::int32_t i = 0; i < copies; ++i) owned[archetype][session::InstanceKey{1, i + 1}] = true;
}

} // namespace

TEST_CASE("text: parse status, packs, help, close, debug") {
    CHECK(parse_command("").action == Action::window);
    CHECK(parse_command("   ").action == Action::window);
    CHECK(parse_command("Status").action == Action::status);
    CHECK(parse_command("collection").action == Action::collection);
    CHECK(parse_command("collection").value.empty());
    const Command look = parse_command("Collection  gray wolf ");
    CHECK(look.action == Action::collection);
    CHECK(look.value == "gray wolf");
    CHECK(parse_command("packs").action == Action::packs);
    CHECK(parse_command("HELP").action == Action::help);
    CHECK(parse_command("close").action == Action::close);
    CHECK(parse_command("debug").action == Action::debug);
    CHECK(parse_command("packs now").action == Action::invalid);
    const Command card = parse_command("Card  Gray Wolf ");
    CHECK(card.action == Action::card);
    CHECK(card.value == "Gray Wolf");
    CHECK(parse_command("card").action == Action::invalid);
    const Command raw = parse_command("debug CARD 100005656");
    CHECK(raw.action == Action::debug_card);
    CHECK(raw.value == "100005656");
    CHECK(parse_command("debug card").action == Action::invalid);
    CHECK(parse_command("debug card wolf").action == Action::invalid);
    CHECK(parse_command("debug card 12345678901").action == Action::invalid); // more digits than an ID has
    CHECK(parse_command("debug cards 1").action == Action::invalid);
    const Command bad = parse_command("dance");
    CHECK(bad.action == Action::invalid);
    CHECK_FALSE(bad.error.empty());
}

TEST_CASE("text: parse open") {
    Command c = parse_command("open 3");
    CHECK(c.action == Action::open);
    CHECK(c.index == 3);
    CHECK(c.count == 1);
    c = parse_command("  open\t2  4 ");
    CHECK(c.action == Action::open);
    CHECK(c.index == 2);
    CHECK(c.count == kMaxOpenPerCommand);
    CHECK(parse_command("open").action == Action::invalid);
    CHECK(parse_command("open 0").action == Action::invalid);
    CHECK(parse_command("open -1").action == Action::invalid);
    CHECK(parse_command("open 1 0").action == Action::invalid);
    CHECK(parse_command("open 1 5").action == Action::invalid);
    CHECK(parse_command("open x").action == Action::invalid);
    CHECK(parse_command("open 1 2 3").action == Action::invalid);
    CHECK(parse_command("open 99999999999999999999").action == Action::invalid);
    CHECK(parse_command("open 1 a b c d e f g h").action == Action::invalid);
}

TEST_CASE("text: parse set") {
    Command c = parse_command("set client_dir /games/Legends of Norrath");
    CHECK(c.action == Action::set);
    CHECK(c.key == "client_dir");
    CHECK(c.value == "/games/Legends of Norrath");
    c = parse_command("set CLIENT_DIR \"C:\\Games\\LoN\"");
    CHECK(c.action == Action::set);
    CHECK(c.value == "C:\\Games\\LoN");
    c = parse_command("set client_dir");
    CHECK(c.action == Action::set);
    CHECK(c.value.empty());
    CHECK(parse_command("set").action == Action::invalid);
    CHECK(parse_command("set server x").action == Action::invalid);
    c = parse_command("set transport RELAY");
    CHECK(c.action == Action::set);
    CHECK(c.key == "transport");
    CHECK(c.value == "relay");
    CHECK(parse_command("set transport auto").value == "auto");
    CHECK(parse_command("set transport tcp").value == "tcp");
    CHECK(parse_command("set transport").action == Action::invalid);
    CHECK(parse_command("set transport wss").action == Action::invalid);
    CHECK(parse_command("set client_dir a\x01" "b").action == Action::invalid);
    CHECK(parse_command("set client_dir " + std::string(kMaxPathBytes + 1, 'a')).action == Action::invalid);
}

TEST_CASE("text: printable") {
    CHECK(printable("plain") == "plain");
    CHECK(printable("a\ab\nc") == "a?b?c");
    CHECK(printable("abcdef", 3) == "abc");
    // "é" is two bytes; cutting after its first byte backs off to before it.
    CHECK(printable("x\xc3\xa9y", 2) == "x");
    CHECK(printable("x\xc3\xa9y", 3) == "x\xc3\xa9");
}

TEST_CASE("text: card names and labels") {
    const cards::CardDb db = make_db();
    CHECK(card_name(&db, kCardId) == "Some Hero");
    CHECK(card_name(nullptr, kCardId) == "archetype 2001");
    CHECK(card_name(&db, 999) == "archetype 999");
    CHECK(card_name(&db, kFoilOfCard) == "Some Hero");
    CHECK(card_label(&db, kCardId) == "Some Hero (rarity 3)");
    CHECK(card_label(&db, kFoilOfCard) == "Some Hero (rarity 3) [foil]");
    CHECK(card_label(&db, kLootId) == "Loot Thing [loot]");
    CHECK(card_label(nullptr, kFoilOfCard) == "archetype 302001 [foil]");
}

TEST_CASE("text: unopened products and the pack list") {
    const cards::CardDb db = make_db();
    session::Archetypes owned;
    own(owned, kPackId, 3);
    own(owned, kDeckId, 1);
    own(owned, kCardId, 5);
    owned[kLootId]; // an archetype with no instances left
    const std::vector<ProductEntry> entries = unopened_products(owned, db);
    REQUIRE(entries.size() == 2);
    CHECK(entries[0] == ProductEntry{kPackId, "Booster Pack", cards::ProductType::pack, 3});
    CHECK(entries[1] == ProductEntry{kDeckId, "Starter Deck", cards::ProductType::deck, 1});
    CHECK(total_count(entries) == 4);

    const std::vector<std::string> lines = pack_lines(entries);
    REQUIRE(lines.size() == 3);
    CHECK(lines[1] == "  1. Booster Pack (pack) x3");
    CHECK(lines[2] == "  2. Starter Deck (deck) x1");

    const std::vector<std::string> capped = pack_lines(entries, 1);
    REQUIRE(capped.size() == 3);
    CHECK(capped[2] == "  ... and 1 more");

    CHECK(pack_lines({}).size() == 1);
}

TEST_CASE("text: picking instances") {
    session::Archetypes owned;
    own(owned, kPackId, 3);
    const std::vector<wire::InstanceId> two = pick_instances(owned, kPackId, 2);
    REQUIRE(two.size() == 2);
    CHECK(two[0] == wire::InstanceId{kPackId, 1, 1});
    CHECK(two[1] == wire::InstanceId{kPackId, 1, 2});
    CHECK(pick_instances(owned, kPackId, 10).size() == 3);
    CHECK(pick_instances(owned, kDeckId, 1).empty());
}

TEST_CASE("text: delivery lines") {
    const cards::CardDb db = make_db();
    std::vector<session::OwnedInstance> got;
    got.push_back({wire::InstanceId{kCardId, 1, 1}, true});
    got.push_back({wire::InstanceId{kFoilOfCard, 1, 2}, true});
    got.push_back({wire::InstanceId{kCardId, 1, 3}, true});
    const std::vector<std::string> lines = delivery_lines("Booster\x07Pack", got, &db);
    REQUIRE(lines.size() == 3);
    CHECK(lines[0] == "Received 3 items from Booster?Pack:");
    CHECK(lines[1] == "  2x Some Hero (rarity 3)");
    CHECK(lines[2] == "  Some Hero (rarity 3) [foil]");

    const std::vector<std::string> plain = delivery_lines("", got, nullptr, 1);
    REQUIRE(plain.size() == 3);
    CHECK(plain[0] == "Received 3 items from the server:");
    CHECK(plain[1] == "  2x archetype 2001");
    CHECK(plain[2] == "  ... and 1 more");
}

TEST_CASE("text: status lines") {
    StatusFacts f;
    f.card_data = "not set";
    std::vector<std::string> lines = status_lines(f);
    REQUIRE(lines.size() == 3);
    CHECK(lines[0].find("not announced") != std::string::npos);
    CHECK(lines[1] == "Connection: " + std::string(session::to_string(session::Phase::idle)));

    f.service = Service::usable;
    f.host = "cards.example.org";
    f.port = 15780;
    f.relay_offered = true;
    f.session.phase = session::Phase::ready;
    f.session.instances = 10;
    f.unopened = 4;
    lines = status_lines(f);
    REQUIRE(lines.size() == 4);
    CHECK(lines[0] == "Card service: cards.example.org:15780, and a wss:// relay");
    CHECK(lines[2] == "Collection: 6 cards, 4 unopened packs and decks");
    f.transport = "raw TCP (setting tcp)";
    lines = status_lines(f);
    REQUIRE(lines.size() == 5);
    CHECK(lines[2] == "Transport: raw TCP (setting tcp)");
    f.transport.clear();

    f.session.phase = session::Phase::syncing;
    f.session.archetypes_received = 5;
    f.session.archetypes_total = 9;
    lines = status_lines(f);
    CHECK(lines[2] == "Collection: receiving, 5 of 9 card kinds");

    f.service = Service::unusable;
    f.announce_reason = "bad port";
    f.session.phase = session::Phase::failed;
    f.session.reason = "refused";
    lines = status_lines(f);
    CHECK(lines[0].find("bad port") != std::string::npos);
    CHECK(lines[1].find("(refused)") != std::string::npos);

    // The folder's line, when given, comes just before the card data's.
    f.folder = "Legends of Norrath folder: /games/LoN (set with /lon set client_dir)";
    lines = status_lines(f);
    REQUIRE(lines.size() >= 2);
    CHECK(lines[lines.size() - 2] == f.folder);
    CHECK(lines.back() == "Card data: not set");
}

TEST_CASE("text: debug lines") {
    DebugFacts f;
    f.seen = true;
    f.host = "10.0.0.7";
    f.port = 1;
    f.flags = 0x15;
    f.session_line = "lon session: idle, skipped 0";
    f.card_data = "not set";
    std::vector<std::string> lines = debug_lines(f);
    REQUIRE(lines.size() == 5);
    CHECK(lines[0] == "announcement: yes, host 10.0.0.7, port 1, flags 0x15");
    CHECK(lines[1] == "relay: none offered");
    CHECK(lines[3] == "last failure: none");
    f.relay = "wss://relay.example.org:443/";
    f.transport = "raw TCP";
    lines = debug_lines(f);
    REQUIRE(lines.size() == 6);
    CHECK(lines[1] == "relay: wss://relay.example.org:443/");
    CHECK(lines[2] == "transport: raw TCP");
    f.folder = "Legends of Norrath folder: not found";
    lines = debug_lines(f);
    REQUIRE(lines.size() == 7);
    CHECK(lines[5] == "Legends of Norrath folder: not found");
    CHECK(lines[6] == "card data: not set");
}

TEST_CASE("text: help") { CHECK(help_lines().size() >= 5); }

TEST_CASE("text: settings file") {
    const Settings s{"/a b", TransportMode::relay};
    CHECK(settings_file_text(s) == "client_dir=/a b\ntransport=relay\n");
    CHECK(parse_settings(settings_file_text(s)) == s);
    CHECK(parse_settings("other=1\r\nclient_dir=C:\\x\r\ntransport=tcp\r\n") ==
          Settings{"C:\\x", TransportMode::tcp});
    CHECK(parse_settings("") == Settings{});
    CHECK(parse_settings("client_dir=a\x01" "b\n").client_dir.empty());
    CHECK(parse_settings("client_dir=first\nclient_dir=second").client_dir == "second");
    CHECK(parse_settings("transport=wss\n").transport == TransportMode::automatic);
    // A file from before the transport setting.
    CHECK(parse_settings("client_dir=/x\n") == Settings{"/x", TransportMode::automatic});
}

TEST_CASE("text: choosing the transport") {
    using M = TransportMode;
    auto kind = [](M mode, bool relay, bool ws) { return choose_transport(mode, relay, ws).kind; };
    // tcp is tried only when asked for, or when no relay is offered under auto.
    CHECK(kind(M::tcp, true, false) == TransportKind::tcp);
    CHECK(kind(M::tcp, false, true) == TransportKind::tcp);
    CHECK(kind(M::automatic, false, false) == TransportKind::tcp);
    CHECK(kind(M::automatic, false, true) == TransportKind::tcp);
    // A relay offered: WebSocket when the client has it, else nothing (never raw TCP by itself).
    CHECK(kind(M::automatic, true, true) == TransportKind::websocket);
    CHECK(kind(M::relay, true, true) == TransportKind::websocket);
    const TransportChoice no_ws = choose_transport(M::automatic, true, false);
    CHECK_FALSE(no_ws.kind);
    CHECK(no_ws.refusal == kRelayNeedsWebSocket);
    CHECK(choose_transport(M::relay, true, false).refusal == kRelayNeedsWebSocket);
    const TransportChoice no_relay = choose_transport(M::relay, false, true);
    CHECK_FALSE(no_relay.kind);
    CHECK(no_relay.refusal.find("no usable wss://") != std::string::npos);

    CHECK(transport_line(M::automatic, false, false) == "raw TCP (setting auto)");
    CHECK(transport_line(M::automatic, true, true) == "relay over WebSocket (setting auto)");
    CHECK(transport_line(M::relay, true, true, "HTTP 403\n") ==
          "relay over WebSocket (setting relay); last error: HTTP 403?");
    CHECK(transport_line(M::automatic, true, false) ==
          "none: the relay needs WebSocket support for plugins, which this client lacks (setting auto)");
    CHECK(transport_line(M::relay, false, false) == "none: no relay offered (setting relay)");
}

TEST_CASE("text: status while syncing says how long ago the login was and counts the pings") {
    StatusFacts f;
    f.card_data = "not set";
    f.session.phase = session::Phase::syncing;
    std::vector<std::string> lines = status_lines(f);
    for (const std::string& line : lines) CHECK(line.find("Logged in") == std::string::npos); // not logged in yet

    f.session.logged_in_at = 5'000;
    f.session.pings_sent = 3;
    f.session.pings_received = 0;
    f.now = 27'400;
    lines = status_lines(f);
    REQUIRE(lines.size() == 5);
    CHECK(lines[2] == "Collection: receiving, 0 of 0 card kinds");
    CHECK(lines[3] == "Logged in 22 s ago; pings sent 3, received 0");
    CHECK(lines[4] == "Card data: not set");
}

TEST_CASE("text: trace lines in /lon debug") {
    session::TraceEntry up;
    up.direction = session::TraceDirection::up;
    up.class_id = 0x19b;
    up.version = 7;
    up.length = 100;
    up.at_ms = 1234;
    CHECK(trace_line(up) == "+1234 ms up 0x19b v7 len 100");
    session::TraceEntry down = up;
    down.direction = session::TraceDirection::down;
    down.class_id = 0x70;
    down.version = 1;
    down.length = 4;
    CHECK(trace_line(down) == "+1234 ms down 0x70 v1 len 4");

    DebugFacts f;
    f.card_data = "not set";
    const std::size_t base = debug_lines(f).size();
    for (std::size_t i = 0; i < kMaxTraceLines + 10; ++i) {
        session::TraceEntry e = up;
        e.at_ms = static_cast<session::Millis>(i);
        f.trace.push_back(e);
    }
    f.trace_total = 500;
    const std::vector<std::string> lines = debug_lines(f);
    REQUIRE(lines.size() == base + 1 + kMaxTraceLines);
    CHECK(lines[base] == "trace: last " + std::to_string(kMaxTraceLines) + " of 500 messages, newest last");
    CHECK(lines.back() == "+" + std::to_string(kMaxTraceLines + 9) + " ms up 0x19b v7 len 100");
}
