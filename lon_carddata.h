#pragma once

// Card names, properties and pictures from the card game's own files (read-only): the archetype store in
// data/archetypes/ (index.dat + storage.dat) and the picture bundle cards.rcc (lon_rcc.h). Rules text, actions and
// rule trees are not read here.
//
// Every rule below was checked against the game's library (LegendsOfNorrath.dll, addresses in the comments) and
// against the player's real files, which decode completely (all 6027 card records, each to its last byte).
//
// --- Record store (index reader 0x10044610, storage reader 0x10044ca0, inflate 0x10044b00) ---
// The index file holds compact integers (lon_wire.h): a flag, a time stamp, then until the end of the file one entry
// per record: ID, stored length, raw length, offset into the storage file. The storage file holds the records at
// those offsets. A record with a raw length is one zlib stream that inflates to exactly that many bytes; a raw length
// of 0 means the record is stored as is (the message store, whose index has only zeros there and whose reader never
// inflates; the card store always inflates and every card has a raw length).
//
// --- Card record: class 70037, version 7 (0x10214330, base reader 0x1003d060) ---
//   two header levels (class 70037, version 7), the archetype ID, two compact integers (meaning unknown), then the
//   nullable property container (0x10036820: a compact integer, 0 = present, then the object), then two compact
//   integers the game keeps as flags.
//   property container: class 19 (0x100ce160): one header, a property set, three lists of compact integers, a list of
//     pairs of compact integers (all empty in the real file; read and dropped).
//   property set: class 23 (0x10192b90, 0x10192400): one header, a count, then per entry a compact key and one
//     serialized object, which must be a value object.
//   value object: class 22 (0x101d7ed0): one header, a compact type, one compact integer the reader ignores, then the
//     payload by type:
//       1 bool (compact), 2 int (compact), 3 string, 6 list of ints (count, compacts), 7 list of strings (count,
//       strings), 8 list of objects (count, objects), 5 / 9 / 10 nullable object (compact, 0 = present, then the
//       object), 13 list of int pairs (count, pairs of compacts), 14 map of int to object (count, then a compact and an
//       object each).
//     Any other type is an error for that record. Nested objects are read only when they are value objects; another
//     class is an error for the record (the real card file has types 2, 3 and 6 only).
//   No version gate in the container, set and value readers; the header class IDs are checked.
//
// --- Inheritance (0x100cbcd0, 0x100cbc60) ---
// Property 569 (an int) names the parent archetype. A property a card does not have itself comes from its parent,
// then the parent's parent, and so on (the real file nests at most two deep: card -> type -> "Object").
// The game's int getter (0x100383e0) gives 0 for a missing property or one that is not an int; so do the int fields
// below.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include "lon_rcc.h"
#include "lon_wire.h"

namespace lon::cards {

// --- Record store ---
inline constexpr std::size_t kIndexHeaderFields = 2; // flag, time stamp
inline constexpr std::size_t kIndexEntryFields = 4;  // ID, stored length, raw length, offset
inline constexpr std::size_t kIndexEntryMinBytes = kIndexEntryFields * wire::kCompactMinBytes;
// Our caps. The real index.dat is 68 KB with 6027 entries; the largest index (ruleIndex.dat) has 86878.
inline constexpr std::size_t kMaxIndexFileBytes = 16u * 1024u * 1024u;
inline constexpr std::size_t kMaxIndexEntries = 1'000'000;
// The largest stored record in any store is under 2 KB, the largest inflated one under 10 KB.
inline constexpr std::size_t kMaxStoredRecordBytes = 1024u * 1024u;
inline constexpr std::size_t kMaxRawRecordBytes = 1024u * 1024u;

struct IndexEntry {
    std::int32_t id = 0;
    std::uint32_t stored_length = 0;
    std::uint32_t raw_length = 0; // 0 = stored as is
    std::uint32_t offset = 0;
    bool operator==(const IndexEntry&) const = default;
};

struct Index {
    std::int32_t flag = 0;       // 0 in the card index; meaning unknown
    std::int32_t time_stamp = 0; // seconds since 1970 in the real files (May 2013)
    std::vector<IndexEntry> entries;
};

struct IndexResult {
    std::optional<Index> index;
    std::string error;
    std::size_t error_offset = 0;
};

// Reads a whole index file's bytes. Negative lengths or offsets and repeated IDs are errors.
IndexResult read_index(std::span<const std::byte> data);

struct RecordResult {
    std::optional<std::vector<std::byte>> bytes; // the record, inflated when the index says so
    std::string error;                           // when `bytes` is empty: why
};

// One store: its index, read whole, and its storage file, opened once and read one record at a time.
// Not thread-safe (reading moves the storage file's position).
class RecordStore {
public:
    struct OpenResult;
    static OpenResult open(const std::filesystem::path& index_file, const std::filesystem::path& storage_file);
    static OpenResult from_memory(std::span<const std::byte> index_bytes, std::vector<std::byte> storage_bytes);

    const Index& index() const { return index_; }
    const IndexEntry* find(std::int32_t id) const;
    RecordResult read(std::int32_t id);
    RecordResult read(const IndexEntry& entry);

private:
    RecordStore(Index index, rcc::ByteSource storage);

    Index index_;
    std::unordered_map<std::int32_t, std::size_t> by_id_;
    rcc::ByteSource storage_;
};

struct RecordStore::OpenResult {
    std::optional<RecordStore> store;
    std::string error;
};

// --- Serialized classes in a card record ---
inline constexpr std::int32_t kCardClass = 70037;
inline constexpr std::int32_t kCardVersion = 7;
inline constexpr std::size_t kCardHeaderLevels = 2;
inline constexpr std::int32_t kPropertyContainerClass = 19;
inline constexpr std::int32_t kPropertySetClass = 23;
inline constexpr std::int32_t kValueClass = 22;
inline constexpr std::int32_t kNullablePresent = 0; // the nullable-object flag value meaning "an object follows"

// Value object types (0x101d7ed0).
inline constexpr std::int32_t kValueBool = 1;
inline constexpr std::int32_t kValueInt = 2;
inline constexpr std::int32_t kValueString = 3;
inline constexpr std::int32_t kValueNullableObjectA = 5;
inline constexpr std::int32_t kValueIntList = 6;
inline constexpr std::int32_t kValueStringList = 7;
inline constexpr std::int32_t kValueObjectList = 8;
inline constexpr std::int32_t kValueNullableObjectB = 9;
inline constexpr std::int32_t kValueNullableObjectC = 10;
inline constexpr std::int32_t kValueIntPairs = 13;
inline constexpr std::int32_t kValueObjectMap = 14;

// Our caps.
inline constexpr std::size_t kMaxValueDepth = 8;            // nested value objects; the real file nests none
inline constexpr std::int32_t kMaxProperties = 100'000;     // a real card has at most a few dozen
inline constexpr std::size_t kMaxInheritanceDepth = 16;     // the real file nests two deep
// The fewest bytes a value object takes: header, type, the ignored integer and a one-byte payload.
inline constexpr std::size_t kValueMinBytes = wire::kHeaderMinBytes + 3 * wire::kCompactMinBytes;

// A value type this module reads but does not keep (its bytes are consumed correctly).
struct SkippedValue {
    std::int32_t type = 0;
    bool operator==(const SkippedValue&) const = default;
};
using Value = std::variant<bool, std::int32_t, std::string, std::vector<std::int32_t>, std::vector<std::string>,
                           SkippedValue>;

struct CardRecord {
    std::int32_t id = 0;
    std::int32_t unknown_int1 = 0;
    std::int32_t unknown_int2 = 0;
    bool has_properties = false;
    std::map<std::int32_t, Value> properties; // the card's own properties, by key
    std::int32_t unknown_flag1 = 0;
    std::int32_t unknown_flag2 = 0;
};

struct CardRecordResult {
    std::optional<CardRecord> record; // set only when the whole record was read, to its last byte
    std::string error;
    std::size_t error_offset = 0;
};

CardRecordResult decode_card_record(std::span<const std::byte> data);

// --- Property keys ---
inline constexpr std::int32_t kKeyName = 1;
inline constexpr std::int32_t kKeyCardType = 28;
inline constexpr std::int32_t kKeySet = 73;              // set number; read by the picture rule (0x10228020)
inline constexpr std::int32_t kKeyCollectorNumber = 74;
inline constexpr std::int32_t kKeyRarity = 76;
inline constexpr std::int32_t kKeyBasePrinting = 300;    // a string: the picture to use (0x103b5d10)
inline constexpr std::int32_t kKeyParent = 569;          // 0x100cbcd0
inline constexpr std::int32_t kKeyProductType = 797;     // 0x100457b0, 0x10228020
inline constexpr std::int32_t kKeyLootGame = 1220;       // read by the picture rule for loot cards (0x10228020)

// Product type values (property 797).
inline constexpr std::int32_t kProductPack = 2;
inline constexpr std::int32_t kProductDeck = 3;
inline constexpr std::int32_t kProductPass = 4;
inline constexpr std::int32_t kProductFoilA = 7; // 0x100457b0 calls an archetype with 7 or 8 a foil
inline constexpr std::int32_t kProductFoilB = 8;

enum class ProductType { none, pack, deck, pass, other };
ProductType product_type_of(std::int32_t raw);

// --- Foils (0x10040160, 0x100457b0) ---
// An ID whose digit for 100 000 (of the ID modulo 1 000 000) is 3 or 4 is a foil printing; it has no record of its own,
// and the picture rule (0x103b5d10) takes its base card's picture from ID - 300 000.
inline constexpr std::int32_t kFoilDigitModulus = 1'000'000;
inline constexpr std::int32_t kFoilDigitDivisor = 100'000;
inline constexpr std::int32_t kFoilDigitA = 3;
inline constexpr std::int32_t kFoilDigitB = 4;
inline constexpr std::int32_t kFoilOffset = 300'000;
bool has_foil_digit(std::int32_t id);

// A card with the fields this module resolves (own value, else inherited; ints 0 when missing).
struct Card {
    std::int32_t id = 0;
    std::string name;
    std::int32_t set = 0;
    std::int32_t collector_number = 0;
    std::int32_t rarity = 0;
    std::int32_t card_type = 0;
    std::int32_t product_raw = 0;
    ProductType product = ProductType::none;
    std::int32_t parent = 0;
    std::optional<std::string> base_printing;    // property 300 when it is a string
    std::optional<std::int32_t> base_printing_id; // the same, when it is a decimal archetype ID
    std::map<std::int32_t, Value> properties;     // own properties only
};

struct FoilInfo {
    bool foil = false;
    std::optional<std::int32_t> base; // the base card's ID, for a foil by ID digit
};

class CardDb {
public:
    struct LoadResult;
    // Loads every card from <dir>/index.dat and <dir>/storage.dat in one pass.
    static LoadResult load(const std::filesystem::path& archetypes_dir);
    static LoadResult load(RecordStore& store);

    std::size_t size() const { return cards_.size(); }
    const Card* find(std::int32_t id) const;
    const std::unordered_map<std::int32_t, Card>& cards() const { return cards_; }

    // A property, the card's own or inherited; nullptr when no card on the chain has it (or the chain is broken,
    // cyclic or deeper than kMaxInheritanceDepth).
    const Value* property(std::int32_t id, std::int32_t key) const;
    std::optional<std::int32_t> int_property(std::int32_t id, std::int32_t key) const;
    std::optional<std::string> string_property(std::int32_t id, std::int32_t key) const;

    // 0x100457b0: foil by ID digit, or a card whose product type (own or inherited) is 7 or 8. Works for IDs without
    // a record (the foil printings have none).
    FoilInfo foil_info(std::int32_t id) const;

    // Adds or replaces a card from a decoded record and re-resolves every card (for tests and hand-made data).
    void add(CardRecord record);
    void resolve_all();

private:
    std::unordered_map<std::int32_t, Card> cards_;
};

struct CardDb::LoadResult {
    std::optional<CardDb> db;          // empty only when the store could not be opened
    std::vector<std::string> errors;   // records that failed to read or decode (capped), with their IDs
    std::size_t failed_records = 0;
};
inline constexpr std::size_t kMaxReportedErrors = 50;

// --- Pictures (the card picture rule 0x10228020, falling back to 0x103b5d10) ---
// The picture paths the client tries for an archetype, in order; the first one the bundle holds is the picture.
// Products (797 = 2, 3, 4): "/images/card/uncompressed/<id>.png", then
//   "/images/card/uncompressed_set<set>/<id>.png", then the normal rule.
// Foil products (797 = 7, 8; this includes loot cards, which inherit 7): "<id>.jpg", "<id - 300000>.jpg",
//   "<property 300>.jpg", "uncompressed_set<set>/<id>.png", then a fixed picture: "100011206.png" for that one
//   archetype, else "loot2.png" when property 1220 is 70002, else "loot1.png".
// Normal rule (0x103b5d10): "<property 300>.jpg" when the card has it; else "<id - 300000>.jpg" for a foil by ID
//   digit; else "<id>.jpg". (When that file is missing the client shows a placeholder, not covered here.)
// Not covered: states of a card on the table (face down, playmats, transformed cards) and the client's "text side"
// flag for packs and loot cards.
inline constexpr std::int32_t kSpecialPictureArchetype = 100011206;
inline constexpr std::int32_t kLootGameSecondPicture = 70002;
std::vector<std::string> picture_candidates(const CardDb& db, std::int32_t id);
// The first candidate `exists` accepts.
std::optional<std::string> picture_path(const CardDb& db, std::int32_t id,
                                        const std::function<bool(const std::string&)>& exists);
std::optional<std::string> picture_path(const CardDb& db, std::int32_t id, rcc::Bundle& bundle);

} // namespace lon::cards
