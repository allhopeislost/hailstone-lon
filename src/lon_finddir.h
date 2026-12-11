// Which Legends of Norrath folder the plugin reads its card files from: the one the player set (client_dir), else
// the one it finds by itself inside the EverQuest folder the player picked in Hailstone (docs/development.md "Finding
// the Legends of Norrath folder").
//
// The SDK gives a plugin no way to ask for the EverQuest folder. Hailstone keeps it as `assets.path` in
// `hailstone.ini`, in its own data folder: the folder that holds `plugins/<name>/`, the plugin's own folder
// (host->config_dir). The plugin's glue reads the head of that file once (at most kMaxClientSettingsBytes); this
// part takes that one key out of the text and looks for the card game's folder inside the folder it names. Nothing
// here writes anything.
#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace lon::finddir {

// The client's settings file, beside the plugins/ folder, and the one key read from it.
inline constexpr std::string_view kClientSettingsFile = "hailstone.ini";
inline constexpr std::string_view kPluginsFolder = "plugins";
inline constexpr std::string_view kEverQuestFolderKey = "assets.path";
// The client's settings file is small (a few KiB); a larger one is read only this far, and a line cut there is
// dropped rather than read as a shorter value. (The lines are not counted: the bytes bound them.)
inline constexpr std::size_t kMaxClientSettingsBytes = 256u * 1024u;

// The card game's folder in the EverQuest folder, as EverQuest installs it. On a case-sensitive file system another
// spelling of the name is found too, by looking at no more than kMaxFolderEntries entries of the EverQuest folder (a
// real one has thousands of files at its top; only names are compared, once).
inline constexpr std::string_view kCardGameFolder = "LegendsOfNorrath";
inline constexpr std::size_t kMaxFolderEntries = 65'536;

// What makes a folder the card game's: the card index below it (the file the card names are loaded from).
inline constexpr std::string_view kDataDir = "data";
inline constexpr std::string_view kArchetypesDir = "archetypes";
inline constexpr std::string_view kIndexFile = "index.dat";

enum class Source {
    player, // client_dir, as the player set it
    found,  // found in the EverQuest folder Hailstone's settings name
    none,   // neither
};

// Why nothing was found (Source::none).
enum class Miss {
    none,
    no_settings_file,          // the plugin's folder is not where Hailstone keeps plugins, or the file is not there
    no_everquest_folder,       // the file names no EverQuest folder
    unusable_everquest_folder, // it names one that is not a full path to an existing folder (or not readable as one)
    no_card_game_folder,       // that folder has no LegendsOfNorrath folder
    no_card_data,              // it has one, without data/archetypes/index.dat
    too_many_entries,          // none seen in the first kMaxFolderEntries entries, and there are more
    unusable_card_game_folder, // the one found is not a path a client_dir may be (too long, control characters)
};

struct Folder {
    Source source = Source::none;
    std::string dir; // UTF-8; "" for Source::none
    Miss miss = Miss::none;
    bool operator==(const Folder&) const = default;
};

// UTF-8 text to a path and back, the same on every platform (on Windows a path's own string() is not UTF-8).
std::filesystem::path path_from_utf8(std::string_view text);
std::string utf8_of(const std::filesystem::path& path);

// The card files below a Legends of Norrath folder.
std::filesystem::path archetypes_dir(const std::filesystem::path& client_dir);
bool has_card_data(const std::filesystem::path& client_dir);

// The client's settings file for a plugin whose own folder (host->config_dir) is `plugin_dir`:
// <data>/plugins/<name> gives <data>/hailstone.ini. Empty when `plugin_dir` is not in a folder named plugins.
std::filesystem::path client_settings_file(const std::filesystem::path& plugin_dir);

// The value of `key` in the text of the client's settings file, read as the client reads it: "key=value" lines, both
// sides trimmed of spaces, tabs and line ends; lines starting with '#', ';' or '[' skipped; the last one wins. Text past
// kMaxClientSettingsBytes is not looked at, nor the line cut there. nullopt when the key is missing or its value empty.
std::optional<std::string> settings_value(std::string_view text, std::string_view key);

// The card game's folder in `everquest_dir`, by kCardGameFolder (any letter case, the first in name order when several
// spellings are there), when it has card data; `miss` says why not (no_card_game_folder, no_card_data, or
// too_many_entries when more than `max_entries` entries were there and none of those looked at matched). An entry whose
// name cannot be read as text is skipped.
std::optional<std::filesystem::path> card_game_folder(const std::filesystem::path& everquest_dir, Miss& miss,
                                                      std::size_t max_entries = kMaxFolderEntries);

// The folder to read the card files from. A client_dir the player set always wins, as it is (its checks are the
// command's). Else `client_settings_text`, the head of the client's settings file (nullopt: it could not be read),
// gives the EverQuest folder, which must pass the checks a client_dir passes (text::check_path_text, a full path, an
// existing folder) before anything below it is looked at; the folder found there passes the same checks. Never
// throws: a value the file system cannot take as a path (on Windows, text that is not UTF-8) is
// unusable_everquest_folder. Source::none always comes with a Miss other than Miss::none.
Folder choose(std::string_view player_dir, const std::optional<std::string>& client_settings_text,
              std::size_t max_entries = kMaxFolderEntries);

// Why nothing was found, as a short clause ("your EverQuest folder has no LegendsOfNorrath folder").
const char* to_string(Miss miss);
// One line for /lon status and /lon debug: where the folder came from, and its path (the player's own).
std::string describe(const Folder& folder);

} // namespace lon::finddir
