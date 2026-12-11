// The lon plugin: Legends of Norrath card packs over the card game service a server announces (docs/development.md).
// This file is the glue to the client's SDK only: it feeds the announcement packet to lon_announce, drives the session
// (lon_session) from the pulse over the client's sockets (lon_transport_host), loads the card names (lon_carddata) on
// first use, writes what lon_text formats into the chat window, and feeds the card window (ui/modern/lon.lua) what
// lon_view builds, with pictures lon_artcache writes into the window's folder. Which Legends of Norrath folder it reads
// is lon_finddir's choice. It makes no OS calls of its own (files go through the standard library).

#include "hailstone_plugin.h"

HAILSTONE_PLUGIN

#include "hailstone_plugin.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "lon_announce.h"
#include "lon_artcache.h"
#include "lon_carddata.h"
#include "lon_carddetail.h"
#include "lon_finddir.h"
#include "lon_rcc.h"
#include "lon_redeem.h"
#include "lon_session.h"
#include "lon_text.h"
#include "lon_transport_host.h"
#include "lon_transport_ws.h"
#include "lon_view.h"

namespace fs = std::filesystem;

namespace {

constexpr const char* kCommandName = "/lon";
constexpr std::string_view kChatPrefix = "[lon] ";
constexpr std::string_view kSettingsFileName = "lon.ini";
constexpr std::string_view kTempSuffix = ".tmp";
constexpr std::uint32_t kDefaultChatColor = 0; // write_chat: 0 is the chat window's default colour
constexpr std::size_t kHostPathBufferSize = 4096;
constexpr int kLogDebug = 0; // host->log levels run 0 debug .. 3 error
constexpr int kLogInfo = 1;
constexpr int kLogWarning = 2;
// The card files below client_dir (lon_carddata.h, lon_finddir.h).
constexpr std::string_view kIndexFile = lon::finddir::kIndexFile;
// The record behind login map key 4 (lon_session.h kLoginPairActionIndexKey), beside index.dat.
constexpr std::string_view kActionIndexFile = "actionIndex.dat";
// The picture bundle in client_dir (lon_rcc.h); every card and product picture the window shows is in it.
constexpr std::string_view kCardBundle = "cards.rcc";
// The card window: its Lua in the plugin's folder (docs/plugins.md "Plugin windows"), its functions and menu entry.
constexpr std::string_view kUiDir = "ui";
constexpr std::string_view kUiPackDir = "modern";
constexpr const char* kMenuLabel = "Legends of Norrath";
constexpr const char* kUiRevision = "rev";
constexpr const char* kUiView = "view";
constexpr const char* kUiAction = "act";
constexpr const char* kUiCells = "cells";
constexpr const char* kUiDetail = "detail";
constexpr std::size_t kMaxActionNameBytes = 32;
// A Lua number given as a float is taken as a whole number only up to here (below 2^53, where doubles stop holding
// every whole number); past it the argument counts as missing.
constexpr double kMaxExactWhole = 9.0e15;

void chat(std::string_view text) {
    if (!host || !host->write_chat) return;
    std::string line(kChatPrefix);
    line += text;
    host->write_chat(host->host, line.c_str(), kDefaultChatColor);
}

void chat_lines(const std::vector<std::string>& lines) {
    for (const std::string& line : lines) chat(line);
}

void log_line(int level, const std::string& text) {
    if (host && host->log) host->log(host->host, level, text.c_str());
}

fs::path path_from_utf8(std::string_view text) { return lon::finddir::path_from_utf8(text); }

// host->config_dir: the plugin's own folder for its files (docs/plugins.md, "Where plugins and scripts keep their
// files"). Empty when the client gives none.
fs::path plugin_dir() {
    if (!host || !host->config_dir) return {};
    std::vector<char> buf(kHostPathBufferSize);
    const int n = host->config_dir(host->host, buf.data(), buf.size());
    if (n <= 0 || static_cast<std::size_t>(n) >= buf.size()) return {};
    return path_from_utf8(std::string_view(buf.data(), static_cast<std::size_t>(n)));
}

// The head of the client's settings file (lon_finddir.h), at most kMaxClientSettingsBytes and one byte more, so
// that settings_value can tell a cut file; nullopt when there is none or it cannot be read. Read-only; nothing else
// is taken from it than lon_finddir's one key.
std::optional<std::string> client_settings_text(const fs::path& plugin_folder) {
    const fs::path file = lon::finddir::client_settings_file(plugin_folder);
    if (file.empty()) return std::nullopt;
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::string text(lon::finddir::kMaxClientSettingsBytes + 1, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(std::max<std::streamsize>(0, in.gcount())));
    return text;
}

// The server this login is on (host->server_info, needs `read`): its name, login host and world, or "" before the
// world login or without the permission.
std::string server_key() {
    if (!host || !host->server_info) return {};
    HailstoneServer s{};
    s.size = sizeof s;
    if (host->server_info(host->host, &s) != 1) return {};
    auto field = [](const char* p, std::size_t n) {
        const std::string_view all(p, n);
        return std::string(all.substr(0, all.find('\0')));
    };
    return field(s.name, sizeof s.name) + '\n' + field(s.host, sizeof s.host) + '\n' + field(s.world, sizeof s.world);
}

bool path_is_directory(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

bool path_is_file(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

// The first compact integer of a card store file (the value the game sends as login map key 2 or 4); 0 when the file
// is missing or does not start with one.
std::int32_t first_compact(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return 0;
    std::vector<std::byte> head(lon::wire::kCompactMaxBytes);
    in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<std::size_t>(std::max<std::streamsize>(0, in.gcount())));
    lon::wire::Reader r(head);
    const std::int32_t value = r.compact();
    return r.ok() ? value : 0;
}

lon::session::Millis now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// --- The window's functions: arguments in, plain Lua data out (sdk/hailstone_plugin.h "the plugin's Lua windows") ---

std::optional<std::int64_t> arg_int(const HailstoneArgs* args, std::size_t index) {
    HailstoneValue v{};
    if (!host->arg || !host->arg(host->host, args, index, &v)) return std::nullopt;
    if (v.kind == HAILSTONE_INT) return v.i;
    if (v.kind == HAILSTONE_FLOAT && v.f >= -kMaxExactWhole && v.f <= kMaxExactWhole)
        return static_cast<std::int64_t>(v.f);
    return std::nullopt;
}

bool arg_bool(const HailstoneArgs* args, std::size_t index) {
    HailstoneValue v{};
    if (!host->arg || !host->arg(host->host, args, index, &v)) return false;
    return v.kind == HAILSTONE_BOOL && v.i != 0;
}

// A short string argument ("" when it is none or longer than `max_bytes`).
std::string arg_text(const HailstoneArgs* args, std::size_t index, std::size_t max_bytes) {
    HailstoneValue v{};
    if (!host->arg || !host->arg(host->host, args, index, &v) || v.kind != HAILSTONE_STRING || !v.s) return {};
    const std::string_view s(v.s);
    return s.size() <= max_bytes ? std::string(s) : std::string();
}

// Writes one result: tables and arrays opened, filled and closed in order.
class Out {
public:
    explicit Out(HailstoneOut* out) : out_(out) {}
    void table() { host->out_begin_table(host->host, out_); }
    void array() { host->out_begin_array(host->host, out_); }
    void end() { host->out_end(host->host, out_); }
    void key(const char* k) { host->out_key(host->host, out_, k); }
    void value(std::int64_t i) {
        HailstoneValue v{};
        v.kind = HAILSTONE_INT;
        v.i = i;
        host->out_value(host->host, out_, &v);
    }
    void value(bool b) {
        HailstoneValue v{};
        v.kind = HAILSTONE_BOOL;
        v.i = b ? 1 : 0;
        host->out_value(host->host, out_, &v);
    }
    void value(const std::string& s) {
        HailstoneValue v{};
        v.kind = HAILSTONE_STRING;
        v.s = s.c_str();
        host->out_value(host->host, out_, &v);
    }
    void value(const char* s) { value(std::string(s)); }
    template <typename T> void field(const char* k, const T& v) {
        key(k);
        value(v);
    }
    // (std::size_t and std::uint64_t are one type on the platforms built; counts and serials pass through this)
    void field(const char* k, std::size_t n) { field(k, static_cast<std::int64_t>(n)); }
    void field(const char* k, std::int32_t n) { field(k, static_cast<std::int64_t>(n)); }

private:
    HailstoneOut* out_;
};

bool ui_functions_available() {
    return host && host->add_ui_function && host->remove_ui_function && host->arg && host->out_value &&
           host->out_begin_array && host->out_begin_table && host->out_key && host->out_end;
}

// The session holds one transport for its life; this one hands each call to the transport chosen for the current
// run (chosen only while no session runs).
class ChosenTransport final : public lon::session::Transport {
public:
    explicit ChosenTransport(lon::session::Transport& initial) : current_(&initial) {}
    void use(lon::session::Transport& transport) { current_ = &transport; }

    std::int32_t open(const std::string& address, std::uint16_t port) override { return current_->open(address, port); }
    lon::session::LinkState state(std::int32_t handle) override { return current_->state(handle); }
    std::int64_t send(std::int32_t handle, std::span<const std::byte> data) override {
        return current_->send(handle, data);
    }
    std::int64_t recv(std::int32_t handle, std::span<std::byte> out) override { return current_->recv(handle, out); }
    std::string error(std::int32_t handle) override { return current_->error(handle); }
    void close(std::int32_t handle) override { current_->close(handle); }

private:
    lon::session::Transport* current_;
};

class Lon {
public:
    void initialize() {
        const fs::path dir = plugin_dir();
        plugin_folder_ = dir;
        settings_file_ = dir;
        if (!settings_file_.empty()) settings_file_ /= path_from_utf8(kSettingsFileName);
        load_settings();
        // config_dir is <data>/plugins/<name>. For an installed add-on that is the folder its binary and its ui/
        // folder are in (docs/plugins.md "Where plugins and scripts keep their files"), so the window's Lua finds the
        // pictures written below it. A copy a server ships (servers/<profile>/plugins/) has its ui/ elsewhere: the
        // cache then finds no ui/modern folder here, says so once in the log, and the grid draws placeholders.
        if (!dir.empty()) art_.emplace(dir / path_from_utf8(kUiDir) / path_from_utf8(kUiPackDir));
        if (!AddCommand(kCommandName, &Lon::on_command, this)) log_line(kLogWarning, "lon: could not add /lon");
        add_window();
    }

    void shutdown() {
        RemoveCommand(kCommandName);
        // (every name: one added while another was refused is removed too; removing one never added does nothing)
        if (ui_functions_available()) {
            for (const char* name : {kUiRevision, kUiView, kUiAction, kUiCells, kUiDetail})
                host->remove_ui_function(host->host, name);
        }
        session_.close();
        // A redeem still waiting ends here as "outcome unknown": logged, so no "redeem sent" line is left without its
        // end (the chat is not written while the plugin is being unloaded).
        while (std::optional<lon::session::Event> e = session_.next_event()) {
            if (e->kind == lon::session::EventKind::redeem_finished) log_redeem_end(*e);
        }
        forget_announcement();
    }

    void pulse() {
        session_.pulse(now_ms()); // returns at once when no session runs
        while (std::optional<lon::session::Event> e = session_.next_event()) on_event(*e);
        redeem_lost_line_.clear(); // (only for a failure drained right after it)
        // An open that got no delivery in time is given up (lon_view.h kOpenNoticeLifetimeMs).
        if (pending_open_ && lon::view::open_wait_over(pending_open_since_, now_ms())) {
            pending_open_.reset();
            dirty_ = true;
        }
        // The window's pictures: a bounded number read from the bundle and written each pulse.
        if (art_ && art_->has_queued()) {
            // Only the Last opened grid's pictures are in the view; the Collection's come through cells(), which the
            // window asks again while a picture it holds is pending, so its pictures need no rebuild of the view.
            if (art_->pump([this](std::int32_t archetype) { return picture_bytes(archetype); }) > 0 &&
                tab_ == lon::view::Tab::last_opened)
                dirty_ = true;
        }
    }

    void game_state(int state) {
        // Back at the login screen: the next login brings its own announcement.
        if (state == GAMESTATE_PRECHARSELECT) {
            session_.close();
            forget_announcement();
            announce_reason_.clear();
            listed_.clear();
            delivery_.reset();
            pending_open_.reset();
            pending_confirm_.reset();
            notice_ = lon::view::Notice{};
            dirty_ = true;
        }
    }

    // Reads the packet only; it is never changed or dropped (other plugins need it).
    void packet(int direction, const HailstonePacket& p) {
        if (direction != HAILSTONE_IN || p.opcode != lon::announce::kOpcode || !p.data) return;
        lon::announce::Result r = lon::announce::decode(std::span<const std::byte>(
            reinterpret_cast<const std::byte*>(p.data), p.size));
        if (!r.announcement) {
            announce_reason_ = r.reason;
            log_line(kLogWarning, "lon: unusable card service announcement: " + r.reason);
            return;
        }
        forget_announcement();
        announcement_ = std::move(r.announcement);
        announce_server_ = server_key();
    }

private:
    static void on_command(void* user, const char* args) noexcept {
        try {
            static_cast<Lon*>(user)->command(args ? args : "");
        } catch (...) {
            // An exception must not cross into the client (hailstone_plugin.h, "Exceptions").
        }
    }

    void command(std::string_view args) {
        const lon::text::Command c = lon::text::parse_command(args);
        switch (c.action) {
        case lon::text::Action::window: open_window(); return;
        case lon::text::Action::status: status(); return;
        case lon::text::Action::packs: packs(); return;
        case lon::text::Action::collection: collection(c.value); return;
        case lon::text::Action::card: card(c.value); return;
        case lon::text::Action::open: open(c.index, c.count); return;
        case lon::text::Action::redeem: redeem_ask(c.value); return;
        case lon::text::Action::redeem_confirm: redeem_confirm(); return;
        case lon::text::Action::set:
            if (c.key == lon::text::kKeyTransport) set_transport(c.value);
            else set_client_dir(c.value);
            return;
        case lon::text::Action::help: chat_lines(lon::text::help_lines()); return;
        case lon::text::Action::close: close(); return;
        case lon::text::Action::debug: debug(); return;
        case lon::text::Action::debug_card: debug_card(c.value); return;
        case lon::text::Action::invalid: chat(c.error); return;
        }
    }

    // --- Announcement ---

    void forget_announcement() {
        if (announcement_) lon::announce::wipe_secret(*announcement_);
        announcement_.reset();
        announce_server_.clear();
    }

    // The announcement, if it is still this server's.
    const lon::announce::Announcement* current_announcement() {
        if (announcement_ && server_key() != announce_server_) forget_announcement();
        return announcement_ ? &*announcement_ : nullptr;
    }

    // --- Connection ---

    // Starts a session when none runs. True when one is running (or was just started).
    bool ensure_connected() {
        const lon::session::Phase phase = session_.status().phase;
        if (phase != lon::session::Phase::idle && phase != lon::session::Phase::failed) return true;
        const lon::announce::Announcement* a = current_announcement();
        if (!a) {
            say(announce_reason_.empty() ? "This server has not announced a card game service on this login."
                                         : "The server's card game announcement is unusable: " + announce_reason_);
            return false;
        }
        const lon::text::TransportChoice choice =
            lon::text::choose_transport(settings_.transport, a->relay.has_value(), websocket_available());
        lon::session::Transport* transport = choice.kind ? transport_for(*choice.kind) : nullptr;
        if (!transport) {
            say(choice.refusal.empty() ? std::string(lon::text::kRelayNeedsWebSocket) : choice.refusal);
            return false;
        }
        chosen_.use(*transport);
        kind_ = *choice.kind;
        if (kind_ == lon::text::TransportKind::websocket) ws_.configure(a->relay->url);

        lon::session::Config config;
        config.gateway_host = a->host;
        config.gateway_port = a->port;
        config.method = lon::session::LoginMethod::session_id;
        config.secret = a->session_id; // the session wipes its copy once sent
        // The SDK gives no EQ account name, so the user name stays empty (docs/development.md "Not there yet"); the
        // original sends one in the gateway request. The card game inside EverQuest calls itself "EQ".
        config.login_client = std::string(lon::session::kLoginClientEverQuest);
        if (!client_dir().empty()) {
            const fs::path dir = archetypes_dir();
            config.card_index_value = first_compact(dir / path_from_utf8(kIndexFile));
            config.action_index_value = first_compact(dir / path_from_utf8(kActionIndexFile));
        }
        // A loopback host in the gateway reply means the gateway's own endpoint (the server's relay answers so).
        config.loopback_reply_means_gateway = true;
        // A refused start fails the session with a reason, which reaches the chat as a failed event.
        if (!session_.start(std::move(config), now_ms())) return false;
        say("Connecting to the card service...", lon::view::NoticeKind::connecting);
        return true;
    }

    // --- Transports ---
    // The client's WebSockets for plugins are "added later in ABI 4": an older client lacks them, and then a relay is
    // refused with one line (lon_text kRelayNeedsWebSocket).
    static bool websocket_available() { return lon::WsTransport::available(); }

    lon::session::Transport* transport_for(lon::text::TransportKind kind) {
        switch (kind) {
        case lon::text::TransportKind::tcp: return &tcp_;
        case lon::text::TransportKind::websocket: return &ws_;
        }
        return nullptr;
    }

    std::string transport_line() const {
        const bool relay = announcement_ && announcement_->relay;
        const bool ws_in_use = kind_ == lon::text::TransportKind::websocket;
        return lon::text::transport_line(settings_.transport, relay, websocket_available(),
                                         ws_in_use ? ws_.last_error() : std::string());
    }

    bool ready() const { return session_.status().phase == lon::session::Phase::ready; }

    void close() {
        const bool was_running = session_.status().phase != lon::session::Phase::idle;
        session_.close(); // (a redeem still waiting ends as "outcome unknown" on the next pulse)
        pending_open_.reset();
        pending_confirm_.reset();
        say(was_running ? "Disconnected from the card service." : "Not connected.");
    }

    // --- Card data ---

    // The Legends of Norrath folder in use (lon_finddir choose): the player's client_dir, else the one found in the
    // EverQuest folder. Looked for once, when first needed, and again after /lon set client_dir; never per frame.
    const lon::finddir::Folder& folder() {
        if (!folder_chosen_) {
            try {
                folder_ = lon::finddir::choose(settings_.client_dir, settings_.client_dir.empty()
                                                                         ? client_settings_text(plugin_folder_)
                                                                         : std::nullopt);
            } catch (...) {
                // (choose never throws; reading the settings file may, e.g. out of memory)
                folder_ = lon::finddir::Folder{lon::finddir::Source::none, {}, lon::finddir::Miss::no_settings_file};
            }
            folder_chosen_ = true;
            // (where it came from only: the path is the player's, shown to them in the chat, not logged)
            log_line(kLogDebug, std::string("lon: Legends of Norrath folder: ") +
                                    (folder_.source == lon::finddir::Source::player  ? "set by the player"
                                     : folder_.source == lon::finddir::Source::found ? "found in the EverQuest folder"
                                                                                     : "not found"));
        }
        return folder_;
    }

    const std::string& client_dir() { return folder().dir; }

    fs::path archetypes_dir() {
        if (client_dir().empty()) return {};
        return lon::finddir::archetypes_dir(path_from_utf8(client_dir()));
    }

    // Loads the card names once per client_dir, on first use. One pass reads and inflates every card record.
    void ensure_cards() {
        if (cards_tried_) return;
        cards_tried_ = true;
        cards_.reset();
        if (client_dir().empty()) {
            cards_state_ = "no Legends of Norrath folder; archetype numbers are shown instead of names";
            return;
        }
        const fs::path dir = archetypes_dir();
        if (!path_is_file(dir / path_from_utf8(kIndexFile))) {
            cards_state_ = "client_dir has no data/archetypes/index.dat; archetype numbers are shown instead of names";
            return;
        }
        const auto start = std::chrono::steady_clock::now();
        lon::cards::CardDb::LoadResult result = lon::cards::CardDb::load(dir);
        const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                                 start).count();
        if (!result.db) {
            cards_state_ = "could not be read" +
                           (result.errors.empty() ? std::string() : ": " + lon::text::printable(result.errors.front()));
            return;
        }
        cards_ = std::move(result.db);
        collection_.collection_changed(); // names, rarities and sets came
        cards_state_ = std::to_string(cards_->size()) + " cards loaded in " + std::to_string(took) + " ms";
        if (result.failed_records > 0) cards_state_ += ", " + std::to_string(result.failed_records) + " unreadable";
        log_line(kLogDebug, "lon: card data: " + cards_state_);
    }

    const lon::cards::CardDb* cards() const { return cards_ ? &*cards_ : nullptr; }

    std::vector<lon::text::ProductEntry> products() {
        ensure_cards();
        if (!cards_) return {};
        return lon::text::unopened_products(session_.collection().archetypes(), *cards_);
    }

    // --- Commands ---

    void status() {
        if (current_announcement()) ensure_connected();
        ensure_cards();
        lon::text::StatusFacts f;
        if (const lon::announce::Announcement* a = current_announcement()) {
            f.service = lon::text::Service::usable;
            f.host = a->host;
            f.port = a->port;
            f.relay_offered = a->relay.has_value();
        } else if (!announce_reason_.empty()) {
            f.service = lon::text::Service::unusable;
            f.announce_reason = announce_reason_;
        }
        f.session = session_.status();
        f.now = now_ms();
        f.transport = transport_line();
        if (cards_ && ready()) f.unopened = lon::text::total_count(products());
        f.folder = lon::finddir::describe(folder());
        f.card_data = cards_state_;
        chat_lines(lon::text::status_lines(f));
    }

    void packs() {
        if (!ensure_connected()) return;
        if (!ready()) {
            say(std::string("The collection is not ready yet (") + lon::session::to_string(session_.status().phase) +
                "); try again in a moment.");
            return;
        }
        ensure_cards();
        if (!cards_) {
            say("Packs cannot be told from cards without card data: " + cards_state_);
            return;
        }
        const std::vector<lon::text::ProductEntry> entries = products();
        listed_.clear();
        for (const lon::text::ProductEntry& e : entries) listed_.push_back(e.archetype);
        chat_lines(lon::text::pack_lines(entries));
    }

    // `expected`: the window's row, which must still be that product (the list may have changed under the click).
    void open(std::size_t index, std::size_t count, std::optional<std::int32_t> expected = std::nullopt) {
        if (!ensure_connected()) return;
        if (!ready()) {
            say(std::string("Cannot open yet: the collection is not ready (") +
                lon::session::to_string(session_.status().phase) + ").");
            return;
        }
        ensure_cards();
        if (!cards_) {
            say("Packs cannot be told from cards without card data: " + cards_state_);
            return;
        }
        // The index refers to the last list shown; without one, to the list as it is now.
        if (listed_.empty()) {
            for (const lon::text::ProductEntry& e : products()) listed_.push_back(e.archetype);
        }
        if (index == 0 || index > listed_.size()) {
            say("No product " + std::to_string(index) + "; /lon packs lists them.");
            return;
        }
        const std::int32_t archetype = listed_[index - 1];
        if (expected && *expected != archetype) {
            say("The list of packs changed; nothing was opened.");
            return;
        }
        const std::string name = lon::text::card_name(cards(), archetype);
        const std::vector<lon::wire::InstanceId> ids =
            lon::text::pick_instances(session_.collection().archetypes(), archetype, count);
        if (ids.size() < count) {
            say("You have " + std::to_string(ids.size()) + " of " + name + ", not " + std::to_string(count) + ".");
            return;
        }
        const lon::session::OpenResult result = session_.open(ids);
        if (result != lon::session::OpenResult::sent) {
            say("Cannot open " + name + ": " + lon::session::to_string(result) + ".");
            return;
        }
        pending_open_ = archetype; // the next delivery is taken to be this open's
        pending_open_since_ = now_ms();
        say("Opening " + std::to_string(count) + " " + name + "...", lon::view::NoticeKind::opening);
    }

    // --- Redeeming a loot card (lon_redeem.h) ---
    // Two steps always: /lon redeem <card> (or the detail's Redeem button) shows what it does, and only
    // /lon redeem confirm (or the window's own confirmation) sends it. Every step checks everything again.

    // Why `archetype` cannot be redeemed now ("" when it can); `copy`: the copy to use (true: a tradable one).
    std::string redeem_refusal(std::int32_t archetype, std::optional<bool>& copy) {
        copy.reset();
        if (!ready()) {
            return std::string("Cannot redeem yet: the collection is not ready (") +
                   lon::session::to_string(session_.status().phase) + ").";
        }
        if (session_.redeem_pending()) return "Another redeem is still waiting for its answer.";
        if (const std::optional<lon::session::Millis> left = session_.redeem_hold_left(archetype)) {
            return "Cannot redeem " + lon::text::card_name(cards(), archetype) + ". " + lon::redeem::hold_text(*left);
        }
        ensure_cards();
        if (!cards_) return "Redeeming needs card data: " + cards_state_;
        const std::string name = lon::text::card_name(cards(), archetype);
        const lon::redeem::Verdict verdict = lon::redeem::verdict(*cards_, archetype);
        if (verdict != lon::redeem::Verdict::offer)
            return name + ": " + lon::redeem::refusal(verdict, lon::redeem::game_label(*cards_, archetype));
        const lon::view::Owned o = owned(archetype);
        copy = lon::redeem::copy_to_use(lon::redeem::Copies{o.count, o.untradable});
        if (!copy) return "You have no " + name + " to redeem.";
        return {};
    }

    // /lon redeem <name or number>: the confirmation, kept for /lon redeem confirm.
    void redeem_ask(const std::string& query) {
        pending_confirm_.reset();
        if (!ensure_connected()) return;
        ensure_cards();
        if (!cards_) {
            say("Redeeming needs card data: " + cards_state_);
            return;
        }
        const lon::detail::Match m = lon::detail::find_card(*cards_, query);
        if (!m.archetype) {
            say("No card has \"" + lon::text::printable(query, lon::detail::kMaxQueryBytes) + "\" in its name.");
            return;
        }
        std::optional<bool> copy;
        if (const std::string refusal = redeem_refusal(*m.archetype, copy); !refusal.empty()) {
            say(refusal);
            return;
        }
        const lon::view::Owned o = owned(*m.archetype);
        pending_confirm_ = lon::redeem::PendingConfirm{*m.archetype, *copy, now_ms()};
        chat_lines(lon::redeem::confirm_lines(lon::text::card_name(cards(), *m.archetype),
                                              lon::redeem::Copies{o.count, o.untradable}, *copy));
        chat("Type /lon redeem confirm within " +
             std::to_string(lon::redeem::kConfirmLifetimeMs / lon::text::kMillisPerSecond) +
             " seconds to go ahead; nothing is sent until then.");
    }

    // /lon redeem confirm: sends the confirmation /lon redeem <card> left, if it has not expired.
    void redeem_confirm() {
        if (!pending_confirm_) {
            say("Nothing to confirm: /lon redeem <name or number> first.");
            return;
        }
        const lon::redeem::PendingConfirm p = *pending_confirm_;
        pending_confirm_.reset();
        if (lon::redeem::confirm_expired(p, now_ms())) {
            say("That confirmation expired; nothing was sent. /lon redeem <name or number> asks again.");
            return;
        }
        send_redeem(p.archetype, p.tradable_copy);
    }

    // Sends the request after a confirmation for that card and that copy; refused when anything changed since.
    void send_redeem(std::int32_t archetype, bool expected_copy) {
        std::optional<bool> copy;
        if (const std::string refusal = redeem_refusal(archetype, copy); !refusal.empty()) {
            say(refusal);
            return;
        }
        const std::string name = lon::text::card_name(cards(), archetype);
        if (*copy != expected_copy) {
            say("Your copies of " + name + " changed since you confirmed; nothing was sent. Look again first.");
            return;
        }
        const lon::session::RedeemStart result = session_.redeem(archetype, *copy);
        if (result != lon::session::RedeemStart::sent) {
            log_line(kLogWarning, "lon: redeem of archetype " + std::to_string(archetype) + " not sent: " +
                                      lon::session::to_string(result));
            say("Cannot redeem " + name + ": " + lon::session::to_string(result) +
                (result == lon::session::RedeemStart::send_failed
                     ? ". If the connection dropped, check your collection after you connect again."
                     : "."));
            return;
        }
        log_line(kLogInfo, "lon: redeem sent: archetype " + std::to_string(archetype) + ", tradable_state " +
                               std::to_string(*copy ? lon::msg::kTradableStateTradable
                                                    : lon::msg::kTradableStateNonTradable));
        say("Redeeming " + name + "...", lon::view::NoticeKind::redeeming);
    }

    void set_client_dir(const std::string& value) {
        if (!value.empty()) {
            const fs::path dir = path_from_utf8(value);
            if (!dir.is_absolute() || !path_is_directory(dir)) {
                chat("client_dir must be an existing folder given as a full path; not changed.");
                return;
            }
        }
        settings_.client_dir = value;
        folder_chosen_ = false; // chosen again at the next use (folder()); cleared, it is looked for again
        cards_tried_ = false;
        cards_.reset();
        cards_state_.clear();
        bundle_tried_ = false;
        bundle_.reset();
        collection_.collection_changed();
        if (art_) art_->reset_sources();
        dirty_ = true;
        const bool saved = save_settings();
        if (settings_.client_dir.empty()) {
            chat(saved ? "client_dir cleared." : "client_dir cleared for now; the settings file could not be written.");
            chat(lon::finddir::describe(folder()));
            return;
        }
        std::string line = "client_dir set to " + lon::text::printable(settings_.client_dir, lon::text::kMaxPathBytes);
        if (!path_is_file(archetypes_dir() / path_from_utf8(kIndexFile)))
            line += " (it has no data/archetypes/index.dat)";
        chat(saved ? line + "." : line + " for now; the settings file could not be written.");
    }

    void set_transport(const std::string& value) {
        const std::optional<lon::text::TransportMode> mode = lon::text::transport_mode_from(value);
        if (!mode) return; // parse_command gives only valid values
        settings_.transport = *mode;
        const std::string line = std::string("transport set to ") + lon::text::to_string(*mode);
        chat(save_settings() ? line + "; it counts from the next connection."
                             : line + " for now; the settings file could not be written.");
    }

    void debug() {
        ensure_cards();
        lon::text::DebugFacts f;
        if (const lon::announce::Announcement* a = current_announcement()) {
            f.seen = true;
            f.host = a->host;
            f.port = a->port;
            f.flags = a->flags;
            if (a->relay) f.relay = lon::announce::to_display(*a->relay);
        }
        f.transport = transport_line();
        f.announce_reason = announce_reason_;
        f.session_line = session_.debug_line();
        f.last_failure = last_failure_;
        f.folder = lon::finddir::describe(folder());
        f.card_data = cards_state_;
        f.trace.assign(session_.trace().begin(), session_.trace().end());
        f.trace_total = session_.trace_total();
        chat_lines(lon::text::debug_lines(f));
    }

    // /lon card <name or number>: the best match's detail in the chat (lon_view card_lines).
    void card(const std::string& query) {
        ensure_cards();
        if (!cards_) {
            chat("A card's text needs card data: " + cards_state_);
            return;
        }
        const lon::detail::Match m = lon::detail::find_card(*cards_, query);
        if (!m.archetype) {
            chat("No card has \"" + lon::text::printable(query, lon::detail::kMaxQueryBytes) + "\" in its name.");
            return;
        }
        const lon::view::DetailView d = lon::view::detail_view(cards(), *m.archetype, owned(*m.archetype), {},
                                                               session_.redeem_hold_left(*m.archetype));
        chat_lines(lon::view::card_lines(d, m.others));
    }

    // /lon debug card <number>: the record's own properties as they are (lon_carddetail property_lines).
    void debug_card(const std::string& number) {
        ensure_cards();
        if (!cards_) {
            chat("Card data: " + cards_state_);
            return;
        }
        std::int64_t id = 0;
        for (const char c : number) id = id * 10 + (c - '0'); // (digits only, at most 10: parse_command)
        if (id <= 0 || id > std::numeric_limits<std::int32_t>::max()) {
            chat("No card " + number + ".");
            return;
        }
        const std::vector<std::string> lines = lon::detail::property_lines(*cards_, static_cast<std::int32_t>(id));
        if (lines.empty()) {
            chat("No card " + number + ".");
            return;
        }
        chat_lines(lines);
    }

    // How many of a card the collection holds; not known before it is there.
    lon::view::Owned owned(std::int32_t archetype) const {
        if (!ready()) return {};
        return lon::view::owned_of(session_.collection().archetypes(), archetype);
    }

    // --- Session events ---

    void on_event(const lon::session::Event& e) {
        dirty_ = true; // the collection, the products or the status moved
        collection_.collection_changed();
        switch (e.kind) {
        case lon::session::EventKind::logged_in:
            chat("Logged in to the card service; receiving your collection...");
            return;
        case lon::session::EventKind::sync_finished: {
            ensure_cards();
            listed_.clear();
            std::string line = "Collection received: " + std::to_string(session_.status().instances) + " items";
            if (cards_) line += ", " + std::to_string(lon::text::total_count(products())) + " unopened packs and decks";
            chat(line + ". /lon packs lists them.");
            return;
        }
        case lon::session::EventKind::delivery: {
            ensure_cards();
            listed_.clear(); // counts and products changed
            const std::vector<std::string> lines = lon::text::delivery_lines(e.text, e.instances, cards());
            chat_lines(lines);
            delivery_ = lon::view::delivery_from(e.text, e.instances, pending_open_);
            pending_open_.reset();
            if (!lines.empty()) notice_ = lon::view::Notice{lines.front(), lon::view::NoticeKind::report, now_ms()};
            // The window shows what came.
            tab_ = lon::view::Tab::last_opened;
            ++tab_serial_;
            return;
        }
        case lon::session::EventKind::instances_removed:
            listed_.clear();
            log_line(kLogDebug, "lon: " + std::to_string(e.instances.size()) + " instances removed");
            return;
        case lon::session::EventKind::redeem_stray:
            // Never credited to a request: logged so that a late answer after a timeout can still be found.
            log_line(kLogWarning, "lon: redeem answer not matched to a request: archetype " +
                                      std::to_string(e.archetype) + ", response " + (e.granted ? "1" : "0") +
                                      ", code " + std::to_string(e.code));
            return;
        case lon::session::EventKind::redeem_finished: {
            // The collection is left as it is: whatever the service changes comes as its own sync messages.
            log_redeem_end(e);
            ensure_cards();
            const std::string line = lon::text::printable(
                lon::redeem::outcome_line(lon::text::card_name(cards(), e.archetype), e.redeem, e.code, e.text),
                lon::view::kMaxNoticeBytes);
            say(line);
            if (e.redeem == lon::session::RedeemOutcome::unknown) redeem_lost_line_ = line;
            return;
        }
        case lon::session::EventKind::failed:
            last_failure_ = e.text;
            // ws_open said no before any connection existed, so there is no ws_error text; the client logs why.
            if (kind_ == lon::text::TransportKind::websocket && ws_.open_refused())
                last_failure_ += " (the client refused the WebSocket; see the client's log)";
            pending_open_.reset();
            pending_confirm_.reset();
            say("Card service: " + lon::text::printable(last_failure_) + ". Type /lon to connect again.");
            // A redeem the failure cut short stays in the window's notice too (it is in the chat already).
            if (!redeem_lost_line_.empty()) {
                notice_.text = lon::text::printable(redeem_lost_line_ + " " + notice_.text, lon::view::kMaxNoticeBytes);
            }
            return;
        }
    }

    void log_redeem_end(const lon::session::Event& e) {
        std::string log = "lon: redeem ended: archetype " + std::to_string(e.archetype) + ", outcome " +
                          lon::session::to_string(e.redeem);
        if (e.redeem != lon::session::RedeemOutcome::unknown) log += ", response code " + std::to_string(e.code);
        if (!e.text.empty()) log += " (" + lon::text::printable(e.text) + ")";
        log_line(e.redeem == lon::session::RedeemOutcome::granted ? kLogInfo : kLogWarning, log);
    }

    // --- The card window (ui/modern/lon.lua) ---
    //
    // The window calls these functions through hs.Plugin("lon") (and cells() and detail(), under "Collection tab"
    // below):
    //   rev(open)               the view's revision (moves only when the content changed); `open`: the window is up,
    //                           so the grid's pictures may be asked for
    //   view()                  the whole view, as a table (only when rev moved)
    //   act(name, a, b)         open (a: the row's 1-based index, b: its archetype), again, connect, close, tab (a:
    //                           "packs", "last" or "collection"), filter (a: search, kind, rarity, foil, set or
    //                           sort; b: its value), clear (the filters, not the sort), redeem (a: the loot card,
    //                           b: true for a tradable copy; after the window's own confirmation)
    // Every action goes through the code the text commands use, with the same refusals; a refusal is also the
    // window's notice line.

    // A line in the chat that the window shows too, as its notice; how long it stays: lon_view.h "The notice line".
    void say(const std::string& line, lon::view::NoticeKind kind = lon::view::NoticeKind::report) {
        chat(line);
        notice_ = lon::view::Notice{line, kind, now_ms()};
        dirty_ = true;
    }

    void add_window() {
        if (!ui_functions_available()) return; // no `ui` capability: the text commands still work
        bool ok = true;
        ok = host->add_ui_function(host->host, kUiRevision, &Lon::ui_revision, this) != 0 && ok;
        ok = host->add_ui_function(host->host, kUiView, &Lon::ui_view, this) != 0 && ok;
        ok = host->add_ui_function(host->host, kUiAction, &Lon::ui_action, this) != 0 && ok;
        ok = host->add_ui_function(host->host, kUiCells, &Lon::ui_cells, this) != 0 && ok;
        ok = host->add_ui_function(host->host, kUiDetail, &Lon::ui_detail, this) != 0 && ok;
        // Refused (a server that withholds `ui`): /lon falls back to the text of /lon status.
        window_ = ok;
        if (!ok) log_line(kLogWarning, "lon: could not add the card window's functions; /lon shows text only");
        if (host->add_menu && !host->add_menu(host->host, kMenuLabel, kCommandName))
            log_line(kLogWarning, "lon: could not add the menu entry");
    }

    // "/lon": the window, and a connection as /lon status starts one.
    void open_window() {
        if (!window_) {
            status(); // a client without the plugin's windows gets the text
            return;
        }
        ++open_serial_;
        dirty_ = true;
        if (current_announcement()) ensure_connected();
        ensure_cards();
    }

    static int ui_revision(void* user, const HailstoneArgs* args, HailstoneOut* out) noexcept {
        try {
            Lon& self = *static_cast<Lon*>(user);
            Out(out).value(static_cast<std::int64_t>(self.refresh_view(arg_bool(args, 0))));
            return 1;
        } catch (...) {
            return 0;
        }
    }

    static int ui_view(void* user, const HailstoneArgs*, HailstoneOut* out) noexcept {
        try {
            static_cast<Lon*>(user)->write_view(Out(out));
            return 1;
        } catch (...) {
            return 0;
        }
    }

    static int ui_action(void* user, const HailstoneArgs* args, HailstoneOut*) noexcept {
        try {
            static_cast<Lon*>(user)->action(args);
        } catch (...) {
        }
        return 0;
    }

    void action(const HailstoneArgs* args) {
        const std::optional<lon::view::Action> what = lon::view::action_from(arg_text(args, 0, kMaxActionNameBytes));
        if (!what) return;
        switch (*what) {
        case lon::view::Action::open: {
            const std::optional<std::int64_t> index = arg_int(args, 1);
            const std::optional<std::int64_t> archetype = arg_int(args, 2);
            if (!index || !archetype || *index <= 0 || *archetype <= 0 ||
                *archetype > std::numeric_limits<std::int32_t>::max())
                return;
            // The window's rows are the product list as it is now: the index counts in that list.
            listed_.clear();
            for (const lon::view::PackRow& row : model_.view().packs) listed_.push_back(row.archetype);
            open(static_cast<std::size_t>(*index), 1, static_cast<std::int32_t>(*archetype));
            return;
        }
        case lon::view::Action::again: open_another(); return;
        case lon::view::Action::connect:
            ensure_connected();
            ensure_cards();
            dirty_ = true;
            return;
        case lon::view::Action::close: close(); return;
        case lon::view::Action::tab:
            if (const std::optional<lon::view::Tab> tab = lon::view::tab_from(arg_text(args, 1, kMaxActionNameBytes))) {
                tab_ = *tab;
                dirty_ = true;
            }
            return;
        case lon::view::Action::filter: set_filter(args); return;
        case lon::view::Action::clear:
            if (collection_.clear_filters()) dirty_ = true;
            return;
        case lon::view::Action::redeem: {
            // (sent by the window only after its own confirmation; everything is checked again here)
            const std::optional<std::int64_t> archetype = arg_int(args, 1);
            if (!archetype || *archetype <= 0 || *archetype > std::numeric_limits<std::int32_t>::max()) return;
            pending_confirm_.reset();
            send_redeem(static_cast<std::int32_t>(*archetype), arg_bool(args, 2));
            return;
        }
        }
    }

    // act("filter", key, value): one of the Collection tab's filters or its sort (CollectionModel::apply checks the
    // value). Kept for the session only.
    void set_filter(const HailstoneArgs* args) {
        const std::optional<lon::view::FilterKey> key = lon::view::filter_key_from(arg_text(args, 1, kMaxActionNameBytes));
        if (!key) return;
        lon::view::FilterValue value;
        HailstoneValue v{};
        // A longer search is cut, not refused (the field may hold more than the search keeps). One byte past the
        // limit is kept so that search_text makes the cut itself, on a character boundary.
        if (host->arg(host->host, args, 2, &v) && v.kind == HAILSTONE_STRING && v.s)
            value.text = std::string(std::string_view(v.s).substr(0, lon::view::kMaxSearchBytes + 1));
        value.number = arg_int(args, 2);
        value.flag = arg_bool(args, 2);
        if (collection_.apply(*key, value)) dirty_ = true;
    }

    // --- Collection tab ---

    // The entries again when the collection or the card data changed, the order again when they or the filter did
    // (CollectionModel). It runs only here: when the Collection tab is shown (refresh_view, cells) or /lon collection
    // asks, never per frame. A rebuild walks every owned archetype once (lookups in the card data); the order filters
    // them and sorts what passes, n log n on a few thousand.
    void ensure_collection() {
        if (collection_.ensure(ready() ? &session_.collection().archetypes() : nullptr, cards())) dirty_ = true;
    }

    void collection(const std::string& search) {
        if (!ensure_connected()) return;
        if (!ready()) {
            say(std::string("The collection is not ready yet (") + lon::session::to_string(session_.status().phase) +
                "); try again in a moment.");
            return;
        }
        ensure_cards();
        ensure_collection();
        lon::view::Filter f;
        f.search = lon::view::search_text(search);
        const std::vector<std::size_t> order = lon::view::select(collection_.entries(), f);
        chat_lines(lon::view::collection_lines(collection_.entries(), order, f));
    }

    // cells(offset, count, pictures, anchor): the Collection grid's cells from `offset` (at most
    // view::kMaxWindowCells), the order's length, its revision, and where the card `anchor` is now (-1: gone).
    static int ui_cells(void* user, const HailstoneArgs* args, HailstoneOut* out) noexcept {
        try {
            static_cast<Lon*>(user)->write_cells(args, Out(out));
            return 1;
        } catch (...) {
            return 0;
        }
    }

    void write_cells(const HailstoneArgs* args, Out o) {
        ensure_collection();
        const std::int64_t offset = std::max<std::int64_t>(0, arg_int(args, 0).value_or(0));
        const std::int64_t count = std::max<std::int64_t>(0, arg_int(args, 1).value_or(0));
        const bool pictures = arg_bool(args, 2) && art_.has_value();
        const std::optional<std::int64_t> anchor = arg_int(args, 3);
        lon::view::PictureFor picture_for;
        std::vector<std::int32_t> asked;
        if (pictures) {
            picture_for = [this, &asked](std::int32_t archetype) {
                asked.push_back(archetype);
                const lon::art::Cache::Picture p = art_->request(archetype);
                lon::view::Picture pic;
                if (p.state == lon::art::Cache::State::ready) pic.path = p.path;
                pic.pending = p.state == lon::art::Cache::State::pending;
                return pic;
            };
        }
        const std::vector<lon::view::Cell> cells =
            lon::view::cells(collection_.entries(), collection_.order(), static_cast<std::size_t>(offset),
                             static_cast<std::size_t>(count), picture_for);
        if (pictures) art_->keep_only(asked); // the cells that scrolled away wait no longer
        std::int64_t anchor_at = -1;
        if (anchor && *anchor > 0 && *anchor <= std::numeric_limits<std::int32_t>::max()) {
            if (const std::optional<std::size_t> at =
                    lon::view::position_of(collection_.entries(), collection_.order(), static_cast<std::int32_t>(*anchor)))
                anchor_at = static_cast<std::int64_t>(*at);
        }
        o.table();
        o.field("rev", static_cast<std::int64_t>(collection_.revision()));
        o.field("total", collection_.order().size());
        o.field("offset", static_cast<std::int64_t>(offset));
        o.field("anchor", anchor_at);
        o.key("cells");
        o.array();
        for (const lon::view::Cell& c : cells) {
            o.table();
            o.field("index", c.index);
            o.field("id", c.archetype);
            o.field("name", c.name);
            o.field("rarity", c.rarity);
            o.field("count", c.count_label);
            o.field("tip", c.tip);
            o.field("border", lon::view::to_string(c.border));
            o.field("foil", c.foil);
            o.field("loot", c.loot);
            o.field("redeemed", c.redeemed);
            o.field("product", c.product);
            o.field("art", c.picture.path);
            o.field("pending", c.picture.pending);
            o.end();
        }
        o.end();
        o.end();
    }

    // detail(list, index, expected): one card of a grid's list ("collection": the Collection's order as it is now;
    // "last": the Last opened grid), at its 0-based place, as lon_view's DetailView; asked when a card is clicked or
    // stepped to, again while its picture is being written and when the list moved. `expected` (0: any) is the card
    // the window clicked or shows: `found` is false, and `total` the list's length, when another card is at that place
    // or the place is not in the list (lon_view detail_place).
    static int ui_detail(void* user, const HailstoneArgs* args, HailstoneOut* out) noexcept {
        try {
            static_cast<Lon*>(user)->write_detail(args, Out(out));
            return 1;
        } catch (...) {
            return 0;
        }
    }

    void write_detail(const HailstoneArgs* args, Out o) {
        const std::string list = arg_text(args, 0, kMaxActionNameBytes);
        const std::int64_t index = arg_int(args, 1).value_or(-1);
        const std::int64_t want = arg_int(args, 2).value_or(0);
        const std::int32_t expected =
            want > 0 && want <= std::numeric_limits<std::int32_t>::max() ? static_cast<std::int32_t>(want) : 0;
        lon::view::DetailPlace place;
        if (list == lon::view::to_string(lon::view::Tab::collection)) {
            ensure_collection();
            place = lon::view::detail_place(collection_.entries(), collection_.order(), index, expected);
        } else if (list == lon::view::to_string(lon::view::Tab::last_opened) && delivery_) {
            place = lon::view::detail_place(delivery_->shown, index, expected);
        }
        const std::optional<std::int32_t> archetype = place.archetype;
        const std::size_t total = place.total;
        lon::view::DetailView d;
        if (archetype) {
            lon::view::PictureFor picture_for;
            if (art_) {
                picture_for = [this](std::int32_t a) {
                    const lon::art::Cache::Picture p = art_->request(a);
                    lon::view::Picture pic;
                    if (p.state == lon::art::Cache::State::ready) pic.path = p.path;
                    pic.pending = p.state == lon::art::Cache::State::pending;
                    return pic;
                };
            }
            ensure_cards();
            d = lon::view::detail_view(cards(), *archetype, owned(*archetype), picture_for,
                                       session_.redeem_hold_left(*archetype));
            d.index = static_cast<std::size_t>(index);
        }
        d.total = total;
        o.table();
        o.field("found", archetype.has_value());
        o.field("known", d.found);
        o.field("index", d.index);
        o.field("total", d.total);
        o.field("id", d.archetype);
        o.field("name", d.name);
        o.field("type_line", d.type_line);
        o.field("slot", d.slot);
        o.field("class", d.card_class);
        o.field("alignment", d.alignment);
        o.key("stats");
        o.array();
        for (const lon::view::Fact& f : d.stats) {
            o.table();
            o.field("label", f.label);
            o.field("value", f.value);
            o.end();
        }
        o.end();
        o.key("keywords");
        o.array();
        for (const std::string& k : d.keywords) o.value(k);
        o.end();
        write_paragraphs(o, "rules", d.rules);
        write_paragraphs(o, "flavor", d.flavor);
        o.field("set_line", d.set_line);
        o.field("rarity", d.rarity);
        o.field("foil", d.foil);
        o.field("loot", d.loot);
        o.field("redeemed", d.redeemed);
        o.field("product", d.product);
        o.field("owned", d.owned);
        o.field("art", d.picture.path);
        o.field("pending", d.picture.pending);
        o.field("game", d.game);
        o.field("can_redeem", d.can_redeem);
        o.field("redeem_tradable", d.redeem_tradable);
        o.field("redeem_note", d.redeem_note);
        o.field("held", d.held);
        o.key("redeem_confirm");
        o.array();
        for (const std::string& line : d.redeem_confirm) o.value(line);
        o.end();
        o.end();
    }

    // Paragraphs as an array of arrays of { kind = "plain" | "bold" | "marker", text }.
    static void write_paragraphs(Out& o, const char* key, const std::vector<lon::detail::Paragraph>& paragraphs) {
        o.key(key);
        o.array();
        for (const lon::detail::Paragraph& p : paragraphs) {
            o.array();
            for (const lon::detail::Span& span : p.spans) {
                o.table();
                o.field("kind", lon::detail::to_string(span.kind));
                o.field("text", span.text);
                o.end();
            }
            o.end();
        }
        o.end();
    }

    // "Open another": one more of the newest delivery's product, through the same path as /lon open.
    void open_another() {
        if (!delivery_ || !delivery_->product) return;
        const std::int32_t archetype = *delivery_->product;
        if (!ready() || !cards_) {
            open(1, 1, archetype); // (gives the same refusal /lon open gives)
            return;
        }
        const std::vector<lon::text::ProductEntry> list = products();
        listed_.clear();
        for (const lon::text::ProductEntry& e : list) listed_.push_back(e.archetype);
        const std::size_t index = lon::view::index_of(list, archetype);
        if (index == 0) {
            say("You have no more " + lon::text::card_name(cards(), archetype) + ".");
            return;
        }
        open(index, 1, archetype);
    }

    lon::view::StatusFacts status_facts() {
        lon::view::StatusFacts f;
        if (current_announcement()) {
            f.service = lon::text::Service::usable;
        } else if (!announce_reason_.empty()) {
            f.service = lon::text::Service::unusable;
            f.announce_reason = announce_reason_;
        }
        f.session = session_.status();
        f.client_dir_set = !client_dir().empty(); // (set by the player or found)
        f.cards_loaded = cards_.has_value();
        f.card_data = cards_state_;
        if (cards_ && ready()) f.unopened = lon::text::total_count(products_);
        return f;
    }

    // Builds the view again when something it shows may have moved, and gives its revision.
    std::uint64_t refresh_view(bool window_up) {
        const bool pictures = window_up && tab_ == lon::view::Tab::last_opened && art_.has_value();
        if (window_up && tab_ == lon::view::Tab::collection) ensure_collection(); // (sets dirty_ when it moved)
        if (dirty_) products_ = cards_ && ready() ? products() : std::vector<lon::text::ProductEntry>{};
        const lon::view::StatusFacts facts = status_facts();
        const lon::view::Status now = lon::view::status(facts);
        const bool redeeming = session_.redeem_pending().has_value();
        std::string notice = lon::view::current_notice(notice_, facts.session.phase, now_ms(), pending_open_.has_value(),
                                                       redeeming);
        if (!dirty_ && now == last_status_ && pictures == last_pictures_ && notice == last_notice_)
            return model_.revision();
        dirty_ = false;
        last_status_ = now;
        last_pictures_ = pictures;
        last_notice_ = notice;

        lon::view::Inputs in;
        in.tab = tab_;
        in.tab_serial = tab_serial_;
        in.open_serial = open_serial_;
        in.notice = std::move(notice);
        in.redeem_pending = redeeming;
        in.status = facts;
        in.products = products_;
        in.delivery = delivery_ ? &*delivery_ : nullptr;
        in.collection_revision = collection_.revision();
        in.owned_kinds = ready() ? session_.collection().archetype_count() : 0;
        in.collection_totals = collection_.totals();
        in.filter = collection_.filter();
        in.sets = collection_.sets();
        lon::view::PictureFor picture_for;
        if (pictures) {
            picture_for = [this](std::int32_t archetype) {
                const lon::art::Cache::Picture p = art_->request(archetype);
                lon::view::Picture out;
                if (p.state == lon::art::Cache::State::ready) out.path = p.path;
                out.pending = p.state == lon::art::Cache::State::pending;
                return out;
            };
        }
        model_.set(lon::view::build(in, cards(), picture_for));
        // Why the grid has no pictures, once (a server-shipped copy, a cache folder that is a link, ...).
        if (art_ && !art_error_logged_ && !art_->error().empty()) {
            art_error_logged_ = true;
            log_line(kLogWarning, "lon: card pictures: " + art_->error());
        }
        return model_.revision();
    }

    void write_view(Out o) {
        const lon::view::View& v = model_.view();
        o.table();
        o.field("rev", static_cast<std::int64_t>(model_.revision()));
        o.field("tab", lon::view::to_string(v.tab));
        o.field("tab_serial", static_cast<std::int64_t>(v.tab_serial));
        o.field("open_serial", static_cast<std::int64_t>(v.open_serial));
        o.field("status", v.status.text);
        o.field("status_kind", lon::view::to_string(v.status.kind));
        o.field("can_connect", v.status.can_connect);
        o.field("can_close", v.status.can_close);
        o.field("notice", v.notice);
        o.field("redeem_pending", v.redeem_pending);
        o.field("pack_total", v.pack_total);
        o.key("packs");
        o.array();
        for (const lon::view::PackRow& row : v.packs) {
            o.table();
            o.field("id", row.archetype);
            o.field("name", row.name);
            o.field("kind", row.kind);
            o.field("count", row.count);
            o.end();
        }
        o.end();
        o.field("has_delivery", v.has_delivery);
        o.field("source", v.source_line);
        o.field("summary", v.summary);
        o.field("more", v.more);
        o.field("can_open_another", v.can_open_another);
        o.field("another_name", v.another_name);
        o.field("collection_ready", v.collection_ready);
        o.field("names_missing", v.names_missing);
        o.field("folder_missing", v.folder_missing);
        o.field("collection_revision", static_cast<std::int64_t>(v.collection_revision));
        o.key("grid");
        o.table();
        o.field("columns", v.grid.columns);
        o.field("margin_rows", v.grid.margin_rows);
        o.field("max_window_cells", v.grid.max_window_cells);
        o.field("max_visible_rows", v.grid.max_visible_rows);
        o.end();
        o.field("owned_kinds", v.owned_kinds);
        o.field("collection_header", v.collection_header);
        o.field("collection_kinds", v.collection_totals.kinds);
        o.field("collection_shown", v.collection_totals.shown);
        o.key("filter");
        o.table();
        o.field("search", v.filter.search);
        o.field("kind", lon::view::to_string(v.filter.kind));
        o.field("rarity", lon::view::to_string(v.filter.rarity));
        o.field("foil", v.filter.foil_only);
        o.field("set", v.filter.set);
        o.field("sort", lon::view::to_string(v.filter.sort));
        o.field("narrows", v.filter.narrows());
        o.end();
        o.key("sets");
        o.array();
        for (const std::int32_t set : v.sets) {
            o.table();
            o.field("id", set);
            o.field("name", lon::view::set_label(set));
            o.end();
        }
        o.end();
        o.key("cards");
        o.array();
        for (const lon::view::Card& c : v.cards) {
            o.table();
            o.field("id", c.archetype);
            o.field("name", c.name);
            o.field("rarity", c.rarity);
            o.field("border", lon::view::to_string(c.border));
            o.field("foil", c.foil);
            o.field("loot", c.loot);
            o.field("redeemed", c.redeemed);
            o.field("product", c.product);
            o.field("art", c.picture.path);
            o.field("pending", c.picture.pending);
            o.end();
        }
        o.end();
        o.end();
    }

    // A picture's bytes for the cache: the path the game's picture rule picks (lon_carddata.h) in cards.rcc.
    std::optional<std::vector<std::byte>> picture_bytes(std::int32_t archetype) {
        if (!cards_) return std::nullopt;
        if (!bundle_tried_) {
            bundle_tried_ = true;
            if (!client_dir().empty()) {
                lon::rcc::Bundle::OpenResult r =
                    lon::rcc::Bundle::open(path_from_utf8(client_dir()) / path_from_utf8(kCardBundle));
                if (r.bundle) bundle_.emplace(std::move(*r.bundle));
                else log_line(kLogWarning, "lon: cards.rcc: " + lon::text::printable(r.error));
            }
        }
        if (!bundle_) return std::nullopt;
        const std::optional<std::string> path = lon::cards::picture_path(*cards_, archetype, *bundle_);
        if (!path) return std::nullopt;
        lon::rcc::FileResult file = bundle_->read(*path);
        return std::move(file.bytes);
    }

    // --- Settings file ---

    void load_settings() {
        settings_ = lon::text::Settings{};
        if (settings_file_.empty()) return;
        std::ifstream in(settings_file_, std::ios::binary);
        if (!in) return; // no file yet
        std::string text(lon::text::kMaxSettingsFileBytes, '\0');
        in.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<std::size_t>(in.gcount()));
        settings_ = lon::text::parse_settings(text);
    }

    // Written to a temporary file first and renamed over the old one, so a failed write keeps the old settings.
    bool save_settings() const {
        if (settings_file_.empty()) return false;
        fs::path tmp = settings_file_;
        tmp += path_from_utf8(kTempSuffix);
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) return false;
            out << lon::text::settings_file_text(settings_);
            if (!out.flush()) return false;
        }
        std::error_code ec;
        fs::rename(tmp, settings_file_, ec);
        if (!ec) return true;
        std::error_code ignored;
        fs::remove(tmp, ignored);
        return false;
    }

    // Declared before the session, which closes its links through them when it goes.
    lon::HostTransport tcp_;
    lon::WsTransport ws_;
    ChosenTransport chosen_{tcp_};
    lon::session::Session session_{chosen_};
    lon::text::TransportKind kind_ = lon::text::TransportKind::tcp; // the transport of the last run

    std::optional<lon::announce::Announcement> announcement_;
    std::string announce_server_; // server_key() when it arrived
    std::string announce_reason_; // why the last unusable one was refused

    std::optional<lon::cards::CardDb> cards_;
    bool cards_tried_ = false;
    std::string cards_state_ = "not loaded yet";

    std::vector<std::int32_t> listed_; // the archetypes of the last pack list, in its order
    std::string last_failure_;
    lon::text::Settings settings_;
    fs::path settings_file_;
    fs::path plugin_folder_; // host->config_dir
    lon::finddir::Folder folder_; // folder(): valid once folder_chosen_
    bool folder_chosen_ = false;

    // The card window.
    bool window_ = false; // its functions were offered
    lon::view::Model model_;
    bool dirty_ = true;   // what the view shows may have changed
    lon::view::Status last_status_;
    bool last_pictures_ = false;
    std::vector<lon::text::ProductEntry> products_; // as of the last build
    lon::view::Tab tab_ = lon::view::Tab::packs;
    std::uint64_t tab_serial_ = 0;
    std::uint64_t open_serial_ = 0;
    lon::view::Notice notice_;
    std::string last_notice_; // as shown by the last build
    std::optional<lon::view::Delivery> delivery_; // the newest
    std::optional<std::int32_t> pending_open_;    // the product of an open sent and not yet delivered
    lon::session::Millis pending_open_since_ = 0;
    std::optional<lon::redeem::PendingConfirm> pending_confirm_; // /lon redeem waiting for /lon redeem confirm
    std::string redeem_lost_line_; // a redeem's "outcome unknown" line in this pulse's events (see on_event)
    std::optional<lon::art::Cache> art_;
    bool art_error_logged_ = false;
    // The Collection tab (ensure_collection).
    lon::view::CollectionModel collection_; // its filter is for the session; not saved
    std::optional<lon::rcc::Bundle> bundle_;
    bool bundle_tried_ = false;
};

std::unique_ptr<Lon> g_lon;

} // namespace

HAILSTONE_API void InitializePlugin(void) {
    try {
        g_lon = std::make_unique<Lon>();
        g_lon->initialize();
    } catch (...) {
        g_lon.reset();
    }
}

HAILSTONE_API void ShutdownPlugin(void) {
    try {
        if (g_lon) g_lon->shutdown();
    } catch (...) {
    }
    g_lon.reset();
}

HAILSTONE_API void OnPulse(void) {
    try {
        if (g_lon) g_lon->pulse();
    } catch (...) {
    }
}

HAILSTONE_API void SetGameState(int state) {
    try {
        if (g_lon) g_lon->game_state(state);
    } catch (...) {
    }
}

HAILSTONE_API int OnPacket(int stream, int direction, HailstonePacket* p) {
    (void)stream; // the announcement counts on the world and the zone stream alike
    try {
        if (g_lon && p) g_lon->packet(direction, *p);
    } catch (...) {
    }
    return 0; // never drop it
}
