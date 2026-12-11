// Card data (lon_carddata.h): hand-made index, storage and card records, malformed ones, and the card game's own files
// when LON_CLIENT_DIR names the card game's folder.
#include <doctest/doctest.h>

#include <zlib.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "lon_carddata.h"
#include "lon_rcc.h"
#include "lon_wire.h"

using namespace lon;

namespace {

std::vector<std::byte> deflate_bytes(const std::vector<std::byte>& input) {
    uLongf size = compressBound(static_cast<uLong>(input.size()));
    std::vector<std::byte> out(size);
    const int code = compress2(reinterpret_cast<Bytef*>(out.data()), &size,
                               reinterpret_cast<const Bytef*>(input.data()), static_cast<uLong>(input.size()),
                               Z_BEST_COMPRESSION);
    REQUIRE(code == Z_OK);
    out.resize(size);
    return out;
}

// --- Value objects and card records, written the way the game's records are ---

constexpr std::int32_t kValueVersion = 4;      // what the real file carries; the reader has no version gate
constexpr std::int32_t kContainerVersion = 2;  // likewise
constexpr std::int32_t kPropertySetVersion = 1;

void value_header(wire::Writer& w, std::int32_t type) {
    w.header({cards::kValueClass, kValueVersion});
    w.compact(type);
    w.compact(1); // the ignored integer (1 in the real file)
}

using Write = std::function<void(wire::Writer&)>;

Write int_value(std::int32_t v) {
    return [v](wire::Writer& w) {
        value_header(w, cards::kValueInt);
        w.compact(v);
    };
}

Write string_value(std::string s) {
    return [s](wire::Writer& w) {
        value_header(w, cards::kValueString);
        w.string(s);
    };
}

struct Prop {
    std::int32_t key;
    Write value;
};

struct CardSpec {
    std::int32_t id = 0;
    std::vector<Prop> props;
    bool has_properties = true;
    std::int32_t version = cards::kCardVersion;
};

std::vector<std::byte> make_card(const CardSpec& spec) {
    wire::Writer w;
    w.headers({cards::kCardClass, spec.version}, cards::kCardHeaderLevels);
    w.compact(spec.id);
    w.compact(0);
    w.compact(1);
    if (spec.has_properties) {
        w.compact(cards::kNullablePresent);
        w.header({cards::kPropertyContainerClass, kContainerVersion});
        w.header({cards::kPropertySetClass, kPropertySetVersion});
        w.compact(static_cast<std::int32_t>(spec.props.size()));
        for (const Prop& p : spec.props) {
            w.compact(p.key);
            p.value(w);
        }
        for (int list = 0; list < 4; ++list) w.compact(0); // three int lists and the pair list, empty
    } else {
        w.compact(1); // null
    }
    w.compact(1);
    w.compact(0);
    return w.take();
}

struct StoreImage {
    std::vector<std::byte> index;
    std::vector<std::byte> storage;
};

// Index and storage files for records, each stored as one zlib stream (or as is with `raw` false).
StoreImage make_store(const std::vector<std::pair<std::int32_t, std::vector<std::byte>>>& records, bool raw = true) {
    StoreImage image;
    wire::Writer index;
    index.compact(0);
    index.compact(1368492446);
    wire::Writer storage_header;
    storage_header.compact(0);
    storage_header.compact(1368492446);
    image.storage = storage_header.take();
    for (const auto& [id, bytes] : records) {
        const std::vector<std::byte> stored = raw ? deflate_bytes(bytes) : bytes;
        index.compact(id);
        index.compact(static_cast<std::int32_t>(stored.size()));
        index.compact(raw ? static_cast<std::int32_t>(bytes.size()) : 0);
        index.compact(static_cast<std::int32_t>(image.storage.size()));
        image.storage.insert(image.storage.end(), stored.begin(), stored.end());
    }
    image.index = index.take();
    return image;
}

cards::RecordStore open_store(const StoreImage& image) {
    cards::RecordStore::OpenResult opened = cards::RecordStore::from_memory(image.index, image.storage);
    INFO(opened.error);
    REQUIRE(opened.store);
    return std::move(*opened.store);
}

cards::CardDb load_db(const std::vector<CardSpec>& specs) {
    std::vector<std::pair<std::int32_t, std::vector<std::byte>>> records;
    for (const CardSpec& s : specs) records.emplace_back(s.id, make_card(s));
    cards::RecordStore store = open_store(make_store(records));
    cards::CardDb::LoadResult loaded = cards::CardDb::load(store);
    REQUIRE(loaded.db);
    CHECK(loaded.failed_records == 0);
    return std::move(*loaded.db);
}

// A small family like the real one: Object <- Unit <- a unit card; Item Grant <- a loot card; a pack.
constexpr std::int32_t kObject = 100004287;
constexpr std::int32_t kUnit = 100004294;
constexpr std::int32_t kWolf = 100005656;
constexpr std::int32_t kAvatar = 100021120;
constexpr std::int32_t kItemGrant = 100005215;
constexpr std::int32_t kLoot = 100005214;
constexpr std::int32_t kPack = 5900001;
constexpr std::int32_t kUnitType = 70064;
constexpr std::int32_t kCommon = 70035;

std::vector<CardSpec> family() {
    return {
        {kObject, {{cards::kKeyName, string_value("Object")}, {cards::kKeySet, int_value(1)},
                   {cards::kKeyCollectorNumber, int_value(0)}}},
        {kUnit, {{cards::kKeyName, string_value("Unit")}, {cards::kKeyCardType, int_value(kUnitType)},
                 {cards::kKeyParent, int_value(kObject)}}},
        {kWolf, {{cards::kKeyName, string_value("Gray Wolf")}, {cards::kKeySet, int_value(2)},
                 {cards::kKeyCollectorNumber, int_value(183)}, {cards::kKeyRarity, int_value(kCommon)},
                 {cards::kKeyParent, int_value(kUnit)}}},
        {kAvatar, {{cards::kKeyName, string_value("Tahka")}, {cards::kKeyBasePrinting, string_value("100021170")},
                   {cards::kKeyParent, int_value(kUnit)}}},
        {kItemGrant, {{cards::kKeyName, string_value("Item Grant")}, {cards::kKeyProductType, int_value(7)}}},
        {kLoot, {{cards::kKeyName, string_value("A Warg Summoning Drum")}, {cards::kKeySet, int_value(1)},
                 {cards::kKeyLootGame, int_value(cards::kLootGameSecondPicture)},
                 {cards::kKeyParent, int_value(kItemGrant)}}},
        {kPack, {{cards::kKeyName, string_value("Ethernauts Booster Pack")}, {cards::kKeySet, int_value(5)},
                 {cards::kKeyProductType, int_value(cards::kProductPack)}}},
    };
}

} // namespace

TEST_CASE("Lon carddata: a card record with every value type") {
    const Write nested_int = int_value(9);
    CardSpec spec;
    spec.id = 42;
    spec.props = {
        {1, string_value("Name")},
        {2, int_value(-5)},
        {3, [](wire::Writer& w) { value_header(w, cards::kValueBool); w.compact(1); }},
        {4, [](wire::Writer& w) {
             value_header(w, cards::kValueIntList);
             w.compact(3);
             w.compact(7);
             w.compact(-1);
             w.compact(100000);
         }},
        {5, [](wire::Writer& w) {
             value_header(w, cards::kValueStringList);
             w.compact(2);
             w.string("a");
             w.string("");
         }},
        {6, [nested_int](wire::Writer& w) {
             value_header(w, cards::kValueObjectList);
             w.compact(2);
             nested_int(w);
             nested_int(w);
         }},
        {7, [](wire::Writer& w) { value_header(w, cards::kValueNullableObjectA); w.compact(1); }},
        {8, [nested_int](wire::Writer& w) {
             value_header(w, cards::kValueNullableObjectB);
             w.compact(cards::kNullablePresent);
             nested_int(w);
         }},
        {9, [nested_int](wire::Writer& w) {
             value_header(w, cards::kValueNullableObjectC);
             w.compact(cards::kNullablePresent);
             nested_int(w);
         }},
        {10, [](wire::Writer& w) {
             value_header(w, cards::kValueIntPairs);
             w.compact(2);
             w.compact(1);
             w.compact(2);
             w.compact(3);
             w.compact(4);
         }},
        {11, [nested_int](wire::Writer& w) {
             value_header(w, cards::kValueObjectMap);
             w.compact(1);
             w.compact(77);
             nested_int(w);
         }},
    };
    const std::vector<std::byte> data = make_card(spec);
    const cards::CardRecordResult result = cards::decode_card_record(data);
    INFO(result.error);
    REQUIRE(result.record);
    const cards::CardRecord& r = *result.record;
    CHECK(r.id == 42);
    CHECK(r.has_properties);
    CHECK(r.unknown_int2 == 1);
    CHECK(r.unknown_flag1 == 1);
    REQUIRE(r.properties.size() == 11);
    CHECK(std::get<std::string>(r.properties.at(1)) == "Name");
    CHECK(std::get<std::int32_t>(r.properties.at(2)) == -5);
    CHECK(std::get<bool>(r.properties.at(3)));
    CHECK(std::get<std::vector<std::int32_t>>(r.properties.at(4)) == std::vector<std::int32_t>{7, -1, 100000});
    CHECK(std::get<std::vector<std::string>>(r.properties.at(5)) == std::vector<std::string>{"a", ""});
    CHECK(std::get<cards::SkippedValue>(r.properties.at(6)).type == cards::kValueObjectList);
    CHECK(std::get<cards::SkippedValue>(r.properties.at(7)).type == cards::kValueNullableObjectA);
    CHECK(std::get<cards::SkippedValue>(r.properties.at(11)).type == cards::kValueObjectMap);

    for (std::size_t n = 0; n < data.size(); ++n) {
        INFO("prefix of " << n << " bytes");
        CHECK_FALSE(cards::decode_card_record(std::span<const std::byte>(data.data(), n)).record);
    }
    std::vector<std::byte> longer = data;
    longer.push_back(std::byte{0});
    const cards::CardRecordResult extra = cards::decode_card_record(longer);
    CHECK_FALSE(extra.record);
    CHECK(extra.error_offset == data.size());

    CardSpec empty;
    empty.id = 7;
    empty.has_properties = false;
    const cards::CardRecordResult none = cards::decode_card_record(make_card(empty));
    REQUIRE(none.record);
    CHECK_FALSE(none.record->has_properties);
    CHECK(none.record->properties.empty());
}

TEST_CASE("Lon carddata: malformed card records") {
    const auto fails = [](const CardSpec& spec) { return !cards::decode_card_record(make_card(spec)).record; };
    { // an unknown value type
        CardSpec s{1, {{1, [](wire::Writer& w) { value_header(w, 4); w.compact(0); }}}};
        CHECK(fails(s));
        CardSpec s0{1, {{1, [](wire::Writer& w) { value_header(w, 0); }}}};
        CHECK(fails(s0));
    }
    { // a nested object that is not a value object
        CardSpec s{1, {{1, [](wire::Writer& w) {
                           value_header(w, cards::kValueNullableObjectA);
                           w.compact(cards::kNullablePresent);
                           w.header({cards::kPropertySetClass, 1});
                           w.compact(0);
                       }}}};
        CHECK(fails(s));
    }
    { // a property that is not a value object
        CardSpec s{1, {{1, [](wire::Writer& w) { w.header({350, 1}); w.compact(1); w.compact(2); w.compact(3); }}}};
        CHECK(fails(s));
    }
    { // nesting deeper than the cap
        CardSpec s{1, {{1, [](wire::Writer& w) {
                           for (std::size_t i = 0; i <= cards::kMaxValueDepth + 1; ++i) {
                               value_header(w, cards::kValueNullableObjectB);
                               w.compact(cards::kNullablePresent);
                           }
                           value_header(w, cards::kValueInt);
                           w.compact(0);
                       }}}};
        CHECK(fails(s));
    }
    { // nesting up to the cap is fine
        CardSpec s{1, {{1, [](wire::Writer& w) {
                           for (std::size_t i = 0; i < cards::kMaxValueDepth; ++i) {
                               value_header(w, cards::kValueNullableObjectB);
                               w.compact(cards::kNullablePresent);
                           }
                           value_header(w, cards::kValueInt);
                           w.compact(0);
                       }}}};
        CHECK_FALSE(fails(s));
    }
    { // a key twice
        CardSpec s{1, {{1, int_value(1)}, {1, int_value(2)}}};
        CHECK(fails(s));
    }
    { // another record version
        CardSpec s{1, {}};
        s.version = 6;
        CHECK(fails(s));
    }
    { // list counts larger than the data, or negative
        CardSpec s{1, {{1, [](wire::Writer& w) { value_header(w, cards::kValueIntList); w.compact(1000); }}}};
        CHECK(fails(s));
        CardSpec n{1, {{1, [](wire::Writer& w) { value_header(w, cards::kValueStringList); w.compact(-1); }}}};
        CHECK(fails(n));
    }
    { // another class where the container or the record belongs
        std::vector<std::byte> data = make_card(CardSpec{1, {}});
        wire::Writer w;
        w.headers({cards::kCardClass, cards::kCardVersion}, cards::kCardHeaderLevels);
        w.compact(1);
        w.compact(0);
        w.compact(1);
        w.compact(cards::kNullablePresent);
        w.header({cards::kPropertySetClass, 1}); // the set without its container
        w.compact(0);
        CHECK_FALSE(cards::decode_card_record(w.data()).record);
        data[0] = std::byte{0};
        CHECK_FALSE(cards::decode_card_record(data).record);
    }
    CHECK_FALSE(cards::decode_card_record({}).record);
}

TEST_CASE("Lon carddata: index and record store") {
    const std::vector<std::byte> a = make_card(CardSpec{1, {{1, string_value("A")}}});
    const std::vector<std::byte> b = make_card(CardSpec{2, {{1, string_value("B")}}});
    {
        const StoreImage image = make_store({{1, a}, {2, b}});
        const cards::IndexResult index = cards::read_index(image.index);
        INFO(index.error);
        REQUIRE(index.index);
        CHECK(index.index->time_stamp == 1368492446);
        REQUIRE(index.index->entries.size() == 2);
        CHECK(index.index->entries[1].id == 2);
        CHECK(index.index->entries[1].raw_length == b.size());

        cards::RecordStore store = open_store(image);
        const cards::RecordResult rb = store.read(2);
        INFO(rb.error);
        REQUIRE(rb.bytes);
        CHECK(*rb.bytes == b);
        CHECK_FALSE(store.read(3).bytes);
        CHECK(store.find(1) != nullptr);
        CHECK(store.find(3) == nullptr);
    }
    { // stored as is
        cards::RecordStore store = open_store(make_store({{1, a}}, false));
        const cards::RecordResult ra = store.read(1);
        REQUIRE(ra.bytes);
        CHECK(*ra.bytes == a);
    }
    { // index: cut short, negative fields, a repeated ID
        const StoreImage image = make_store({{1, a}, {2, b}});
        for (std::size_t n = 0; n < image.index.size(); ++n) {
            const cards::IndexResult cut = cards::read_index(std::span<const std::byte>(image.index.data(), n));
            // Cuts between entries are whole indexes; a cut inside an entry or the header is not.
            if (cut.index) CHECK(cut.index->entries.size() < 2);
        }
        CHECK_FALSE(cards::read_index({}).index);
        wire::Writer w;
        w.compact(0);
        w.compact(0);
        wire::Writer negative = w;
        negative.compact(1);
        negative.compact(-4);
        negative.compact(4);
        negative.compact(6);
        CHECK_FALSE(cards::read_index(negative.data()).index);
        wire::Writer twice = w;
        for (int i = 0; i < 2; ++i) {
            twice.compact(1);
            twice.compact(4);
            twice.compact(4);
            twice.compact(6);
        }
        CHECK_FALSE(cards::read_index(twice.data()).index);
        wire::Writer partial = w;
        partial.compact(1);
        partial.compact(4);
        CHECK_FALSE(cards::read_index(partial.data()).index);
    }
    { // records outside the storage file, over the caps, damaged, or of the wrong size
        const auto store_with = [&](std::int32_t stored, std::int32_t raw, std::int32_t offset,
                                    const std::vector<std::byte>& storage) {
            wire::Writer w;
            w.compact(0);
            w.compact(0);
            w.compact(1);
            w.compact(stored);
            w.compact(raw);
            w.compact(offset);
            cards::RecordStore::OpenResult opened = cards::RecordStore::from_memory(w.data(), storage);
            REQUIRE(opened.store);
            return std::move(*opened.store);
        };
        const std::vector<std::byte> packed = deflate_bytes(a);
        const auto size = static_cast<std::int32_t>(packed.size());
        const auto raw = static_cast<std::int32_t>(a.size());
        CHECK(store_with(size, raw, 0, packed).read(1).bytes);
        CHECK_FALSE(store_with(size, raw, 1, packed).read(1).bytes);              // runs past the end
        CHECK_FALSE(store_with(size + 1, raw, 0, packed).read(1).bytes);          // runs past the end
        CHECK_FALSE(store_with(size, raw, 0x7fffffff, packed).read(1).bytes);     // offset far past the end
        CHECK_FALSE(store_with(0x7fffffff, raw, 0x7fffffff, packed).read(1).bytes); // over the stored cap
        CHECK_FALSE(store_with(size, static_cast<std::int32_t>(cards::kMaxRawRecordBytes + 1), 0, packed)
                        .read(1)
                        .bytes);                                                  // over the raw cap
        CHECK_FALSE(store_with(size, raw - 1, 0, packed).read(1).bytes);          // inflates to more
        CHECK_FALSE(store_with(size, raw + 1, 0, packed).read(1).bytes);          // inflates to less
        std::vector<std::byte> damaged = packed;
        damaged[0] = std::byte{0};
        CHECK_FALSE(store_with(size, raw, 0, damaged).read(1).bytes);             // not zlib
        CHECK_FALSE(store_with(size - 1, raw, 0, packed).read(1).bytes);          // cut short
    }
}

TEST_CASE("Lon carddata: loading, inheritance, foils and products") {
    const cards::CardDb db = load_db(family());
    CHECK(db.size() == 7);
    const cards::Card* wolf = db.find(kWolf);
    REQUIRE(wolf);
    CHECK(wolf->name == "Gray Wolf");
    CHECK(wolf->set == 2);
    CHECK(wolf->collector_number == 183);
    CHECK(wolf->rarity == kCommon);
    CHECK(wolf->card_type == kUnitType); // from Unit
    CHECK(wolf->parent == kUnit);
    CHECK(wolf->product == cards::ProductType::none);
    CHECK_FALSE(wolf->base_printing);

    const cards::Card* unit = db.find(kUnit);
    REQUIRE(unit);
    CHECK(unit->set == 1); // from Object
    CHECK(unit->collector_number == 0);

    const cards::Card* avatar = db.find(kAvatar);
    REQUIRE(avatar);
    CHECK(avatar->base_printing == std::string("100021170"));
    CHECK(avatar->base_printing_id == 100021170);

    const cards::Card* pack = db.find(kPack);
    REQUIRE(pack);
    CHECK(pack->product == cards::ProductType::pack);
    CHECK(pack->set == 5);

    const cards::Card* loot = db.find(kLoot);
    REQUIRE(loot);
    CHECK(loot->product_raw == cards::kProductFoilA); // from Item Grant
    CHECK(loot->product == cards::ProductType::other);

    CHECK(db.int_property(kWolf, cards::kKeyCardType) == kUnitType);
    CHECK_FALSE(db.int_property(kWolf, cards::kKeyName)); // a string, not an int
    CHECK(db.string_property(kWolf, cards::kKeyName) == std::string("Gray Wolf"));
    CHECK(db.property(kWolf, 99999) == nullptr);
    CHECK(db.property(123, cards::kKeyName) == nullptr);

    // Foils.
    const cards::FoilInfo plain = db.foil_info(kWolf);
    CHECK_FALSE(plain.foil);
    const cards::FoilInfo foil = db.foil_info(kWolf + cards::kFoilOffset);
    CHECK(foil.foil);
    CHECK(foil.base == kWolf);
    const cards::FoilInfo digit4 = db.foil_info(100405656);
    CHECK(digit4.foil);
    CHECK(digit4.base == 100105656);
    const cards::FoilInfo loot_foil = db.foil_info(kLoot);
    CHECK(loot_foil.foil);
    CHECK_FALSE(loot_foil.base);
    CHECK_FALSE(db.foil_info(-300000).foil);
    CHECK(cards::has_foil_digit(300000));
    CHECK_FALSE(cards::has_foil_digit(200000));

    CHECK(cards::product_type_of(0) == cards::ProductType::none);
    CHECK(cards::product_type_of(3) == cards::ProductType::deck);
    CHECK(cards::product_type_of(4) == cards::ProductType::pass);
    CHECK(cards::product_type_of(8) == cards::ProductType::other);
}

TEST_CASE("Lon carddata: broken inheritance and failed records") {
    { // a cycle and a missing parent end the lookup without a value
        std::vector<CardSpec> specs = {
            {10, {{cards::kKeyParent, int_value(11)}}},
            {11, {{cards::kKeyParent, int_value(10)}}},
            {12, {{cards::kKeyParent, int_value(999)}}},
            {13, {{cards::kKeyParent, string_value("10")}, {cards::kKeyName, string_value("Odd")}}},
        };
        const cards::CardDb db = load_db(specs);
        CHECK(db.property(10, cards::kKeyName) == nullptr);
        CHECK(db.property(12, cards::kKeyName) == nullptr);
        CHECK(db.find(13)->name == "Odd");
        CHECK(db.find(13)->parent == 0);
        CHECK(db.property(13, cards::kKeySet) == nullptr);
    }
    { // a chain longer than the cap
        std::vector<CardSpec> specs;
        const auto depth = static_cast<std::int32_t>(cards::kMaxInheritanceDepth + 2);
        for (std::int32_t i = 0; i < depth; ++i) {
            CardSpec s{1000 + i, {{cards::kKeyParent, int_value(1000 + i + 1)}}};
            specs.push_back(s);
        }
        specs.push_back(CardSpec{1000 + depth, {{cards::kKeyName, string_value("Root")}}});
        const cards::CardDb db = load_db(specs);
        CHECK(db.string_property(1000 + depth - 1, cards::kKeyName) == std::string("Root"));
        CHECK(db.property(1000, cards::kKeyName) == nullptr);
    }
    { // a record that fails to decode, and one holding another ID, are reported and skipped
        CardSpec bad{2, {{1, [](wire::Writer& w) { value_header(w, 4); }}}};
        const StoreImage image = make_store({{1, make_card(CardSpec{1, {{1, string_value("A")}}})},
                                             {2, make_card(bad)},
                                             {3, make_card(CardSpec{4, {}})}});
        cards::RecordStore store = open_store(image);
        const cards::CardDb::LoadResult loaded = cards::CardDb::load(store);
        REQUIRE(loaded.db);
        CHECK(loaded.db->size() == 1);
        CHECK(loaded.failed_records == 2);
        CHECK(loaded.errors.size() == 2);
    }
    { // add() re-resolves
        cards::CardDb db;
        db.add(cards::decode_card_record(make_card(CardSpec{5, {{cards::kKeyParent, int_value(6)}}})).record.value());
        CHECK(db.find(5)->name.empty());
        db.add(cards::decode_card_record(make_card(CardSpec{6, {{1, string_value("Parent")}}})).record.value());
        CHECK(db.find(5)->name == "Parent");
    }
}

TEST_CASE("Lon carddata: picture candidates") {
    const cards::CardDb db = load_db(family());
    using Paths = std::vector<std::string>;
    CHECK(cards::picture_candidates(db, kWolf) == Paths{"/images/card/100005656.jpg"});
    CHECK(cards::picture_candidates(db, kAvatar) == Paths{"/images/card/100021170.jpg"});
    CHECK(cards::picture_candidates(db, kWolf + cards::kFoilOffset) == Paths{"/images/card/100005656.jpg"});
    CHECK(cards::picture_candidates(db, 1234567) == Paths{"/images/card/1234567.jpg"}); // no record
    CHECK(cards::picture_candidates(db, kPack) == Paths{"/images/card/uncompressed/5900001.png",
                                                        "/images/card/uncompressed_set5/5900001.png",
                                                        "/images/card/5900001.jpg"});
    CHECK(cards::picture_candidates(db, kLoot) == Paths{"/images/card/100005214.jpg", "/images/card/99705214.jpg",
                                                        "/images/card/uncompressed_set1/100005214.png",
                                                        "/images/card/loot2.png"});
    // picture_path takes the first candidate that exists.
    const std::set<std::string> present = {"/images/card/uncompressed_set5/5900001.png", "/images/card/5900001.jpg"};
    const auto exists = [&](const std::string& p) { return present.count(p) != 0; };
    CHECK(cards::picture_path(db, kPack, exists) == std::string("/images/card/uncompressed_set5/5900001.png"));
    CHECK_FALSE(cards::picture_path(db, kWolf, exists));
}

TEST_CASE("Lon carddata: the card game's files") {
    const char* dir = std::getenv("LON_CLIENT_DIR");
    if (dir == nullptr || *dir == '\0') {
        MESSAGE("LON_CLIENT_DIR is not set: the game's card data is not checked");
        return;
    }
    const std::filesystem::path root(dir);
    cards::CardDb::LoadResult loaded = cards::CardDb::load(root / "data" / "archetypes");
    INFO((loaded.errors.empty() ? std::string() : loaded.errors.front()));
    REQUIRE(loaded.db);
    CHECK(loaded.failed_records == 0);
    const cards::CardDb& db = *loaded.db;
    CHECK(db.size() == 6027);

    const cards::Card* wolf = db.find(kWolf);
    REQUIRE(wolf);
    CHECK(wolf->name == "Gray Wolf");
    CHECK(wolf->set == 2);
    CHECK(wolf->collector_number == 183);
    CHECK(wolf->rarity == kCommon);
    CHECK(wolf->card_type == kUnitType);
    CHECK(wolf->parent == kUnit);

    const cards::Card* pass = db.find(900001);
    REQUIRE(pass);
    CHECK(pass->name == "Event Pass");
    CHECK(pass->product == cards::ProductType::pass);

    const cards::Card* pack = db.find(kPack);
    REQUIRE(pack);
    CHECK(pack->name == "Ethernauts Booster Pack");
    CHECK(pack->product == cards::ProductType::pack);
    CHECK(pack->set == 5);

    const cards::Card* unit = db.find(kUnit);
    REQUIRE(unit);
    CHECK(unit->set == 1); // inherited from Object

    const cards::Card* tahka = db.find(kAvatar);
    REQUIRE(tahka);
    CHECK(tahka->base_printing_id == 100021170);

    rcc::Bundle::OpenResult opened = rcc::Bundle::open(root / "cards.rcc");
    INFO(opened.error);
    REQUIRE(opened.bundle);
    rcc::Bundle& bundle = *opened.bundle;
    {
        const std::optional<std::string> path = cards::picture_path(db, kWolf, bundle);
        REQUIRE(path);
        CHECK(*path == "/images/card/100005656.jpg");
        const rcc::FileResult jpeg = bundle.read(*path);
        INFO(jpeg.error);
        REQUIRE(jpeg.bytes);
        CHECK(jpeg.bytes->size() > 1024);
        CHECK(jpeg.bytes->size() < 2u * 1024u * 1024u);
        REQUIRE(jpeg.bytes->size() > 3);
        CHECK((*jpeg.bytes)[0] == std::byte{0xff});
        CHECK((*jpeg.bytes)[1] == std::byte{0xd8});
        CHECK((*jpeg.bytes)[2] == std::byte{0xff});
    }
    {
        const std::optional<std::string> path = cards::picture_path(db, kPack, bundle);
        REQUIRE(path);
        CHECK(*path == "/images/card/uncompressed/5900001.png");
        const rcc::FileResult png = bundle.read(*path);
        REQUIRE(png.bytes);
        REQUIRE(png.bytes->size() > 4);
        CHECK((*png.bytes)[0] == std::byte{0x89});
        CHECK((*png.bytes)[1] == std::byte{'P'});
    }
}
