// A card's detail in the window and in /lon card (lon_view.h "A card's detail"), and the Collection's search over the
// keywords and the rules text.
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "lon_view.h"

using namespace lon;
using namespace lon::view;

namespace {

constexpr std::int32_t kUnitType = 100004294;
constexpr std::int32_t kUnitValue = 70064;
constexpr std::int32_t kWolf = 5001;
constexpr std::int32_t kPack = 5002;
constexpr std::int32_t kBare = 5003;
constexpr std::int32_t kFoilWolf = kWolf + cards::kFoilOffset;
constexpr std::int32_t kFrenzy = 70403;

cards::CardRecord record(std::int32_t id, const std::string& name) {
    cards::CardRecord r;
    r.id = id;
    r.has_properties = true;
    r.properties[cards::kKeyName] = name;
    return r;
}

cards::CardDb make_db() {
    cards::CardDb db;
    cards::CardRecord unit = record(kUnitType, "Unit");
    unit.properties[cards::kKeyCardType] = kUnitValue;
    db.add(unit);
    cards::CardRecord wolf = record(kWolf, "Gray Wolf");
    wolf.properties[cards::kKeyParent] = kUnitType;
    wolf.properties[cards::kKeyCardType] = kUnitValue;
    wolf.properties[cards::kKeySet] = 1;
    wolf.properties[cards::kKeyCollectorNumber] = 10;
    wolf.properties[cards::kKeyRarity] = kRarityCommon;
    wolf.properties[detail::kKeyCost] = 2;
    wolf.properties[detail::kKeyAttack] = 3;
    wolf.properties[detail::kKeyDamageBonus] = 1;
    wolf.properties[detail::kKeyHealth] = 4;
    wolf.properties[detail::kKeyClass] = 70005;
    wolf.properties[detail::kKeyTraits] = std::vector<std::int32_t>{70005, detail::kTraitLight};
    wolf.properties[detail::kKeyKeywords] = std::vector<std::int32_t>{kFrenzy};
    wolf.properties[detail::kKeyRulesText] = std::string("[MAIN] Howl at the <b>moon</b>.\nRun.");
    wolf.properties[detail::kKeyFlavorText] = std::string("Awoo.");
    db.add(wolf);
    cards::CardRecord pack = record(kPack, "Booster Pack");
    pack.properties[cards::kKeyProductType] = cards::kProductPack;
    pack.properties[cards::kKeySet] = 16; // a set the game does not name
    pack.properties[detail::kKeyRulesText] = std::string("Holds cards.");
    db.add(pack);
    db.add(record(kBare, "Bare"));
    return db;
}

void own(session::Archetypes& owned, std::int32_t archetype, std::size_t n, std::size_t untradable = 0) {
    for (std::size_t i = 0; i < n; ++i)
        owned[archetype][session::InstanceKey{0, static_cast<std::int32_t>(i + 1)}] = i >= untradable;
}

} // namespace

TEST_CASE("detail view: how many you have") {
    session::Archetypes owned;
    own(owned, kWolf, 3, 1);
    const Owned wolf = owned_of(owned, kWolf);
    CHECK(wolf == Owned{true, 3, 1});
    CHECK(owned_of(owned, kPack) == Owned{true, 0, 0});
    CHECK_FALSE(Owned{}.known);
}

TEST_CASE("detail view: a card") {
    const cards::CardDb db = make_db();
    std::vector<std::int32_t> asked;
    const PictureFor pictures = [&](std::int32_t a) {
        asked.push_back(a);
        return Picture{"cache/" + std::to_string(a) + ".jpg", false};
    };

    const DetailView v = detail_view(&db, kWolf, Owned{true, 3, 1}, pictures);
    CHECK(v.found);
    CHECK(v.archetype == kWolf);
    CHECK(v.name == "Gray Wolf");
    CHECK(v.type_line == "Unit, Animal");
    CHECK(v.card_class == "Scout");
    CHECK(v.alignment == "Light");
    CHECK(v.stats == std::vector<Fact>{{"Cost", "2"}, {"Attack", "3"}, {"Damage bonus", "+1"}, {"Health", "4"}});
    CHECK(v.keywords == std::vector<std::string>{"Frenzy"});
    CHECK(v.rules.size() == 2);
    CHECK(v.flavor.size() == 1);
    CHECK(v.set_line == "Oathbound #10");
    CHECK(v.rarity == "Common");
    CHECK_FALSE(v.foil);
    CHECK(v.owned == "You have 3 (1 not tradable)");
    CHECK(v.picture.path == "cache/5001.jpg");
    CHECK(asked == std::vector<std::int32_t>{kWolf});

    const DetailView foil = detail_view(&db, kFoilWolf, Owned{true, 0, 0}, {});
    CHECK(foil.found);
    CHECK(foil.foil);
    CHECK(foil.name == "Gray Wolf");
    CHECK(foil.owned == "You have none");
    CHECK(foil.picture.path.empty());

    const DetailView pack = detail_view(&db, kPack, Owned{}, {});
    CHECK(pack.product);
    CHECK(pack.rarity == "Pack");
    CHECK(pack.set_line == "Set 16"); // no collector number
    CHECK(pack.owned.empty());        // not known before the collection is there

    const DetailView bare = detail_view(&db, kBare, Owned{}, {});
    CHECK(bare.found);
    CHECK(bare.set_line.empty());
    CHECK(bare.stats.empty());

    const DetailView missing = detail_view(&db, 777, Owned{}, {});
    CHECK_FALSE(missing.found);
    CHECK(missing.name == "archetype 777");

    const DetailView no_data = detail_view(nullptr, kFoilWolf, Owned{}, {});
    CHECK_FALSE(no_data.found);
    CHECK(no_data.foil);
}

TEST_CASE("detail view: the place a detail asks for, checked against the card the window expects") {
    const cards::CardDb db = make_db();
    session::Archetypes owned;
    own(owned, kWolf, 1);
    own(owned, kPack, 1);
    std::vector<CollectionEntry> entries = collection_entries(owned, &db);
    Filter by_name;
    by_name.sort = SortOrder::name;
    std::vector<std::size_t> order = select(entries, by_name); // Booster Pack, Gray Wolf
    CHECK(detail_place(entries, order, 1, kWolf) == DetailPlace{kWolf, 2});
    CHECK(detail_place(entries, order, 1, 0) == DetailPlace{kWolf, 2}); // any card (after a step)
    CHECK(detail_place(entries, order, 2, 0) == DetailPlace{std::nullopt, 2});
    CHECK(detail_place(entries, order, -1, 0) == DetailPlace{std::nullopt, 2});

    // the list built again under the window: another card at the clicked place gives none
    by_name.search = "wolf";
    order = select(entries, by_name); // Gray Wolf only
    CHECK(detail_place(entries, order, 0, kPack) == DetailPlace{std::nullopt, 1});
    CHECK(detail_place(entries, order, 0, kWolf) == DetailPlace{kWolf, 1});

    const std::vector<std::int32_t> shown{kPack, kWolf};
    CHECK(detail_place(shown, 1, kWolf) == DetailPlace{kWolf, 2});
    CHECK(detail_place(shown, 1, kPack) == DetailPlace{std::nullopt, 2});
    CHECK(detail_place(shown, 5, 0) == DetailPlace{std::nullopt, 2});
}

TEST_CASE("detail view: /lon card's lines") {
    const cards::CardDb db = make_db();
    const std::vector<std::string> lines = card_lines(detail_view(&db, kWolf, Owned{true, 1, 0}, {}), 2);
    REQUIRE(lines.size() == 9);
    CHECK(lines[0] == "Gray Wolf (Common, Oathbound #10)");
    CHECK(lines[1] == "  Unit, Animal; Scout; Light");
    CHECK(lines[2] == "  Cost 2, Attack 3, Damage bonus +1, Health 4");
    CHECK(lines[3] == "  Keywords: Frenzy");
    CHECK(lines[4] == "  [MAIN] Howl at the moon.");
    CHECK(lines[5] == "  Run.");
    CHECK(lines[6] == "  \"Awoo.\"");
    CHECK(lines[7] == "  You have 1.");
    CHECK(lines[8] == "  2 other cards match.");

    CHECK(card_lines(detail_view(&db, kWolf, Owned{}, {}), 0, 3).size() == 3); // capped
    const std::vector<std::string> unknown = card_lines(detail_view(nullptr, 42, Owned{}, {}), 0);
    REQUIRE(unknown.size() == 2);
    CHECK(unknown[0] == "archetype 42");
    CHECK(unknown[1] == "  No card data for this card.");
}

TEST_CASE("detail view: the Collection's search takes keywords and rules text") {
    const cards::CardDb db = make_db();
    session::Archetypes owned;
    own(owned, kWolf, 1);
    own(owned, kPack, 1);
    const std::vector<CollectionEntry> entries = collection_entries(owned, &db);
    auto pick = [&](const std::string& text) {
        Filter f;
        f.search = text;
        std::vector<std::int32_t> out;
        for (std::size_t i : select(entries, f)) out.push_back(entries[i].archetype);
        return out;
    };
    CHECK(pick("MOON") == std::vector<std::int32_t>{kWolf});    // rules text, any letter case
    CHECK(pick("frenzy") == std::vector<std::int32_t>{kWolf});  // a keyword
    CHECK(pick("holds") == std::vector<std::int32_t>{kPack});   // a product's text
    CHECK(pick("booster") == std::vector<std::int32_t>{kPack}); // the name, as before
    CHECK(pick("awoo").empty());                                // not the flavor text
}
