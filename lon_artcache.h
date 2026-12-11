#pragma once

// The card window's pictures on disk: a small cache of card and product pictures in the plugin's own UI folder
// (<plugin>/ui/modern/cache/), where the window's Lua loads them with hs.UI.assets.InterfaceImage (the client's
// docs/plugins.md "Plugin windows", docs/ui-api.md API 1.16). Each file holds a picture's bytes exactly as they come
// out of the player's card game bundle (lon_rcc.h): no decoding, no conversion.
//
// What reaches a path: only the numeric archetype ID and an extension chosen from the bytes' own signature
// ("100005656.jpg", "5900001.png"). Nothing else from a data file or the server becomes part of a file name, and
// nothing is written outside the cache folder. The cache folder is made inside an existing UI folder only. Neither
// the UI folder nor the cache folder may be a symbolic link (the cache is not used then); the folders above the UI
// folder (the plugin's own and its parents) are not checked.
//
// Bounded: at most kMaxFiles files and kMaxTotalBytes bytes (the least recently asked for removed first), at most
// kMaxWritesPerPulse pictures read and written per pump, at most kMaxQueued waiting. A picture that is missing,
// too large or of another format is "missing", and the window draws a plain placeholder for it.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace lon::art {

// --- Our bounds ---
inline constexpr std::size_t kMaxFiles = 400;                       // a pack shows 15, a deck up to 60
inline constexpr std::uint64_t kMaxTotalBytes = 64ull * 1024 * 1024;
inline constexpr std::size_t kMaxWritesPerPulse = 1;                // one bundle read and one file write per pulse
inline constexpr std::size_t kMaxPictureBytes = 8u * 1024u * 1024u; // the largest picture in the bundles is ~2 MB
inline constexpr std::size_t kMaxQueued = 64;
inline constexpr std::size_t kMaxRememberedMissing = 4096;
inline constexpr std::size_t kMaxScanEntries = 4096;                // directory entries looked at on the first use

// The cache folder, inside the plugin's ui/modern/ folder; the paths handed to Lua start with it.
inline constexpr std::string_view kCacheFolder = "cache";
inline constexpr std::string_view kTempSuffix = ".tmp";

// --- Names (pure) ---
enum class Format { jpeg, png };

// The format the bytes' signature says (JPEG FF D8 FF; PNG's eight-byte signature), or empty for anything else.
std::optional<Format> format_of(std::span<const std::byte> bytes);
std::string_view extension(Format format); // "jpg", "png"
// "<archetype>.<extension>"; "" for an archetype of 0 or below (none is a picture's).
std::string file_name(std::int32_t archetype, Format format);

struct NameInfo {
    std::int32_t archetype = 0;
    Format format = Format::jpeg;
    bool operator==(const NameInfo&) const = default;
};
// Only a name file_name makes (digits without a leading zero, a positive 32-bit value, ".jpg" or ".png").
std::optional<NameInfo> parse_file_name(std::string_view name);
// A name file_name makes followed by kTempSuffix: a write that did not finish.
std::optional<NameInfo> parse_temp_name(std::string_view name);
// The path Lua asks for: "cache/<name>".
std::string relative_path(std::string_view name);

// --- Bookkeeping (pure): which files the cache holds, oldest first ---
struct Entry {
    std::int32_t archetype = 0;
    Format format = Format::jpeg;
    std::uint64_t bytes = 0;
    std::uint64_t order = 0; // larger is newer
    bool operator==(const Entry&) const = default;
};

class Index {
public:
    Index(std::size_t max_files, std::uint64_t max_bytes) : max_files_(max_files), max_bytes_(max_bytes) {}

    const Entry* find(std::int32_t archetype) const;
    // Adds a file as the newest (one of the same archetype is replaced). It does not make room: make_room first.
    void add(std::int32_t archetype, Format format, std::uint64_t bytes);
    // Makes the entry the newest.
    void touch(std::int32_t archetype);
    bool remove(std::int32_t archetype);
    // Whether a file this size can be kept at all.
    bool fits(std::uint64_t bytes) const { return max_files_ > 0 && bytes <= max_bytes_; }
    // The entries to remove, oldest first, so that one more file of `bytes` stays within the bounds; they are taken
    // out of the index.
    std::vector<Entry> make_room(std::uint64_t bytes);
    // The entries to remove, oldest first, until the index is within its bounds; taken out of the index.
    std::vector<Entry> trim();

    std::size_t size() const { return entries_.size(); }
    std::uint64_t total_bytes() const { return total_; }

private:
    std::vector<Entry> evict_while(std::size_t files, std::uint64_t bytes);

    std::size_t max_files_;
    std::uint64_t max_bytes_;
    std::unordered_map<std::int32_t, Entry> entries_;
    std::map<std::uint64_t, std::int32_t> by_order_;
    std::uint64_t next_order_ = 1;
    std::uint64_t total_ = 0;
};

// --- The cache folder ---
struct Limits {
    std::size_t max_files = kMaxFiles;
    std::uint64_t max_bytes = kMaxTotalBytes;
    std::size_t max_picture_bytes = kMaxPictureBytes;
    std::size_t max_queued = kMaxQueued;
    std::size_t max_missing = kMaxRememberedMissing;
    std::size_t max_scan = kMaxScanEntries;
};

class Cache {
public:
    // A picture's bytes by archetype, as the bundle holds them; empty when there is none.
    using Source = std::function<std::optional<std::vector<std::byte>>(std::int32_t archetype)>;
    enum class State { ready, pending, missing };
    struct Picture {
        State state = State::missing;
        std::string path; // ready: relative to the UI folder ("cache/100005656.jpg")
    };

    // `ui_dir` is the plugin's ui/modern/ folder. Nothing is made or read before the first request.
    explicit Cache(std::filesystem::path ui_dir, Limits limits = {});

    // Ready (with its path) when the file is there; else pending (queued for pump) or missing. Never blocks on a
    // picture: the first call scans the cache folder once (at most max_scan entries).
    Picture request(std::int32_t archetype);
    // Reads and writes up to `max_files` queued pictures. Returns how many were settled (written, or found missing).
    std::size_t pump(const Source& source, std::size_t max_files = kMaxWritesPerPulse);
    bool has_queued() const { return !queue_.empty(); }
    // Drops every queued picture not in `wanted` (cells that scrolled away): the newest window's ask wins.
    void keep_only(std::span<const std::int32_t> wanted);
    std::size_t queued() const { return queue_.size(); }
    // Forgets which pictures were missing and drops the queue (another card folder may hold them).
    void reset_sources();

    // Why the cache cannot be used ("" while it can or before the first request).
    const std::string& error() const { return error_; }
    std::size_t file_count() const { return index_.size(); }
    std::uint64_t total_bytes() const { return index_.total_bytes(); }

private:
    bool open();
    void scan();
    void remove_file(const std::string& name);
    bool write_file(const std::string& name, std::span<const std::byte> bytes);
    void mark_missing(std::int32_t archetype);

    std::filesystem::path ui_dir_;
    std::filesystem::path dir_;
    Limits limits_;
    Index index_;
    bool opened_ = false;
    bool usable_ = false;
    std::string error_;
    std::deque<std::int32_t> queue_;
    std::unordered_set<std::int32_t> queued_;
    std::unordered_set<std::int32_t> missing_;
};

} // namespace lon::art
