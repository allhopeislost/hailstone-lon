#pragma once

// A saved card collection (the card game's data/collections/*.cln files): one serialized collection object in the
// format of lon_wire.h, no compression. Pure: the caller reads the file.
//
// Layout, as the game's reader has it (collection 0x10072a90, its map 0x100727b0, entry 0x10077d80, lists 0x10077790)
// and as a real default.cln decodes to its end:
//   collection header (class 51), three strings, an entry count, then per entry a compact key and one entry object
//   (class 52); from collection version 2 a compact integer, a string and a compact integer; from version 3 one more
//   compact integer.
//   entry: header, archetype, (before entry version 7: one more compact integer), a compact integer, from version 4
//   a compact integer the game keeps as a flag (non-zero = set), then two lists of instance IDs (entry versions 6 and
//   7; older versions store something else and are refused).
// What most of these values mean is not known; they are kept under "unknown" names so nothing is dropped.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "lon_wire.h"

namespace lon::collection {

inline constexpr std::int32_t kCollectionClass = 51; // 0x10072f00
inline constexpr std::int32_t kEntryClass = 52;      // 0x10076dc0
// Versions the readers handle; the game writes collection version 3 (0x10072f20) and entry version 7 (0x10076e10).
inline constexpr std::int32_t kMinCollectionVersion = 1;
inline constexpr std::int32_t kMaxCollectionVersion = 3;
inline constexpr std::int32_t kCollectionTrailerVersion = 2; // the integer, string, integer after the entries
inline constexpr std::int32_t kCollectionLastIntVersion = 3; // the last integer
inline constexpr std::int32_t kMinEntryVersion = 6;          // older entries do not hold two instance ID lists
inline constexpr std::int32_t kMaxEntryVersion = 7;
inline constexpr std::int32_t kEntryFlagVersion = 4;       // the flag integer is present from here on
inline constexpr std::int32_t kEntryNoLegacyIntVersion = 7; // the extra integer after the archetype ends here
inline constexpr std::size_t kHeaderStrings = 3;

// Our caps. The player's default.cln holds 9445 entries.
inline constexpr std::int32_t kMaxEntries = 100'000;
// The fewest bytes an entry can take: its key, its header, then archetype, one integer and two list counts.
inline constexpr std::size_t kEntryMinCompactFields = 4;
inline constexpr std::size_t kEntryMinBytes =
    wire::kCompactMinBytes + wire::kHeaderMinBytes + kEntryMinCompactFields * wire::kCompactMinBytes;
// Larger files are not read at all (the player's default.cln is about 1.5 MB).
inline constexpr std::size_t kMaxCollectionFileBytes = 64u * 1024u * 1024u;

struct Entry {
    std::int32_t key = 0;       // the map key; the archetype in every entry of default.cln
    std::int32_t version = 0;   // the entry's header version
    std::int32_t archetype = 0; // the card or product
    std::optional<std::int32_t> unknown_legacy; // entry versions below 7 only
    std::int32_t unknown_int = 0;
    std::optional<std::int32_t> unknown_flag; // entry version 4 and later; the game keeps only whether it is non-zero
    std::vector<wire::InstanceId> instances;
    // The second list. Named after the matching list of the delivery messages; its meaning in the file is not checked.
    std::vector<wire::InstanceId> non_tradable;
};

struct Collection {
    std::int32_t version = 0;
    std::array<std::string, kHeaderStrings> header_strings; // "default", "", "" in default.cln
    std::vector<Entry> entries;
    // Version 2 and later.
    std::optional<std::int32_t> unknown_trailer_int1;
    std::optional<std::string> unknown_trailer_string;
    std::optional<std::int32_t> unknown_trailer_int2;
    // Version 3 and later.
    std::optional<std::int32_t> unknown_trailer_int3;
};

struct ReadResult {
    std::optional<Collection> collection; // set only when the whole input was read, to its last byte
    std::string error;                    // when `collection` is empty: why
    std::size_t error_offset = 0;         // the byte the reader stopped at
};

ReadResult read_collection(std::span<const std::byte> data);

// The entry for an archetype, or nullptr.
const Entry* find_entry(const Collection& collection, std::int32_t archetype);
// Instance IDs in both lists of every entry.
std::size_t total_instances(const Collection& collection);

} // namespace lon::collection
