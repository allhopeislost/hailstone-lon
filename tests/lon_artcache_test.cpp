// The card window's picture cache (lon_artcache.h): names, signatures, eviction order, budgets, and the folder it
// writes, in a scratch folder of its own.
#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include "lon_artcache.h"

using namespace lon::art;
namespace fs = std::filesystem;

namespace {

// A folder of its own under the system's temporary folder, removed with everything in it at the end.
class ScratchDir {
public:
    ScratchDir() {
        static std::atomic<std::uint64_t> counter{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = fs::temp_directory_path() /
                ("lon_artcache_test_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
        fs::create_directories(path_);
    }
    ~ScratchDir() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    ScratchDir(const ScratchDir&) = delete;
    ScratchDir& operator=(const ScratchDir&) = delete;
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

std::vector<std::byte> bytes_of(std::initializer_list<unsigned> values, std::size_t pad = 0) {
    std::vector<std::byte> out;
    for (unsigned v : values) out.push_back(static_cast<std::byte>(v));
    out.resize(out.size() + pad, std::byte{0x42});
    return out;
}

std::vector<std::byte> jpeg(std::size_t pad = 16) { return bytes_of({0xff, 0xd8, 0xff, 0xe0}, pad); }
std::vector<std::byte> png(std::size_t pad = 16) {
    return bytes_of({0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a}, pad);
}

std::vector<std::byte> read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> out(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) out[i] = static_cast<std::byte>(raw[i]);
    return out;
}

void write_file(const fs::path& p, std::string_view text) {
    std::ofstream out(p, std::ios::binary);
    out << text;
}

std::set<std::string> names_in(const fs::path& dir) {
    std::set<std::string> names;
    for (const fs::directory_entry& e : fs::directory_iterator(dir)) names.insert(e.path().filename().string());
    return names;
}

// A source that hands out the given bytes by archetype and counts its calls.
struct FakeSource {
    std::map<std::int32_t, std::vector<std::byte>> pictures;
    std::size_t calls = 0;
    Cache::Source source() {
        return [this](std::int32_t archetype) -> std::optional<std::vector<std::byte>> {
            ++calls;
            const auto it = pictures.find(archetype);
            if (it == pictures.end()) return std::nullopt;
            return it->second;
        };
    }
};

} // namespace

TEST_CASE("artcache: signatures choose the extension") {
    CHECK(format_of(jpeg()) == Format::jpeg);
    CHECK(format_of(png()) == Format::png);
    CHECK_FALSE(format_of(bytes_of({'B', 'M', 0, 0})));            // a BMP is not cached
    CHECK_FALSE(format_of(bytes_of({0xff, 0xd8})));                // too short
    CHECK_FALSE(format_of(bytes_of({0x89, 'P', 'N', 'G', 0x0d}))); // a cut PNG signature
    CHECK_FALSE(format_of({}));
    CHECK(extension(Format::jpeg) == "jpg");
    CHECK(extension(Format::png) == "png");
}

TEST_CASE("artcache: names come from the archetype number alone") {
    CHECK(file_name(100005656, Format::jpeg) == "100005656.jpg");
    CHECK(file_name(5900001, Format::png) == "5900001.png");
    CHECK(file_name(0, Format::jpeg).empty());
    CHECK(file_name(-3, Format::png).empty());
    CHECK(relative_path("5.jpg") == "cache/5.jpg");

    CHECK(parse_file_name("100005656.jpg") == NameInfo{100005656, Format::jpeg});
    CHECK(parse_file_name("2147483647.png") == NameInfo{2147483647, Format::png});
    for (const char* bad : {"", ".jpg", "0.jpg", "012.jpg", "12.JPG", "12.jpeg", "12.bmp", "12", "-1.jpg",
                            "2147483648.jpg", "99999999999.jpg", "1a.jpg", "12.jpg.tmp", "../1.jpg", "1.jpg/x",
                            "1 .jpg", "lon.ini"}) {
        INFO(bad);
        CHECK_FALSE(parse_file_name(bad));
    }
    CHECK(parse_temp_name("12.png.tmp") == NameInfo{12, Format::png});
    CHECK_FALSE(parse_temp_name("12.png"));
    CHECK_FALSE(parse_temp_name(".tmp"));
    CHECK_FALSE(parse_temp_name("x.png.tmp"));
}

TEST_CASE("artcache: the index removes the least recently used first") {
    Index index(3, 100);
    index.add(1, Format::jpeg, 10);
    index.add(2, Format::jpeg, 10);
    index.add(3, Format::png, 10);
    CHECK(index.size() == 3);
    CHECK(index.total_bytes() == 30);
    index.touch(1); // 2 is now the oldest
    std::vector<Entry> gone = index.make_room(10);
    REQUIRE(gone.size() == 1);
    CHECK(gone[0].archetype == 2);
    CHECK(index.size() == 2);
    CHECK_FALSE(index.find(2));
    REQUIRE(index.find(1));

    // Bytes count too: 85 more needs 3 (for the file count) and then 1 (for the bytes) to go; 4 is the newest.
    index.add(4, Format::jpeg, 10); // 3, 1, 4
    gone = index.make_room(85);
    REQUIRE(gone.size() == 2);
    CHECK(gone[0].archetype == 3);
    CHECK(gone[1].archetype == 1);
    CHECK(index.total_bytes() == 10);

    // Replacing an entry does not count it twice.
    index.add(4, Format::png, 30);
    CHECK(index.size() == 1);
    CHECK(index.total_bytes() == 30);
    CHECK(index.find(4)->format == Format::png);

    CHECK(index.fits(100));
    CHECK_FALSE(index.fits(101));
    CHECK_FALSE(Index(0, 100).fits(1));

    Index over(1, 1000);
    over.add(7, Format::jpeg, 1);
    over.add(8, Format::jpeg, 1); // add does not make room by itself
    gone = over.trim();
    REQUIRE(gone.size() == 1);
    CHECK(gone[0].archetype == 7);
    CHECK(over.remove(8));
    CHECK_FALSE(over.remove(8));
    CHECK(over.total_bytes() == 0);
}

TEST_CASE("artcache: no UI folder, no cache") {
    ScratchDir scratch;
    Cache cache(scratch.path() / "ui" / "modern");
    CHECK(cache.request(5).state == Cache::State::missing);
    CHECK_FALSE(cache.error().empty());
    CHECK_FALSE(fs::exists(scratch.path() / "ui")); // nothing was made
    Cache unnamed{fs::path{}};
    CHECK(unnamed.request(5).state == Cache::State::missing);
}

TEST_CASE("artcache: pictures are written on demand, at most so many per pump") {
    ScratchDir scratch;
    const fs::path ui = scratch.path() / "ui" / "modern";
    fs::create_directories(ui);
    Cache cache(ui);
    FakeSource src;
    src.pictures[100005656] = jpeg(100);
    src.pictures[5900001] = png(50);
    src.pictures[42] = bytes_of({'B', 'M', 1, 2, 3}); // not a JPEG or a PNG

    CHECK(cache.request(0).state == Cache::State::missing);
    CHECK(cache.request(100005656).state == Cache::State::pending);
    CHECK(cache.request(100005656).state == Cache::State::pending); // queued once
    CHECK(cache.request(5900001).state == Cache::State::pending);
    CHECK(cache.request(42).state == Cache::State::pending);
    CHECK(cache.request(77).state == Cache::State::pending); // the bundle has none
    CHECK(fs::is_directory(ui / "cache"));
    CHECK(cache.has_queued());

    CHECK(cache.pump(src.source(), 1) == 1);
    CHECK(src.calls == 1);
    const Cache::Picture first = cache.request(100005656);
    CHECK(first.state == Cache::State::ready);
    CHECK(first.path == "cache/100005656.jpg");
    CHECK(read_file(ui / "cache" / "100005656.jpg") == src.pictures[100005656]); // the bytes as they came

    CHECK(cache.pump(src.source(), 10) == 3);
    CHECK_FALSE(cache.has_queued());
    CHECK(cache.request(5900001).path == "cache/5900001.png");
    CHECK(cache.request(42).state == Cache::State::missing);
    CHECK(cache.request(77).state == Cache::State::missing);
    const std::size_t calls = src.calls;
    cache.request(77);
    CHECK(cache.pump(src.source(), 10) == 0); // a missing one is not asked for again
    CHECK(src.calls == calls);

    // Only the two pictures are in the folder; nothing beside the cache folder was written.
    CHECK(names_in(ui / "cache") == std::set<std::string>{"100005656.jpg", "5900001.png"});
    CHECK(names_in(ui) == std::set<std::string>{"cache"});
    CHECK(cache.file_count() == 2);
    CHECK(cache.total_bytes() == src.pictures[100005656].size() + src.pictures[5900001].size());

    // Another card folder may have them: forgetting lets them be asked for again.
    cache.reset_sources();
    src.pictures[77] = jpeg(5);
    CHECK(cache.request(77).state == Cache::State::pending);
    CHECK(cache.pump(src.source()) == 1);
    CHECK(cache.request(77).state == Cache::State::ready);

    // A file removed behind the cache's back is made again.
    fs::remove(ui / "cache" / "77.jpg");
    CHECK(cache.request(77).state == Cache::State::pending);
    cache.pump(src.source());
    CHECK(fs::exists(ui / "cache" / "77.jpg"));
}

TEST_CASE("artcache: the newest window's asks win") {
    ScratchDir scratch;
    const fs::path ui = scratch.path() / "modern";
    fs::create_directories(ui);
    Cache cache(ui);
    for (std::int32_t id = 1; id <= 6; ++id) cache.request(id);
    CHECK(cache.queued() == 6);
    const std::vector<std::int32_t> wanted = {5, 6, 7}; // the grid scrolled on: 1 to 4 are gone, 7 was never asked
    cache.keep_only(wanted);
    CHECK(cache.queued() == 2);
    FakeSource src;
    for (std::int32_t id = 1; id <= 7; ++id) src.pictures[id] = jpeg();
    CHECK(cache.pump(src.source(), 10) == 2);
    CHECK(names_in(ui / "cache") == std::set<std::string>{"5.jpg", "6.jpg"});
    // A dropped one is asked for again when it comes back into view.
    CHECK(cache.request(1).state == Cache::State::pending);
    CHECK(cache.queued() == 1);
    cache.keep_only({});
    CHECK_FALSE(cache.has_queued());
}

TEST_CASE("artcache: the bounds, oldest out first") {
    ScratchDir scratch;
    const fs::path ui = scratch.path() / "modern";
    fs::create_directories(ui);
    Limits limits;
    limits.max_files = 2;
    limits.max_bytes = 1000;
    limits.max_picture_bytes = 300;
    limits.max_queued = 3;
    Cache cache(ui, limits);
    FakeSource src;
    for (std::int32_t id = 1; id <= 5; ++id) src.pictures[id] = jpeg(100);
    src.pictures[9] = jpeg(400); // larger than one picture may be

    for (std::int32_t id = 1; id <= 4; ++id) cache.request(id); // the fourth does not fit the queue
    cache.pump(src.source(), 10);
    CHECK(names_in(ui / "cache") == std::set<std::string>{"2.jpg", "3.jpg"}); // 1 went for 3
    CHECK(cache.request(1).state == Cache::State::pending);
    CHECK(cache.request(4).state == Cache::State::pending);
    cache.request(2); // 2 is now newer than 3
    cache.pump(src.source(), 10);
    CHECK(names_in(ui / "cache") == std::set<std::string>{"1.jpg", "4.jpg"});

    cache.request(9);
    cache.pump(src.source(), 10);
    CHECK(cache.request(9).state == Cache::State::missing);
    CHECK_FALSE(fs::exists(ui / "cache" / "9.jpg"));
}

TEST_CASE("artcache: an earlier run's files") {
    ScratchDir scratch;
    const fs::path ui = scratch.path() / "modern";
    const fs::path dir = ui / "cache";
    fs::create_directories(dir);
    write_file(dir / "11.jpg", "old");
    write_file(dir / "12.png", "newer");
    write_file(dir / "13.jpg.tmp", "unfinished");
    write_file(dir / "readme.txt", "not ours");
    fs::create_directory(dir / "14.jpg"); // a folder with a picture's name is not a picture
    const auto now = fs::file_time_type::clock::now();
    fs::last_write_time(dir / "11.jpg", now - std::chrono::hours(2));
    fs::last_write_time(dir / "12.png", now - std::chrono::hours(1));

    Limits limits;
    limits.max_files = 1;
    Cache cache(ui, limits);
    CHECK(cache.request(12).path == "cache/12.png"); // kept: the newer
    CHECK(cache.file_count() == 1);
    CHECK_FALSE(fs::exists(dir / "11.jpg"));     // over the bound: the oldest went
    CHECK_FALSE(fs::exists(dir / "13.jpg.tmp")); // an unfinished write went
    CHECK(fs::exists(dir / "readme.txt"));       // what is not ours stays
    CHECK(fs::is_directory(dir / "14.jpg"));
    CHECK(cache.request(14).state == Cache::State::pending);
}

TEST_CASE("artcache: a cache folder that is a link is not used") {
    ScratchDir scratch;
    const fs::path ui = scratch.path() / "modern";
    const fs::path elsewhere = scratch.path() / "elsewhere";
    fs::create_directories(ui);
    fs::create_directories(elsewhere);
    std::error_code ec;
    fs::create_directory_symlink(elsewhere, ui / "cache", ec);
    if (ec) {
        MESSAGE("no symbolic links here: not checked");
        return;
    }
    Cache cache(ui);
    CHECK(cache.request(5).state == Cache::State::missing);
    CHECK_FALSE(cache.error().empty());
    FakeSource src;
    src.pictures[5] = jpeg();
    cache.pump(src.source());
    CHECK(fs::is_empty(elsewhere));

    // A UI folder that is itself a link: nothing is made through it.
    const fs::path real_ui = scratch.path() / "real_modern";
    fs::create_directories(real_ui);
    fs::create_directory_symlink(real_ui, scratch.path() / "linked_modern", ec);
    if (!ec) {
        Cache linked(scratch.path() / "linked_modern");
        CHECK(linked.request(5).state == Cache::State::missing);
        CHECK_FALSE(linked.error().empty());
        CHECK(fs::is_empty(real_ui));
    }

    // Something that is not a folder in its place.
    ScratchDir other;
    fs::create_directories(other.path() / "modern");
    write_file(other.path() / "modern" / "cache", "a file");
    Cache blocked(other.path() / "modern");
    CHECK(blocked.request(5).state == Cache::State::missing);
}
