#include "lon_carddata.h"

#include <charconv>
#include <limits>
#include <system_error>
#include <utility>

#include "lon_inflate.h"

namespace lon::cards {

namespace {

constexpr char kIndexFileName[] = "index.dat";
constexpr char kStorageFileName[] = "storage.dat";
constexpr char kPictureDir[] = "/images/card/";
constexpr char kProductPictureDir[] = "/images/card/uncompressed/";
constexpr char kSetPictureDirPrefix[] = "/images/card/uncompressed_set";
constexpr char kJpegSuffix[] = ".jpg";
constexpr char kPngSuffix[] = ".png";
constexpr char kSpecialPicture[] = "/images/card/100011206.png";
constexpr char kLootPicture1[] = "/images/card/loot1.png";
constexpr char kLootPicture2[] = "/images/card/loot2.png";
// Pairs of compact integers in the container's last list and in value type 13.
constexpr std::size_t kPairMinBytes = 2 * wire::kCompactMinBytes;
// A property set entry: its key and a value object.
constexpr std::size_t kEntryMinBytes = wire::kCompactMinBytes + kValueMinBytes;
// The property container's lists of compact integers.
constexpr std::size_t kContainerIntLists = 3;

std::string number(std::int64_t value) { return std::to_string(value); }

std::string text_of(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

std::optional<std::vector<std::byte>> read_small_file(const std::filesystem::path& path, std::size_t cap,
                                                      std::string& error) {
    std::optional<rcc::ByteSource> source = rcc::ByteSource::open_file(path, error);
    if (!source) return std::nullopt;
    if (source->size() > cap) {
        error = text_of(path) + " is larger than " + number(static_cast<std::int64_t>(cap)) + " bytes";
        return std::nullopt;
    }
    std::optional<std::vector<std::byte>> bytes = source->read(0, static_cast<std::size_t>(source->size()));
    if (!bytes) error = "cannot read " + text_of(path);
    return bytes;
}

// --- Value objects ---

// Reads one serialized object that must be a value object (class 22), consuming exactly its bytes.
Value read_value_object(wire::Reader& in, std::size_t depth);

// A nullable object: a flag, then the object when the flag says so.
void skip_nullable_value(wire::Reader& in, std::size_t depth) {
    const std::int32_t flag = in.compact();
    if (in.ok() && flag == kNullablePresent) (void)read_value_object(in, depth + 1);
}

Value read_value_body(wire::Reader& in, std::size_t depth) {
    const std::int32_t type = in.compact();
    (void)in.compact(); // read and ignored by the game (0x101d7ed0)
    if (!in.ok()) return SkippedValue{type};
    switch (type) {
    case kValueBool:
        return in.compact() != 0;
    case kValueInt:
        return in.compact();
    case kValueString:
        return in.string();
    case kValueIntList: {
        const std::size_t count = in.list_count(wire::kCompactMinBytes);
        std::vector<std::int32_t> list;
        if (!in.ok()) return list;
        list.reserve(count); // bounded by list_count against the remaining bytes
        for (std::size_t i = 0; i < count && in.ok(); ++i) list.push_back(in.compact());
        return list;
    }
    case kValueStringList: {
        const std::size_t count = in.list_count(wire::kStringMinBytes);
        std::vector<std::string> list;
        if (!in.ok()) return list;
        list.reserve(count);
        for (std::size_t i = 0; i < count && in.ok(); ++i) list.push_back(in.string());
        return list;
    }
    case kValueObjectList: {
        const std::size_t count = in.list_count(kValueMinBytes);
        for (std::size_t i = 0; i < count && in.ok(); ++i) (void)read_value_object(in, depth + 1);
        return SkippedValue{type};
    }
    case kValueNullableObjectA:
    case kValueNullableObjectB:
    case kValueNullableObjectC:
        skip_nullable_value(in, depth);
        return SkippedValue{type};
    case kValueIntPairs: {
        const std::size_t count = in.list_count(kPairMinBytes);
        for (std::size_t i = 0; i < count && in.ok(); ++i) {
            (void)in.compact();
            (void)in.compact();
        }
        return SkippedValue{type};
    }
    case kValueObjectMap: {
        const std::size_t count = in.list_count(kEntryMinBytes);
        for (std::size_t i = 0; i < count && in.ok(); ++i) {
            (void)in.compact();
            (void)read_value_object(in, depth + 1);
        }
        return SkippedValue{type};
    }
    default:
        in.fail("value type " + number(type) + " not supported");
        return SkippedValue{type};
    }
}

Value read_value_object(wire::Reader& in, std::size_t depth) {
    if (depth > kMaxValueDepth) {
        in.fail("value objects nested deeper than " + number(static_cast<std::int64_t>(kMaxValueDepth)));
        return SkippedValue{};
    }
    in.expect_headers(kValueClass, 1);
    if (!in.ok()) return SkippedValue{};
    return read_value_body(in, depth);
}

// The property container (class 19) and its property set (class 23).
void read_property_container(wire::Reader& in, std::map<std::int32_t, Value>& properties) {
    in.expect_headers(kPropertyContainerClass, 1);
    in.expect_headers(kPropertySetClass, 1);
    const std::size_t count = in.list_count(kEntryMinBytes, kMaxProperties);
    for (std::size_t i = 0; i < count && in.ok(); ++i) {
        const std::int32_t key = in.compact();
        Value value = read_value_object(in, 0);
        if (!in.ok()) return;
        if (!properties.emplace(key, std::move(value)).second) {
            in.fail("property " + number(key) + " appears twice");
            return;
        }
    }
    for (std::size_t list = 0; list < kContainerIntLists && in.ok(); ++list) {
        const std::size_t n = in.list_count(wire::kCompactMinBytes);
        for (std::size_t i = 0; i < n && in.ok(); ++i) (void)in.compact();
    }
    const std::size_t pairs = in.list_count(kPairMinBytes);
    for (std::size_t i = 0; i < pairs && in.ok(); ++i) {
        (void)in.compact();
        (void)in.compact();
    }
}

std::optional<std::int32_t> own_int(const Card& card, std::int32_t key) {
    const auto it = card.properties.find(key);
    if (it == card.properties.end()) return std::nullopt;
    if (const auto* value = std::get_if<std::int32_t>(&it->second)) return *value;
    return std::nullopt;
}

std::optional<std::int32_t> decimal_id(const std::string& text) {
    if (text.empty()) return std::nullopt;
    for (const char c : text) {
        if (c < '0' || c > '9') return std::nullopt;
    }
    std::int32_t value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc() || end != text.data() + text.size()) return std::nullopt;
    return value;
}

std::string id_text(std::int64_t id) { return number(id); }

} // namespace

// --- Index ---

IndexResult read_index(std::span<const std::byte> data) {
    IndexResult result;
    if (data.size() > kMaxIndexFileBytes) {
        result.error = "index larger than " + number(static_cast<std::int64_t>(kMaxIndexFileBytes)) + " bytes";
        return result;
    }
    wire::Reader in(data);
    Index index;
    index.flag = in.compact();
    index.time_stamp = in.compact();
    std::unordered_map<std::int32_t, std::size_t> seen;
    while (in.ok() && !in.at_end()) {
        if (index.entries.size() == kMaxIndexEntries) {
            in.fail("index holds more than " + number(static_cast<std::int64_t>(kMaxIndexEntries)) + " entries");
            break;
        }
        IndexEntry entry;
        entry.id = in.compact();
        const std::int32_t stored = in.compact();
        const std::int32_t raw = in.compact();
        const std::int32_t offset = in.compact();
        if (!in.ok()) break;
        if (stored < 0 || raw < 0 || offset < 0) {
            in.fail("index entry " + number(entry.id) + " has a negative length or offset");
            break;
        }
        entry.stored_length = static_cast<std::uint32_t>(stored);
        entry.raw_length = static_cast<std::uint32_t>(raw);
        entry.offset = static_cast<std::uint32_t>(offset);
        if (!seen.emplace(entry.id, index.entries.size()).second) {
            in.fail("index entry " + number(entry.id) + " appears twice");
            break;
        }
        index.entries.push_back(entry);
    }
    if (!in.ok()) {
        result.error = in.error();
        result.error_offset = in.position();
        return result;
    }
    result.index = std::move(index);
    return result;
}

// --- RecordStore ---

RecordStore::RecordStore(Index index, rcc::ByteSource storage)
    : index_(std::move(index)), storage_(std::move(storage)) {
    by_id_.reserve(index_.entries.size());
    for (std::size_t i = 0; i < index_.entries.size(); ++i) by_id_.emplace(index_.entries[i].id, i);
}

RecordStore::OpenResult RecordStore::open(const std::filesystem::path& index_file,
                                          const std::filesystem::path& storage_file) {
    OpenResult result;
    std::string error;
    const std::optional<std::vector<std::byte>> index_bytes = read_small_file(index_file, kMaxIndexFileBytes, error);
    if (!index_bytes) {
        result.error = error;
        return result;
    }
    IndexResult index = read_index(*index_bytes);
    if (!index.index) {
        result.error = text_of(index_file) + ": " + index.error + " at byte " +
                       number(static_cast<std::int64_t>(index.error_offset));
        return result;
    }
    std::optional<rcc::ByteSource> storage = rcc::ByteSource::open_file(storage_file, error);
    if (!storage) {
        result.error = error;
        return result;
    }
    result.store = RecordStore(std::move(*index.index), std::move(*storage));
    return result;
}

RecordStore::OpenResult RecordStore::from_memory(std::span<const std::byte> index_bytes,
                                                 std::vector<std::byte> storage_bytes) {
    OpenResult result;
    IndexResult index = read_index(index_bytes);
    if (!index.index) {
        result.error = index.error;
        return result;
    }
    result.store = RecordStore(std::move(*index.index), rcc::ByteSource::from_memory(std::move(storage_bytes)));
    return result;
}

const IndexEntry* RecordStore::find(std::int32_t id) const {
    const auto it = by_id_.find(id);
    return it == by_id_.end() ? nullptr : &index_.entries[it->second];
}

RecordResult RecordStore::read(std::int32_t id) {
    const IndexEntry* entry = find(id);
    if (entry == nullptr) {
        RecordResult result;
        result.error = "no record " + number(id);
        return result;
    }
    return read(*entry);
}

RecordResult RecordStore::read(const IndexEntry& entry) {
    RecordResult result;
    const std::string which = "record " + number(entry.id);
    if (entry.stored_length > kMaxStoredRecordBytes || entry.raw_length > kMaxRawRecordBytes) {
        result.error = which + " is larger than the limit";
        return result;
    }
    std::optional<std::vector<std::byte>> stored = storage_.read(entry.offset, entry.stored_length);
    if (!stored) {
        result.error = which + " runs past the end of the storage file";
        return result;
    }
    if (entry.raw_length == 0) {
        result.bytes = std::move(stored);
        return result;
    }
    inflate::Result inflated = inflate::zlib_stream(*stored, entry.raw_length);
    if (!inflated.bytes) {
        result.error = which + ": " + inflated.error;
        return result;
    }
    if (inflated.bytes->size() != entry.raw_length) {
        result.error = which + " inflates to " + number(static_cast<std::int64_t>(inflated.bytes->size())) +
                       " bytes instead of " + number(entry.raw_length);
        return result;
    }
    result.bytes = std::move(inflated.bytes);
    return result;
}

// --- Card records ---

CardRecordResult decode_card_record(std::span<const std::byte> data) {
    CardRecordResult result;
    wire::Reader in(data);
    CardRecord record;
    const std::int32_t version = in.expect_headers(kCardClass, kCardHeaderLevels);
    if (in.ok() && version != kCardVersion) in.fail("card record version " + number(version) + " not supported");
    record.id = in.compact();
    record.unknown_int1 = in.compact();
    record.unknown_int2 = in.compact();
    const std::int32_t present = in.compact();
    if (in.ok() && present == kNullablePresent) {
        record.has_properties = true;
        read_property_container(in, record.properties);
    }
    record.unknown_flag1 = in.compact();
    record.unknown_flag2 = in.compact();
    if (in.ok() && !in.at_end()) {
        in.fail(number(static_cast<std::int64_t>(in.remaining())) + " bytes left after the card record");
    }
    if (!in.ok()) {
        result.error = in.error();
        result.error_offset = in.position();
        return result;
    }
    result.record = std::move(record);
    return result;
}

// --- Products and foils ---

ProductType product_type_of(std::int32_t raw) {
    switch (raw) {
    case 0:
        return ProductType::none;
    case kProductPack:
        return ProductType::pack;
    case kProductDeck:
        return ProductType::deck;
    case kProductPass:
        return ProductType::pass;
    default:
        return ProductType::other;
    }
}

bool has_foil_digit(std::int32_t id) {
    const std::int32_t digit = (id % kFoilDigitModulus) / kFoilDigitDivisor;
    return digit == kFoilDigitA || digit == kFoilDigitB;
}

// --- CardDb ---

CardDb::LoadResult CardDb::load(const std::filesystem::path& archetypes_dir) {
    RecordStore::OpenResult opened =
        RecordStore::open(archetypes_dir / kIndexFileName, archetypes_dir / kStorageFileName);
    if (!opened.store) {
        LoadResult result;
        result.errors.push_back(opened.error);
        return result;
    }
    return load(*opened.store);
}

CardDb::LoadResult CardDb::load(RecordStore& store) {
    LoadResult result;
    CardDb db;
    db.cards_.reserve(store.index().entries.size());
    const auto report = [&](std::string message) {
        ++result.failed_records;
        if (result.errors.size() < kMaxReportedErrors) result.errors.push_back(std::move(message));
    };
    for (const IndexEntry& entry : store.index().entries) {
        RecordResult bytes = store.read(entry);
        if (!bytes.bytes) {
            report(bytes.error);
            continue;
        }
        CardRecordResult decoded = decode_card_record(*bytes.bytes);
        if (!decoded.record) {
            report("record " + number(entry.id) + ": " + decoded.error + " at byte " +
                   number(static_cast<std::int64_t>(decoded.error_offset)));
            continue;
        }
        if (decoded.record->id != entry.id) {
            report("record " + number(entry.id) + " holds archetype " + number(decoded.record->id));
            continue;
        }
        Card card;
        card.id = decoded.record->id;
        card.properties = std::move(decoded.record->properties);
        db.cards_.insert_or_assign(card.id, std::move(card));
    }
    db.resolve_all();
    result.db = std::move(db);
    return result;
}

const Card* CardDb::find(std::int32_t id) const {
    const auto it = cards_.find(id);
    return it == cards_.end() ? nullptr : &it->second;
}

const Value* CardDb::property(std::int32_t id, std::int32_t key) const {
    std::int32_t current = id;
    for (std::size_t depth = 0; depth <= kMaxInheritanceDepth; ++depth) {
        const Card* card = find(current);
        if (card == nullptr) return nullptr;
        const auto it = card->properties.find(key);
        if (it != card->properties.end()) return &it->second;
        // The parent link is always the card's own property (0x100cbcd0 reads the card's own set).
        const std::optional<std::int32_t> parent = own_int(*card, kKeyParent);
        if (!parent || *parent == 0) return nullptr;
        current = *parent;
    }
    return nullptr;
}

std::optional<std::int32_t> CardDb::int_property(std::int32_t id, std::int32_t key) const {
    const Value* value = property(id, key);
    if (value == nullptr) return std::nullopt;
    if (const auto* i = std::get_if<std::int32_t>(value)) return *i;
    return std::nullopt;
}

std::optional<std::string> CardDb::string_property(std::int32_t id, std::int32_t key) const {
    const Value* value = property(id, key);
    if (value == nullptr) return std::nullopt;
    if (const auto* s = std::get_if<std::string>(value)) return *s;
    return std::nullopt;
}

FoilInfo CardDb::foil_info(std::int32_t id) const {
    FoilInfo info;
    if (has_foil_digit(id)) {
        info.foil = true;
        info.base = id - kFoilOffset; // the digit is 3 or 4, so id >= 300000 and this cannot overflow
        return info;
    }
    const std::int32_t product = int_property(id, kKeyProductType).value_or(0);
    info.foil = product == kProductFoilA || product == kProductFoilB;
    return info;
}

void CardDb::add(CardRecord record) {
    Card card;
    card.id = record.id;
    card.properties = std::move(record.properties);
    cards_.insert_or_assign(card.id, std::move(card));
    resolve_all();
}

void CardDb::resolve_all() {
    for (auto& [id, card] : cards_) {
        card.name = string_property(id, kKeyName).value_or(std::string());
        card.set = int_property(id, kKeySet).value_or(0);
        card.collector_number = int_property(id, kKeyCollectorNumber).value_or(0);
        card.rarity = int_property(id, kKeyRarity).value_or(0);
        card.card_type = int_property(id, kKeyCardType).value_or(0);
        card.product_raw = int_property(id, kKeyProductType).value_or(0);
        card.product = product_type_of(card.product_raw);
        card.parent = own_int(card, kKeyParent).value_or(0);
        card.base_printing = string_property(id, kKeyBasePrinting);
        card.base_printing_id = card.base_printing ? decimal_id(*card.base_printing) : std::nullopt;
    }
}

// --- Pictures ---

std::vector<std::string> picture_candidates(const CardDb& db, std::int32_t id) {
    std::vector<std::string> paths;
    const std::string own = id_text(id);
    const std::string foil_base = id_text(static_cast<std::int64_t>(id) - kFoilOffset);
    const std::int32_t product = db.int_property(id, kKeyProductType).value_or(0);
    const std::string set_dir = kSetPictureDirPrefix + number(db.int_property(id, kKeySet).value_or(0)) + "/";
    const Value* base_printing = db.property(id, kKeyBasePrinting);
    const std::string* base_name = base_printing != nullptr ? std::get_if<std::string>(base_printing) : nullptr;

    if (product == kProductFoilA || product == kProductFoilB) {
        paths.push_back(kPictureDir + own + kJpegSuffix);
        paths.push_back(kPictureDir + foil_base + kJpegSuffix);
        if (base_name != nullptr) paths.push_back(kPictureDir + *base_name + kJpegSuffix);
        paths.push_back(set_dir + own + kPngSuffix);
        if (id == kSpecialPictureArchetype) {
            paths.emplace_back(kSpecialPicture);
        } else if (db.int_property(id, kKeyLootGame).value_or(0) == kLootGameSecondPicture) {
            paths.emplace_back(kLootPicture2);
        } else {
            paths.emplace_back(kLootPicture1);
        }
        return paths;
    }
    if (product == kProductPack || product == kProductDeck || product == kProductPass) {
        paths.push_back(kProductPictureDir + own + kPngSuffix);
        paths.push_back(set_dir + own + kPngSuffix);
    }
    // The normal rule (0x103b5d10).
    if (base_printing != nullptr) {
        if (base_name != nullptr) paths.push_back(kPictureDir + *base_name + kJpegSuffix);
    } else if (has_foil_digit(id)) {
        paths.push_back(kPictureDir + foil_base + kJpegSuffix);
    } else {
        paths.push_back(kPictureDir + own + kJpegSuffix);
    }
    return paths;
}

std::optional<std::string> picture_path(const CardDb& db, std::int32_t id,
                                        const std::function<bool(const std::string&)>& exists) {
    for (std::string& path : picture_candidates(db, id)) {
        if (exists(path)) return std::move(path);
    }
    return std::nullopt;
}

std::optional<std::string> picture_path(const CardDb& db, std::int32_t id, rcc::Bundle& bundle) {
    return picture_path(db, id, [&bundle](const std::string& path) { return bundle.contains(path); });
}

} // namespace lon::cards
