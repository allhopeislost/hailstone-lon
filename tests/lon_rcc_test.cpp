// Qt resource bundles (lon_rcc.h) and the zlib wrapper (lon_inflate.h): hand-made bundles, malformed ones, and the
// card game's own bundles when LON_CLIENT_DIR names the card game's folder.
#include <doctest/doctest.h>

#include <zlib.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "hailstone_byte_io.h"
#include "lon_inflate.h"
#include "lon_rcc.h"

using namespace lon;

namespace {

std::vector<std::byte> bytes_of(std::string_view text) {
    std::vector<std::byte> out(text.size());
    std::transform(text.begin(), text.end(), out.begin(), [](char c) { return static_cast<std::byte>(c); });
    return out;
}

std::string text_of(const std::vector<std::byte>& bytes) {
    std::string out(bytes.size(), '\0');
    std::transform(bytes.begin(), bytes.end(), out.begin(), [](std::byte b) { return static_cast<char>(b); });
    return out;
}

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

void put_be32(std::vector<std::byte>& image, std::size_t offset, std::uint32_t value) {
    hailstone::ByteWriter w;
    w.be(value);
    std::copy(w.data().begin(), w.data().end(), image.begin() + static_cast<std::ptrdiff_t>(offset));
}

void put_be16(std::vector<std::byte>& image, std::size_t offset, std::uint16_t value) {
    hailstone::ByteWriter w;
    w.be(value);
    std::copy(w.data().begin(), w.data().end(), image.begin() + static_cast<std::ptrdiff_t>(offset));
}

std::uint32_t get_be32(const std::vector<std::byte>& image, std::size_t offset) {
    hailstone::ByteReader in(image.data() + offset, sizeof(std::uint32_t));
    return in.be<std::uint32_t>();
}

std::vector<std::uint16_t> ascii_units(std::string_view text) {
    return std::vector<std::uint16_t>(text.begin(), text.end());
}

struct TestFile {
    std::string path; // "/a/b.txt"
    std::string content;
    std::uint16_t language = rcc::kLanguageC;
    bool compressed = false;
};

// Builds a bundle the way the game's bundles are laid out: header, data, names, tree; children consecutive, sorted by
// name hash, after their parent. Same-named siblings (language variants) keep the order they were given in.
std::vector<std::byte> make_bundle(const std::vector<TestFile>& files) {
    struct TNode {
        std::string name;
        bool dir = true;
        std::size_t file = 0;
        std::vector<std::size_t> kids;
    };
    std::vector<TNode> nodes(1);
    for (std::size_t f = 0; f < files.size(); ++f) {
        std::size_t at = 0;
        std::string_view rest = files[f].path;
        while (!rest.empty()) {
            if (rest.front() == '/') {
                rest.remove_prefix(1);
                continue;
            }
            const std::size_t end = std::min(rest.find('/'), rest.size());
            const std::string part(rest.substr(0, end));
            rest.remove_prefix(end);
            const bool leaf = rest.empty();
            std::size_t next = nodes.size();
            if (!leaf) {
                for (std::size_t k : nodes[at].kids) {
                    if (nodes[k].dir && nodes[k].name == part) next = k;
                }
            }
            if (next == nodes.size()) {
                TNode n;
                n.name = part;
                n.dir = !leaf;
                n.file = f;
                nodes.push_back(n);
                nodes[at].kids.push_back(next);
            }
            at = next;
        }
    }
    for (TNode& n : nodes) {
        std::stable_sort(n.kids.begin(), n.kids.end(), [&](std::size_t a, std::size_t b) {
            return rcc::qt_hash(ascii_units(nodes[a].name)) < rcc::qt_hash(ascii_units(nodes[b].name));
        });
    }
    // Breadth-first numbering, so every directory's children are consecutive and follow it.
    std::vector<std::size_t> order = {0};
    std::map<std::size_t, std::uint32_t> number_of = {{0, 0}};
    for (std::size_t i = 0; i < order.size(); ++i) {
        for (std::size_t k : nodes[order[i]].kids) {
            number_of[k] = static_cast<std::uint32_t>(order.size());
            order.push_back(k);
        }
    }

    hailstone::ByteWriter data;
    hailstone::ByteWriter names;
    hailstone::ByteWriter tree;
    for (std::size_t i = 0; i < order.size(); ++i) {
        const TNode& n = nodes[order[i]];
        const auto name_offset = static_cast<std::uint32_t>(names.size());
        if (i != 0) {
            const std::vector<std::uint16_t> units = ascii_units(n.name);
            names.be(static_cast<std::uint16_t>(units.size()));
            names.be(rcc::qt_hash(units));
            for (std::uint16_t u : units) names.be(u);
        }
        tree.be(i == 0 ? 0u : name_offset);
        if (n.dir) {
            tree.be(rcc::kFlagDirectory);
            tree.be(static_cast<std::uint32_t>(n.kids.size()));
            tree.be(n.kids.empty() ? 0u : number_of[n.kids.front()]);
        } else {
            const TestFile& file = files[n.file];
            std::vector<std::byte> content = bytes_of(file.content);
            for (std::byte& b : content) b ^= std::byte{rcc::kXorKey};
            tree.be(file.compressed ? rcc::kFlagCompressed : std::uint16_t{0});
            tree.be(std::uint16_t{0});
            tree.be(file.language);
            tree.be(static_cast<std::uint32_t>(data.size()));
            if (file.compressed) {
                const std::vector<std::byte> packed = deflate_bytes(content);
                data.be(static_cast<std::uint32_t>(rcc::kSizePrefixBytes + packed.size()));
                data.be(static_cast<std::uint32_t>(content.size()));
                data.bytes(packed);
            } else {
                data.be(static_cast<std::uint32_t>(content.size()));
                data.bytes(content);
            }
        }
    }
    hailstone::ByteWriter out;
    out.bytes(bytes_of("qres"));
    out.be(rcc::kVersion);
    const auto data_offset = static_cast<std::uint32_t>(rcc::kHeaderBytes);
    const auto names_offset = static_cast<std::uint32_t>(data_offset + data.size());
    const auto tree_offset = static_cast<std::uint32_t>(names_offset + names.size());
    out.be(tree_offset);
    out.be(data_offset);
    out.be(names_offset);
    out.bytes(data.data());
    out.bytes(names.data());
    out.bytes(tree.data());
    return out.take();
}

rcc::Bundle open_bundle(std::vector<std::byte> image) {
    rcc::Bundle::OpenResult opened = rcc::Bundle::from_memory(std::move(image));
    INFO(opened.error);
    REQUIRE(opened.bundle);
    return std::move(*opened.bundle);
}

// The header: magic, version, then the tree, data and names offsets.
std::size_t tree_offset(const std::vector<std::byte>& image) { return get_be32(image, rcc::kMagicBytes + 4); }
std::size_t node_offset(const std::vector<std::byte>& image, std::uint32_t node) {
    return tree_offset(image) + node * rcc::kNodeBytes;
}

const std::vector<TestFile> kFiles = {
    {"/images/card/1.jpg", "first picture"},
    {"/images/card/2.jpg", "second picture, stored compressed", rcc::kLanguageC, true},
    {"/images/card/pack.png", "german pack", 42},
    {"/images/card/pack.png", "french pack", 37},
    {"/images/card/pack.png", "neutral pack", rcc::kLanguageC},
    {"/images/card/only_fr.png", "french only", 37},
    {"/sounds/a.ogg", "sound"},
};

} // namespace

TEST_CASE("Lon inflate: round trips, limits and malformed streams") {
    const std::vector<std::byte> plain = bytes_of(std::string(10000, 'x') + "end");
    const std::vector<std::byte> packed = deflate_bytes(plain);
    {
        const inflate::Result r = inflate::zlib_stream(packed, plain.size());
        INFO(r.error);
        REQUIRE(r.bytes);
        CHECK(*r.bytes == plain);
    }
    { // a generous limit gives the same bytes
        const inflate::Result r = inflate::zlib_stream(packed, plain.size() * 10);
        REQUIRE(r.bytes);
        CHECK(*r.bytes == plain);
    }
    { // one byte under the output size
        const inflate::Result r = inflate::zlib_stream(packed, plain.size() - 1);
        CHECK_FALSE(r.bytes);
        CHECK_FALSE(r.error.empty());
    }
    { // a limit of zero
        CHECK_FALSE(inflate::zlib_stream(packed, 0).bytes);
        const inflate::Result empty = inflate::zlib_stream(deflate_bytes({}), 0);
        REQUIRE(empty.bytes);
        CHECK(empty.bytes->empty());
    }
    { // every cut of the stream
        for (std::size_t n = 0; n < packed.size(); ++n) {
            INFO("prefix of " << n << " bytes");
            CHECK_FALSE(inflate::zlib_stream(std::span<const std::byte>(packed.data(), n), plain.size()).bytes);
        }
    }
    { // bytes after the stream
        std::vector<std::byte> longer = packed;
        longer.push_back(std::byte{0});
        CHECK_FALSE(inflate::zlib_stream(longer, plain.size()).bytes);
    }
    { // not zlib at all, and a damaged checksum
        CHECK_FALSE(inflate::zlib_stream(bytes_of("this is not a zlib stream"), 1000).bytes);
        std::vector<std::byte> damaged = packed;
        damaged.back() ^= std::byte{0xff};
        CHECK_FALSE(inflate::zlib_stream(damaged, plain.size()).bytes);
        CHECK_FALSE(inflate::zlib_stream({}, 1000).bytes);
    }
}

TEST_CASE("Lon rcc: helpers") {
    CHECK(rcc::qt_hash(ascii_units("")) == 0);
    CHECK(rcc::qt_hash(ascii_units("a")) == 0x61);
    CHECK(rcc::qt_hash(ascii_units("ab")) == 0x672);
    // Long enough for the top nibble to fold back in.
    const std::vector<std::uint16_t> long_name = ascii_units("100005656.jpg");
    std::uint32_t h = 0;
    for (std::uint16_t u : long_name) {
        h = (h << 4) + u;
        const std::uint32_t g = h & 0xf0000000u;
        h ^= g >> 23;
        h &= ~g;
    }
    CHECK(rcc::qt_hash(long_name) == h);

    CHECK(rcc::utf16_units("abc") == ascii_units("abc"));
    CHECK(rcc::utf16_units("\xc3\xa9") == std::vector<std::uint16_t>{0xe9});
    CHECK(rcc::utf16_units("\xf0\x9f\x82\xa1") == std::vector<std::uint16_t>{0xd83c, 0xdca1});
    CHECK_FALSE(rcc::utf16_units("\xc3"));         // cut short
    CHECK_FALSE(rcc::utf16_units("\xc0\xaf"));     // overlong
    CHECK_FALSE(rcc::utf16_units("\xed\xa0\x80")); // a surrogate
    CHECK_FALSE(rcc::utf16_units("\xff"));
}

TEST_CASE("Lon rcc: a hand-made bundle") {
    rcc::Bundle bundle = open_bundle(make_bundle(kFiles));
    {
        const rcc::FileResult r = bundle.read("/images/card/1.jpg");
        INFO(r.error);
        REQUIRE(r.bytes);
        CHECK(text_of(*r.bytes) == "first picture");
    }
    { // Qt's prefix and doubled separators
        const rcc::FileResult r = bundle.read(":/images//card/1.jpg");
        REQUIRE(r.bytes);
        CHECK(text_of(*r.bytes) == "first picture");
    }
    { // compressed
        const std::optional<rcc::FileInfo> info = bundle.find("/images/card/2.jpg");
        REQUIRE(info);
        CHECK(info->compressed);
        const rcc::FileResult r = bundle.read(*info);
        INFO(r.error);
        REQUIRE(r.bytes);
        CHECK(text_of(*r.bytes) == "second picture, stored compressed");
    }
    { // the neutral variant wins wherever it stands among its siblings
        const std::optional<rcc::FileInfo> info = bundle.find("/images/card/pack.png");
        REQUIRE(info);
        CHECK(info->language == rcc::kLanguageC);
        const rcc::FileResult r = bundle.read(*info);
        REQUIRE(r.bytes);
        CHECK(text_of(*r.bytes) == "neutral pack");
    }
    { // without a neutral variant, the first one
        const rcc::FileResult r = bundle.read("/images/card/only_fr.png");
        REQUIRE(r.bytes);
        CHECK(text_of(*r.bytes) == "french only");
    }
    CHECK(bundle.contains("/sounds/a.ogg"));
    CHECK_FALSE(bundle.contains("/sounds/b.ogg"));
    CHECK_FALSE(bundle.contains("/images/card"));          // a directory
    CHECK_FALSE(bundle.contains("/images/card/1.jpg/x"));  // a file used as a directory
    CHECK_FALSE(bundle.contains("/"));
    CHECK_FALSE(bundle.contains(""));
    CHECK_FALSE(bundle.contains("/images/card/\xff.jpg")); // not UTF-8
    std::string error;
    CHECK_FALSE(bundle.find("/images/card/3.jpg", &error));
    CHECK(error == "not found");

    std::string deep;
    for (std::size_t i = 0; i <= rcc::kMaxPathSegments; ++i) deep += "/d";
    CHECK_FALSE(bundle.contains(deep));
    CHECK_FALSE(bundle.contains(std::string(rcc::kMaxPathBytes + 1, 'a')));
}

TEST_CASE("Lon rcc: malformed bundles") {
    const std::vector<std::byte> good = make_bundle(kFiles);
    const auto opens = [](std::vector<std::byte> image) { return rcc::Bundle::from_memory(std::move(image)).bundle; };
    CHECK(opens(good));

    SUBCASE("header") {
        for (std::size_t n = 0; n < rcc::kHeaderBytes; ++n) {
            CHECK_FALSE(opens(std::vector<std::byte>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n))));
        }
        std::vector<std::byte> image = good;
        image[0] = std::byte{'Q'};
        CHECK_FALSE(opens(image));
        image = good;
        put_be32(image, rcc::kMagicBytes, 2); // version
        CHECK_FALSE(opens(image));
        for (std::size_t field = 1; field <= 3; ++field) { // tree, data, names offsets past the end
            image = good;
            put_be32(image, rcc::kMagicBytes + field * 4, static_cast<std::uint32_t>(good.size()));
            CHECK_FALSE(opens(image));
        }
        image = good;
        put_be32(image, rcc::kMagicBytes + 4, static_cast<std::uint32_t>(good.size() - 1)); // tree with no full node
        CHECK_FALSE(opens(image));
    }

    SUBCASE("root that is not a directory, unknown flags") {
        std::vector<std::byte> image = good;
        put_be16(image, node_offset(image, 0) + 4, 0);
        CHECK_FALSE(opens(image));
        image = good;
        put_be16(image, node_offset(image, 0) + 4, 0x0102);
        CHECK_FALSE(opens(image));
        image = good;
        put_be16(image, node_offset(image, 0) + 4, rcc::kFlagDirectory | rcc::kFlagCompressed);
        CHECK_FALSE(opens(image));
    }

    SUBCASE("cyclic and out-of-range children") {
        std::vector<std::byte> image = good;
        put_be32(image, node_offset(image, 0) + 10, 0); // the root as its own first child
        CHECK_FALSE(opens(image));
        image = good;
        put_be32(image, node_offset(image, 1) + 10, 1); // a directory as its own child
        {
            rcc::Bundle b = open_bundle(image);
            CHECK_FALSE(b.contains("/images/card/1.jpg"));
            CHECK_FALSE(b.contains("/sounds/a.ogg"));
        }
        image = good;
        put_be32(image, node_offset(image, 0) + 6, 0xffffffffu); // child count that overflows
        CHECK_FALSE(opens(image));
        image = good;
        put_be32(image, node_offset(image, 0) + 10, 0x7fffffffu); // first child far past the tree
        CHECK_FALSE(opens(image));
    }

    SUBCASE("names") {
        rcc::Bundle b = open_bundle(good);
        const std::optional<rcc::FileInfo> info = b.find("/sounds/a.ogg");
        REQUIRE(info);
        std::vector<std::byte> image = good;
        // Every node's name offset far past the end.
        const std::size_t tree = tree_offset(image);
        const std::size_t count = (image.size() - tree) / rcc::kNodeBytes;
        for (std::size_t i = 1; i < count; ++i) put_be32(image, tree + i * rcc::kNodeBytes, 0x7fffffffu);
        rcc::Bundle broken = open_bundle(image);
        std::string error;
        CHECK_FALSE(broken.find("/sounds/a.ogg", &error));
        CHECK_FALSE(error.empty());
        // A name length past the end of the bundle, with the stored hash still matching.
        image = good;
        const std::size_t names = get_be32(image, rcc::kMagicBytes + 12);
        put_be16(image, names, 0xffff);
        rcc::Bundle long_name = open_bundle(image);
        (void)long_name.contains("/images/card/1.jpg"); // must not crash or read past the end
    }

    SUBCASE("file data") {
        rcc::Bundle b = open_bundle(good);
        std::optional<rcc::FileInfo> info = b.find("/images/card/1.jpg");
        REQUIRE(info);
        rcc::FileInfo bad = *info;
        bad.stored_size = static_cast<std::uint32_t>(good.size());
        CHECK_FALSE(b.read(bad).bytes);
        bad.stored_size = static_cast<std::uint32_t>(rcc::kMaxFileBytes + 1);
        CHECK_FALSE(b.read(bad).bytes);

        // A data offset past the end.
        std::vector<std::byte> image = good;
        const std::size_t tree = tree_offset(image);
        const std::size_t count = (image.size() - tree) / rcc::kNodeBytes;
        for (std::size_t i = 1; i < count; ++i) {
            const std::size_t at = tree + i * rcc::kNodeBytes;
            if ((static_cast<std::uint8_t>(image[at + 5]) & rcc::kFlagDirectory) == 0) {
                put_be32(image, at + 10, 0x7fffff00u);
            }
        }
        rcc::Bundle far = open_bundle(image);
        CHECK_FALSE(far.read("/images/card/1.jpg").bytes);

        // Compressed: a bad stream, a length over the cap, a length that does not match.
        std::optional<rcc::FileInfo> packed = b.find("/images/card/2.jpg");
        REQUIRE(packed);
        image = good;
        const std::size_t stream = static_cast<std::size_t>(packed->data_offset) + rcc::kSizePrefixBytes;
        image[stream] = std::byte{0};
        CHECK_FALSE(open_bundle(image).read("/images/card/2.jpg").bytes);
        image = good;
        const auto length_at = static_cast<std::size_t>(packed->data_offset);
        put_be32(image, length_at, static_cast<std::uint32_t>(rcc::kMaxFileBytes + 1));
        CHECK_FALSE(open_bundle(image).read("/images/card/2.jpg").bytes);
        image = good;
        const std::uint32_t length = get_be32(image, length_at);
        put_be32(image, length_at, length + 1);
        CHECK_FALSE(open_bundle(image).read("/images/card/2.jpg").bytes);
        put_be32(image, length_at, length - 1);
        CHECK_FALSE(open_bundle(image).read("/images/card/2.jpg").bytes);
        rcc::FileInfo tiny = *packed;
        tiny.stored_size = 2;
        CHECK_FALSE(b.read(tiny).bytes);
    }
}

TEST_CASE("Lon rcc: the card game's bundles") {
    const char* dir = std::getenv("LON_CLIENT_DIR");
    if (dir == nullptr || *dir == '\0') {
        MESSAGE("LON_CLIENT_DIR is not set: the game's .rcc bundles are not checked");
        return;
    }
    const std::filesystem::path root(dir);
    {
        rcc::Bundle::OpenResult opened = rcc::Bundle::open(root / "cards.rcc");
        INFO(opened.error);
        REQUIRE(opened.bundle);
        rcc::Bundle& cards = *opened.bundle;
        // French and German variants come before the neutral one here.
        const std::optional<rcc::FileInfo> pack = cards.find("/images/card/uncompressed_set15/15900001.png");
        REQUIRE(pack);
        CHECK(pack->language == rcc::kLanguageC);
        const rcc::FileResult png = cards.read(*pack);
        INFO(png.error);
        REQUIRE(png.bytes);
        REQUIRE(png.bytes->size() > 8);
        CHECK((*png.bytes)[0] == std::byte{0x89});
        CHECK((*png.bytes)[1] == std::byte{'P'});
        CHECK((*png.bytes)[2] == std::byte{'N'});
        CHECK((*png.bytes)[3] == std::byte{'G'});
    }
    {
        rcc::Bundle::OpenResult opened = rcc::Bundle::open(root / "foil.rcc");
        INFO(opened.error);
        REQUIRE(opened.bundle);
        const std::optional<rcc::FileInfo> info = opened.bundle->find("/images/foils/large/100013467.bmp");
        REQUIRE(info);
        CHECK(info->compressed);
        const rcc::FileResult bmp = opened.bundle->read(*info);
        INFO(bmp.error);
        REQUIRE(bmp.bytes);
        REQUIRE(bmp.bytes->size() > 2);
        CHECK((*bmp.bytes)[0] == std::byte{'B'});
        CHECK((*bmp.bytes)[1] == std::byte{'M'});
    }
}
