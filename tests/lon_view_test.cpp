// The card window's content (lon_view.h): rows, cards, the summary, the status line and the revision.
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "lon_view.h"

using namespace lon;
using namespace lon::view;

namespace {

constexpr std::int32_t kPackId = 1001;
constexpr std::int32_t kDeckId = 1002;
constexpr std::int32_t kCommonCard = 2001;
constexpr std::int32_t kUncommonCard = 2002;
constexpr std::int32_t kRareCard = 2003;
constexpr std::int32_t kOddCard = 2004; // a rarity the window has no name for
constexpr std::int32_t kLootCard = 2005;
constexpr std::int32_t kFoilOfRare = kRareCard + cards::kFoilOffset; // digit for 100 000 is 3: a foil printing
constexpr std::int32_t kOddRarity = 70047; // the game gives it only the code "PA", no name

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
    db.add(record(kCommonCard, "Gray Wolf", 0, kRarityCommon));
    db.add(record(kUncommonCard, "Savage Dire Wolf", 0, kRarityUncommon));
    db.add(record(kRareCard, "Fippy\x07 Darkpaw", 0, kRarityRare)); // a control character from the data file
    db.add(record(kOddCard, "Odd One", 0, kOddRarity));
    cards::CardRecord loot = record(kLootCard, "Lightstone", cards::kProductFoilA, kRarityCommon);
    loot.properties[cards::kKeyLootGame] = 70001;
    db.add(loot);
    return db;
}

session::OwnedInstance instance(std::int32_t archetype, std::int32_t serial) {
    session::OwnedInstance i;
    i.id = wire::InstanceId{archetype, 0, serial};
    return i;
}

StatusFacts ready_facts(std::size_t instances, std::size_t unopened) {
    StatusFacts f;
    f.service = text::Service::usable;
    f.session.phase = session::Phase::ready;
    f.session.instances = instances;
    f.client_dir_set = true;
    f.cards_loaded = true;
    f.unopened = unopened;
    return f;
}

} // namespace

TEST_CASE("view: tabs and rarity") {
    CHECK(std::string(to_string(Tab::packs)) == "packs");
    CHECK(std::string(to_string(Tab::last_opened)) == "last");
    CHECK(tab_from("packs") == Tab::packs);
    CHECK(tab_from("last") == Tab::last_opened);
    CHECK(tab_from("collection") == Tab::collection);
    CHECK(std::string(to_string(Tab::collection)) == "collection");
    CHECK_FALSE(tab_from("Collection")); // names are exact
    CHECK_FALSE(tab_from("trade"));
    CHECK_FALSE(tab_from(""));

    for (Action a : {Action::open, Action::again, Action::connect, Action::close, Action::tab, Action::filter,
                     Action::clear})
        CHECK(action_from(to_string(a)) == a);
    CHECK(std::string(to_string(Action::again)) == "again"); // the names ui/modern/lon.lua sends
    CHECK_FALSE(action_from("Open"));
    CHECK_FALSE(action_from(""));
    CHECK_FALSE(action_from("shown"));

    CHECK(rarity_label(kRarityCommon) == "Common");
    CHECK(rarity_label(kRarityUncommon) == "Uncommon");
    CHECK(rarity_label(kRarityRare) == "Rare");
    CHECK(rarity_label(kRarityUltraRare) == "Ultra Rare");
    CHECK(rarity_label(0).empty());
    CHECK(rarity_label(kOddRarity) == "Rarity 70047");
    // The names the game's filter panel gives (LegendsOfNorrath.dll 0x1022e6b0), every one of them.
    const std::vector<std::pair<std::int32_t, std::string>> names = {
        {70035, "Common"}, {70036, "Uncommon"}, {70037, "Rare"}, {70038, "Promo"}, {70039, "Fixed"},  {70042, "EQ"},
        {70043, "EQII"},   {70044, "EQP"},      {70045, "EQIIP"}, {70046, "Raid"}, {70049, "Ultra Rare"},
    };
    for (const auto& [id, name] : names) {
        INFO(id);
        CHECK(rarity_label(id) == name);
    }
    // Only a corner code (A, S, PA at 0x101d2300), no name: the number.
    for (std::int32_t unnamed : {70040, 70041, 70047}) CHECK(rarity_label(unnamed) == "Rarity " + std::to_string(unnamed));
    CHECK(border_for(kRarityFixed, false) == Border::other); // named, but no colour of its own

    CHECK(border_for(kRarityCommon, false) == Border::common);
    CHECK(border_for(kRarityUncommon, false) == Border::uncommon);
    CHECK(border_for(kRarityRare, false) == Border::rare);
    CHECK(border_for(kRarityUltraRare, false) == Border::other);
    CHECK(border_for(kOddRarity, false) == Border::other);
    CHECK(border_for(kRarityCommon, true) == Border::foil);
    CHECK(std::string(to_string(Border::foil)) == "foil");
    CHECK(std::string(to_string(Border::other)) == "other");
}

TEST_CASE("view: the packs tab uses lon_text's product list") {
    const cards::CardDb db = make_db();
    session::Archetypes owned;
    owned[kPackId][session::InstanceKey{0, 1}] = true;
    owned[kPackId][session::InstanceKey{0, 2}] = true;
    owned[kDeckId][session::InstanceKey{0, 3}] = true;
    owned[kCommonCard][session::InstanceKey{0, 4}] = true; // a card is not a product
    const std::vector<text::ProductEntry> products = text::unopened_products(owned, db);
    const std::vector<PackRow> rows = pack_rows(products);
    REQUIRE(rows.size() == 2);
    CHECK(rows[0] == PackRow{kPackId, "Booster Pack", "pack", 2});
    CHECK(rows[1] == PackRow{kDeckId, "Starter Deck", "deck", 1});
    CHECK(index_of(products, kPackId) == 1);
    CHECK(index_of(products, kDeckId) == 2);
    CHECK(index_of(products, kCommonCard) == 0); // not a product
    CHECK(index_of({}, kPackId) == 0);

    Inputs in;
    in.products = products;
    const View v = build(in, &db, nullptr);
    CHECK(v.packs == rows);
    CHECK(v.pack_total == 3);
    CHECK_FALSE(v.has_delivery);
    CHECK(v.cards.empty());
}

TEST_CASE("view: a delivery keeps its first cards and counts every kind") {
    std::vector<session::OwnedInstance> many;
    for (std::int32_t i = 0; i < static_cast<std::int32_t>(kMaxGridCards) + 5; ++i)
        many.push_back(instance(i % 2 == 0 ? kCommonCard : kRareCard, i + 1));
    const Delivery d = delivery_from("Shop", many, kPackId);
    CHECK(d.total == kMaxGridCards + 5);
    CHECK(d.shown.size() == kMaxGridCards);
    CHECK(d.shown[0] == kCommonCard);
    CHECK(d.shown[1] == kRareCard);
    REQUIRE(d.kinds.size() == 2);
    CHECK(d.kinds[0].first == kCommonCard);
    CHECK(d.kinds[0].second + d.kinds[1].second == kMaxGridCards + 5);
    CHECK(d.product == kPackId);
    CHECK(d.source == "Shop");

    const cards::CardDb db = make_db();
    Inputs in;
    in.delivery = &d;
    const View v = build(in, &db, nullptr);
    CHECK(v.cards.size() == kMaxGridCards);
    CHECK(v.more == 5);
}

TEST_CASE("view: the last opened grid") {
    const cards::CardDb db = make_db();
    const std::vector<session::OwnedInstance> got = {
        instance(kCommonCard, 1), instance(kCommonCard, 2), instance(kUncommonCard, 3), instance(kRareCard, 4),
        instance(kFoilOfRare, 5), instance(kLootCard, 6),   instance(kOddCard, 7),       instance(kPackId, 8),
    };
    const Delivery d = delivery_from("server\x1b text", got, kPackId);

    session::Archetypes owned;
    owned[kPackId][session::InstanceKey{0, 9}] = true; // one more of the opened pack
    const std::vector<text::ProductEntry> products = text::unopened_products(owned, db);

    std::vector<std::int32_t> asked;
    const PictureFor pictures = [&asked](std::int32_t archetype) {
        asked.push_back(archetype);
        Picture p;
        if (archetype == kRareCard) p.path = "cache/2003.jpg";
        else p.pending = true;
        return p;
    };

    Inputs in;
    in.tab = Tab::last_opened;
    in.status = ready_facts(10, 1);
    in.products = products;
    in.delivery = &d;
    const View v = build(in, &db, pictures);
    CHECK(v.has_delivery);
    CHECK(v.source_line == "Booster Pack: 8 items"); // the product we opened names it; a product inside: items
    REQUIRE(v.cards.size() == 8);
    CHECK(asked.size() == 8); // one ask per card in the grid

    CHECK(v.cards[0].name == "Gray Wolf");
    CHECK(v.cards[0].rarity == "Common");
    CHECK(v.cards[0].border == Border::common);
    CHECK_FALSE(v.cards[0].foil);
    CHECK(v.cards[0].picture.pending);

    CHECK(v.cards[2].border == Border::uncommon);
    CHECK(v.cards[3].name == "Fippy? Darkpaw"); // made printable
    CHECK(v.cards[3].border == Border::rare);
    CHECK(v.cards[3].picture.path == "cache/2003.jpg");

    // A foil printing: its base card's name and rarity, the foil border and tag.
    CHECK(v.cards[4].name == "Fippy? Darkpaw");
    CHECK(v.cards[4].rarity == "Rare");
    CHECK(v.cards[4].foil);
    CHECK(v.cards[4].border == Border::foil);

    // A loot card (product type 7 by inheritance in the real file) is tagged loot, not foil, with its rarity's border.
    CHECK(v.cards[5].loot);
    CHECK_FALSE(v.cards[5].foil);
    CHECK(v.cards[5].border == Border::common);

    CHECK(v.cards[6].rarity == "Rarity 70047");
    CHECK(v.cards[6].border == Border::other);

    CHECK(v.cards[7].product);
    CHECK(v.cards[7].rarity == "Pack");
    CHECK(v.cards[7].border == Border::other);

    // The foil printing counts as rare and as a foil; the loot card as common (not shown) and as loot.
    CHECK(v.summary == "2 rare, 1 uncommon, 1 other, 1 foil, 1 loot, 1 product");
    CHECK(v.more == 0);
    CHECK(v.can_open_another);
    CHECK(v.another_name == "Booster Pack");

    // Without pictures asked for (the window is closed or on another tab), none are.
    asked.clear();
    const View closed = build(in, &db, nullptr);
    CHECK(asked.empty());
    CHECK(closed.cards[3].picture.path.empty());

    // None left of the product, or not ready: no "Open another".
    Inputs none = in;
    none.products = {};
    CHECK_FALSE(build(none, &db, nullptr).can_open_another);
    Inputs busy = in;
    busy.status.session.phase = session::Phase::syncing;
    CHECK_FALSE(build(busy, &db, nullptr).can_open_another);

    // A delivery that is not ours names the server's source, made printable.
    const Delivery theirs = delivery_from("server\x1b text", got, std::nullopt);
    Inputs other = in;
    other.delivery = &theirs;
    const View w = build(other, &db, nullptr);
    CHECK(w.source_line == "server? text: 8 items");
    CHECK_FALSE(w.can_open_another);
}

TEST_CASE("view: the summary") {
    Summary s;
    CHECK(summary_text(s).empty());
    s.common = 15;
    CHECK(summary_text(s) == "15 common");
    s.rare = 1;
    s.uncommon = 3;
    s.foil = 1;
    s.loot = 1;
    CHECK(summary_text(s) == "1 rare, 3 uncommon, 1 foil, 1 loot");
    s.products = 2;
    CHECK(summary_text(s) == "1 rare, 3 uncommon, 1 foil, 1 loot, 2 products");
    s.ultra_rare = 1; // first: the rarest
    CHECK(summary_text(s) == "1 ultra rare, 1 rare, 3 uncommon, 1 foil, 1 loot, 2 products");

    // An Ultra Rare and a Fixed card delivered: counted as ultra rare and as other.
    cards::CardDb db = make_db();
    db.add(record(4001, "Big One", 0, kRarityUltraRare));
    db.add(record(4002, "Cyndra", 0, kRarityFixed));
    const std::vector<session::OwnedInstance> special = {instance(4001, 1), instance(4002, 2), instance(kCommonCard, 3)};
    const Summary counted = summarize(delivery_from("", special, std::nullopt), &db);
    CHECK(counted.ultra_rare == 1);
    CHECK(counted.other == 1);
    CHECK(counted.common == 1);
    CHECK(summary_text(counted) == "1 ultra rare, 1 other");

    // Without card data: names are numbers and there is no summary.
    const std::vector<session::OwnedInstance> got = {instance(kCommonCard, 1), instance(kFoilOfRare, 2)};
    const Delivery d = delivery_from("", got, std::nullopt);
    Inputs in;
    in.delivery = &d;
    const View v = build(in, nullptr, nullptr);
    CHECK(v.source_line == "the server: 2 cards");
    CHECK(v.summary.empty());
    REQUIRE(v.cards.size() == 2);
    CHECK(v.cards[0].name == "archetype 2001");
    CHECK(v.cards[0].border == Border::other);
    CHECK(v.cards[1].foil); // by its ID digit
    CHECK(v.cards[1].border == Border::foil);
}

TEST_CASE("view: the status line") {
    StatusFacts f;
    Status s = status(f);
    CHECK(s.kind == StatusKind::not_announced);
    CHECK_FALSE(s.can_connect);

    f.service = text::Service::unusable;
    f.announce_reason = "bad\nreason";
    s = status(f);
    CHECK(s.kind == StatusKind::unusable);
    CHECK(s.text == "The server's card game announcement is unusable: bad?reason");

    f.service = text::Service::usable;
    s = status(f);
    CHECK(s.kind == StatusKind::needs_client_dir);
    CHECK(s.can_connect);

    f.client_dir_set = true;
    s = status(f);
    CHECK(s.kind == StatusKind::idle);
    CHECK(s.text == "Not connected.");
    CHECK(s.can_connect);
    CHECK_FALSE(s.can_close);

    f.session.phase = session::Phase::logging_in;
    s = status(f);
    CHECK(s.kind == StatusKind::connecting);
    CHECK(s.can_close);
    CHECK_FALSE(s.can_connect);

    f.session.phase = session::Phase::syncing;
    f.session.archetypes_received = 120;
    f.session.archetypes_total = 3000;
    s = status(f);
    CHECK(s.kind == StatusKind::syncing);
    CHECK(s.text == "Receiving your collection: 120 of 3000 card kinds...");

    f.session.phase = session::Phase::failed;
    f.session.reason = "no answer\x07";
    s = status(f);
    CHECK(s.kind == StatusKind::failed);
    CHECK(s.text == "Connection failed: no answer?");
    CHECK(s.can_connect);

    f.session.phase = session::Phase::ready;
    f.session.instances = 100;
    f.cards_loaded = false;
    f.card_data = "could not be read";
    s = status(f);
    CHECK(s.kind == StatusKind::card_data);
    CHECK(s.text == "Card data: could not be read");

    f.cards_loaded = true;
    f.unopened = 4;
    s = status(f);
    CHECK(s.kind == StatusKind::ready);
    CHECK(s.text == "Connected: 96 cards, 4 unopened packs and decks");
    CHECK(s.can_close);

    f.client_dir_set = false;
    CHECK(status(f).kind == StatusKind::needs_client_dir);
    CHECK(status(f).text.find("/lon set client_dir") != std::string::npos);
    CHECK(std::string(to_string(StatusKind::needs_client_dir)) == "needs_client_dir");
}

TEST_CASE("view: the collection asks for the folder only when none is in use") {
    Inputs in;
    in.status.client_dir_set = false;
    View v = build(in, nullptr, nullptr);
    CHECK(v.folder_missing);
    CHECK(v.names_missing);

    // A folder found (or set) whose card data did not load: names are missing, the folder is not.
    in.status.client_dir_set = true;
    v = build(in, nullptr, nullptr);
    CHECK_FALSE(v.folder_missing);
    CHECK(v.names_missing);
    in.status.session.phase = session::Phase::ready;
    CHECK(status(in.status).kind == StatusKind::card_data);

    in.status.cards_loaded = true;
    v = build(in, nullptr, nullptr);
    CHECK_FALSE(v.folder_missing);
    CHECK_FALSE(v.names_missing);
}

TEST_CASE("view: the notice is made printable and cut") {
    Inputs in;
    in.notice = std::string(kMaxNoticeBytes + 50, 'x') + "\x07";
    const View v = build(in, nullptr, nullptr);
    CHECK(v.notice.size() == kMaxNoticeBytes);
    in.notice = "Cannot open\tthat.";
    CHECK(build(in, nullptr, nullptr).notice == "Cannot open?that.");
}

TEST_CASE("view: notices go when they no longer apply") {
    using session::Phase;
    CHECK(current_notice(Notice{}, Phase::ready, 0, false).empty());

    // "Connecting..." stays while connecting or logging in, and goes once synced, ready or failed (the stale line the
    // window showed under "Connected").
    const Notice connecting{"Connecting to the card service...", NoticeKind::connecting, 1'000};
    CHECK(current_notice(connecting, Phase::connecting, 1'500, false) == connecting.text);
    CHECK(current_notice(connecting, Phase::logging_in, 90'000, false) == connecting.text); // no lifetime of its own
    for (Phase gone : {Phase::syncing, Phase::ready, Phase::failed, Phase::idle})
        CHECK(current_notice(connecting, gone, 1'500, false).empty());

    // "Opening..." stays while its delivery is awaited in a ready session, at most kOpenNoticeLifetimeMs.
    const Notice opening{"Opening 1 Booster Pack...", NoticeKind::opening, 1'000};
    CHECK(current_notice(opening, Phase::ready, 1'000 + kOpenNoticeLifetimeMs - 1, true) == opening.text);
    CHECK(current_notice(opening, Phase::ready, 1'000 + kOpenNoticeLifetimeMs, true).empty()); // given up
    CHECK_FALSE(open_wait_over(1'000, 1'000 + kOpenNoticeLifetimeMs - 1));
    CHECK(open_wait_over(1'000, 1'000 + kOpenNoticeLifetimeMs));
    CHECK(current_notice(opening, Phase::ready, 1'500, false).empty()); // the delivery came
    CHECK(current_notice(opening, Phase::failed, 1'500, true).empty()); // the connection failed meanwhile

    // A refusal or a result: for kNoticeLifetimeMs.
    const Notice refusal{"The list of packs changed; nothing was opened.", NoticeKind::report, 5'000};
    CHECK(current_notice(refusal, Phase::ready, 5'000, false) == refusal.text);
    CHECK(current_notice(refusal, Phase::ready, 5'000 + kNoticeLifetimeMs - 1, false) == refusal.text);
    CHECK(current_notice(refusal, Phase::ready, 5'000 + kNoticeLifetimeMs, false).empty());
    CHECK(current_notice(refusal, Phase::idle, 6'000, false) == refusal.text); // whatever the state
}

TEST_CASE("view: the revision moves only when the content changed") {
    Model m;
    const std::uint64_t first = m.revision();
    CHECK_FALSE(m.set(View{}));
    CHECK(m.revision() == first);

    View v;
    v.notice = "hello";
    CHECK(m.set(v));
    const std::uint64_t second = m.revision();
    CHECK(second != first);
    CHECK_FALSE(m.set(v));
    CHECK(m.revision() == second);

    v.open_serial = 1; // a /lon asking for the window
    CHECK(m.set(v));
    CHECK(m.revision() != second);
    CHECK(m.view().open_serial == 1);
}
