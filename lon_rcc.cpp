#include "lon_rcc.h"

#include <cstring>
#include <ios>
#include <limits>
#include <system_error>
#include <utility>

#include "hailstone_byte_io.h"
#include "lon_inflate.h"

namespace lon::rcc {

namespace {

constexpr unsigned kHashShift = 4;
constexpr std::uint32_t kHashTopNibble = 0xf0000000u;
constexpr unsigned kHashFoldShift = 23;

// UTF-8 decoding.
constexpr std::uint8_t kUtf8ContinuationMask = 0xc0;
constexpr std::uint8_t kUtf8ContinuationTag = 0x80;
constexpr std::uint8_t kUtf8PayloadMask = 0x3f;
constexpr unsigned kUtf8PayloadBits = 6;
constexpr std::uint8_t kUtf8AsciiLimit = 0x80;
constexpr std::uint8_t kUtf8TwoByteTagMask = 0xe0;
constexpr std::uint8_t kUtf8TwoByteTag = 0xc0;
constexpr std::uint8_t kUtf8ThreeByteTagMask = 0xf0;
constexpr std::uint8_t kUtf8ThreeByteTag = 0xe0;
constexpr std::uint8_t kUtf8FourByteTagMask = 0xf8;
constexpr std::uint8_t kUtf8FourByteTag = 0xf0;
constexpr std::uint8_t kUtf8TwoBytePayload = 0x1f;
constexpr std::uint8_t kUtf8ThreeBytePayload = 0x0f;
constexpr std::uint8_t kUtf8FourBytePayload = 0x07;
constexpr std::uint32_t kUtf8TwoByteMin = 0x80;
constexpr std::uint32_t kUtf8ThreeByteMin = 0x800;
constexpr std::uint32_t kUtf8FourByteMin = 0x10000;
constexpr std::uint32_t kMaxCodePoint = 0x10ffff;
constexpr std::uint32_t kSurrogateFirst = 0xd800;
constexpr std::uint32_t kSurrogateLast = 0xdfff;
constexpr std::uint32_t kHighSurrogateBase = 0xd800;
constexpr std::uint32_t kLowSurrogateBase = 0xdc00;
constexpr unsigned kSurrogateBits = 10;
constexpr std::uint32_t kSurrogateMask = 0x3ff;
constexpr std::uint32_t kSupplementaryBase = 0x10000;

constexpr char kResourcePrefix = ':';
constexpr char kPathSeparator = '/';

std::string text_of(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

std::string number(std::uint64_t value) { return std::to_string(value); }

} // namespace

// --- ByteSource ---

std::optional<ByteSource> ByteSource::open_file(const std::filesystem::path& path, std::string& error) {
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) {
        error = "cannot size " + text_of(path) + ": " + ec.message();
        return std::nullopt;
    }
    auto file = std::make_unique<std::ifstream>(path, std::ios::binary);
    if (!*file) {
        error = "cannot open " + text_of(path);
        return std::nullopt;
    }
    ByteSource source;
    source.file_ = std::move(file);
    source.size_ = static_cast<std::uint64_t>(size);
    return source;
}

ByteSource ByteSource::from_memory(std::vector<std::byte> bytes) {
    ByteSource source;
    source.size_ = bytes.size();
    source.memory_ = std::move(bytes);
    return source;
}

std::optional<std::vector<std::byte>> ByteSource::read(std::uint64_t offset, std::size_t count) {
    if (count > size_ || offset > size_ - count) return std::nullopt;
    if (file_ == nullptr) {
        const auto begin = memory_.begin() + static_cast<std::ptrdiff_t>(offset);
        return std::vector<std::byte>(begin, begin + static_cast<std::ptrdiff_t>(count));
    }
    if (offset > static_cast<std::uint64_t>((std::numeric_limits<std::streamoff>::max)()) ||
        count > static_cast<std::size_t>((std::numeric_limits<std::streamsize>::max)())) {
        return std::nullopt;
    }
    std::vector<std::byte> bytes(count);
    if (count == 0) return bytes;
    file_->clear();
    file_->seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    file_->read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(count));
    if (!*file_ || file_->gcount() != static_cast<std::streamsize>(count)) {
        file_->clear();
        return std::nullopt;
    }
    return bytes;
}

// --- Helpers ---

std::uint32_t qt_hash(std::span<const std::uint16_t> units) {
    std::uint32_t h = 0;
    for (const std::uint16_t unit : units) {
        h = (h << kHashShift) + unit;
        const std::uint32_t top = h & kHashTopNibble;
        h ^= top >> kHashFoldShift;
        h &= ~top;
    }
    return h;
}

std::optional<std::vector<std::uint16_t>> utf16_units(std::string_view utf8) {
    std::vector<std::uint16_t> units;
    units.reserve(utf8.size());
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto lead = static_cast<std::uint8_t>(utf8[i]);
        std::size_t extra = 0;
        std::uint32_t code = 0;
        std::uint32_t minimum = 0;
        if (lead < kUtf8AsciiLimit) {
            code = lead;
        } else if ((lead & kUtf8TwoByteTagMask) == kUtf8TwoByteTag) {
            extra = 1;
            code = lead & kUtf8TwoBytePayload;
            minimum = kUtf8TwoByteMin;
        } else if ((lead & kUtf8ThreeByteTagMask) == kUtf8ThreeByteTag) {
            extra = 2;
            code = lead & kUtf8ThreeBytePayload;
            minimum = kUtf8ThreeByteMin;
        } else if ((lead & kUtf8FourByteTagMask) == kUtf8FourByteTag) {
            extra = 3;
            code = lead & kUtf8FourBytePayload;
            minimum = kUtf8FourByteMin;
        } else {
            return std::nullopt;
        }
        if (extra > utf8.size() - i - 1) return std::nullopt;
        for (std::size_t k = 1; k <= extra; ++k) {
            const auto next = static_cast<std::uint8_t>(utf8[i + k]);
            if ((next & kUtf8ContinuationMask) != kUtf8ContinuationTag) return std::nullopt;
            code = (code << kUtf8PayloadBits) | (next & kUtf8PayloadMask);
        }
        if (code < minimum || code > kMaxCodePoint || (code >= kSurrogateFirst && code <= kSurrogateLast)) {
            return std::nullopt;
        }
        if (code >= kSupplementaryBase) {
            const std::uint32_t rest = code - kSupplementaryBase;
            units.push_back(static_cast<std::uint16_t>(kHighSurrogateBase + (rest >> kSurrogateBits)));
            units.push_back(static_cast<std::uint16_t>(kLowSurrogateBase + (rest & kSurrogateMask)));
        } else {
            units.push_back(static_cast<std::uint16_t>(code));
        }
        i += extra + 1;
    }
    return units;
}

// --- Bundle ---

Bundle::OpenResult Bundle::open(const std::filesystem::path& path) {
    std::string error;
    std::optional<ByteSource> source = ByteSource::open_file(path, error);
    if (!source) {
        OpenResult result;
        result.error = error;
        return result;
    }
    return open_source(std::move(*source));
}

Bundle::OpenResult Bundle::from_memory(std::vector<std::byte> bytes) {
    return open_source(ByteSource::from_memory(std::move(bytes)));
}

Bundle::OpenResult Bundle::open_source(ByteSource source) {
    OpenResult result;
    const std::optional<std::vector<std::byte>> header = source.read(0, kHeaderBytes);
    if (!header) {
        result.error = "resource bundle shorter than its header";
        return result;
    }
    if (std::memcmp(header->data(), kMagic, kMagicBytes) != 0) {
        result.error = "not a Qt resource bundle (no \"qres\" signature)";
        return result;
    }
    hailstone::ByteReader in(*header);
    in.skip(kMagicBytes);
    const std::uint32_t version = in.be<std::uint32_t>();
    const std::uint32_t tree = in.be<std::uint32_t>();
    const std::uint32_t data = in.be<std::uint32_t>();
    const std::uint32_t names = in.be<std::uint32_t>();
    if (version != kVersion) {
        result.error = "resource bundle version " + number(version) + " not supported";
        return result;
    }
    const std::uint64_t size = source.size();
    if (tree >= size || data >= size || names >= size) {
        result.error = "resource bundle offsets past its end";
        return result;
    }
    const std::uint64_t fitting = (size - tree) / kNodeBytes;
    if (fitting == 0) {
        result.error = "resource bundle has no room for its root node";
        return result;
    }
    Bundle bundle(std::move(source));
    bundle.tree_ = tree;
    bundle.data_ = data;
    bundle.names_ = names;
    bundle.node_count_ = static_cast<std::uint32_t>(fitting < kMaxNodes ? fitting : kMaxNodes);
    std::string error;
    const std::optional<Node> root = bundle.node(kRootNode, error);
    if (!root) {
        result.error = error;
        return result;
    }
    if ((root->flags & kFlagDirectory) == 0) {
        result.error = "resource bundle root is not a directory";
        return result;
    }
    result.bundle = std::move(bundle);
    return result;
}

std::optional<Bundle::Node> Bundle::node(std::uint32_t index, std::string& error) {
    if (index >= node_count_) {
        error = "resource node " + number(index) + " past the end of the tree";
        return std::nullopt;
    }
    const std::optional<std::vector<std::byte>> bytes =
        source_.read(tree_ + static_cast<std::uint64_t>(index) * kNodeBytes, kNodeBytes);
    if (!bytes) {
        error = "cannot read resource node " + number(index);
        return std::nullopt;
    }
    hailstone::ByteReader in(*bytes);
    Node n;
    n.name_offset = in.be<std::uint32_t>();
    n.flags = in.be<std::uint16_t>();
    if ((n.flags & ~kKnownFlags) != 0 || n.flags == kKnownFlags) {
        error = "resource node " + number(index) + " has unknown flags " + number(n.flags);
        return std::nullopt;
    }
    if ((n.flags & kFlagDirectory) != 0) {
        n.child_count = in.be<std::uint32_t>();
        n.first_child = in.be<std::uint32_t>();
        // Children always follow their parent, which also rules out cycles.
        if (n.child_count != 0 &&
            (n.first_child <= index || n.first_child >= node_count_ || n.child_count > node_count_ - n.first_child)) {
            error = "resource directory node " + number(index) + " has children outside the tree";
            return std::nullopt;
        }
    } else {
        n.country = in.be<std::uint16_t>();
        n.language = in.be<std::uint16_t>();
        n.data_offset = in.be<std::uint32_t>();
    }
    return n;
}

std::optional<std::uint32_t> Bundle::name_hash(std::uint32_t name_offset, std::string& error) {
    const std::optional<std::vector<std::byte>> bytes = source_.read(names_ + name_offset, kNameHeaderBytes);
    if (!bytes) {
        error = "resource name at " + number(name_offset) + " past the end of the bundle";
        return std::nullopt;
    }
    hailstone::ByteReader in(*bytes);
    in.skip(sizeof(std::uint16_t));
    return in.be<std::uint32_t>();
}

std::optional<bool> Bundle::name_equals(std::uint32_t name_offset, const std::vector<std::uint16_t>& units,
                                        std::string& error) {
    const std::optional<std::vector<std::byte>> header = source_.read(names_ + name_offset, kNameHeaderBytes);
    if (!header) {
        error = "resource name at " + number(name_offset) + " past the end of the bundle";
        return std::nullopt;
    }
    hailstone::ByteReader head(*header);
    const std::uint16_t length = head.be<std::uint16_t>();
    if (length > kMaxNameUnits) {
        error = "resource name of " + number(length) + " characters";
        return std::nullopt;
    }
    if (length != units.size()) return false;
    const std::optional<std::vector<std::byte>> text =
        source_.read(names_ + name_offset + kNameHeaderBytes, static_cast<std::size_t>(length) * kNameUnitBytes);
    if (!text) {
        error = "resource name at " + number(name_offset) + " runs past the end of the bundle";
        return std::nullopt;
    }
    hailstone::ByteReader in(*text);
    for (const std::uint16_t unit : units) {
        if (in.be<std::uint16_t>() != unit) return false;
    }
    return true;
}

std::optional<std::uint32_t> Bundle::child(const Node& parent_node, const std::vector<std::uint16_t>& units, bool last,
                                           std::string& error) {
    const std::uint32_t wanted = qt_hash(units);
    const std::uint32_t first = parent_node.first_child;
    // Lower bound of the wanted hash among the children (sorted by hash); at most log2(count) + 1 probes.
    std::uint32_t low = 0;
    std::uint32_t high = parent_node.child_count;
    while (low < high) {
        const std::uint32_t mid = low + (high - low) / 2;
        const std::optional<Node> n = node(first + mid, error);
        if (!n) return std::nullopt;
        const std::optional<std::uint32_t> h = name_hash(n->name_offset, error);
        if (!h) return std::nullopt;
        if (*h < wanted) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    std::optional<std::uint32_t> found;
    for (std::uint32_t i = low; i < parent_node.child_count; ++i) {
        const std::uint32_t index = first + i;
        const std::optional<Node> n = node(index, error);
        if (!n) return std::nullopt;
        const std::optional<std::uint32_t> h = name_hash(n->name_offset, error);
        if (!h) return std::nullopt;
        if (*h != wanted) break;
        const std::optional<bool> same = name_equals(n->name_offset, units, error);
        if (!same) return std::nullopt;
        if (!*same) continue;
        const bool directory = (n->flags & kFlagDirectory) != 0;
        if (!last) {
            if (directory) return index;
            continue;
        }
        if (directory) continue;
        if (n->language == kLanguageC) return index;
        if (!found) found = index;
    }
    if (!found) error = "not found";
    return found;
}

std::optional<FileInfo> Bundle::find(std::string_view path, std::string* error_out) {
    std::string error;
    const auto fail = [&](std::string reason) -> std::optional<FileInfo> {
        if (error_out != nullptr) *error_out = std::move(reason);
        return std::nullopt;
    };
    if (path.size() > kMaxPathBytes) return fail("resource path too long");
    if (!path.empty() && path.front() == kResourcePrefix) path.remove_prefix(1);

    std::vector<std::string_view> segments;
    std::size_t start = 0;
    while (start <= path.size()) {
        std::size_t end = path.find(kPathSeparator, start);
        if (end == std::string_view::npos) end = path.size();
        if (end > start) {
            if (segments.size() == kMaxPathSegments) return fail("resource path has too many parts");
            segments.push_back(path.substr(start, end - start));
        }
        start = end + 1;
    }
    if (segments.empty()) return fail("not found");

    std::uint32_t current = kRootNode;
    std::optional<Node> current_node = node(current, error);
    if (!current_node) return fail(error);
    for (std::size_t s = 0; s < segments.size(); ++s) {
        const std::optional<std::vector<std::uint16_t>> units = utf16_units(segments[s]);
        if (!units || units->size() > kMaxNameUnits) return fail("not found");
        const bool last = s + 1 == segments.size();
        const std::optional<std::uint32_t> next = child(*current_node, *units, last, error);
        if (!next) return fail(error);
        current = *next;
        current_node = node(current, error);
        if (!current_node) return fail(error);
    }

    FileInfo info;
    info.node = current;
    info.country = current_node->country;
    info.language = current_node->language;
    info.compressed = (current_node->flags & kFlagCompressed) != 0;
    const std::optional<std::vector<std::byte>> prefix =
        source_.read(data_ + current_node->data_offset, kSizePrefixBytes);
    if (!prefix) return fail("resource data of " + std::string(path) + " past the end of the bundle");
    hailstone::ByteReader in(*prefix);
    info.stored_size = in.be<std::uint32_t>();
    info.data_offset = data_ + current_node->data_offset + kSizePrefixBytes;
    return info;
}

FileResult Bundle::read(std::string_view path) {
    FileResult result;
    const std::optional<FileInfo> info = find(path, &result.error);
    if (!info) return result;
    return read(*info);
}

FileResult Bundle::read(const FileInfo& file) {
    FileResult result;
    if (file.stored_size > kMaxFileBytes) {
        result.error = "resource file of " + number(file.stored_size) + " bytes is over the limit";
        return result;
    }
    std::optional<std::vector<std::byte>> stored = source_.read(file.data_offset, file.stored_size);
    if (!stored) {
        result.error = "resource file runs past the end of the bundle";
        return result;
    }
    std::vector<std::byte> bytes;
    if (file.compressed) {
        if (stored->size() < kSizePrefixBytes) {
            result.error = "compressed resource file without its length";
            return result;
        }
        hailstone::ByteReader in(*stored);
        const std::uint32_t length = in.be<std::uint32_t>();
        if (length > kMaxFileBytes) {
            result.error = "compressed resource file of " + number(length) + " bytes is over the limit";
            return result;
        }
        inflate::Result inflated =
            inflate::zlib_stream(std::span<const std::byte>(*stored).subspan(kSizePrefixBytes), length);
        if (!inflated.bytes) {
            result.error = "compressed resource file: " + inflated.error;
            return result;
        }
        if (inflated.bytes->size() != length) {
            result.error = "compressed resource file inflates to " + number(inflated.bytes->size()) +
                           " bytes instead of " + number(length);
            return result;
        }
        bytes = std::move(*inflated.bytes);
    } else {
        bytes = std::move(*stored);
    }
    for (std::byte& b : bytes) b ^= std::byte{kXorKey};
    result.bytes = std::move(bytes);
    return result;
}

} // namespace lon::rcc
