#pragma once

// The card window's content (ui/modern/lon.lua): what it shows, made from the session's state, the collection, the
// card data and the newest delivery. Pure: no host, file or network access, so all of it is unit tested. The product
// list is lon_text's (unopened_products), the same the chat shows. Text from the server and the card files goes
// through text::printable before it reaches Lua, as the chat lines do.
//
// A Model holds the last View and a revision that moves only when the content changed, so the window asks for the
// whole view again only then.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "lon_carddata.h"
#include "lon_carddetail.h"
#include "lon_session.h"
#include "lon_text.h"

namespace lon::view {

// --- Tabs ---
enum class Tab { packs, last_opened, collection };
const char* to_string(Tab tab); // "packs", "last", "collection"
std::optional<Tab> tab_from(std::string_view text);

// --- The window's actions (ui/modern/lon.lua calls act(<name>, ...) with these names) ---
// filter: a = the filter's key (filter_key_from), b = its value; clear: every filter back to All (the sort stays).
// redeem: a = the loot card's archetype, b = true for a tradable copy (DetailView redeem_tradable); the window sends it
// only after the player confirmed, and the plugin checks everything again.
enum class Action { open, again, connect, close, tab, filter, clear, redeem };
const char* to_string(Action action); // "open", "again", "connect", "close", "tab", "filter", "clear", "redeem"
std::optional<Action> action_from(std::string_view text);

// --- Rarity ---
// Property 76 names the rarity as an archetype number. The names are the ones the game's card filter shows players:
// LegendsOfNorrath.dll 0x1022e6b0 (the filter panel's rarity list) adds each name with its number. The same numbers
// carry the corner codes of 0x101d2300 (C, U, R, P, F, EQ, EQII, EQP, EQIIP, M, UR). 70040, 70041 and 70047 have
// only a code there (A, S, PA) and no name in the filter: they show as "Rarity <n>".
inline constexpr std::int32_t kRarityCommon = 70035;    // 0x11193
inline constexpr std::int32_t kRarityUncommon = 70036;  // 0x11194
inline constexpr std::int32_t kRarityRare = 70037;      // 0x11195
inline constexpr std::int32_t kRarityPromo = 70038;     // 0x11196
inline constexpr std::int32_t kRarityFixed = 70039;     // 0x11197
inline constexpr std::int32_t kRarityEq = 70042;        // 0x1119a
inline constexpr std::int32_t kRarityEq2 = 70043;       // 0x1119b
inline constexpr std::int32_t kRarityEqp = 70044;       // 0x1119c
inline constexpr std::int32_t kRarityEq2p = 70045;      // 0x1119d
inline constexpr std::int32_t kRarityRaid = 70046;      // 0x1119e (code M)
inline constexpr std::int32_t kRarityUltraRare = 70049; // 0x111a1

// The card's border in the window: by rarity, a foil's own (loot cards keep their rarity's).
enum class Border { common, uncommon, rare, foil, other };
const char* to_string(Border border); // "common", "uncommon", "rare", "foil", "other"
// The game's name ("Common" ... "Ultra Rare", "Promo", "Fixed", "Raid", "EQ" ...), "" for none, else "Rarity <n>".
// Borders: common, uncommon and rare have their own; every other rarity a neutral one.
std::string rarity_label(std::int32_t rarity);
Border border_for(std::int32_t rarity, bool foil);

// --- Packs tab ---
struct PackRow {
    std::int32_t archetype = 0;
    std::string name; // printable
    std::string kind; // "pack", "deck"
    std::size_t count = 0;
    bool operator==(const PackRow&) const = default;
};
std::vector<PackRow> pack_rows(std::span<const text::ProductEntry> products);
// The archetype's 1-based place in the product list, or 0 when it is not there (none left): "Open another".
std::size_t index_of(std::span<const text::ProductEntry> products, std::int32_t archetype);

// --- Last opened tab ---
// The grid shows at most this many cards of a delivery (a booster gives 15, a starter deck about 60); the rest are
// counted. Only these ask for pictures.
inline constexpr std::size_t kMaxGridCards = 60;

// What a session delivery event gave, kept as the newest delivery.
struct Delivery {
    std::string source;                                      // the transaction's source as the server sent it
    std::vector<std::int32_t> shown;                         // the first kMaxGridCards instances' archetypes, in order
    std::vector<std::pair<std::int32_t, std::size_t>> kinds; // every archetype with its count, in first-seen order
    std::size_t total = 0;                                   // instances
    std::optional<std::int32_t> product;                     // the product an open of ours asked for, if any
    bool operator==(const Delivery&) const = default;
};
Delivery delivery_from(std::string_view source, std::span<const session::OwnedInstance> instances,
                       std::optional<std::int32_t> product);

struct Picture {
    std::string path;     // relative to the window's folder ("cache/100005656.jpg"); "" for none
    bool pending = false; // being written; the window draws a placeholder meanwhile
    bool operator==(const Picture&) const = default;
};
using PictureFor = std::function<Picture(std::int32_t archetype)>;

struct Card {
    std::int32_t archetype = 0;
    std::string name;   // printable, whole (the window cuts it to fit and shows it whole in a tooltip)
    std::string rarity; // rarity_label, or the product's kind ("Pack", "Deck") for a product
    Border border = Border::other;
    bool foil = false;
    bool loot = false;
    bool redeemed = false; // a loot card's redeemed twin (lon_redeem.h): tagged Redeemed, not loot
    bool product = false; // a pack or deck inside the delivery (a deck that holds packs): its own picture
    Picture picture;
    bool operator==(const Card&) const = default;
};

struct Summary {
    std::size_t total = 0;
    std::size_t ultra_rare = 0;
    std::size_t common = 0;
    std::size_t uncommon = 0;
    std::size_t rare = 0;
    std::size_t other = 0; // another rarity (Promo, Fixed, Raid, the EQ ones, unnamed) or none
    std::size_t foil = 0;
    std::size_t loot = 0;
    std::size_t redeemed = 0;
    std::size_t products = 0;
    bool operator==(const Summary&) const = default;
};
Summary summarize(const Delivery& delivery, const cards::CardDb* db);
// "1 ultra rare, 1 rare, 3 uncommon, 1 foil, 1 loot, 1 redeemed"; "15 common" when none of those; "" for an empty
// delivery.
std::string summary_text(const Summary& summary);

// --- Status line ---
enum class StatusKind { not_announced, unusable, idle, connecting, syncing, failed, needs_client_dir, card_data, ready };
const char* to_string(StatusKind kind);

struct StatusFacts {
    text::Service service = text::Service::not_announced;
    std::string announce_reason;
    session::Status session;
    bool client_dir_set = false;        // a Legends of Norrath folder is in use: the player's client_dir or one found
    bool cards_loaded = false;
    std::string card_data;              // the card data's state, as /lon status shows it
    std::optional<std::size_t> unopened; // product instances, once ready with card data
};

struct Status {
    StatusKind kind = StatusKind::not_announced;
    std::string text;
    bool can_connect = false; // a Connect button makes sense
    bool can_close = false;   // a connection runs
    bool operator==(const Status&) const = default;
};
Status status(const StatusFacts& facts);

// --- Collection tab ---
// The owned archetypes as entries (built once per change of the collection or the card data), a filtered and sorted
// order of them (once per change of the entries, the filter or the sort), and windows of that order as cells (only
// the ones the grid shows, at most kMaxWindowCells a call). Nothing here runs per frame.
// loot: the loot cards and their redeemed twins; cards: neither of those, nor products.
enum class KindFilter { all, cards, loot, products };
// other: the EQ rarities, the ones without a name, and products.
enum class RarityFilter { all, common, uncommon, rare, ultra_rare, promo, fixed, raid, other };
enum class SortOrder { set, name, rarity, count };
const char* to_string(KindFilter kind);     // "all", "cards", "loot", "products"
const char* to_string(RarityFilter rarity); // "all", "common", "uncommon", "rare", "ultra_rare", "promo", "fixed",
                                            // "raid", "other"
const char* to_string(SortOrder sort);      // "set", "name", "rarity", "count"
std::optional<KindFilter> kind_filter_from(std::string_view text);
std::optional<RarityFilter> rarity_filter_from(std::string_view text);
std::optional<SortOrder> sort_order_from(std::string_view text);

inline constexpr std::size_t kMaxSearchBytes = 64;
inline constexpr std::size_t kMaxWindowCells = 60; // cells one call gives, whatever was asked

// The Collection grid (ui/modern/lon.lua takes these from the view: View::grid): five cards a row; it asks for the
// rows on screen and one either side. It fills the height there is, up to kMaxVisibleGridRows whole rows (less than
// that many row steps, a step being a card and the gap under it). A window less than n steps high shows at most n + 1
// rows at any scroll (one or two cut at its edges), so what it asks always fits one answer: n + 1 rows and the two
// margins.
inline constexpr std::size_t kGridColumns = 5;
inline constexpr std::size_t kGridMarginRows = 1;
inline constexpr std::size_t kMaxVisibleGridRows = kMaxWindowCells / kGridColumns - 1 - 2 * kGridMarginRows; // 9
static_assert((kMaxVisibleGridRows + 1 + 2 * kGridMarginRows) * kGridColumns <= kMaxWindowCells);

struct Filter {
    std::string search;                   // search_text: a part of the name, a keyword or the rules text, any case
    KindFilter kind = KindFilter::all;
    RarityFilter rarity = RarityFilter::all;
    bool foil_only = false;
    std::int32_t set = 0;                 // 0: every set
    SortOrder sort = SortOrder::set;
    bool operator==(const Filter&) const = default;
    bool narrows() const; // any filter other than All (the sort does not count)
};
// The search text as kept: printable, cut to kMaxSearchBytes, spaces at both ends taken off.
std::string search_text(std::string_view text);

// The keys act("filter", key, value) takes; a value that does not fit its key is ignored.
enum class FilterKey { search, kind, rarity, foil, set, sort };
std::optional<FilterKey> filter_key_from(std::string_view text);

struct CollectionEntry {
    std::int32_t archetype = 0;
    std::string name;        // printable
    std::string folded;      // the name in lower case (ASCII letters), for the search
    std::string text_folded; // the keywords and the rules text in lower case (detail::search_text), for the search
    std::int32_t set = 0;
    std::int32_t number = 0; // collector number
    std::int32_t rarity = 0;
    std::string rarity_text; // rarity_label, or the product's kind ("Pack")
    Border border = Border::other;
    bool foil = false;
    bool loot = false;
    bool redeemed = false;
    bool product = false;
    std::string type;        // type_label
    std::size_t count = 0;
    std::size_t untradable = 0;
    bool operator==(const CollectionEntry&) const = default;
};
std::vector<CollectionEntry> collection_entries(const session::Archetypes& owned, const cards::CardDb* db);

// The card type's name: property 28 is a number. The card data's type records, the cards' parents, hold their own:
// in the real card file 100004290 "Avatar" 70066, 100004291 "Item" 70061, 100004292 "Ability" 70062, 100004293
// "Quest" 70063, 100004294 "Unit" 70064, 100004295 "Tactic" 70065. So the name is that of the nearest ancestor
// holding the card's value; "" without a type, "Type <n>" when no ancestor holds it.
std::string type_label(const cards::CardDb& db, std::int32_t archetype);
// The set's name as the game's set filter shows it (lon_carddetail.h, set_name): "Oathbound" ... "Debt of the
// Ratonga"; "Set <n>" for a number the game does not name; "" for 0.
std::string set_label(std::int32_t set);

// The entries' positions that pass the filter, in the filter's sort; ties end on the archetype number, so the order
// is the same every time.
std::vector<std::size_t> select(std::span<const CollectionEntry> entries, const Filter& filter);
// The sets of the entries, ascending, without 0.
std::vector<std::int32_t> owned_sets(std::span<const CollectionEntry> entries);

struct CollectionTotals {
    std::size_t kinds = 0; // distinct archetypes owned
    std::size_t cards = 0; // instances owned
    std::size_t shown = 0; // kinds the filter lets through
    bool operator==(const CollectionTotals&) const = default;
};
CollectionTotals collection_totals(std::span<const CollectionEntry> entries, std::span<const std::size_t> order);
// "312 kinds, 1204 cards" and, when a filter narrows it, "; 40 shown".
std::string totals_text(const CollectionTotals& totals, bool narrowed);

struct Cell {
    std::size_t index = 0; // place in the order
    std::int32_t archetype = 0;
    std::string name;
    std::string rarity;
    std::string count_label; // "x3"; "" for one
    std::string tip;         // whole name, set and number, rarity, type, how many and how many not tradable
    Border border = Border::other;
    bool foil = false;
    bool loot = false;
    bool redeemed = false;
    bool product = false;
    Picture picture;
    bool operator==(const Cell&) const = default;
};
// The cells from `offset` on, at most min(count, kMaxWindowCells); none past the end. Pictures are asked for only
// for these, and only when `pictures` is set.
std::vector<Cell> cells(std::span<const CollectionEntry> entries, std::span<const std::size_t> order,
                        std::size_t offset, std::size_t count, const PictureFor& pictures);
// Where an archetype is in the order now (to keep the grid at the same card after a rebuild); empty when filtered
// out or no longer owned.
std::optional<std::size_t> position_of(std::span<const CollectionEntry> entries, std::span<const std::size_t> order,
                                       std::int32_t archetype);
// /lon collection: the totals, then the first `max_lines` matches (name, rarity, count), then "... and N more".
std::vector<std::string> collection_lines(std::span<const CollectionEntry> entries,
                                          std::span<const std::size_t> order, const Filter& filter,
                                          std::size_t max_lines = text::kMaxListLines);

// A value act("filter", key, value) gave: text for search, kind, rarity and sort; a number for set; a flag for foil.
struct FilterValue {
    std::string text;
    std::optional<std::int64_t> number;
    bool flag = false;
};

// The Collection tab's state: the entries, their order and sets, the filter, and a revision that moves only when
// what the tab shows moved. Building happens in ensure() alone, and only for what changed.
class CollectionModel {
public:
    // The collection or the card data changed (a sync, a delivery, a removal, card data loaded or set).
    void collection_changed() { entries_dirty_ = true; }
    // One filter from act("filter", key, value), its value checked; true when the filter changed. An unfit value
    // (an unknown kind, a negative set) changes nothing.
    bool apply(FilterKey key, const FilterValue& value);
    // Every filter back to All; the sort stays. True when that changed anything.
    bool clear_filters();
    // Brings the entries and the order up to date. `owned` null: the collection is not ready, and what was built is
    // dropped (built again once it is). True when the revision moved.
    bool ensure(const session::Archetypes* owned, const cards::CardDb* db);

    const std::vector<CollectionEntry>& entries() const { return entries_; }
    const std::vector<std::size_t>& order() const { return order_; }
    const std::vector<std::int32_t>& sets() const { return sets_; }
    const CollectionTotals& totals() const { return totals_; }
    const Filter& filter() const { return filter_; }
    std::uint64_t revision() const { return revision_; }

private:
    bool set_filter(Filter next);

    std::vector<CollectionEntry> entries_;
    std::vector<std::size_t> order_;
    std::vector<std::int32_t> sets_;
    CollectionTotals totals_;
    Filter filter_;
    bool entries_dirty_ = true;
    bool order_dirty_ = true;
    std::uint64_t revision_ = 0;
};

// --- A card's detail (the window's, over the grid; and /lon card's chat lines) ---
// Built from detail::card_detail (lon_carddetail.h) when the window asks for one card, never per frame.
struct Owned {
    bool known = false; // the collection is there to count from
    std::size_t count = 0;
    std::size_t untradable = 0;
    bool operator==(const Owned&) const = default;
};
Owned owned_of(const session::Archetypes& owned, std::int32_t archetype);

struct Fact {
    std::string label; // "Cost", "Attack", "Defense", "Damage bonus", "Health", "Level"
    std::string value; // "3"; a damage bonus with its sign as the card shows it ("+1")
    bool operator==(const Fact&) const = default;
};

struct DetailView {
    bool found = false;         // card data holds the card; else only the name ("archetype N") and the counts
    std::int32_t archetype = 0;
    std::size_t index = 0;      // its place in the list it was opened from (0-based)
    std::size_t total = 0;      // that list's length
    std::string name;
    std::string type_line;      // "Unit, Orc, Undead"
    std::string slot;           // "Two-Hand", ""
    std::string card_class;     // "Fighter", ""
    std::string alignment;      // "Light", "Shadow", ""
    std::vector<Fact> stats;
    std::vector<std::string> keywords;
    std::vector<detail::Paragraph> rules;
    std::vector<detail::Paragraph> flavor;
    std::string set_line;       // "Oathbound #302", "Set 16 #4", "" without a set
    std::string rarity;         // rarity_label, or the product's kind ("Pack")
    bool foil = false;
    bool loot = false;
    bool redeemed = false;      // a loot card's redeemed twin
    bool product = false;
    std::string owned;          // "You have 3 (1 not tradable)", "You have none", "" when not known
    Picture picture;
    // A loot card or its twin: the game its item is for ("EverQuest", "EverQuest II"; lon_redeem.h game_label).
    std::string game;
    // Redeem (lon_redeem.h): offered for an EverQuest loot card the player owns. Then `redeem_confirm` holds the
    // confirmation's lines and `redeem_tradable` the copy it uses. Otherwise, for a loot card, `redeem_note` says why
    // not ("" for other cards).
    bool can_redeem = false;
    bool redeem_tradable = false;
    std::vector<std::string> redeem_confirm;
    std::string redeem_note;
    // Redeem is held back only by the hold after an unknown outcome (redeem_note says how long): the window asks for
    // the detail again while this is set, so the note and the button follow the hold's end.
    bool held = false;
    bool operator==(const DetailView&) const = default;
};
// `hold_left`: the card is held after a redeem with an unknown outcome (lon_session.h kRedeemHoldMs), for this much
// longer; Redeem is then not offered and the note says why and for how long.
DetailView detail_view(const cards::CardDb* db, std::int32_t archetype, const Owned& owned,
                       const PictureFor& pictures, std::optional<session::Millis> hold_left = std::nullopt);

// The card the window's detail(list, index, expected) asks for: the list's card at `index` (0-based), or none when
// the index is outside the list or when `expected` (not 0: the card the window clicked or shows) is not the card
// there now (the list was built again under it). `total`: the list's length either way.
struct DetailPlace {
    std::optional<std::int32_t> archetype;
    std::size_t total = 0;
    bool operator==(const DetailPlace&) const = default;
};
// The Collection's list: `order` into `entries`.
DetailPlace detail_place(std::span<const CollectionEntry> entries, std::span<const std::size_t> order,
                         std::int64_t index, std::int32_t expected);
// The Last opened grid's cards.
DetailPlace detail_place(std::span<const std::int32_t> shown, std::int64_t index, std::int32_t expected);

// /lon card: the name and its rarity, set and number; the type line and slot; the numbers; the keywords; the rules
// paragraphs; the flavor; what you have; how many other cards matched. At most `max_lines`, each cut to
// kMaxCardLineBytes.
inline constexpr std::size_t kMaxCardLines = 16;
inline constexpr std::size_t kMaxCardLineBytes = 400;
std::vector<std::string> card_lines(const DetailView& d, std::size_t others, std::size_t max_lines = kMaxCardLines);

// --- The notice line (under the status: what the last action reported) ---
// A progress notice goes once what it announced came or failed: "Connecting..." while the connection is being made
// (connecting, logging in), "Opening..." while the open's delivery is awaited in a ready session, at most
// kOpenNoticeLifetimeMs. Any other notice (a refusal, a result) goes after kNoticeLifetimeMs. A new notice always
// replaces the old.
// An open whose delivery has not come in kOpenNoticeLifetimeMs is given up: its notice goes, and the next delivery
// is no longer taken to be that open's (open_wait_over).
enum class NoticeKind { report, connecting, opening, redeeming };
inline constexpr session::Millis kNoticeLifetimeMs = 10'000;
inline constexpr session::Millis kOpenNoticeLifetimeMs = 30'000;
// Whether an open sent at `since` has waited out kOpenNoticeLifetimeMs.
bool open_wait_over(session::Millis since, session::Millis now);

struct Notice {
    std::string text;
    NoticeKind kind = NoticeKind::report;
    session::Millis since = 0; // when it was given
};
// The text to show now; "" for none. `open_pending`: an open was sent and its delivery has not come yet.
// `redeem_pending`: a redeem request waits for its answer (the session ends that wait itself, kRedeemTimeoutMs); a
// "Redeeming..." notice stays that long.
std::string current_notice(const Notice& notice, session::Phase phase, session::Millis now, bool open_pending,
                           bool redeem_pending = false);

// --- The whole view ---
inline constexpr std::size_t kMaxNoticeBytes = 400;

struct Inputs {
    Tab tab = Tab::packs;
    std::uint64_t tab_serial = 0;  // moves when the plugin chose the tab (a delivery came)
    std::uint64_t open_serial = 0; // moves on every /lon that asks for the window
    std::string notice;            // the last refusal or report of an action
    bool redeem_pending = false;   // a redeem request waits for its answer: the Redeem button is off
    StatusFacts status;
    std::span<const text::ProductEntry> products; // empty without card data or before the collection
    const Delivery* delivery = nullptr;           // the newest, if any
    // The Collection tab's state (its cells come through cells(), not the view).
    std::uint64_t collection_revision = 0; // moves when the entries or the order changed
    std::size_t owned_kinds = 0;           // for the tab's label, also before the entries are built
    CollectionTotals collection_totals;
    Filter filter;
    std::span<const std::int32_t> sets; // owned_sets
};

// The grid's numbers the window works with, sent so that its copies cannot drift from these.
struct GridNumbers {
    std::size_t columns = kGridColumns;
    std::size_t margin_rows = kGridMarginRows;
    std::size_t max_window_cells = kMaxWindowCells;
    std::size_t max_visible_rows = kMaxVisibleGridRows;
    bool operator==(const GridNumbers&) const = default;
};

struct View {
    Tab tab = Tab::packs;
    GridNumbers grid;
    std::uint64_t tab_serial = 0;
    std::uint64_t open_serial = 0;
    Status status;
    std::string notice;
    bool redeem_pending = false;
    std::vector<PackRow> packs;
    std::size_t pack_total = 0; // instances
    bool has_delivery = false;
    std::string source_line; // "Oathbound Booster Pack: 15 cards"
    std::vector<Card> cards;
    std::size_t more = 0; // cards of the delivery not in the grid
    std::string summary;
    bool can_open_another = false; // the delivery's product is still owned and the collection is ready
    std::string another_name;
    // Collection tab
    bool collection_ready = false; // the session holds the whole collection (also without card data)
    bool names_missing = false;    // no card data: numbers for names, no pictures
    bool folder_missing = false;   // no Legends of Norrath folder, set or found (names_missing then too)
    std::uint64_t collection_revision = 0;
    std::size_t owned_kinds = 0;
    CollectionTotals collection_totals;
    std::string collection_header; // totals_text
    Filter filter;
    std::vector<std::int32_t> sets;
    bool operator==(const View&) const = default;
};

// Pictures are asked for only for the cards in the grid, and only when `pictures` is set (the window is open on the
// last opened tab).
View build(const Inputs& in, const cards::CardDb* db, const PictureFor& pictures);

class Model {
public:
    // Takes the view; true (and a new revision) when it differs from the last.
    bool set(View next);
    const View& view() const { return view_; }
    std::uint64_t revision() const { return revision_; }

private:
    View view_;
    std::uint64_t revision_ = 1;
};

} // namespace lon::view
