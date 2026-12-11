#include "lon_carddetail.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <limits>
#include <system_error>
#include <tuple>
#include <unordered_set>
#include <utility>

#include "lon_text.h"

namespace lon::detail {

namespace {

struct Named {
    std::int32_t id;
    const char* name;
};

// The game's keyword names (0x10302fb0 fills the map 0x103081b0 reads).
constexpr std::array<Named, 43> kKeywords{{
    {70403, "Frenzy"}, {70404, "Guardian"}, {70405, "Hidden"}, {70406, "Protector"}, {70407, "Legend"},
    {70408, "Aim"}, {70409, "Ambush"}, {70410, "Block"}, {70411, "Cautious"}, {70412, "Intercept"},
    {70413, "Quick"}, {70414, "Sticky"}, {70416, "Strike"}, {70417, "Completed"},
    {70418, "Take Tactics Back Into Hand"}, {70441, "Overwhelm"}, {70442, "Sentinel"}, {70443, "Reinforce"},
    {70449, "Invulnerable"}, {70457, "Raid Boss"}, {70473, "Vigilant"}, {70474, "Restore"}, {70482, "Charge 1"},
    {70483, "Charge 2"}, {70484, "Charge 3"}, {70485, "Bulwark"}, {70486, "Spectral"}, {70487, "Hosted Raid Boss"},
    {70497, "Lookout"}, {70508, "Durable"}, {70529, "Attuned"}, {70544, "Chaotic Infusion"}, {70555, "Immobile"},
    {70578, "First Chance"}, {70579, "Charge 4"}, {70581, "Stealth"}, {70621, "Conquest"}, {70630, "Tithe"},
    {70848, "Adventurer"}, {71044, "Advance"}, {71045, "Blockade"}, {71046, "Flanking"}, {71146, "Crossfire"},
}};

// Traits (the map 0x10308460 reads).
constexpr std::array<Named, 74> kTraits{{
    {70001, "Orc"}, {70002, "Gnoll"}, {70003, "Dwarf"}, {70004, "Barbarian"}, {70005, "Animal"}, {70006, "Pet"},
    {70007, "Weapon"}, {70008, "Armor"}, {70009, "Shield"}, {70010, "Light"}, {70011, "Shadow"}, {70012, "Reward"},
    {70013, "Unarmed"}, {70014, "Fire"}, {70015, "Undead"}, {70016, "Maiden"}, {70017, "Elf"}, {70018, "Cold"},
    {70019, "Giant"}, {70020, "Dragon"}, {70021, "Knight"}, {70022, "Earth"}, {70023, "Air"}, {70024, "Archery"},
    {70025, "Stealth"}, {70026, "Human"}, {70027, "Iksar"}, {70028, "Gnome"}, {70031, "Ogre"}, {70032, "Nature"},
    {70033, "Froglok"}, {70034, "Goblin"}, {70035, "Ooze"}, {70036, "Plant"}, {70037, "Construct"}, {70038, "God"},
    {70040, "Sebilite"}, {70041, "Burynai"}, {70042, "Troll"}, {70043, "Halfling"}, {70044, "Sarnak"},
    {70045, "Erudite"}, {70046, "Song"}, {70047, "Fae"}, {70048, "Insect"}, {70065, "Half-Elf"}, {70069, "Arasai"},
    {70070, "Minion"}, {70090, "Elemental"}, {70091, "Dryad"}, {70092, "Owlbear"}, {70093, "Drakkin"},
    {70095, "Champion"}, {70102, "Aviak"}, {70103, "Vultak"}, {70104, "Kerra"}, {70105, "Voidman"},
    {70106, "Ratonga"}, {70109, "Shissar"}, {70115, "Amygdalan"}, {70116, "Mermaid"}, {70117, "Centaur"},
    {70118, "Bixie"}, {70119, "Minotaur"}, {70120, "Bugbear"}, {70125, "Drakota"}, {70126, "Vah Shir"},
    {70129, "Huvul"}, {70130, "Vitrik"}, {70131, "Warder"}, {70132, "Seal"}, {70133, "Droag"}, {70134, "Drachnid"},
    {70135, "Skorpikis"},
}};

// Item slots (the map 0x10308530 reads).
constexpr std::array<Named, 21> kSlots{{
    {70001, "Primary"}, {70002, "Secondary"}, {70003, "Ranged"}, {70004, "Head"}, {70005, "Back"}, {70006, "Feet"},
    {70007, "Hands"}, {70008, "Waist"}, {70009, "Chest"}, {70010, "Stance"}, {70011, "Wrist"}, {70012, "Legs"},
    {70013, "Charm"}, {70014, "Ear"}, {70015, "Neck"}, {70016, "Finger"}, {70017, "Mount"}, {70018, "Warder"},
    {70027, "God"}, {70028, "Two-Hand"}, {70030, "Holding"},
}};

// Classes (the map 0x10308350 reads; EQCardTranslator::vf11 0x1022f0c0 gives it for property 71177).
constexpr std::array<Named, 5> kClasses{{
    {70001, "Fighter"}, {70002, "Generic"}, {70003, "Mage"}, {70004, "Priest"}, {70005, "Scout"},
}};

// Card types (the map 0x10308280 reads; vf11 gives it for property 28).
constexpr std::array<Named, 7> kCardTypes{{
    {70061, "Item"}, {70062, "Ability"}, {70063, "Quest"}, {70064, "Unit"}, {70065, "Tactic"}, {70066, "Avatar"},
    {70067, "Marker"},
}};

// Sets: the deck builder's set filter (0x1025d680) pairs each name with the value of property 73.
constexpr std::array<Named, 15> kSets{{
    {1, "Oathbound"}, {2, "Forsworn"}, {3, "Inquisitor"}, {4, "Oathbreaker"}, {5, "Ethernauts"},
    {6, "Against the Void"}, {7, "Storm Break"}, {8, "Travelers"}, {9, "Vengeful Gods"},
    {10, "Doom of the Ancient Ones"}, {11, "Dragonbrood - The Anarchs"}, {12, "Legacies"},
    {13, "Priestess of the Anarchs"}, {14, "Fall of the Estarim"}, {15, "Debt of the Ratonga"},
}};

template <std::size_t N> const char* find_name(const std::array<Named, N>& table, std::int32_t id) {
    for (const Named& n : table) {
        if (n.id == id) return n.name;
    }
    return nullptr;
}

// The markers the translator replaces with pictures, letter case as written (EQCardTranslator::vf13 0x1022f880).
constexpr std::array<std::string_view, 5> kMarkers{"[MAIN]", "[ATT]", "[DEF]", "[Good]", "[Evil]"};
// " >> " becomes an arrow picture with its spaces kept (0x103b81c0).
constexpr std::string_view kArrowWithSpaces = " >> ";

struct Entity {
    std::string_view name; // between '&' and ';'
    char value;
};
constexpr std::array<Entity, 5> kEntities{{{"lt", '<'}, {"gt", '>'}, {"amp", '&'}, {"quot", '"'}, {"nbsp", ' '}}};
constexpr std::size_t kMaxEntityBytes = 6; // the longest name ("nbsp", 4) and its ';', with one byte to spare

// The slot line of an item that takes both hands (0x1022f0c0, 0x1022dab0 write this word, not a slot's name).
constexpr const char* kTwoHand = "Two-Hand";

constexpr unsigned char kUtf8ContinuationMask = 0xc0;
constexpr unsigned char kUtf8Continuation = 0x80;
constexpr std::size_t kMaxIdDigits = 10;
constexpr std::size_t kSubtitleBytes = 160;

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string folded(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = lower(c);
    return out;
}

// The text cut to `max` bytes at a character's start.
std::string_view cut_utf8(std::string_view text, std::size_t max) {
    if (text.size() <= max) return text;
    std::size_t length = max;
    while (length > 0 && (static_cast<unsigned char>(text[length]) & kUtf8ContinuationMask) == kUtf8Continuation)
        --length;
    return text.substr(0, length);
}

// Builds paragraphs of spans, folding white space as rich text does.
class Builder {
public:
    std::vector<Paragraph> take() {
        end_paragraph();
        return std::move(paragraphs_);
    }
    bool full() const { return spans_ >= kMaxSpans || paragraphs_.size() >= kMaxParagraphs; }

    void set_bold(bool bold) { bold_ = bold; }
    void space() { pending_space_ = true; }
    // A character that does not fold (an entity's).
    void put(char c) {
        flush_space();
        add(text_kind(), std::string(1, c));
    }
    void text(std::string_view chars) {
        for (const char c : chars) {
            if (is_space(c)) space();
            else put(c);
        }
    }
    void marker(std::string_view marker) {
        flush_space();
        add(SpanKind::marker, std::string(marker));
        last_marker_ = true; // a marker is a span of its own, never merged with the next one
    }
    void end_paragraph() {
        pending_space_ = false;
        last_marker_ = false;
        while (!current_.spans.empty()) {
            Span& last = current_.spans.back();
            if (last.kind != SpanKind::marker) {
                while (!last.text.empty() && last.text.back() == ' ') last.text.pop_back();
            }
            if (!last.text.empty()) break;
            current_.spans.pop_back();
        }
        if (!current_.spans.empty() && paragraphs_.size() < kMaxParagraphs) {
            for (Span& span : current_.spans) span.text = text::printable(span.text, kMaxTextBytes);
            paragraphs_.push_back(std::move(current_));
        }
        current_ = Paragraph{};
    }

private:
    SpanKind text_kind() const { return bold_ ? SpanKind::bold : SpanKind::plain; }
    // A folded space goes at the end of the text before it (not at a paragraph's start), so that a bold word does
    // not take the space in front of it.
    void flush_space() {
        if (pending_space_ && !current_.spans.empty()) {
            Span& last = current_.spans.back();
            if (last.kind != SpanKind::marker) last.text += ' ';
            else add(SpanKind::plain, " ");
        }
        pending_space_ = false;
    }
    void add(SpanKind kind, std::string text) {
        if (!current_.spans.empty() && current_.spans.back().kind == kind && !last_marker_) {
            current_.spans.back().text += text;
            return;
        }
        if (spans_ >= kMaxSpans) return;
        ++spans_;
        last_marker_ = false;
        current_.spans.push_back(Span{kind, std::move(text)});
    }

    std::vector<Paragraph> paragraphs_;
    Paragraph current_;
    std::size_t spans_ = 0;
    bool bold_ = false;
    bool pending_space_ = false;
    bool last_marker_ = false;
};

// The tag's name in lower case, without a leading '/' ("b", "br", "p", "link").
std::string tag_name(std::string_view tag, bool& closing) {
    closing = !tag.empty() && tag.front() == '/';
    if (closing) tag.remove_prefix(1);
    std::string name;
    for (const char c : tag) {
        const char l = lower(c);
        if (l < 'a' || l > 'z') break;
        name += l;
    }
    return name;
}

const std::vector<std::int32_t>* int_list(const cards::CardDb& db, std::int32_t id, std::int32_t key) {
    const cards::Value* value = db.property(id, key);
    return value ? std::get_if<std::vector<std::int32_t>>(value) : nullptr;
}

std::string join(const std::vector<std::string>& parts, std::string_view separator) {
    std::string out;
    for (const std::string& part : parts) {
        if (!out.empty()) out += separator;
        out += part;
    }
    return out;
}

std::string value_text(const cards::Value& value) {
    if (const bool* b = std::get_if<bool>(&value)) return *b ? "true" : "false";
    if (const std::int32_t* i = std::get_if<std::int32_t>(&value)) return std::to_string(*i);
    if (const std::string* s = std::get_if<std::string>(&value)) return "\"" + text::printable(*s) + "\"";
    auto list = [](const auto& items, auto&& show) {
        std::string out = "[";
        const std::size_t n = std::min(items.size(), kMaxDebugListItems);
        for (std::size_t i = 0; i < n; ++i) {
            if (i > 0) out += ", ";
            out += show(items[i]);
        }
        if (n < items.size()) out += ", ... (" + std::to_string(items.size()) + " in all)";
        return out + "]";
    };
    if (const auto* ints = std::get_if<std::vector<std::int32_t>>(&value))
        return list(*ints, [](std::int32_t i) { return std::to_string(i); });
    if (const auto* strings = std::get_if<std::vector<std::string>>(&value))
        return list(*strings, [](const std::string& s) { return "\"" + text::printable(s) + "\""; });
    return "(value type " + std::to_string(std::get<cards::SkippedValue>(value).type) + ", not kept)";
}

const cards::Card* record_of(const cards::CardDb& db, std::int32_t archetype) {
    if (const cards::Card* card = db.find(archetype)) return card;
    if (const std::optional<std::int32_t> base = db.foil_info(archetype).base) return db.find(*base);
    return nullptr;
}

std::optional<std::int32_t> parse_id(std::string_view text) {
    if (text.empty() || text.size() > kMaxIdDigits) return std::nullopt;
    for (const char c : text) {
        if (c < '0' || c > '9') return std::nullopt;
    }
    std::int64_t value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc() || end != text.data() + text.size() || value > std::numeric_limits<std::int32_t>::max())
        return std::nullopt;
    return static_cast<std::int32_t>(value);
}

} // namespace

const char* keyword_name(std::int32_t id) { return find_name(kKeywords, id); }
const char* trait_name(std::int32_t id) { return find_name(kTraits, id); }
const char* slot_name(std::int32_t id) { return find_name(kSlots, id); }
const char* class_name(std::int32_t id) { return find_name(kClasses, id); }
const char* card_type_name(std::int32_t id) { return find_name(kCardTypes, id); }
const char* set_name(std::int32_t set) { return find_name(kSets, set); }

const char* to_string(SpanKind kind) {
    switch (kind) {
    case SpanKind::bold: return "bold";
    case SpanKind::marker: return "marker";
    case SpanKind::plain: break;
    }
    return "plain";
}

std::vector<Paragraph> decode_text(std::string_view raw) {
    raw = cut_utf8(raw, kMaxTextBytes);
    Builder out;
    std::size_t i = 0;
    while (i < raw.size() && !out.full()) {
        const std::string_view rest = raw.substr(i);
        const char c = raw[i];
        if (c == '\n') {
            out.end_paragraph();
            ++i;
            continue;
        }
        if (c == '<') {
            const std::size_t close = rest.substr(0, kMaxTagBytes).find('>');
            if (close != std::string_view::npos) {
                bool closing = false;
                const std::string name = tag_name(rest.substr(1, close - 1), closing);
                if (name == "b") out.set_bold(!closing);
                else if (name == "br" || name == "p") out.end_paragraph();
                // every other tag (the links the game strips, html, head, body, meta, font) draws nothing
                i += close + 1;
                continue;
            }
        }
        if (c == '&') {
            const std::size_t semi = rest.substr(0, kMaxEntityBytes + 1).find(';');
            bool done = false;
            if (semi != std::string_view::npos) {
                const std::string_view name = rest.substr(1, semi - 1);
                for (const Entity& e : kEntities) {
                    if (e.name != name) continue;
                    out.put(e.value);
                    i += semi + 1;
                    done = true;
                    break;
                }
            }
            if (done) continue;
        }
        if (c == '[') {
            bool done = false;
            for (const std::string_view marker : kMarkers) {
                if (rest.substr(0, marker.size()) != marker) continue;
                out.marker(marker);
                i += marker.size();
                done = true;
                break;
            }
            if (done) continue;
        }
        if (c == ' ' && rest.substr(0, kArrowWithSpaces.size()) == kArrowWithSpaces) {
            out.space();
            out.marker(kArrowMarker);
            out.space();
            i += kArrowWithSpaces.size();
            continue;
        }
        out.text(rest.substr(0, 1));
        ++i;
    }
    return out.take();
}

std::string plain_text(const Paragraph& paragraph) {
    std::string out;
    for (const Span& span : paragraph.spans) out += span.text;
    return out;
}

const char* label(StatKind kind) {
    switch (kind) {
    case StatKind::attack: return "Attack";
    case StatKind::defense: return "Defense";
    case StatKind::damage_bonus: return "Damage bonus";
    case StatKind::health: return "Health";
    case StatKind::level: return "Level";
    case StatKind::cost: break;
    }
    return "Cost";
}

CardDetail card_detail(const cards::CardDb& db, std::int32_t archetype) {
    CardDetail d;
    d.archetype = archetype;
    const cards::Card* rec = record_of(db, archetype);
    if (!rec) return d;
    const std::int32_t id = rec->id;
    d.record = id;
    d.found = true;
    d.name = text::printable(rec->name);
    if (rec->card_type != 0) {
        const char* type = card_type_name(rec->card_type);
        d.type = type ? type : "Type " + std::to_string(rec->card_type);
    }

    // The type line and the alignment (from the traits).
    // (each trait and slot once, at most kMaxTraits / kMaxSlots names, the line cut to kMaxLineBytes: a damaged file
    // may hold a list of any length)
    std::vector<std::string> line;
    if (!d.type.empty()) line.push_back(d.type);
    if (const std::vector<std::int32_t>* traits = int_list(db, id, kKeyTraits)) {
        std::unordered_set<std::int32_t> seen;
        std::size_t named = 0; // traits on the line (the type, when there is one, is not counted)
        for (const std::int32_t t : *traits) {
            if (t == kTraitLight || t == kTraitShadow) {
                if (d.alignment.empty()) d.alignment = trait_name(t);
                continue; // (the alignment may come after the cap is reached)
            }
            if (named >= kMaxTraits || !seen.insert(t).second) continue;
            if (const char* name = trait_name(t)) {
                line.emplace_back(name);
                ++named;
            }
        }
    }
    d.type_line = std::string(cut_utf8(join(line, ", "), kMaxLineBytes));

    if (const std::vector<std::int32_t>* slots = int_list(db, id, kKeySlots)) {
        const bool primary = std::find(slots->begin(), slots->end(), kSlotPrimary) != slots->end();
        const bool secondary = std::find(slots->begin(), slots->end(), kSlotSecondary) != slots->end();
        if (primary && secondary) {
            d.slot = kTwoHand;
        } else {
            std::vector<std::string> names;
            std::unordered_set<std::int32_t> seen;
            for (const std::int32_t s : *slots) {
                if (names.size() >= kMaxSlots) break;
                if (!seen.insert(s).second) continue;
                if (const char* name = slot_name(s)) names.emplace_back(name);
            }
            d.slot = std::string(cut_utf8(join(names, ", "), kMaxLineBytes));
        }
    }
    if (const char* name = class_name(db.int_property(id, kKeyClass).value_or(0))) d.card_class = name;

    // Keywords: each once, in order, named ones only; Legend last with the subtitle.
    if (const std::vector<std::int32_t>* keywords = int_list(db, id, kKeyKeywords)) {
        std::unordered_set<std::int32_t> seen;
        bool legend = false;
        for (const std::int32_t k : *keywords) {
            if (k == kKeywordLegend) {
                legend = true;
                continue;
            }
            if (!seen.insert(k).second) continue;
            if (const char* name = keyword_name(k)) d.keywords.emplace_back(name);
        }
        if (legend) {
            std::string legend_text = keyword_name(kKeywordLegend);
            const std::string subtitle = text::printable(db.string_property(id, kKeySubtitle).value_or(""),
                                                         kSubtitleBytes);
            if (!subtitle.empty()) legend_text += ": " + subtitle;
            d.keywords.push_back(std::move(legend_text));
        }
    }

    if (const std::optional<std::int32_t> cost = db.int_property(id, kKeyCost)) d.stats.push_back({StatKind::cost, *cost});
    const std::array<std::pair<StatKind, std::int32_t>, 5> shown{{{StatKind::attack, kKeyAttack},
                                                                  {StatKind::defense, kKeyDefense},
                                                                  {StatKind::damage_bonus, kKeyDamageBonus},
                                                                  {StatKind::health, kKeyHealth},
                                                                  {StatKind::level, kKeyLevel}}};
    for (const auto& [kind, key] : shown) {
        const std::int32_t value = db.int_property(id, key).value_or(0);
        if (value != 0) d.stats.push_back({kind, value});
    }

    if (const std::optional<std::string> rules = db.string_property(id, kKeyRulesText)) d.rules = decode_text(*rules);
    if (const std::optional<std::string> flavor = db.string_property(id, kKeyFlavorText))
        d.flavor = decode_text(*flavor);

    d.set = rec->set;
    if (const char* name = set_name(rec->set)) d.set_name = name;
    d.collector_number = rec->collector_number;
    d.rarity = rec->rarity;
    return d;
}

std::string search_text(const CardDetail& detail) {
    std::string out = folded(join(detail.keywords, "\n"));
    for (const Paragraph& p : detail.rules) {
        if (!out.empty()) out += '\n';
        out += folded(plain_text(p));
    }
    return out;
}

Match find_card(const cards::CardDb& db, std::string_view query) {
    Match m;
    const std::string_view trimmed = [&] {
        std::string_view q = cut_utf8(query, kMaxQueryBytes);
        while (!q.empty() && is_space(q.front())) q.remove_prefix(1);
        while (!q.empty() && is_space(q.back())) q.remove_suffix(1);
        return q;
    }();
    if (trimmed.empty()) return m;
    if (const std::optional<std::int32_t> id = parse_id(trimmed); id && record_of(db, *id)) {
        m.archetype = *id;
        return m;
    }
    const std::string needle = folded(trimmed);
    // (quality: 0 exact, 1 starts with, 2 holds; then 0 with a rarity, 1 without; then the ID)
    std::optional<std::tuple<int, int, std::int32_t>> best;
    std::size_t matches = 0;
    for (const auto& [id, card] : db.cards()) {
        if (card.name.empty()) continue;
        const std::string name = folded(card.name);
        const std::size_t at = name.find(needle);
        if (at == std::string::npos) continue;
        ++matches;
        const int quality = name == needle ? 0 : (at == 0 ? 1 : 2);
        const std::tuple<int, int, std::int32_t> rank{quality, card.rarity != 0 ? 0 : 1, id};
        if (!best || rank < *best) best = rank;
    }
    if (best) {
        m.archetype = std::get<2>(*best);
        m.others = matches - 1;
    }
    return m;
}

std::vector<std::string> property_lines(const cards::CardDb& db, std::int32_t archetype, std::size_t max_lines) {
    std::vector<std::string> out;
    const cards::Card* rec = record_of(db, archetype);
    if (!rec) return out;
    std::string head = "Archetype " + std::to_string(archetype);
    if (rec->id != archetype) head += " (a foil printing; record " + std::to_string(rec->id) + ")";
    out.push_back(head + ": " + std::to_string(rec->properties.size()) + " properties of its own");
    std::size_t shown = 0;
    for (const auto& [key, value] : rec->properties) {
        if (shown == max_lines) break;
        out.push_back(text::printable("Property " + std::to_string(key) + ": " + value_text(value)));
        ++shown;
    }
    if (shown < rec->properties.size())
        out.push_back("... and " + std::to_string(rec->properties.size() - shown) + " more");
    out.push_back("Parent: " + std::to_string(rec->parent));
    return out;
}

} // namespace lon::detail
