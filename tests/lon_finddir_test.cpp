// Finding the Legends of Norrath folder (lon_finddir.h): the client's settings text, the plugin's place in the data
// folder, and made-up EverQuest folders in a scratch folder of their own.
#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <string>
#include <system_error>

#include "lon_finddir.h"
#include "lon_text.h"

using namespace lon::finddir;
namespace fs = std::filesystem;

namespace {

// A folder of its own under the system's temporary folder, removed with everything in it at the end.
class ScratchDir {
public:
    ScratchDir() {
        static std::atomic<std::uint64_t> counter{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = fs::temp_directory_path() /
                ("lon_finddir_test_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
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

// A Legends of Norrath folder named `name` in `everquest`, with its card index unless `with_index` is false.
fs::path make_card_game(const fs::path& everquest, const std::string& name, bool with_index = true) {
    const fs::path dir = everquest / path_from_utf8(name);
    fs::create_directories(archetypes_dir(dir));
    if (with_index) std::ofstream(archetypes_dir(dir) / path_from_utf8(kIndexFile), std::ios::binary) << "x";
    return dir;
}

std::optional<std::string> settings_naming(const fs::path& everquest) {
    return "# Hailstone settings\nassets.path=" + utf8_of(everquest) + "\nassets.recent=elsewhere\n";
}

} // namespace

TEST_CASE("finddir: the one key is read as the client reads its settings") {
    CHECK(settings_value("assets.path=/games/EQ\n", kEverQuestFolderKey) == "/games/EQ");
    CHECK(settings_value("  assets.path =  /games/EQ  \r\n", kEverQuestFolderKey) == "/games/EQ");
    CHECK(settings_value("assets.path=/games/My EQ\xc3\xbc\n", kEverQuestFolderKey) == "/games/My EQ\xc3\xbc");
    CHECK(settings_value("assets.path=C:\\Games\\EverQuest", kEverQuestFolderKey) == "C:\\Games\\EverQuest");
    // The last one wins; comments, sections and other keys are skipped.
    CHECK(settings_value("assets.path=/a\nassets.path=/b\n", kEverQuestFolderKey) == "/b");
    CHECK(settings_value("#assets.path=/a\n;assets.path=/b\n[assets.path=/c]\n", kEverQuestFolderKey) == std::nullopt);
    CHECK(settings_value("assets.paths=/a\nassets.recent=/b\nxassets.path=/c\n", kEverQuestFolderKey) == std::nullopt);
    CHECK(settings_value("assets.path=\n", kEverQuestFolderKey) == std::nullopt);
    CHECK(settings_value("assets.path\n", kEverQuestFolderKey) == std::nullopt);
    CHECK(settings_value("", kEverQuestFolderKey) == std::nullopt);
    // A value holding '=' keeps it.
    CHECK(settings_value("assets.path=/a=b\n", kEverQuestFolderKey) == "/a=b");
}

TEST_CASE("finddir: the last one wins however many lines come before it") {
    constexpr std::size_t kManyLines = 20'000; // more lines than a line bound would have let through
    std::string text = "assets.path=/first\n";
    for (std::size_t i = 0; i < kManyLines; ++i) text += "#\n";
    text += "assets.path=/last\n";
    REQUIRE(text.size() <= kMaxClientSettingsBytes);
    CHECK(settings_value(text, kEverQuestFolderKey) == "/last");
}

TEST_CASE("finddir: a settings text past its bound is read only to its last whole line") {
    const std::string head = "assets.path=/whole\n";
    std::string text = head + std::string(kMaxClientSettingsBytes - head.size() - 4, '#') + "\nassets.path=/cut/off";
    REQUIRE(text.size() > kMaxClientSettingsBytes);
    CHECK(settings_value(text, kEverQuestFolderKey) == "/whole");
    // A key wholly past the bound is not seen.
    text = std::string(kMaxClientSettingsBytes, '#') + "\nassets.path=/late\n";
    CHECK(settings_value(text, kEverQuestFolderKey) == std::nullopt);
    // One line longer than the bound gives nothing.
    CHECK(settings_value("assets.path=/" + std::string(kMaxClientSettingsBytes, 'a'), kEverQuestFolderKey) ==
          std::nullopt);
}

TEST_CASE("finddir: the client's settings file is beside the plugins folder") {
    const fs::path data = fs::temp_directory_path() / "lon_data";
    CHECK(client_settings_file(data / "plugins" / "lon") == data / "hailstone.ini");
    CHECK(client_settings_file(data / "plugins" / "lon" / "") == data / "hailstone.ini");
    CHECK(client_settings_file(data / "Plugins" / "lon") == data / "hailstone.ini");
    CHECK(client_settings_file(data / "servers" / "lon").empty());
    CHECK(client_settings_file(fs::path()).empty());
}

TEST_CASE("finddir: found in the EverQuest folder the settings name") {
    ScratchDir scratch;
    const fs::path everquest = scratch.path() / path_from_utf8("Ever Quest \xc3\xbc"); // a space and a non-ASCII name
    const fs::path lon = make_card_game(everquest, std::string(kCardGameFolder));

    const Folder f = choose("", settings_naming(everquest));
    CHECK(f.source == Source::found);
    CHECK(f.miss == Miss::none);
    CHECK(path_from_utf8(f.dir) == lon);
    CHECK(has_card_data(path_from_utf8(f.dir)));
    CHECK(describe(f).find(f.dir) != std::string::npos);
    CHECK(describe(f).find("found in your EverQuest folder") != std::string::npos);
}

TEST_CASE("finddir: the player's client_dir always wins") {
    ScratchDir scratch;
    const fs::path everquest = scratch.path() / "eq";
    make_card_game(everquest, std::string(kCardGameFolder));
    const Folder f = choose("/somewhere/else", settings_naming(everquest));
    CHECK(f == Folder{Source::player, "/somewhere/else", Miss::none});
    CHECK(describe(f).find("set with /lon set client_dir") != std::string::npos);
    // Without the settings too.
    CHECK(choose("/x", std::nullopt).source == Source::player);
}

TEST_CASE("finddir: another spelling of the folder's name") {
    ScratchDir scratch;
    const fs::path everquest = scratch.path() / "eq";
    make_card_game(everquest, "legendsofnorrath");
    const Folder f = choose("", settings_naming(everquest));
    CHECK(f.source == Source::found);
    CHECK(has_card_data(path_from_utf8(f.dir)));
    CHECK(path_from_utf8(f.dir).parent_path() == everquest);
}

TEST_CASE("finddir: why nothing was found") {
    ScratchDir scratch;
    const fs::path everquest = scratch.path() / "eq";
    fs::create_directories(everquest);

    CHECK(choose("", std::nullopt).miss == Miss::no_settings_file);
    CHECK(choose("", std::string("assets.recent=/x\n")).miss == Miss::no_everquest_folder);
    CHECK(choose("", std::string("assets.path=relative/eq\n")).miss == Miss::unusable_everquest_folder);
    CHECK(choose("", settings_naming(scratch.path() / "missing")).miss == Miss::unusable_everquest_folder);
    CHECK(choose("", std::string("assets.path=") + utf8_of(everquest) + "\x01\n").miss ==
          Miss::unusable_everquest_folder);
    CHECK(choose("", "assets.path=/" + std::string(lon::text::kMaxPathBytes, 'a') + "\n").miss ==
          Miss::unusable_everquest_folder);
    // A file, not a folder.
    std::ofstream(everquest / "file", std::ios::binary) << "x";
    CHECK(choose("", settings_naming(everquest / "file")).miss == Miss::unusable_everquest_folder);

    Folder f = choose("", settings_naming(everquest));
    CHECK(f.source == Source::none);
    CHECK(f.dir.empty());
    CHECK(f.miss == Miss::no_card_game_folder);
    CHECK(describe(f).find("not found") != std::string::npos);
    CHECK(describe(f).find("/lon set client_dir <path>") != std::string::npos);

    make_card_game(everquest, std::string(kCardGameFolder), false);
    CHECK(choose("", settings_naming(everquest)).miss == Miss::no_card_data);
    // A file of the name is not the folder.
    ScratchDir other;
    std::ofstream(other.path() / path_from_utf8(kCardGameFolder), std::ios::binary) << "x";
    CHECK(choose("", settings_naming(other.path())).miss == Miss::no_card_game_folder);

    for (const Miss m : {Miss::none, Miss::no_settings_file, Miss::no_everquest_folder, Miss::unusable_everquest_folder,
                         Miss::no_card_game_folder, Miss::no_card_data, Miss::too_many_entries,
                         Miss::unusable_card_game_folder})
        CHECK(std::string(to_string(m)) != "unknown");
}

TEST_CASE("finddir: text that is not UTF-8 in the value is refused, not thrown") {
    // (On Windows the path cannot be made from it; elsewhere it names no existing folder. Either way: unusable.)
    Folder f;
    CHECK_NOTHROW(f = choose("", std::string("assets.path=/no\xff\xfeutf8\n")));
    CHECK(f.source == Source::none);
    CHECK(f.miss == Miss::unusable_everquest_folder);
}

TEST_CASE("finddir: an EverQuest folder with more entries than are looked at") {
    // The bound is the function's parameter (kMaxFolderEntries by default); a small one stands for a large folder.
    constexpr std::size_t kSmallBound = 3;
    ScratchDir scratch;
    const fs::path everquest = scratch.path() / "eq";
    fs::create_directories(everquest);
    for (std::size_t i = 0; i < kSmallBound + 2; ++i)
        std::ofstream(everquest / ("file" + std::to_string(i)), std::ios::binary) << "x";

    // Nothing of the name, and more entries than the bound: not "there is none".
    Miss miss = Miss::none;
    CHECK_FALSE(card_game_folder(everquest, miss, kSmallBound));
    CHECK(miss == Miss::too_many_entries);
    Folder f = choose("", settings_naming(everquest), kSmallBound);
    CHECK(f.source == Source::none);
    CHECK(f.miss == Miss::too_many_entries);
    CHECK(describe(f).find("/lon set client_dir <path>") != std::string::npos);

    // All entries looked at: there is none.
    CHECK_FALSE(card_game_folder(everquest, miss, kSmallBound + 2));
    CHECK(miss == Miss::no_card_game_folder);
    CHECK_FALSE(card_game_folder(everquest, miss));
    CHECK(miss == Miss::no_card_game_folder);

    // The usual name is found whatever the bound (it is asked for by name first).
    make_card_game(everquest, std::string(kCardGameFolder));
    CHECK(card_game_folder(everquest, miss, kSmallBound));
    CHECK(miss == Miss::none);
}

TEST_CASE("finddir: nothing found never says found") {
    for (const std::optional<std::string>& text :
         {std::optional<std::string>(), std::optional<std::string>(""), std::optional<std::string>("assets.path=x\n")}) {
        const Folder f = choose("", text);
        CHECK(f.source == Source::none);
        CHECK(f.miss != Miss::none);
    }
}
