#include "lon_view.h"

#include <algorithm>
#include <array>
#include <limits>
#include <map>

#include "lon_redeem.h"

namespace lon::view {

namespace {

constexpr std::string_view kTabPacks = "packs";
constexpr std::string_view kTabLast = "last";
constexpr std::string_view kTabCollection = "collection";

bool is_product(const cards::Card* card) {
    return card && (card->product == cards::ProductType::pack || card->product == cards::ProductType::deck ||
                    card->product == cards::ProductType::pass);
}

// "Pack", "Deck", "Pass": a product's label in the grid.
std::string product_label(cards::ProductType kind) {
    std::string label = text::kind_name(kind);
    if (!label.empty() && label.front() >= 'a' && label.front() <= 'z')
        label.front() = static_cast<char>(label.front() - 'a' + 'A');
    return label;
}

void add_part(std::string& out, std::size_t n, std::string_view what) {
    if (n == 0) return;
    if (!out.empty()) out += ", ";
    out += std::to_string(n);
    out += ' ';
    out += what;
}

} // namespace

const char* to_string(Tab tab) {
    switch (tab) {
    case Tab::last_opened: return kTabLast.data();
    case Tab::collection: return kTabCollection.data();
    case Tab::packs: break;
    }
    return kTabPacks.data();
}

std::optional<Tab> tab_from(std::string_view text) {
    if (text == kTabPacks) return Tab::packs;
    if (text == kTabLast) return Tab::last_opened;
    if (text == kTabCollection) return Tab::collection;
    return std::nullopt;
}

const char* to_string(Action action) {
    switch (action) {
    case Action::open: return "open";
    case Action::again: return "again";
    case Action::connect: return "connect";
    case Action::close: return "close";
    case Action::filter: return "filter";
    case Action::clear: return "clear";
    case Action::redeem: return "redeem";
    case Action::tab: break;
    }
    return "tab";
}

std::optional<Action> action_from(std::string_view text) {
    for (Action a : {Action::open, Action::again, Action::connect, Action::close, Action::tab, Action::filter,
                     Action::clear, Action::redeem}) {
        if (text == to_string(a)) return a;
    }
    return std::nullopt;
}

const char* to_string(Border border) {
    switch (border) {
    case Border::common: return "common";
    case Border::uncommon: return "uncommon";
    case Border::rare: return "rare";
    case Border::foil: return "foil";
    case Border::other: break;
    }
    return "other";
}

namespace {

// The rarities the game names (lon_view.h "Rarity"): every rule about one reads this table. Higher ranks sort first in
// the rarity sort; promo, fixed, raid and the EQ rarities share "other" (no order among them is known).
enum class RarityRank { ultra_rare, rare, uncommon, common, other, product };

struct RarityInfo {
    std::int32_t id;
    const char* name;
    Border border;
    RarityFilter filter;
    RarityRank rank;
};

constexpr std::array<RarityInfo, 11> kRarities{{
    {kRarityCommon, "Common", Border::common, RarityFilter::common, RarityRank::common},
    {kRarityUncommon, "Uncommon", Border::uncommon, RarityFilter::uncommon, RarityRank::uncommon},
    {kRarityRare, "Rare", Border::rare, RarityFilter::rare, RarityRank::rare},
    {kRarityUltraRare, "Ultra Rare", Border::other, RarityFilter::ultra_rare, RarityRank::ultra_rare},
    {kRarityPromo, "Promo", Border::other, RarityFilter::promo, RarityRank::other},
    {kRarityFixed, "Fixed", Border::other, RarityFilter::fixed, RarityRank::other},
    {kRarityRaid, "Raid", Border::other, RarityFilter::raid, RarityRank::other},
    {kRarityEq, "EQ", Border::other, RarityFilter::other, RarityRank::other},
    {kRarityEq2, "EQII", Border::other, RarityFilter::other, RarityRank::other},
    {kRarityEqp, "EQP", Border::other, RarityFilter::other, RarityRank::other},
    {kRarityEq2p, "EQIIP", Border::other, RarityFilter::other, RarityRank::other},
}};

const RarityInfo* rarity_info(std::int32_t rarity) {
    for (const RarityInfo& r : kRarities) {
        if (r.id == rarity) return &r;
    }
    return nullptr;
}

} // namespace

std::string rarity_label(std::int32_t rarity) {
    if (rarity == 0) return {};
    if (const RarityInfo* r = rarity_info(rarity)) return r->name;
    return "Rarity " + std::to_string(rarity);
}

Border border_for(std::int32_t rarity, bool foil) {
    if (foil) return Border::foil;
    const RarityInfo* r = rarity_info(rarity);
    return r ? r->border : Border::other;
}

std::vector<PackRow> pack_rows(std::span<const text::ProductEntry> products) {
    std::vector<PackRow> rows;
    rows.reserve(products.size());
    for (const text::ProductEntry& e : products)
        rows.push_back(PackRow{e.archetype, text::printable(e.name), text::kind_name(e.kind), e.count});
    return rows;
}

std::size_t index_of(std::span<const text::ProductEntry> products, std::int32_t archetype) {
    for (std::size_t i = 0; i < products.size(); ++i) {
        if (products[i].archetype == archetype) return i + 1;
    }
    return 0;
}

Delivery delivery_from(std::string_view source, std::span<const session::OwnedInstance> instances,
                       std::optional<std::int32_t> product) {
    Delivery d;
    d.source = std::string(source);
    d.total = instances.size();
    d.product = product;
    std::map<std::int32_t, std::size_t> slot; // archetype -> its place in kinds
    for (const session::OwnedInstance& inst : instances) {
        const std::int32_t a = inst.id.archetype;
        if (d.shown.size() < kMaxGridCards) d.shown.push_back(a);
        const auto [it, added] = slot.emplace(a, d.kinds.size());
        if (added) d.kinds.emplace_back(a, 0);
        ++d.kinds[it->second].second;
    }
    return d;
}

Summary summarize(const Delivery& delivery, const cards::CardDb* db) {
    Summary s;
    s.total = delivery.total;
    if (!db) return s;
    for (const auto& [archetype, n] : delivery.kinds) {
        if (is_product(db->find(archetype))) {
            s.products += n;
            continue;
        }
        const bool loot = text::is_loot(*db, archetype);
        const bool redeemed = text::is_redeemed(*db, archetype);
        const bool foil = !loot && !redeemed && db->foil_info(archetype).foil;
        if (loot) s.loot += n;
        if (redeemed) s.redeemed += n;
        if (foil) s.foil += n;
        const RarityInfo* r = rarity_info(text::rarity_of(*db, archetype));
        switch (r ? r->rank : RarityRank::other) {
        case RarityRank::ultra_rare: s.ultra_rare += n; break;
        case RarityRank::rare: s.rare += n; break;
        case RarityRank::uncommon: s.uncommon += n; break;
        case RarityRank::common: s.common += n; break;
        case RarityRank::other:
        case RarityRank::product: s.other += n; break;
        }
    }
    return s;
}

std::string summary_text(const Summary& s) {
    std::string out;
    add_part(out, s.ultra_rare, "ultra rare");
    add_part(out, s.rare, "rare");
    add_part(out, s.uncommon, "uncommon");
    add_part(out, s.other, "other");
    add_part(out, s.foil, "foil");
    add_part(out, s.loot, "loot");
    add_part(out, s.redeemed, "redeemed");
    add_part(out, s.products, s.products == 1 ? "product" : "products");
    if (out.empty()) add_part(out, s.common, "common");
    return out;
}

const char* to_string(StatusKind kind) {
    switch (kind) {
    case StatusKind::not_announced: return "not_announced";
    case StatusKind::unusable: return "unusable";
    case StatusKind::idle: return "idle";
    case StatusKind::connecting: return "connecting";
    case StatusKind::syncing: return "syncing";
    case StatusKind::failed: return "failed";
    case StatusKind::needs_client_dir: return "needs_client_dir";
    case StatusKind::card_data: return "card_data";
    case StatusKind::ready: break;
    }
    return "ready";
}

Status status(const StatusFacts& f) {
    Status s;
    auto set = [&s](StatusKind kind, std::string text, bool can_connect, bool can_close) {
        s.kind = kind;
        s.text = std::move(text);
        s.can_connect = can_connect;
        s.can_close = can_close;
    };
    const std::string needs_dir = "Your Legends of Norrath folder was not found. Set it for card names and packs: "
                                  "/lon set client_dir <path>";
    switch (f.session.phase) {
    case session::Phase::connecting:
    case session::Phase::logging_in: set(StatusKind::connecting, "Connecting to the card service...", false, true); return s;
    case session::Phase::syncing:
        set(StatusKind::syncing,
            "Receiving your collection: " + std::to_string(f.session.archetypes_received) + " of " +
                std::to_string(f.session.archetypes_total) + " card kinds...",
            false, true);
        return s;
    case session::Phase::ready:
        if (!f.client_dir_set) set(StatusKind::needs_client_dir, needs_dir, false, true);
        else if (!f.cards_loaded) set(StatusKind::card_data, "Card data: " + text::printable(f.card_data), false, true);
        else {
            const std::size_t products = std::min(f.unopened.value_or(0), f.session.instances);
            set(StatusKind::ready,
                "Connected: " + std::to_string(f.session.instances - products) + " cards, " +
                    std::to_string(products) + " unopened packs and decks",
                false, true);
        }
        return s;
    case session::Phase::failed:
        set(StatusKind::failed, "Connection failed: " + text::printable(f.session.reason), true, false);
        return s;
    case session::Phase::idle: break;
    }
    switch (f.service) {
    case text::Service::not_announced:
        set(StatusKind::not_announced, "This server has not announced a card game service on this login.", false,
            false);
        return s;
    case text::Service::unusable:
        set(StatusKind::unusable,
            "The server's card game announcement is unusable: " + text::printable(f.announce_reason), false, false);
        return s;
    case text::Service::usable: break;
    }
    if (!f.client_dir_set) set(StatusKind::needs_client_dir, needs_dir, true, false);
    else set(StatusKind::idle, "Not connected.", true, false);
    return s;
}

bool open_wait_over(session::Millis since, session::Millis now) { return now - since >= kOpenNoticeLifetimeMs; }

std::string current_notice(const Notice& notice, session::Phase phase, session::Millis now, bool open_pending,
                           bool redeem_pending) {
    if (notice.text.empty()) return {};
    switch (notice.kind) {
    case NoticeKind::connecting:
        return phase == session::Phase::connecting || phase == session::Phase::logging_in ? notice.text
                                                                                          : std::string();
    case NoticeKind::opening:
        return open_pending && phase == session::Phase::ready && !open_wait_over(notice.since, now) ? notice.text
                                                                                                   : std::string();
    case NoticeKind::redeeming: return redeem_pending ? notice.text : std::string();
    case NoticeKind::report: break;
    }
    return now - notice.since < kNoticeLifetimeMs ? notice.text : std::string();
}

View build(const Inputs& in, const cards::CardDb* db, const PictureFor& pictures) {
    View v;
    v.tab = in.tab;
    v.tab_serial = in.tab_serial;
    v.open_serial = in.open_serial;
    v.status = status(in.status);
    v.notice = text::printable(in.notice, kMaxNoticeBytes);
    v.redeem_pending = in.redeem_pending;
    v.packs = pack_rows(in.products);
    v.pack_total = text::total_count(in.products);
    v.collection_ready = in.status.session.phase == session::Phase::ready;
    v.names_missing = !in.status.cards_loaded;
    v.folder_missing = !in.status.client_dir_set;
    v.collection_revision = in.collection_revision;
    v.owned_kinds = in.owned_kinds;
    v.collection_totals = in.collection_totals;
    v.collection_header = totals_text(in.collection_totals, in.filter.narrows());
    v.filter = in.filter;
    v.sets.assign(in.sets.begin(), in.sets.end());
    if (!in.delivery) return v;

    const Delivery& d = *in.delivery;
    v.has_delivery = true;
    const Summary sum = summarize(d, db);
    std::string from;
    if (d.product && db) from = text::card_name(db, *d.product);
    else from = d.source.empty() ? std::string("the server") : text::printable(d.source);
    const bool items = sum.products > 0;
    v.source_line = from + ": " + std::to_string(d.total) + " " +
                    (items ? (d.total == 1 ? "item" : "items") : (d.total == 1 ? "card" : "cards"));
    v.summary = db ? summary_text(sum) : std::string();
    v.more = d.total > d.shown.size() ? d.total - d.shown.size() : 0;

    v.cards.reserve(d.shown.size());
    for (const std::int32_t a : d.shown) {
        Card c;
        c.archetype = a;
        c.name = text::card_name(db, a);
        if (db) {
            const cards::Card* card = db->find(a);
            c.product = is_product(card);
            c.loot = !c.product && text::is_loot(*db, a);
            c.redeemed = !c.product && text::is_redeemed(*db, a);
            c.foil = !c.product && !c.loot && !c.redeemed && db->foil_info(a).foil;
            if (c.product) {
                c.rarity = product_label(card->product);
                c.border = Border::other;
            } else {
                const std::int32_t rarity = text::rarity_of(*db, a);
                c.rarity = rarity_label(rarity);
                c.border = border_for(rarity, c.foil);
            }
        } else {
            c.foil = cards::has_foil_digit(a);
            c.border = c.foil ? Border::foil : Border::other;
        }
        if (pictures) c.picture = pictures(a);
        v.cards.push_back(std::move(c));
    }

    if (d.product && v.status.kind == StatusKind::ready) {
        const auto it = std::find_if(in.products.begin(), in.products.end(),
                                     [&](const text::ProductEntry& e) { return e.archetype == *d.product; });
        if (it != in.products.end() && it->count > 0) {
            v.can_open_another = true;
            v.another_name = text::printable(it->name);
        }
    }
    return v;
}

// --- Collection tab ---

namespace {

constexpr std::string_view kAll = "all";

std::string folded(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

// The card's record, or a foil printing's base card's (a foil by ID digit has none of its own).
const cards::Card* record_or_base(const cards::CardDb& db, std::int32_t archetype) {
    if (const cards::Card* card = db.find(archetype)) return card;
    if (const std::optional<std::int32_t> base = db.foil_info(archetype).base) return db.find(*base);
    return nullptr;
}

// The rarity sort's rank (the table above): higher rarities first, products last.
RarityRank rarity_rank(const CollectionEntry& e) {
    if (e.product) return RarityRank::product;
    const RarityInfo* r = rarity_info(e.rarity);
    return r ? r->rank : RarityRank::other;
}

bool passes(const CollectionEntry& e, const Filter& f, const std::string& needle) {
    switch (f.kind) {
    case KindFilter::all: break;
    case KindFilter::cards:
        if (e.product || e.loot || e.redeemed) return false;
        break;
    case KindFilter::loot:
        if (!e.loot && !e.redeemed) return false;
        break;
    case KindFilter::products:
        if (!e.product) return false;
        break;
    }
    if (f.rarity != RarityFilter::all) {
        // a product, and a rarity no filter names, are "other"
        const RarityInfo* r = e.product ? nullptr : rarity_info(e.rarity);
        if ((r ? r->filter : RarityFilter::other) != f.rarity) return false;
    }
    if (f.foil_only && !e.foil) return false;
    if (f.set != 0 && e.set != f.set) return false;
    return needle.empty() || e.folded.find(needle) != std::string::npos ||
           e.text_folded.find(needle) != std::string::npos;
}

std::string cell_tip(const CollectionEntry& e) {
    std::string tip = e.name;
    std::string line;
    if (e.set != 0) {
        line = set_label(e.set);
        if (e.number != 0) line += " #" + std::to_string(e.number);
    }
    for (const std::string* part : {&e.rarity_text, &e.type}) {
        if (part->empty()) continue;
        if (!line.empty()) line += ", ";
        line += *part;
    }
    if (e.foil) line += line.empty() ? "Foil" : ", foil";
    if (e.loot) line += line.empty() ? "Loot" : ", loot";
    if (e.redeemed) line += line.empty() ? "Redeemed" : ", redeemed";
    if (!line.empty()) tip += "\n" + line;
    tip += "\nOwned: " + std::to_string(e.count);
    if (e.untradable > 0) tip += " (" + std::to_string(e.untradable) + " not tradable)";
    return tip;
}

} // namespace

const char* to_string(KindFilter kind) {
    switch (kind) {
    case KindFilter::cards: return "cards";
    case KindFilter::loot: return "loot";
    case KindFilter::products: return "products";
    case KindFilter::all: break;
    }
    return kAll.data();
}

const char* to_string(RarityFilter rarity) {
    switch (rarity) {
    case RarityFilter::common: return "common";
    case RarityFilter::uncommon: return "uncommon";
    case RarityFilter::rare: return "rare";
    case RarityFilter::ultra_rare: return "ultra_rare";
    case RarityFilter::promo: return "promo";
    case RarityFilter::fixed: return "fixed";
    case RarityFilter::raid: return "raid";
    case RarityFilter::other: return "other";
    case RarityFilter::all: break;
    }
    return kAll.data();
}

const char* to_string(SortOrder sort) {
    switch (sort) {
    case SortOrder::name: return "name";
    case SortOrder::rarity: return "rarity";
    case SortOrder::count: return "count";
    case SortOrder::set: break;
    }
    return "set";
}

std::optional<KindFilter> kind_filter_from(std::string_view text) {
    for (KindFilter k : {KindFilter::all, KindFilter::cards, KindFilter::loot, KindFilter::products}) {
        if (text == to_string(k)) return k;
    }
    return std::nullopt;
}

std::optional<RarityFilter> rarity_filter_from(std::string_view text) {
    for (RarityFilter r : {RarityFilter::all, RarityFilter::common, RarityFilter::uncommon, RarityFilter::rare,
                           RarityFilter::ultra_rare, RarityFilter::promo, RarityFilter::fixed, RarityFilter::raid,
                           RarityFilter::other}) {
        if (text == to_string(r)) return r;
    }
    return std::nullopt;
}

std::optional<SortOrder> sort_order_from(std::string_view text) {
    for (SortOrder s : {SortOrder::set, SortOrder::name, SortOrder::rarity, SortOrder::count}) {
        if (text == to_string(s)) return s;
    }
    return std::nullopt;
}

std::optional<FilterKey> filter_key_from(std::string_view text) {
    if (text == "search") return FilterKey::search;
    if (text == "kind") return FilterKey::kind;
    if (text == "rarity") return FilterKey::rarity;
    if (text == "foil") return FilterKey::foil;
    if (text == "set") return FilterKey::set;
    if (text == "sort") return FilterKey::sort;
    return std::nullopt;
}

bool Filter::narrows() const {
    return !search.empty() || kind != KindFilter::all || rarity != RarityFilter::all || foil_only || set != 0;
}

std::string search_text(std::string_view text) {
    std::string out = text::printable(text, kMaxSearchBytes);
    const std::size_t first = out.find_first_not_of(' ');
    if (first == std::string::npos) return {};
    const std::size_t last = out.find_last_not_of(' ');
    return out.substr(first, last - first + 1);
}

std::string type_label(const cards::CardDb& db, std::int32_t archetype) {
    const cards::Card* card = record_or_base(db, archetype);
    if (!card || card->card_type == 0) return {};
    const std::int32_t value = card->card_type;
    std::int32_t id = card->parent;
    for (std::size_t depth = 0; depth < cards::kMaxInheritanceDepth && id != 0; ++depth) {
        const cards::Card* up = db.find(id);
        if (!up) break;
        const auto own = up->properties.find(cards::kKeyCardType);
        if (own != up->properties.end()) {
            const std::int32_t* held = std::get_if<std::int32_t>(&own->second);
            if (held && *held == value && !up->name.empty()) return text::printable(up->name);
        }
        id = up->parent;
    }
    return "Type " + std::to_string(value);
}

std::string set_label(std::int32_t set) {
    if (set == 0) return {};
    if (const char* name = detail::set_name(set)) return name;
    return "Set " + std::to_string(set);
}

std::vector<CollectionEntry> collection_entries(const session::Archetypes& owned, const cards::CardDb* db) {
    std::vector<CollectionEntry> out;
    out.reserve(owned.size());
    for (const auto& [archetype, instances] : owned) {
        if (instances.empty()) continue;
        CollectionEntry e;
        e.archetype = archetype;
        e.name = text::card_name(db, archetype);
        e.folded = folded(e.name);
        e.count = instances.size();
        for (const auto& [key, tradable] : instances) {
            if (!tradable) ++e.untradable;
        }
        if (db) {
            const cards::Card* card = db->find(archetype);
            e.product = is_product(card);
            if (const cards::Card* rec = record_or_base(*db, archetype)) {
                e.set = rec->set;
                e.number = rec->collector_number;
            }
            if (e.product) {
                e.rarity_text = product_label(card->product);
            } else {
                e.loot = text::is_loot(*db, archetype);
                e.redeemed = text::is_redeemed(*db, archetype);
                e.foil = !e.loot && !e.redeemed && db->foil_info(archetype).foil;
                e.rarity = text::rarity_of(*db, archetype);
                e.rarity_text = rarity_label(e.rarity);
                e.type = type_label(*db, archetype);
            }
            e.text_folded = detail::search_text(detail::card_detail(*db, archetype));
            e.border = e.product ? Border::other : border_for(e.rarity, e.foil);
        } else {
            e.foil = cards::has_foil_digit(archetype);
            e.border = e.foil ? Border::foil : Border::other;
        }
        out.push_back(std::move(e));
    }
    return out;
}

std::vector<std::size_t> select(std::span<const CollectionEntry> entries, const Filter& filter) {
    const std::string needle = folded(search_text(filter.search));
    std::vector<std::size_t> order;
    order.reserve(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (passes(entries[i], filter, needle)) order.push_back(i);
    }
    auto by = [&](auto less) {
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            const CollectionEntry& x = entries[a];
            const CollectionEntry& y = entries[b];
            if (less(x, y)) return true;
            if (less(y, x)) return false;
            return x.archetype < y.archetype;
        });
    };
    switch (filter.sort) {
    case SortOrder::set:
        by([](const CollectionEntry& x, const CollectionEntry& y) {
            // a set and number first; cards without a set (0) after them
            const bool xs = x.set == 0, ys = y.set == 0;
            if (xs != ys) return ys;
            if (x.set != y.set) return x.set < y.set;
            if (x.number != y.number) return x.number < y.number;
            return x.folded < y.folded;
        });
        break;
    case SortOrder::name:
        by([](const CollectionEntry& x, const CollectionEntry& y) { return x.folded < y.folded; });
        break;
    case SortOrder::rarity:
        by([](const CollectionEntry& x, const CollectionEntry& y) {
            const RarityRank rx = rarity_rank(x), ry = rarity_rank(y);
            if (rx != ry) return rx < ry;
            return x.folded < y.folded;
        });
        break;
    case SortOrder::count:
        by([](const CollectionEntry& x, const CollectionEntry& y) {
            if (x.count != y.count) return x.count > y.count;
            return x.folded < y.folded;
        });
        break;
    }
    return order;
}

std::vector<std::int32_t> owned_sets(std::span<const CollectionEntry> entries) {
    std::vector<std::int32_t> sets;
    for (const CollectionEntry& e : entries) {
        if (e.set != 0) sets.push_back(e.set);
    }
    std::sort(sets.begin(), sets.end());
    sets.erase(std::unique(sets.begin(), sets.end()), sets.end());
    return sets;
}

CollectionTotals collection_totals(std::span<const CollectionEntry> entries, std::span<const std::size_t> order) {
    CollectionTotals t;
    t.kinds = entries.size();
    for (const CollectionEntry& e : entries) t.cards += e.count;
    t.shown = order.size();
    return t;
}

std::string totals_text(const CollectionTotals& t, bool narrowed) {
    std::string out = std::to_string(t.kinds) + (t.kinds == 1 ? " kind, " : " kinds, ") + std::to_string(t.cards) +
                      (t.cards == 1 ? " card" : " cards");
    if (narrowed) out += "; " + std::to_string(t.shown) + " shown";
    return out;
}

std::vector<Cell> cells(std::span<const CollectionEntry> entries, std::span<const std::size_t> order,
                        std::size_t offset, std::size_t count, const PictureFor& pictures) {
    std::vector<Cell> out;
    if (offset >= order.size()) return out;
    const std::size_t n = std::min({count, kMaxWindowCells, order.size() - offset});
    out.reserve(n);
    for (std::size_t i = offset; i < offset + n; ++i) {
        const std::size_t at = order[i];
        if (at >= entries.size()) continue;
        const CollectionEntry& e = entries[at];
        Cell c;
        c.index = i;
        c.archetype = e.archetype;
        c.name = e.name;
        c.rarity = e.rarity_text;
        c.count_label = e.count > 1 ? "x" + std::to_string(e.count) : std::string();
        c.tip = cell_tip(e);
        c.border = e.border;
        c.foil = e.foil;
        c.loot = e.loot;
        c.redeemed = e.redeemed;
        c.product = e.product;
        if (pictures) c.picture = pictures(e.archetype);
        out.push_back(std::move(c));
    }
    return out;
}

std::optional<std::size_t> position_of(std::span<const CollectionEntry> entries, std::span<const std::size_t> order,
                                       std::int32_t archetype) {
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (order[i] < entries.size() && entries[order[i]].archetype == archetype) return i;
    }
    return std::nullopt;
}

std::vector<std::string> collection_lines(std::span<const CollectionEntry> entries,
                                          std::span<const std::size_t> order, const Filter& filter,
                                          std::size_t max_lines) {
    std::vector<std::string> out;
    const CollectionTotals t = collection_totals(entries, order);
    std::string head = "Collection: " + totals_text(t, filter.narrows());
    if (!filter.search.empty()) head += " matching \"" + text::printable(filter.search, kMaxSearchBytes) + "\"";
    out.push_back(head);
    if (order.empty()) {
        out.emplace_back(entries.empty() ? "  Your collection is empty." : "  No card matches.");
        return out;
    }
    const std::size_t shown = std::min(order.size(), max_lines);
    for (std::size_t i = 0; i < shown; ++i) {
        const CollectionEntry& e = entries[order[i]];
        std::string line = "  " + (e.count > 1 ? std::to_string(e.count) + "x " : std::string()) + e.name;
        if (!e.rarity_text.empty()) line += " (" + e.rarity_text + ")";
        if (e.loot) line += " [loot]";
        else if (e.redeemed) line += " [redeemed]";
        else if (e.foil) line += " [foil]";
        out.push_back(std::move(line));
    }
    if (shown < order.size()) out.push_back("  ... and " + std::to_string(order.size() - shown) + " more");
    return out;
}

bool CollectionModel::set_filter(Filter next) {
    if (next == filter_) return false;
    filter_ = std::move(next);
    order_dirty_ = true;
    return true;
}

bool CollectionModel::apply(FilterKey key, const FilterValue& value) {
    Filter f = filter_;
    switch (key) {
    case FilterKey::search: f.search = search_text(value.text); break;
    case FilterKey::kind: f.kind = kind_filter_from(value.text).value_or(f.kind); break;
    case FilterKey::rarity: f.rarity = rarity_filter_from(value.text).value_or(f.rarity); break;
    case FilterKey::foil: f.foil_only = value.flag; break;
    case FilterKey::set:
        if (value.number && *value.number >= 0 && *value.number <= std::numeric_limits<std::int32_t>::max())
            f.set = static_cast<std::int32_t>(*value.number);
        break;
    case FilterKey::sort: f.sort = sort_order_from(value.text).value_or(f.sort); break;
    }
    return set_filter(std::move(f));
}

bool CollectionModel::clear_filters() {
    Filter f;
    f.sort = filter_.sort;
    return set_filter(std::move(f));
}

bool CollectionModel::ensure(const session::Archetypes* owned, const cards::CardDb* db) {
    if (!owned) {
        entries_dirty_ = true; // built again once ready
        if (entries_.empty() && order_.empty()) return false;
        entries_.clear();
        order_.clear();
        sets_.clear();
        totals_ = CollectionTotals{};
        ++revision_;
        return true;
    }
    if (entries_dirty_) {
        entries_ = collection_entries(*owned, db);
        sets_ = owned_sets(entries_);
        entries_dirty_ = false;
        order_dirty_ = true;
    }
    if (!order_dirty_) return false;
    order_ = select(entries_, filter_);
    totals_ = collection_totals(entries_, order_);
    order_dirty_ = false;
    ++revision_;
    return true;
}

// --- A card's detail ---

Owned owned_of(const session::Archetypes& owned, std::int32_t archetype) {
    Owned o;
    o.known = true;
    const auto it = owned.find(archetype);
    if (it == owned.end()) return o;
    o.count = it->second.size();
    for (const auto& [key, tradable] : it->second) {
        if (!tradable) ++o.untradable;
    }
    return o;
}

DetailView detail_view(const cards::CardDb* db, std::int32_t archetype, const Owned& owned,
                       const PictureFor& pictures, std::optional<session::Millis> hold_left) {
    DetailView v;
    v.archetype = archetype;
    v.name = text::card_name(db, archetype);
    if (owned.known) {
        v.owned = owned.count == 0 ? std::string("You have none") : "You have " + std::to_string(owned.count);
        if (owned.untradable > 0) v.owned += " (" + std::to_string(owned.untradable) + " not tradable)";
    }
    if (pictures) v.picture = pictures(archetype);
    if (!db) {
        v.foil = cards::has_foil_digit(archetype);
        return v;
    }
    detail::CardDetail d = detail::card_detail(*db, archetype);
    v.found = d.found;
    if (!d.found) return v;
    const cards::Card* card = db->find(archetype);
    v.product = is_product(card);
    v.loot = !v.product && text::is_loot(*db, archetype);
    v.redeemed = !v.product && text::is_redeemed(*db, archetype);
    v.foil = !v.product && !v.loot && !v.redeemed && db->foil_info(archetype).foil;
    if (v.loot || v.redeemed) v.game = redeem::game_label(*db, archetype);
    if (v.loot) {
        const redeem::Verdict verdict = redeem::verdict(*db, archetype);
        const redeem::Copies copies{owned.count, owned.untradable};
        const std::optional<bool> copy = redeem::copy_to_use(copies);
        if (verdict != redeem::Verdict::offer) {
            v.redeem_note = redeem::refusal(verdict, v.game);
        } else if (!owned.known) {
            v.redeem_note = "Connect to the card service to redeem this card.";
        } else if (!copy) {
            v.redeem_note = "You have no copy of this card to redeem.";
        } else if (hold_left) {
            v.redeem_note = redeem::hold_text(*hold_left);
            v.held = true;
        } else {
            v.can_redeem = true;
            v.redeem_tradable = *copy;
            v.redeem_confirm = redeem::confirm_lines(v.name, copies, *copy);
        }
    }
    v.rarity = v.product ? product_label(card->product) : rarity_label(d.rarity);
    v.type_line = std::move(d.type_line);
    v.slot = std::move(d.slot);
    v.card_class = std::move(d.card_class);
    v.alignment = std::move(d.alignment);
    for (const detail::Stat& s : d.stats) {
        std::string value = std::to_string(s.value);
        if (s.kind == detail::StatKind::damage_bonus && s.value > 0) value = "+" + value;
        v.stats.push_back(Fact{detail::label(s.kind), std::move(value)});
    }
    v.keywords = std::move(d.keywords);
    v.rules = std::move(d.rules);
    v.flavor = std::move(d.flavor);
    v.set_line = set_label(d.set);
    if (!v.set_line.empty() && d.collector_number != 0) v.set_line += " #" + std::to_string(d.collector_number);
    return v;
}

namespace {

DetailPlace place_of(std::size_t total, std::int64_t index, std::int32_t expected,
                     const std::function<std::optional<std::int32_t>(std::size_t)>& at) {
    DetailPlace p;
    p.total = total;
    if (index < 0 || static_cast<std::uint64_t>(index) >= total) return p;
    const std::optional<std::int32_t> archetype = at(static_cast<std::size_t>(index));
    if (archetype && (expected == 0 || *archetype == expected)) p.archetype = archetype;
    return p;
}

} // namespace

DetailPlace detail_place(std::span<const CollectionEntry> entries, std::span<const std::size_t> order,
                         std::int64_t index, std::int32_t expected) {
    return place_of(order.size(), index, expected, [&](std::size_t i) -> std::optional<std::int32_t> {
        if (order[i] >= entries.size()) return std::nullopt;
        return entries[order[i]].archetype;
    });
}

DetailPlace detail_place(std::span<const std::int32_t> shown, std::int64_t index, std::int32_t expected) {
    return place_of(shown.size(), index, expected,
                    [&](std::size_t i) -> std::optional<std::int32_t> { return shown[i]; });
}

std::vector<std::string> card_lines(const DetailView& d, std::size_t others, std::size_t max_lines) {
    std::vector<std::string> lines;
    auto add = [&](std::string line) {
        if (lines.size() < max_lines) lines.push_back(text::printable(line, kMaxCardLineBytes));
    };
    std::string head = d.name;
    std::string about = d.rarity;
    if (!d.set_line.empty()) about += (about.empty() ? "" : ", ") + d.set_line;
    if (d.foil) about += about.empty() ? "foil" : ", foil";
    if (d.loot) about += about.empty() ? "loot" : ", loot";
    if (d.redeemed) about += about.empty() ? "redeemed" : ", redeemed";
    if (!about.empty()) head += " (" + about + ")";
    add(head);
    if (!d.game.empty()) add("  Loot for " + d.game + ".");
    if (!d.found) {
        add("  No card data for this card.");
    } else {
        std::string type = d.type_line;
        if (!d.slot.empty()) type += (type.empty() ? "" : " - ") + d.slot;
        for (const std::string* part : {&d.card_class, &d.alignment}) {
            if (!part->empty()) type += (type.empty() ? "" : "; ") + *part;
        }
        if (!type.empty()) add("  " + type);
        std::string numbers;
        for (const Fact& f : d.stats) numbers += (numbers.empty() ? "" : ", ") + f.label + " " + f.value;
        if (!numbers.empty()) add("  " + numbers);
        std::string keywords;
        for (const std::string& k : d.keywords) keywords += (keywords.empty() ? "" : ", ") + k;
        if (!keywords.empty()) add("  Keywords: " + keywords);
        for (const detail::Paragraph& p : d.rules) add("  " + detail::plain_text(p));
        std::string flavor;
        for (const detail::Paragraph& p : d.flavor) flavor += (flavor.empty() ? "" : " ") + detail::plain_text(p);
        if (!flavor.empty()) add("  \"" + flavor + "\"");
    }
    if (!d.owned.empty()) add("  " + d.owned + ".");
    if (!d.redeem_note.empty()) add("  " + d.redeem_note);
    if (others > 0) add("  " + std::to_string(others) + (others == 1 ? " other card matches." : " other cards match."));
    return lines;
}

bool Model::set(View next) {
    if (next == view_) return false;
    view_ = std::move(next);
    ++revision_;
    return true;
}

} // namespace lon::view
