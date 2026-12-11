#include "lon_finddir.h"

#include <algorithm>
#include <system_error>
#include <vector>

#include "lon_text.h"

namespace fs = std::filesystem;

namespace lon::finddir {

namespace {

// The client trims these from a settings line's key and value (its Config::parse).
constexpr std::string_view kSettingsSpace = " \t\r\n";
constexpr char kKeyValueSeparator = '=';
constexpr std::string_view kSkippedLineStarts = "#;[";
constexpr std::string_view kSetHint = "/lon set client_dir <path>";

std::string_view trim(std::string_view text) {
    const std::size_t first = text.find_first_not_of(kSettingsSpace);
    if (first == std::string_view::npos) return {};
    const std::size_t last = text.find_last_not_of(kSettingsSpace);
    return text.substr(first, last - first + 1);
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool same_ascii_name(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return lower(x) == lower(y);
           });
}

bool folder_exists(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

bool file_exists(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

// The checks a client_dir the player types passes (lon_text parse_set and the plugin's set_client_dir): a path text
// without control characters and within kMaxPathBytes, a full path, an existing folder.
bool usable_folder_text(std::string_view text) {
    if (text.empty() || !text::check_path_text(text).empty()) return false;
    const fs::path p = path_from_utf8(text);
    return p.is_absolute() && folder_exists(p);
}

} // namespace

fs::path path_from_utf8(std::string_view text) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

std::string utf8_of(const fs::path& path) {
    const std::u8string u = path.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

fs::path archetypes_dir(const fs::path& client_dir) {
    return client_dir / path_from_utf8(kDataDir) / path_from_utf8(kArchetypesDir);
}

bool has_card_data(const fs::path& client_dir) {
    return file_exists(archetypes_dir(client_dir) / path_from_utf8(kIndexFile));
}

fs::path client_settings_file(const fs::path& plugin_dir) {
    fs::path own = plugin_dir;
    if (!own.has_filename() && own.has_relative_path()) own = own.parent_path(); // "<data>/plugins/lon/"
    if (!own.has_filename()) return {};
    const fs::path plugins = own.parent_path();
    if (!plugins.has_filename() || !same_ascii_name(utf8_of(plugins.filename()), kPluginsFolder)) return {};
    return plugins.parent_path() / path_from_utf8(kClientSettingsFile);
}

std::optional<std::string> settings_value(std::string_view text, std::string_view key) {
    if (text.size() > kMaxClientSettingsBytes) {
        // Only whole lines before the cut: a line cut short would give a shorter path.
        text = text.substr(0, kMaxClientSettingsBytes);
        const std::size_t last_end = text.rfind('\n');
        text = last_end == std::string_view::npos ? std::string_view() : text.substr(0, last_end + 1);
    }
    std::optional<std::string_view> found;
    while (!text.empty()) { // (each pass takes at least one byte off the bounded text)
        const std::size_t end = text.find('\n');
        const std::string_view line = trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (line.empty() || kSkippedLineStarts.find(line.front()) != std::string_view::npos) continue;
        const std::size_t eq = line.find(kKeyValueSeparator);
        if (eq == std::string_view::npos || trim(line.substr(0, eq)) != key) continue;
        found = trim(line.substr(eq + 1));
    }
    if (!found || found->empty()) return std::nullopt;
    return std::string(*found);
}

std::optional<fs::path> card_game_folder(const fs::path& everquest_dir, Miss& miss, std::size_t max_entries) {
    miss = Miss::no_card_game_folder;
    // The name as EverQuest installs it first; that is the only look on a file system that ignores letter case.
    const fs::path usual = everquest_dir / path_from_utf8(kCardGameFolder);
    if (folder_exists(usual)) {
        if (has_card_data(usual)) {
            miss = Miss::none;
            return usual;
        }
        miss = Miss::no_card_data;
    }
    // Another spelling (a copy from a system that ignores case): the entries of the EverQuest folder, a bounded number.
    std::vector<fs::path> spellings;
    std::error_code ec;
    fs::directory_iterator it(everquest_dir, ec);
    std::size_t seen = 0;
    for (; !ec && it != fs::directory_iterator() && seen < max_entries; ++seen) {
        const fs::path entry = it->path();
        bool match = false;
        try {
            match = same_ascii_name(utf8_of(entry.filename()), kCardGameFolder);
        } catch (...) {
            // (a name that is not text on Windows: not the folder)
        }
        if (match && entry != usual && folder_exists(entry)) spellings.push_back(entry);
        it.increment(ec);
    }
    const bool cut = !ec && seen == max_entries && it != fs::directory_iterator();
    std::sort(spellings.begin(), spellings.end());
    for (const fs::path& p : spellings) {
        if (has_card_data(p)) {
            miss = Miss::none;
            return p;
        }
        miss = Miss::no_card_data;
    }
    // Not seen among the entries looked at, with more left: say so rather than that there is none.
    if (cut && miss == Miss::no_card_game_folder) miss = Miss::too_many_entries;
    return std::nullopt;
}

Folder choose(std::string_view player_dir, const std::optional<std::string>& client_settings_text,
              std::size_t max_entries) {
    Folder out;
    if (!player_dir.empty()) {
        out.source = Source::player;
        out.dir = std::string(player_dir);
        return out;
    }
    if (!client_settings_text) {
        out.miss = Miss::no_settings_file;
        return out;
    }
    const std::optional<std::string> everquest = settings_value(*client_settings_text, kEverQuestFolderKey);
    if (!everquest) {
        out.miss = Miss::no_everquest_folder;
        return out;
    }
    std::string text;
    try {
        if (!usable_folder_text(*everquest)) {
            out.miss = Miss::unusable_everquest_folder;
            return out;
        }
        Miss miss = Miss::no_card_game_folder;
        const std::optional<fs::path> dir =
            card_game_folder(path_from_utf8(*everquest).lexically_normal(), miss, max_entries);
        if (!dir) {
            out.miss = miss == Miss::none ? Miss::no_card_game_folder : miss;
            return out;
        }
        text = utf8_of(*dir);
        // The folder found must pass what a client_dir the player typed passes (a longer one is not used).
        if (!usable_folder_text(text)) {
            out.miss = Miss::unusable_card_game_folder;
            return out;
        }
    } catch (...) {
        // On Windows a path from text that is not UTF-8, or a name that is not valid UTF-16, throws.
        out.miss = Miss::unusable_everquest_folder;
        return out;
    }
    out.source = Source::found;
    out.dir = std::move(text);
    return out;
}

const char* to_string(Miss miss) {
    switch (miss) {
    case Miss::none: return "found";
    case Miss::no_settings_file: return "Hailstone's settings file could not be read";
    case Miss::no_everquest_folder: return "Hailstone's settings name no EverQuest folder";
    case Miss::unusable_everquest_folder:
        return "the EverQuest folder in Hailstone's settings is not a full path to an existing folder";
    case Miss::no_card_game_folder: return "your EverQuest folder has no LegendsOfNorrath folder";
    case Miss::no_card_data: return "the LegendsOfNorrath folder in your EverQuest folder has no data/archetypes/index.dat";
    case Miss::too_many_entries: return "your EverQuest folder has too many entries to search";
    case Miss::unusable_card_game_folder:
        return "the LegendsOfNorrath folder found has a path too long or with control characters";
    }
    return "unknown";
}

std::string describe(const Folder& folder) {
    const std::string prefix = "Legends of Norrath folder: ";
    switch (folder.source) {
    case Source::player:
        return prefix + text::printable(folder.dir, text::kMaxPathBytes) + " (set with /lon set client_dir)";
    case Source::found:
        return prefix + text::printable(folder.dir, text::kMaxPathBytes) +
               " (found in your EverQuest folder; " + std::string(kSetHint) + " picks another)";
    case Source::none: break;
    }
    return prefix + "not found (" + to_string(folder.miss) + "); set it with " + std::string(kSetHint);
}

} // namespace lon::finddir
