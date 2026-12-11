#include "lon_artcache.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <limits>
#include <system_error>
#include <utility>

namespace lon::art {

namespace fs = std::filesystem;

namespace {

constexpr std::array<std::byte, 3> kJpegSignature{std::byte{0xff}, std::byte{0xd8}, std::byte{0xff}};
constexpr std::array<std::byte, 8> kPngSignature{std::byte{0x89}, std::byte{'P'},  std::byte{'N'},  std::byte{'G'},
                                                 std::byte{0x0d}, std::byte{0x0a}, std::byte{0x1a}, std::byte{0x0a}};
constexpr std::string_view kJpegExtension = "jpg";
constexpr std::string_view kPngExtension = "png";
// A positive 32-bit value has at most ten digits.
constexpr std::size_t kMaxIdDigits = 10;

template <std::size_t N>
bool starts_with(std::span<const std::byte> bytes, const std::array<std::byte, N>& signature) {
    return bytes.size() >= N && std::equal(signature.begin(), signature.end(), bytes.begin());
}

fs::path path_of(std::string_view name) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(name.data()), name.size()));
}

} // namespace

std::optional<Format> format_of(std::span<const std::byte> bytes) {
    if (starts_with(bytes, kJpegSignature)) return Format::jpeg;
    if (starts_with(bytes, kPngSignature)) return Format::png;
    return std::nullopt;
}

std::string_view extension(Format format) { return format == Format::png ? kPngExtension : kJpegExtension; }

std::string file_name(std::int32_t archetype, Format format) {
    if (archetype <= 0) return {};
    std::string name = std::to_string(archetype);
    name += '.';
    name += extension(format);
    return name;
}

std::optional<NameInfo> parse_file_name(std::string_view name) {
    const std::size_t dot = name.find('.');
    if (dot == std::string_view::npos || dot == 0 || dot > kMaxIdDigits) return std::nullopt;
    const std::string_view digits = name.substr(0, dot);
    if (digits.front() == '0') return std::nullopt;
    for (char c : digits) {
        if (c < '0' || c > '9') return std::nullopt;
    }
    std::int64_t value = 0;
    const auto [ptr, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
    if (ec != std::errc() || ptr != digits.data() + digits.size() || value <= 0 ||
        value > std::numeric_limits<std::int32_t>::max())
        return std::nullopt;
    const std::string_view ext = name.substr(dot + 1);
    NameInfo info;
    info.archetype = static_cast<std::int32_t>(value);
    if (ext == kJpegExtension) info.format = Format::jpeg;
    else if (ext == kPngExtension) info.format = Format::png;
    else return std::nullopt;
    return info;
}

std::optional<NameInfo> parse_temp_name(std::string_view name) {
    if (name.size() <= kTempSuffix.size() || name.substr(name.size() - kTempSuffix.size()) != kTempSuffix)
        return std::nullopt;
    return parse_file_name(name.substr(0, name.size() - kTempSuffix.size()));
}

std::string relative_path(std::string_view name) {
    std::string path(kCacheFolder);
    path += '/';
    path += name;
    return path;
}

// --- Index ---

const Entry* Index::find(std::int32_t archetype) const {
    const auto it = entries_.find(archetype);
    return it == entries_.end() ? nullptr : &it->second;
}

void Index::add(std::int32_t archetype, Format format, std::uint64_t bytes) {
    remove(archetype);
    Entry e;
    e.archetype = archetype;
    e.format = format;
    e.bytes = bytes;
    e.order = next_order_++;
    by_order_.emplace(e.order, archetype);
    entries_.emplace(archetype, e);
    total_ += bytes;
}

void Index::touch(std::int32_t archetype) {
    const auto it = entries_.find(archetype);
    if (it == entries_.end()) return;
    by_order_.erase(it->second.order);
    it->second.order = next_order_++;
    by_order_.emplace(it->second.order, archetype);
}

bool Index::remove(std::int32_t archetype) {
    const auto it = entries_.find(archetype);
    if (it == entries_.end()) return false;
    by_order_.erase(it->second.order);
    total_ -= it->second.bytes;
    entries_.erase(it);
    return true;
}

std::vector<Entry> Index::evict_while(std::size_t files, std::uint64_t bytes) {
    std::vector<Entry> out;
    while (!by_order_.empty() && (entries_.size() + files > max_files_ || total_ + bytes > max_bytes_)) {
        const std::int32_t oldest = by_order_.begin()->second;
        out.push_back(entries_.at(oldest));
        remove(oldest);
    }
    return out;
}

std::vector<Entry> Index::make_room(std::uint64_t bytes) { return evict_while(1, bytes); }

std::vector<Entry> Index::trim() { return evict_while(0, 0); }

// --- Cache ---

Cache::Cache(fs::path ui_dir, Limits limits)
    : ui_dir_(std::move(ui_dir)), limits_(limits), index_(limits.max_files, limits.max_bytes) {}

bool Cache::open() {
    if (opened_) return usable_;
    opened_ = true;
    std::error_code ec;
    if (ui_dir_.empty() || !fs::is_directory(ui_dir_, ec)) {
        error_ = "the plugin has no ui/modern folder";
        return false;
    }
    if (fs::is_symlink(fs::symlink_status(ui_dir_, ec))) {
        error_ = "the ui/modern folder is a symbolic link; no cache is made in it";
        return false;
    }
    dir_ = ui_dir_ / path_of(kCacheFolder);
    const fs::file_status st = fs::symlink_status(dir_, ec);
    if (fs::is_symlink(st)) {
        error_ = "the cache folder is a symbolic link; it is not used";
        return false;
    }
    if (!fs::exists(st)) {
        // Only the last level: the UI folder itself must already be there.
        if (!fs::create_directory(dir_, ec) || ec) {
            error_ = "the cache folder could not be made";
            return false;
        }
    } else if (!fs::is_directory(st)) {
        error_ = "something that is not a folder is in the cache folder's place";
        return false;
    }
    usable_ = true;
    scan();
    return true;
}

// What an earlier run left: our own files are counted (oldest first by their write time), unfinished writes removed,
// anything else left alone. Then the bounds are applied.
void Cache::scan() {
    struct Found {
        NameInfo info;
        std::uint64_t bytes = 0;
        fs::file_time_type time{};
    };
    std::vector<Found> found;
    std::vector<std::string> unfinished;
    std::error_code ec;
    fs::directory_iterator it(dir_, ec);
    std::size_t seen = 0;
    for (; !ec && it != fs::directory_iterator() && seen < limits_.max_scan; it.increment(ec), ++seen) {
        const fs::directory_entry& entry = *it;
        std::error_code entry_ec;
        if (!entry.is_regular_file(entry_ec) || entry.is_symlink(entry_ec)) continue;
        const std::u8string raw = entry.path().filename().u8string();
        const std::string name(raw.begin(), raw.end());
        if (parse_temp_name(name)) {
            unfinished.push_back(name);
            continue;
        }
        const std::optional<NameInfo> info = parse_file_name(name);
        if (!info) continue;
        Found f;
        f.info = *info;
        f.bytes = entry.file_size(entry_ec);
        if (entry_ec) continue;
        f.time = entry.last_write_time(entry_ec);
        if (entry_ec) continue;
        found.push_back(f);
    }
    for (const std::string& name : unfinished) remove_file(name);
    std::stable_sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.time < b.time; });
    for (const Found& f : found) {
        // Two formats of one archetype (a picture that changed): the newer stays, the older goes.
        if (const Entry* old = index_.find(f.info.archetype)) remove_file(file_name(old->archetype, old->format));
        index_.add(f.info.archetype, f.info.format, f.bytes);
    }
    for (const Entry& e : index_.trim()) remove_file(file_name(e.archetype, e.format));
}

void Cache::remove_file(const std::string& name) {
    if (name.empty()) return;
    std::error_code ec;
    fs::remove(dir_ / path_of(name), ec); // (a symbolic link is removed itself, never what it points at)
}

bool Cache::write_file(const std::string& name, std::span<const std::byte> bytes) {
    const fs::path target = dir_ / path_of(name);
    fs::path temp = target;
    temp += path_of(kTempSuffix);
    std::error_code ec;
    fs::remove(temp, ec); // (whatever is there, a link included, goes first: the write never follows one)
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out.flush()) {
            out.close();
            fs::remove(temp, ec);
            return false;
        }
    }
    fs::rename(temp, target, ec);
    if (!ec) return true;
    std::error_code ignored;
    fs::remove(temp, ignored);
    return false;
}

void Cache::mark_missing(std::int32_t archetype) {
    if (missing_.size() >= limits_.max_missing) missing_.clear();
    missing_.insert(archetype);
}

Cache::Picture Cache::request(std::int32_t archetype) {
    Picture p;
    if (archetype <= 0 || !open()) return p;
    if (missing_.count(archetype) != 0) return p;
    if (const Entry* e = index_.find(archetype)) {
        const std::string name = file_name(e->archetype, e->format);
        std::error_code ec;
        if (fs::is_regular_file(fs::symlink_status(dir_ / path_of(name), ec))) {
            index_.touch(archetype);
            p.state = State::ready;
            p.path = relative_path(name);
            return p;
        }
        index_.remove(archetype); // removed by someone else: made again
    }
    p.state = State::pending;
    if (queued_.count(archetype) == 0 && queue_.size() < limits_.max_queued) {
        queue_.push_back(archetype);
        queued_.insert(archetype);
    }
    return p;
}

std::size_t Cache::pump(const Source& source, std::size_t max_files) {
    std::size_t settled = 0;
    while (settled < max_files && !queue_.empty()) {
        const std::int32_t archetype = queue_.front();
        queue_.pop_front();
        queued_.erase(archetype);
        ++settled;
        if (!usable_) continue;
        std::optional<std::vector<std::byte>> bytes = source ? source(archetype) : std::nullopt;
        const std::optional<Format> format =
            bytes && bytes->size() <= limits_.max_picture_bytes ? format_of(*bytes) : std::nullopt;
        if (!format || !index_.fits(bytes->size())) {
            mark_missing(archetype);
            continue;
        }
        if (const Entry* old = index_.find(archetype)) {
            remove_file(file_name(old->archetype, old->format));
            index_.remove(archetype);
        }
        for (const Entry& e : index_.make_room(bytes->size())) remove_file(file_name(e.archetype, e.format));
        const std::string name = file_name(archetype, *format);
        if (!write_file(name, *bytes)) {
            mark_missing(archetype);
            continue;
        }
        index_.add(archetype, *format, bytes->size());
    }
    return settled;
}

void Cache::keep_only(std::span<const std::int32_t> wanted) {
    const std::unordered_set<std::int32_t> keep(wanted.begin(), wanted.end());
    std::deque<std::int32_t> kept;
    for (const std::int32_t a : queue_) {
        if (keep.count(a) != 0) kept.push_back(a);
        else queued_.erase(a);
    }
    queue_ = std::move(kept);
}

void Cache::reset_sources() {
    missing_.clear();
    queue_.clear();
    queued_.clear();
}

} // namespace lon::art
