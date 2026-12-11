#include "lon_collection.h"

#include <string>
#include <utility>

namespace lon::collection {

namespace {

// One entry object (0x10077d80), after its map key.
Entry read_entry(wire::Reader& in, std::int32_t key) {
    Entry entry;
    entry.key = key;
    entry.version = in.expect_headers(kEntryClass, 1);
    if (!in.ok()) return entry;
    if (entry.version < kMinEntryVersion || entry.version > kMaxEntryVersion) {
        in.fail("collection entry version " + std::to_string(entry.version) + " not supported");
        return entry;
    }
    entry.archetype = in.compact();
    if (entry.version < kEntryNoLegacyIntVersion) entry.unknown_legacy = in.compact();
    entry.unknown_int = in.compact();
    if (entry.version >= kEntryFlagVersion) entry.unknown_flag = in.compact();
    entry.instances = in.instance_id_list();
    entry.non_tradable = in.instance_id_list();
    return entry;
}

} // namespace

ReadResult read_collection(std::span<const std::byte> data) {
    ReadResult result;
    if (data.size() > kMaxCollectionFileBytes) {
        result.error = "collection data larger than " + std::to_string(kMaxCollectionFileBytes) + " bytes";
        return result;
    }
    wire::Reader in(data);
    Collection collection;
    collection.version = in.expect_headers(kCollectionClass, 1);
    if (in.ok() && (collection.version < kMinCollectionVersion || collection.version > kMaxCollectionVersion)) {
        in.fail("collection version " + std::to_string(collection.version) + " not supported");
    }
    for (std::string& text : collection.header_strings) text = in.string();

    const std::size_t count = in.list_count(kEntryMinBytes, kMaxEntries);
    if (in.ok()) collection.entries.reserve(count); // bounded by list_count against the remaining bytes
    for (std::size_t i = 0; i < count && in.ok(); ++i) {
        const std::int32_t key = in.compact();
        Entry entry = read_entry(in, key);
        if (in.ok()) collection.entries.push_back(std::move(entry));
    }

    if (in.ok() && collection.version >= kCollectionTrailerVersion) {
        collection.unknown_trailer_int1 = in.compact();
        collection.unknown_trailer_string = in.string();
        collection.unknown_trailer_int2 = in.compact();
    }
    if (in.ok() && collection.version >= kCollectionLastIntVersion) collection.unknown_trailer_int3 = in.compact();

    if (in.ok() && !in.at_end()) {
        in.fail(std::to_string(in.remaining()) + " bytes left after the collection");
    }
    if (!in.ok()) {
        result.error = in.error();
        result.error_offset = in.position();
        return result;
    }
    result.collection = std::move(collection);
    return result;
}

const Entry* find_entry(const Collection& collection, std::int32_t archetype) {
    for (const Entry& entry : collection.entries) {
        if (entry.archetype == archetype) return &entry;
    }
    return nullptr;
}

std::size_t total_instances(const Collection& collection) {
    std::size_t total = 0;
    for (const Entry& entry : collection.entries) total += entry.instances.size() + entry.non_tradable.size();
    return total;
}

} // namespace lon::collection
