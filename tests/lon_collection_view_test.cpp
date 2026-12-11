// The card window's Collection tab (lon_view.h "Collection tab"): entries, filters, sorts, windows of the order,
// totals, the place of a card after a rebuild, and a large collection.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "lon_view.h"

using namespace lon;
using namespace lon::view;

namespace {

constexpr std::int32_t kUnitType = 100004294; // the card data's type record "Unit" (a parent)
constexpr std::int32_t kUnitTypeValue = 70064;
constexpr std::int32_t kWolf = 3001;      // set 1 #10, common, x3 (one not tradable)
constexpr std::int32_t kDireWolf = 3002;  // set 1 #5, uncommon
constexpr std::int32_t kFippy = 3003;     // set 2 #1, rare, name with a control character
constexpr std::int32_t kAardvark = 3004;  // set 2 #1 (a tie with Fippy on set and number), common
constexpr std::int32_t kOdd = 3005;       // no set, a rarity without a name
constexpr std::int32_t kLoot = 3006;      // set 1 #20, a loot card
constexpr std::int32_t kPack = 3007;      // set 1, a booster pack, x2
constexpr std::int32_t kFoilWolf = kWolf + cards::kFoilOffset; // a foil printing of the wolf

cards::CardRecord record(std::int32_t id, const std::string& name) {
    cards::CardRecord r;
    r.id = id;
    r.has_properties = true;
    r.properties[cards::kKeyName] = name;
    return r;
}

cards::CardRecord card(std::int32_t id, const std::string& name, std::int32_t set, std::int32_t number,
                       std::int32_t rarity) {
    cards::CardRecord r = record(id, name);
    if (set != 0) r.properties[cards::kKeySet] = set;
    if (number != 0) r.properties[cards::kKeyCollectorNumber] = number;
    if (rarity != 0) r.properties[cards::kKeyRarity] = rarity;
    r.properties[cards::kKeyParent] = kUnitType;
    r.properties[cards::kKeyCardType] = kUnitTypeValue; // the cards carry the value too, as in the real file
    return r;
}

cards::CardDb make_db() {
    cards::CardDb db;
    cards::CardRecord unit = record(kUnitType, "Unit");
    unit.properties[cards::kKeyCardType] = kUnitTypeValue;
    db.add(unit);
    db.add(card(kWolf, "Gray Wolf", 1, 10, kRarityCommon));
    db.add(card(kDireWolf, "Savage Dire Wolf", 1, 5, kRarityUncommon));
    db.add(card(kFippy, "Fippy\x07 Darkpaw", 2, 1, kRarityRare));
    db.add(card(kAardvark, "Aardvark", 2, 1, kRarityCommon));
    cards::CardRecord odd = card(kOdd, "Odd One", 0, 0, 70047); // a rarity without a name
    odd.properties[cards::kKeyCardType] = 70099; // no type record holds it
    db.add(odd);
    cards::CardRecord loot = card(kLoot, "Lightstone", 1, 20, kRarityCommon);
    loot.properties[cards::kKeyProductType] = cards::kProductFoilA;
    loot.properties[cards::kKeyLootGame] = 70001;
    db.add(loot);
    cards::CardRecord pack = record(kPack, "Booster Pack");
    pack.properties[cards::kKeyProductType] = cards::kProductPack;
    pack.properties[cards::kKeySet] = 1;
    db.add(pack);
    return db;
}

void own(session::Archetypes& owned, std::int32_t archetype, std::size_t n, std::size_t untradable = 0) {
    for (std::size_t i = 0; i < n; ++i)
        owned[archetype][session::InstanceKey{0, static_cast<std::int32_t>(i + 1)}] = i >= untradable;
}

session::Archetypes make_owned() {
    session::Archetypes owned;
    own(owned, kWolf, 3, 1);
    own(owned, kDireWolf, 1);
    own(owned, kFippy, 1);
    own(owned, kAardvark, 1);
    own(owned, kOdd, 1);
    own(owned, kLoot, 1);
    own(owned, kPack, 2);
    own(owned, kFoilWolf, 1);
    return owned;
}

std::vector<std::int32_t> ids(std::span<const CollectionEntry> entries, std::span<const std::size_t> order) {
    std::vector<std::int32_t> out;
    for (std::size_t i : order) out.push_back(entries[i].archetype);
    return out;
}

const CollectionEntry& entry(const std::vector<CollectionEntry>& entries, std::int32_t archetype) {
    for (const CollectionEntry& e : entries) {
        if (e.archetype == archetype) return e;
    }
    FAIL("no entry for " << archetype);
    return entries.front();
}

} // namespace

TEST_CASE("collection: names of filters, sorts and keys") {
    for (KindFilter k : {KindFilter::all, KindFilter::cards, KindFilter::loot, KindFilter::products})
        CHECK(kind_filter_from(to_string(k)) == k);
    for (RarityFilter r : {RarityFilter::all, RarityFilter::common, RarityFilter::uncommon, RarityFilter::rare,
                           RarityFilter::ultra_rare, RarityFilter::promo, RarityFilter::fixed, RarityFilter::raid,
                           RarityFilter::other})
        CHECK(rarity_filter_from(to_string(r)) == r);
    for (SortOrder s : {SortOrder::set, SortOrder::name, SortOrder::rarity, SortOrder::count})
        CHECK(sort_order_from(to_string(s)) == s);
    CHECK_FALSE(kind_filter_from("All"));
    CHECK_FALSE(sort_order_from(""));
    CHECK(filter_key_from("search") == FilterKey::search);
    CHECK(filter_key_from("foil") == FilterKey::foil);
    CHECK_FALSE(filter_key_from("type"));
    CHECK(tab_from("collection") == Tab::collection);
    CHECK(std::string(to_string(Tab::collection)) == "collection");
    CHECK(action_from("filter") == Action::filter);
    CHECK(action_from("clear") == Action::clear);

    CHECK(search_text("  wolf  ") == "wolf");
    CHECK(search_text("a\tb") == "a?b");
    CHECK(search_text(std::string(kMaxSearchBytes + 10, 'x')).size() == kMaxSearchBytes);
    CHECK(search_text("   ").empty());
    CHECK(set_label(3) == "Inquisitor"); // the game's set filter names sets 1 to 15
    CHECK(set_label(16) == "Set 16");
    CHECK(set_label(0).empty());

    Filter f;
    CHECK_FALSE(f.narrows());
    f.sort = SortOrder::name;
    CHECK_FALSE(f.narrows()); // the sort is not a filter
    f.set = 2;
    CHECK(f.narrows());
}

TEST_CASE("collection: entries") {
    const cards::CardDb db = make_db();
    const std::vector<CollectionEntry> entries = collection_entries(make_owned(), &db);
    CHECK(entries.size() == 8);

    const CollectionEntry& wolf = entry(entries, kWolf);
    CHECK(wolf.name == "Gray Wolf");
    CHECK(wolf.folded == "gray wolf");
    CHECK(wolf.set == 1);
    CHECK(wolf.number == 10);
    CHECK(wolf.rarity_text == "Common");
    CHECK(wolf.border == Border::common);
    CHECK(wolf.type == "Unit");
    CHECK(wolf.count == 3);
    CHECK(wolf.untradable == 1);

    CHECK(entry(entries, kFippy).name == "Fippy? Darkpaw"); // made printable

    const CollectionEntry& foil = entry(entries, kFoilWolf); // no record: the base card's name, set and rarity
    CHECK(foil.name == "Gray Wolf");
    CHECK(foil.set == 1);
    CHECK(foil.foil);
    CHECK(foil.border == Border::foil);

    const CollectionEntry& loot = entry(entries, kLoot);
    CHECK(loot.loot);
    CHECK_FALSE(loot.foil);

    const CollectionEntry& pack = entry(entries, kPack);
    CHECK(pack.product);
    CHECK(pack.rarity_text == "Pack");
    CHECK(pack.type.empty());

    CHECK(entry(entries, kOdd).type == "Type 70099");
    CHECK(entry(entries, kOdd).rarity_text == "Rarity 70047");

    // Without card data: numbers for names, nothing else.
    const std::vector<CollectionEntry> bare = collection_entries(make_owned(), nullptr);
    CHECK(entry(bare, kWolf).name == "archetype 3001");
    CHECK(entry(bare, kFoilWolf).foil);

    // An archetype with no instances left is not an entry.
    session::Archetypes owned = make_owned();
    owned[kWolf].clear();
    CHECK(collection_entries(owned, &db).size() == 7);

    CHECK(owned_sets(entries) == std::vector<std::int32_t>{1, 2});
}

TEST_CASE("collection: each filter alone and combined") {
    const cards::CardDb db = make_db();
    const std::vector<CollectionEntry> entries = collection_entries(make_owned(), &db);
    auto pick = [&](const Filter& f) { return ids(entries, select(entries, f)); };

    Filter all;
    all.sort = SortOrder::name;
    CHECK(pick(all).size() == 8);

    Filter search = all;
    search.search = "WOLF";
    CHECK(pick(search) == std::vector<std::int32_t>{kWolf, kFoilWolf, kDireWolf});

    Filter cards_only = all;
    cards_only.kind = KindFilter::cards;
    CHECK(pick(cards_only) == std::vector<std::int32_t>{kAardvark, kFippy, kWolf, kFoilWolf, kOdd, kDireWolf});
    Filter loot = all;
    loot.kind = KindFilter::loot;
    CHECK(pick(loot) == std::vector<std::int32_t>{kLoot});
    Filter products = all;
    products.kind = KindFilter::products;
    CHECK(pick(products) == std::vector<std::int32_t>{kPack});

    Filter common = all;
    common.rarity = RarityFilter::common;
    CHECK(pick(common) == std::vector<std::int32_t>{kAardvark, kWolf, kFoilWolf, kLoot});
    Filter rare = all;
    rare.rarity = RarityFilter::rare;
    CHECK(pick(rare) == std::vector<std::int32_t>{kFippy});
    Filter other = all;
    other.rarity = RarityFilter::other;
    CHECK(pick(other) == std::vector<std::int32_t>{kPack, kOdd});

    Filter foil = all;
    foil.foil_only = true;
    CHECK(pick(foil) == std::vector<std::int32_t>{kFoilWolf});

    Filter set2 = all;
    set2.set = 2;
    CHECK(pick(set2) == std::vector<std::int32_t>{kAardvark, kFippy});

    Filter combined = all;
    combined.search = "wolf";
    combined.rarity = RarityFilter::common;
    combined.kind = KindFilter::cards;
    combined.set = 1;
    CHECK(pick(combined) == std::vector<std::int32_t>{kWolf, kFoilWolf});
    combined.foil_only = true;
    CHECK(pick(combined) == std::vector<std::int32_t>{kFoilWolf});
    combined.set = 2;
    CHECK(pick(combined).empty());
}

TEST_CASE("collection: the named rarities each have a filter; other takes the rest") {
    auto made = [](std::int32_t archetype, std::int32_t rarity, bool product = false) {
        CollectionEntry e;
        e.archetype = archetype;
        e.rarity = rarity;
        e.product = product;
        e.count = 1;
        return e;
    };
    const std::vector<CollectionEntry> entries = {
        made(1, kRarityCommon), made(2, kRarityUltraRare), made(3, kRarityPromo), made(4, kRarityFixed),
        made(5, kRarityRaid),   made(6, kRarityEq),        made(7, 70047),        made(8, 0, true),
    };
    auto pick = [&](RarityFilter r) {
        Filter f;
        f.rarity = r;
        return ids(entries, select(entries, f));
    };
    CHECK(pick(RarityFilter::ultra_rare) == std::vector<std::int32_t>{2});
    CHECK(pick(RarityFilter::promo) == std::vector<std::int32_t>{3});
    CHECK(pick(RarityFilter::fixed) == std::vector<std::int32_t>{4});
    CHECK(pick(RarityFilter::raid) == std::vector<std::int32_t>{5});
    CHECK(pick(RarityFilter::other) == std::vector<std::int32_t>{6, 7, 8}); // EQ, unnamed, a product
    CHECK(pick(RarityFilter::all).size() == entries.size());

    // The rarity sort: Ultra Rare first, then Rare, Uncommon, Common, the rest, products last.
    Filter by;
    by.sort = SortOrder::rarity;
    CHECK(ids(entries, select(entries, by)) == std::vector<std::int32_t>{2, 1, 3, 4, 5, 6, 7, 8});
}

TEST_CASE("collection: every sort, ties on the archetype number") {
    const cards::CardDb db = make_db();
    const std::vector<CollectionEntry> entries = collection_entries(make_owned(), &db);
    Filter f;
    // set and number; Aardvark and Fippy share set 2 #1 (the name decides); the wolf and its foil share everything
    // (the number decides); no set last.
    f.sort = SortOrder::set;
    CHECK(ids(entries, select(entries, f)) ==
          std::vector<std::int32_t>{kPack, kDireWolf, kWolf, kFoilWolf, kLoot, kAardvark, kFippy, kOdd});
    f.sort = SortOrder::name;
    CHECK(ids(entries, select(entries, f)) ==
          std::vector<std::int32_t>{kAardvark, kPack, kFippy, kWolf, kFoilWolf, kLoot, kOdd, kDireWolf});
    // rare first, then uncommon, common, unnamed rarities, products last
    f.sort = SortOrder::rarity;
    CHECK(ids(entries, select(entries, f)) ==
          std::vector<std::int32_t>{kFippy, kDireWolf, kAardvark, kWolf, kFoilWolf, kLoot, kOdd, kPack});
    // most owned first; the ones with one each by name, then number
    f.sort = SortOrder::count;
    CHECK(ids(entries, select(entries, f)) ==
          std::vector<std::int32_t>{kWolf, kPack, kAardvark, kFippy, kFoilWolf, kLoot, kOdd, kDireWolf});
}

TEST_CASE("collection: windows of the order") {
    const cards::CardDb db = make_db();
    const std::vector<CollectionEntry> entries = collection_entries(make_owned(), &db);
    Filter f;
    f.sort = SortOrder::name;
    const std::vector<std::size_t> order = select(entries, f);

    std::vector<std::int32_t> asked;
    const PictureFor pictures = [&asked](std::int32_t a) {
        asked.push_back(a);
        return Picture{"cache/" + std::to_string(a) + ".jpg", false};
    };
    std::vector<Cell> w = cells(entries, order, 2, 3, pictures);
    REQUIRE(w.size() == 3);
    CHECK(w[0].index == 2);
    CHECK(w[0].archetype == kFippy);
    CHECK(w[1].archetype == kWolf);
    CHECK(w[1].count_label == "x3");
    CHECK(w[0].count_label.empty());
    CHECK(w[1].tip == "Gray Wolf\nOathbound #10, Common, Unit\nOwned: 3 (1 not tradable)");
    CHECK(w[2].tip == "Gray Wolf\nOathbound #10, Common, Unit, foil\nOwned: 1");
    CHECK(w[1].picture.path == "cache/3001.jpg");
    CHECK(asked == std::vector<std::int32_t>{kFippy, kWolf, kFoilWolf}); // only these

    CHECK(cells(entries, order, 0, 0, nullptr).empty());
    CHECK(cells(entries, order, order.size(), 5, nullptr).empty());
    CHECK(cells(entries, order, 1'000'000, 5, nullptr).empty());
    CHECK(cells(entries, order, 6, 1'000'000, nullptr).size() == 2); // to the end
    CHECK(cells(entries, order, 0, static_cast<std::size_t>(-1), nullptr).size() == order.size());
    CHECK(cells(entries, {}, 0, 10, nullptr).empty());
    asked.clear();
    CHECK(cells(entries, order, 0, 3, nullptr)[0].picture.path.empty());
    CHECK(asked.empty());
}

TEST_CASE("collection: totals") {
    const cards::CardDb db = make_db();
    const std::vector<CollectionEntry> entries = collection_entries(make_owned(), &db);
    Filter f;
    f.search = "wolf";
    const CollectionTotals t = collection_totals(entries, select(entries, f));
    CHECK(t == CollectionTotals{8, 11, 3});
    CHECK(totals_text(t, true) == "8 kinds, 11 cards; 3 shown");
    CHECK(totals_text(t, false) == "8 kinds, 11 cards");
    CHECK(totals_text(CollectionTotals{1, 1, 1}, false) == "1 kind, 1 card");
    CHECK(collection_totals({}, {}) == CollectionTotals{});

    // The view carries them, with the header.
    Inputs in;
    in.collection_totals = t;
    in.filter = f;
    in.owned_kinds = 8;
    const std::vector<std::int32_t> sets = owned_sets(entries);
    in.sets = sets;
    const View v = build(in, &db, nullptr);
    CHECK(v.collection_header == "8 kinds, 11 cards; 3 shown");
    CHECK(v.owned_kinds == 8);
    CHECK(v.sets == sets);
    CHECK(v.filter == f);
}

TEST_CASE("collection: a rebuild keeps the place of a card") {
    const cards::CardDb db = make_db();
    session::Archetypes owned = make_owned();
    Filter f;
    f.sort = SortOrder::name;
    std::vector<CollectionEntry> entries = collection_entries(owned, &db);
    std::vector<std::size_t> order = select(entries, f);
    CHECK(position_of(entries, order, kLoot) == 5);

    // A delivery adds two cards that sort before it; a removal takes one away.
    own(owned, 3100, 1); // no record: named "archetype 3100", which sorts right after "aardvark"
    owned.erase(kAardvark);
    entries = collection_entries(owned, &db);
    order = select(entries, f);
    CHECK(position_of(entries, order, kLoot) == 5); // archetype 3100 came in front, Aardvark went
    CHECK(position_of(entries, order, kAardvark) == std::nullopt);

    Filter narrow = f;
    narrow.kind = KindFilter::products;
    const std::vector<std::size_t> few = select(entries, narrow);
    CHECK_FALSE(position_of(entries, few, kLoot)); // filtered out
}

TEST_CASE("collection: the model builds only what changed") {
    const cards::CardDb db = make_db();
    session::Archetypes owned = make_owned();
    CollectionModel m;
    CHECK(m.revision() == 0);

    // Not ready: nothing to drop, nothing moves.
    CHECK_FALSE(m.ensure(nullptr, &db));
    CHECK(m.revision() == 0);

    CHECK(m.ensure(&owned, &db));
    const std::uint64_t built = m.revision();
    CHECK(m.entries().size() == 8);
    CHECK(m.order().size() == 8);
    CHECK(m.sets() == std::vector<std::int32_t>{1, 2});
    CHECK(m.totals() == CollectionTotals{8, 11, 8});
    CHECK_FALSE(m.ensure(&owned, &db)); // nothing changed
    CHECK(m.revision() == built);

    // A filter: the order again, the same entries.
    FilterValue wolf;
    wolf.text = "  Wolf ";
    CHECK(m.apply(FilterKey::search, wolf));
    CHECK(m.filter().search == "Wolf");
    CHECK_FALSE(m.apply(FilterKey::search, wolf)); // the same again: no change
    CHECK(m.ensure(&owned, &db));
    CHECK(m.order().size() == 3);
    CHECK(m.totals().shown == 3);

    // Values that do not fit their key change nothing.
    FilterValue bad;
    bad.text = "everything";
    CHECK_FALSE(m.apply(FilterKey::kind, bad));
    CHECK_FALSE(m.apply(FilterKey::sort, bad));
    bad.number = -1;
    CHECK_FALSE(m.apply(FilterKey::set, bad));
    bad.number = std::int64_t{1} << 40;
    CHECK_FALSE(m.apply(FilterKey::set, bad));
    CHECK_FALSE(m.ensure(&owned, &db));

    FilterValue v;
    v.text = "name";
    CHECK(m.apply(FilterKey::sort, v));
    v.number = 2;
    CHECK(m.apply(FilterKey::set, v));
    v.flag = true;
    CHECK(m.apply(FilterKey::foil, v));
    v.text = "loot";
    CHECK(m.apply(FilterKey::kind, v));
    v.text = "rare";
    CHECK(m.apply(FilterKey::rarity, v));
    CHECK(m.filter().narrows());

    // Clear: every filter back to All, the sort stays.
    CHECK(m.clear_filters());
    CHECK_FALSE(m.filter().narrows());
    CHECK(m.filter().sort == SortOrder::name);
    CHECK_FALSE(m.clear_filters());
    CHECK(m.ensure(&owned, &db));
    CHECK(m.order().size() == 8);

    // The collection changed: entries again, only after being told.
    own(owned, 3100, 1);
    CHECK_FALSE(m.ensure(&owned, &db)); // not told yet
    m.collection_changed();
    CHECK(m.ensure(&owned, &db));
    CHECK(m.entries().size() == 9);

    // Not ready any more: dropped, then built again once ready.
    const std::uint64_t before = m.revision();
    CHECK(m.ensure(nullptr, &db));
    CHECK(m.revision() == before + 1);
    CHECK(m.entries().empty());
    CHECK(m.order().empty());
    CHECK(m.totals() == CollectionTotals{});
    CHECK_FALSE(m.ensure(nullptr, &db));
    CHECK(m.ensure(&owned, &db));
    CHECK(m.entries().size() == 9);

    // Without card data the entries are there, by number.
    m.collection_changed();
    CHECK(m.ensure(&owned, nullptr));
    CHECK(entry(m.entries(), kWolf).name == "archetype 3001");
}

TEST_CASE("collection: the view says whether the grid can be drawn") {
    Inputs in;
    in.status.session.phase = session::Phase::ready;
    in.status.cards_loaded = false; // no client_dir
    View v = build(in, nullptr, nullptr);
    CHECK(v.collection_ready);
    CHECK(v.names_missing);
    in.status.cards_loaded = true;
    in.status.session.phase = session::Phase::syncing;
    v = build(in, nullptr, nullptr);
    CHECK_FALSE(v.collection_ready);
    CHECK_FALSE(v.names_missing);
}

TEST_CASE("collection: the grid's tallest ask fits one answer") {
    // The grid shows at most kMaxVisibleGridRows whole rows; with one more cut by the scroll and a margin row either
    // side it asks for this many cells (ui/modern/lon.lua does the asking; it also clamps the ask to one answer).
    constexpr std::size_t tallest = (kMaxVisibleGridRows + 1 + 2 * kGridMarginRows) * kGridColumns;
    CHECK(tallest <= kMaxWindowCells);
    CHECK(kMaxVisibleGridRows == 9);

    session::Archetypes owned;
    for (std::int32_t a = 1; a <= 1'000; ++a) own(owned, a, 1);
    const std::vector<CollectionEntry> entries = collection_entries(owned, nullptr);
    const std::vector<std::size_t> order = select(entries, Filter{});
    // Asked from the middle: the whole ask comes back, each place once and in order.
    const std::vector<Cell> got = cells(entries, order, 500, tallest, nullptr);
    REQUIRE(got.size() == tallest);
    for (std::size_t i = 0; i < got.size(); ++i) CHECK(got[i].index == 500 + i);
    // One more than an answer holds is cut, never more: the Lua then keeps what came (no ask on every draw).
    CHECK(cells(entries, order, 500, kMaxWindowCells + 1, nullptr).size() == kMaxWindowCells);
}

TEST_CASE("collection: a grid filling any height up to the cap asks for one answer at most") {
    // The rows the window draws and asks for, as ui/modern/lon.lua works them out: first = floor(top / step),
    // last = floor((top + height) / step), plus a margin row either side. The grid's height is anything up to
    // kMaxVisibleGridRows cards with the gaps between them, plus the hover inset at both ends (less than a gap).
    for (int card = 60; card <= 400; card += 37) {
        for (int gap = 5; gap <= 14; gap += 3) {
            const int step = card + gap;
            const int inset = (gap - 1) / 2; // 2 * inset < gap, as HOVER_RING (2) against GAP (7)
            const int cap = static_cast<int>(kMaxVisibleGridRows) * step - gap + 2 * inset;
            for (int h = card; h <= cap + 22; h += 23) {
                const int height = std::min(h, cap); // (the cap itself too)
                for (int top = 0; top <= 3 * step; top += 11) {
                    const int first = top / step;
                    const int last = (top + height) / step;
                    const int asked_rows = last - first + 1 + 2 * static_cast<int>(kGridMarginRows);
                    const std::size_t asked = static_cast<std::size_t>(asked_rows) * kGridColumns;
                    INFO("card " << card << " gap " << gap << " height " << height << " top " << top);
                    REQUIRE(asked <= kMaxWindowCells);
                }
            }
        }
    }
}

TEST_CASE("collection: the view carries the grid's numbers") {
    const View v = build(Inputs{}, nullptr, nullptr);
    CHECK(v.grid.columns == kGridColumns);
    CHECK(v.grid.margin_rows == kGridMarginRows);
    CHECK(v.grid.max_window_cells == kMaxWindowCells);
    CHECK(v.grid.max_visible_rows == kMaxVisibleGridRows);
    CHECK(v.grid == GridNumbers{5, 1, 60, 9});
}

TEST_CASE("collection: chat lines") {
    const cards::CardDb db = make_db();
    const std::vector<CollectionEntry> entries = collection_entries(make_owned(), &db);
    Filter f;
    f.search = "wolf";
    const std::vector<std::string> lines = collection_lines(entries, select(entries, f), f, 2);
    REQUIRE(lines.size() == 4);
    CHECK(lines[0] == "Collection: 8 kinds, 11 cards; 3 shown matching \"wolf\"");
    CHECK(lines[1] == "  Savage Dire Wolf (Uncommon)"); // the default sort: set 1 #5 first
    CHECK(lines[2] == "  3x Gray Wolf (Common)");
    CHECK(lines[3] == "  ... and 1 more");

    Filter none;
    none.search = "zzz";
    const std::vector<std::string> empty = collection_lines(entries, select(entries, none), none);
    REQUIRE(empty.size() == 2);
    CHECK(empty[1] == "  No card matches.");
    CHECK(collection_lines({}, {}, Filter{})[1] == "  Your collection is empty.");
}

TEST_CASE("collection: a large collection stays within the bounds") {
    // About as many kinds as a full collection (some 9,400), without card data (CardDb::add resolves every card again
    // on each add, too slow for a test of this size): the bounds do not depend on it.
    constexpr std::int32_t kKinds = 10'000;
    session::Archetypes owned;
    for (std::int32_t a = 1; a <= kKinds; ++a) own(owned, a, static_cast<std::size_t>(a % 4 + 1));
    const std::vector<CollectionEntry> entries = collection_entries(owned, nullptr);
    REQUIRE(entries.size() == static_cast<std::size_t>(kKinds));

    for (SortOrder s : {SortOrder::set, SortOrder::name, SortOrder::rarity, SortOrder::count}) {
        Filter f;
        f.sort = s;
        const std::vector<std::size_t> order = select(entries, f);
        CHECK(order.size() == entries.size());
        std::size_t asked = 0;
        const PictureFor pictures = [&asked](std::int32_t) {
            ++asked;
            return Picture{};
        };
        CHECK(cells(entries, order, 0, 100'000, pictures).size() == kMaxWindowCells);
        CHECK(asked == kMaxWindowCells);
        CHECK(cells(entries, order, order.size() - 7, 100'000, nullptr).size() == 7);
    }
    Filter f;
    f.search = "9999";
    const std::vector<std::size_t> order = select(entries, f);
    CHECK(ids(entries, order) == std::vector<std::int32_t>{9999});
    const CollectionTotals t = collection_totals(entries, order);
    CHECK(t.kinds == static_cast<std::size_t>(kKinds));
    CHECK(t.cards == 25'000); // 1 + 2 + 3 + 4 per four kinds
    CHECK(t.shown == 1);
    CHECK(collection_lines(entries, select(entries, Filter{}), Filter{}).size() == text::kMaxListLines + 2);
}
