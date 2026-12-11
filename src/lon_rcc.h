#pragma once

// The card game's picture, sound and UI bundles (cards.rcc, foil.rcc, effects.rcc, resources.rcc, sounds.rcc in the
// game's folder): Qt 4 binary resource files, registered as they are by the game (QResource::registerResource,
// LegendsOfNorrath.dll 0x101e2be0). This reads one file out of a bundle by its resource path, without loading the
// bundle (cards.rcc is about 400 MB) and without listing its tree.
//
// Layout, as all five of the game's bundles decode (no rule below is taken from elsewhere):
//   header: "qres", then big-endian u32 version (1), tree offset, data offset, names offset.
//   tree: 14-byte nodes, node 0 the root. Each node: u32 name offset, u16 flags, then
//     a directory (flag 2): u32 child count, u32 index of the first child; the children are consecutive nodes, sorted
//       by name hash, and always come after their parent;
//     a file: u16 country, u16 language (QLocale values; 1 = the neutral "C" locale), u32 data offset.
//   names: u16 length in UTF-16 units, u32 hash, then the name in UTF-16 big-endian. The hash is Qt 4's string hash
//     of those units (every name in the five bundles matches it).
//   data: u32 big-endian stored size, then the stored bytes. A compressed file (flag 1) stores a big-endian u32
//     length and one zlib stream of exactly that length.
//   Every file's content is XORed with 0x73 (before compression, for the compressed ones): the decoded files start
//     with the JPEG, PNG, BMP, Ogg, TrueType, Qt UI or style sheet signature their names promise.
//   A file can exist in several language variants: sibling nodes with the same name (cards.rcc holds French and
//     German variants of about 170 product pictures, in no fixed order). This reader prefers the "C" variant.
//
// A Bundle is not thread-safe: reading moves its file position.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lon::rcc {

// --- Random access to a file or to bytes in memory (also used by the card record store) ---
class ByteSource {
public:
    // Opens a file for reading; empty (with `error` set) when it cannot be opened or sized.
    static std::optional<ByteSource> open_file(const std::filesystem::path& path, std::string& error);
    static ByteSource from_memory(std::vector<std::byte> bytes);

    std::uint64_t size() const { return size_; }
    // Exactly `count` bytes from `offset`; empty when the range is not inside the source or the read fails.
    std::optional<std::vector<std::byte>> read(std::uint64_t offset, std::size_t count);

private:
    ByteSource() = default;

    std::unique_ptr<std::ifstream> file_; // null for a memory source
    std::vector<std::byte> memory_;
    std::uint64_t size_ = 0;
};

// --- Format constants ---
inline constexpr std::size_t kMagicBytes = 4;
inline constexpr char kMagic[kMagicBytes + 1] = "qres";
inline constexpr std::uint32_t kVersion = 1;
inline constexpr std::size_t kHeaderBytes = kMagicBytes + 4 * sizeof(std::uint32_t);
inline constexpr std::size_t kNodeBytes = 14;
inline constexpr std::uint16_t kFlagCompressed = 1;
inline constexpr std::uint16_t kFlagDirectory = 2;
inline constexpr std::uint16_t kKnownFlags = kFlagCompressed | kFlagDirectory;
inline constexpr std::size_t kNameHeaderBytes = sizeof(std::uint16_t) + sizeof(std::uint32_t);
inline constexpr std::size_t kNameUnitBytes = 2;
inline constexpr std::size_t kSizePrefixBytes = 4;
inline constexpr std::uint8_t kXorKey = 0x73;
inline constexpr std::uint16_t kLanguageC = 1;
inline constexpr std::uint32_t kRootNode = 0;

// --- Our caps ---
inline constexpr std::uint32_t kMaxNodes = 1'000'000;      // cards.rcc has 6002, foil.rcc 7873
inline constexpr std::size_t kMaxNameUnits = 1024;         // the longest name in the bundles has 46
inline constexpr std::size_t kMaxPathSegments = 32;        // the deepest path in the bundles has 4
inline constexpr std::size_t kMaxPathBytes = 4096;
inline constexpr std::size_t kMaxFileBytes = 64u * 1024u * 1024u; // the largest file in the bundles is about 2 MB

struct FileInfo {
    std::uint32_t node = 0;
    std::uint16_t country = 0;
    std::uint16_t language = 0;
    bool compressed = false;
    std::uint64_t data_offset = 0; // of the stored bytes, after the size prefix
    std::uint32_t stored_size = 0;
};

struct FileResult {
    std::optional<std::vector<std::byte>> bytes; // the decoded file
    std::string error;                           // when `bytes` is empty: why ("not found" for a missing path)
};

class Bundle {
public:
    struct OpenResult;
    static OpenResult open(const std::filesystem::path& path);
    static OpenResult from_memory(std::vector<std::byte> bytes);

    // Paths look like "/images/card/100005656.jpg"; a leading ':' (Qt's resource prefix) is allowed and empty segments
    // are skipped. The path is UTF-8.
    std::optional<FileInfo> find(std::string_view path, std::string* error = nullptr);
    bool contains(std::string_view path) { return find(path).has_value(); }
    FileResult read(std::string_view path);
    FileResult read(const FileInfo& file);

private:
    explicit Bundle(ByteSource source) : source_(std::move(source)) {}
    static OpenResult open_source(ByteSource source);

    struct Node {
        std::uint32_t name_offset = 0;
        std::uint16_t flags = 0;
        std::uint32_t child_count = 0; // directory
        std::uint32_t first_child = 0; // directory
        std::uint16_t country = 0;     // file
        std::uint16_t language = 0;    // file
        std::uint32_t data_offset = 0; // file
    };
    std::optional<Node> node(std::uint32_t index, std::string& error);
    std::optional<std::uint32_t> name_hash(std::uint32_t name_offset, std::string& error);
    // Whether the node's name equals `units`; empty on a read error.
    std::optional<bool> name_equals(std::uint32_t name_offset, const std::vector<std::uint16_t>& units,
                                    std::string& error);
    // The child of `parent` named `units`; for the last segment the "C" language variant is preferred.
    std::optional<std::uint32_t> child(const Node& parent_node, const std::vector<std::uint16_t>& units, bool last,
                                       std::string& error);

    ByteSource source_;
    std::uint64_t tree_ = 0;
    std::uint64_t data_ = 0;
    std::uint64_t names_ = 0;
    std::uint32_t node_count_ = 0; // nodes that fit between the tree offset and the end of the bundle
};

struct Bundle::OpenResult {
    std::optional<Bundle> bundle;
    std::string error;
};

// Qt 4's hash of a string's UTF-16 units, as stored with each name.
std::uint32_t qt_hash(std::span<const std::uint16_t> units);
// UTF-8 to UTF-16 units; empty for malformed UTF-8.
std::optional<std::vector<std::uint16_t>> utf16_units(std::string_view utf8);

} // namespace lon::rcc
