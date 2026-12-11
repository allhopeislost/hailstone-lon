// Saved card collections (lon_collection.h): hand-made data, malformed data, and the player's own default.cln when
// LON_CLIENT_DIR names the card game's folder.
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ios>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#include "lon_collection.h"
#include "lon_wire.h"

using namespace lon;
using lon::wire::InstanceId;

namespace {

struct EntrySpec {
    std::int32_t archetype;
    std::int32_t version;
    std::vector<InstanceId> instances;
    std::vector<InstanceId> non_tradable;
};

std::vector<std::byte> make_collection(std::int32_t version, const std::vector<EntrySpec>& entries) {
    wire::Writer w;
    w.header({collection::kCollectionClass, version});
    w.string("default");
    w.string("");
    w.string("");
    w.compact(static_cast<std::int32_t>(entries.size()));
    for (const EntrySpec& e : entries) {
        w.compact(e.archetype); // key
        w.header({collection::kEntryClass, e.version});
        w.compact(e.archetype);
        if (e.version < collection::kEntryNoLegacyIntVersion) w.compact(-7);
        w.compact(0);
        if (e.version >= collection::kEntryFlagVersion) w.compact(1);
        w.instance_id_list(e.instances);
        w.instance_id_list(e.non_tradable);
    }
    if (version >= collection::kCollectionTrailerVersion) {
        w.compact(0);
        w.string("");
        w.compact(0);
    }
    if (version >= collection::kCollectionLastIntVersion) w.compact(16);
    return w.take();
}

} // namespace

TEST_CASE("Lon collection: a hand-made collection") {
    const std::vector<EntrySpec> specs = {
        {900001, 7, {{900001, 0, 1}, {900001, 0, 2}}, {}},
        {1300001, 7, {}, {{1300001, 0, 1}}},
        {5, 6, {{5, 0, 3}}, {}},
    };
    const std::vector<std::byte> data = make_collection(3, specs);
    const collection::ReadResult result = collection::read_collection(data);
    INFO(result.error);
    REQUIRE(result.collection);
    const collection::Collection& c = *result.collection;
    CHECK(c.version == 3);
    CHECK(c.header_strings[0] == "default");
    CHECK(c.header_strings[1].empty());
    CHECK(c.header_strings[2].empty());
    REQUIRE(c.entries.size() == 3);
    CHECK(c.entries[0].key == 900001);
    CHECK(c.entries[0].archetype == 900001);
    CHECK(c.entries[0].version == 7);
    CHECK_FALSE(c.entries[0].unknown_legacy);
    CHECK(c.entries[0].unknown_flag == 1);
    CHECK(c.entries[0].instances == specs[0].instances);
    CHECK(c.entries[1].non_tradable == specs[1].non_tradable);
    CHECK(c.entries[2].unknown_legacy == -7);
    CHECK(c.unknown_trailer_int1 == 0);
    CHECK(c.unknown_trailer_string == std::string());
    CHECK(c.unknown_trailer_int2 == 0);
    CHECK(c.unknown_trailer_int3 == 16);
    CHECK(collection::total_instances(c) == 4);
    REQUIRE(collection::find_entry(c, 1300001));
    CHECK(collection::find_entry(c, 1300001)->non_tradable.size() == 1);
    CHECK_FALSE(collection::find_entry(c, 42));

    for (std::size_t n = 0; n < data.size(); ++n) {
        INFO("prefix of " << n << " bytes");
        const collection::ReadResult cut = collection::read_collection(std::span<const std::byte>(data.data(), n));
        CHECK_FALSE(cut.collection);
        CHECK_FALSE(cut.error.empty());
    }
}

TEST_CASE("Lon collection: versions and malformed data") {
    { // version 1 has no trailer
        const std::vector<std::byte> data = make_collection(1, {{7, 7, {{7, 0, 1}}, {}}});
        const collection::ReadResult result = collection::read_collection(data);
        INFO(result.error);
        REQUIRE(result.collection);
        CHECK_FALSE(result.collection->unknown_trailer_int1);
        CHECK_FALSE(result.collection->unknown_trailer_int3);
    }
    { // version 2 has the trailer without its last integer
        const std::vector<std::byte> data = make_collection(2, {});
        const collection::ReadResult result = collection::read_collection(data);
        INFO(result.error);
        REQUIRE(result.collection);
        CHECK(result.collection->unknown_trailer_string);
        CHECK_FALSE(result.collection->unknown_trailer_int3);
    }
    { // a byte too many
        std::vector<std::byte> data = make_collection(3, {{7, 7, {}, {}}});
        data.push_back(std::byte{0});
        const collection::ReadResult result = collection::read_collection(data);
        CHECK_FALSE(result.collection);
        CHECK(result.error_offset == data.size() - 1);
    }
    { // unsupported versions
        CHECK_FALSE(collection::read_collection(make_collection(4, {})).collection);
        CHECK_FALSE(collection::read_collection(make_collection(0, {})).collection);
        CHECK_FALSE(collection::read_collection(make_collection(3, {{7, 5, {}, {}}})).collection);
        CHECK_FALSE(collection::read_collection(make_collection(3, {{7, 8, {}, {}}})).collection);
    }
    { // another class where the collection or an entry belongs
        std::vector<std::byte> data = make_collection(3, {});
        data[0] = std::byte{0x24}; // class 52 instead of 51
        CHECK_FALSE(collection::read_collection(data).collection);
    }
    { // an entry count larger than the data, and one over the cap
        wire::Writer w;
        w.header({collection::kCollectionClass, 3});
        w.string("default");
        w.string("");
        w.string("");
        wire::Writer over_cap = w;
        w.compact(5000);
        over_cap.compact(collection::kMaxEntries + 1);
        CHECK_FALSE(collection::read_collection(w.data()).collection);
        CHECK_FALSE(collection::read_collection(over_cap.data()).collection);
    }
    { // empty input
        CHECK_FALSE(collection::read_collection({}).collection);
    }
}

TEST_CASE("Lon collection: the card game's default.cln") {
    const char* dir = std::getenv("LON_CLIENT_DIR");
    if (dir == nullptr || *dir == '\0') {
        MESSAGE("LON_CLIENT_DIR is not set: default.cln is not checked");
        return;
    }
    const std::filesystem::path path = std::filesystem::path(dir) / "data" / "collections" / "default.cln";
    INFO("file: " << path.string());
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    REQUIRE_FALSE(ec);
    REQUIRE(size <= collection::kMaxCollectionFileBytes);
    std::vector<std::byte> data(static_cast<std::size_t>(size));
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file);
    file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    REQUIRE(file.gcount() == static_cast<std::streamsize>(data.size()));

    const collection::ReadResult result = collection::read_collection(data);
    INFO("error: " << result.error << " at byte " << result.error_offset);
    REQUIRE(result.collection); // read_collection succeeds only when it consumed every byte
    const collection::Collection& c = *result.collection;
    CHECK(c.version == 3);
    CHECK(c.header_strings[0] == "default");
    CHECK(c.entries.size() == 9445);
    REQUIRE_FALSE(c.entries.empty());
    CHECK(c.entries.front().key == 900001);
    const collection::Entry* pass = collection::find_entry(c, 900001);
    REQUIRE(pass);
    CHECK(pass->instances.size() == 100);
    REQUIRE_FALSE(pass->instances.empty());
    const InstanceId first_pass{900001, 0, 1};
    CHECK(pass->instances.front() == first_pass);
    // The file's last byte is 0x10: the complement flag on a zero value, which is -1.
    CHECK(c.unknown_trailer_int3 == -1);
}
