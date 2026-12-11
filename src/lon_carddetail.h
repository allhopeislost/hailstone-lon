#pragma once

// A card made readable: its numbers, type line, keywords, rules text and flavor text, from the card records
// (lon_carddata.h). Pure: no host, file or network access, so all of it is unit tested.
//
// Every rule below was checked against the game's library (LegendsOfNorrath.dll, addresses in the comments) and
// against the player's real files: the rules text of all 5798 cards that have one (5079 their own, 719 loot cards
// their parent's), and the flavor text of all 4087, decode to paragraphs without a tag or marker left over
// (docs/development.md "The card detail" lists the few texts the game itself shows with odd characters).
//
// --- Where the text comes from ---
// The rules text is a string property of the card itself (630); there are no message IDs or placeholders in it
// (`#title#` and the like belong to the game's action log, Action::vf14 0x10019080, not to a card face). The flavor
// text is property 643. The card's actions (566, 567) are rule records and carry no text: the text is written by hand
// beside them.
//
// --- How the game turns property 630 into the text on the card ---
// 1. When a card record is read, the glossary links are taken out: every `<link target="msg:N">` (N digits, letter
//    case as written) and every `</link>` (0x10214de0). A link written with doubled quotes is left there and later
//    rendered as an unknown tag, which shows nothing; so every tag ends up invisible except those below.
// 2. The card text translator (EQCardTranslator::vf13, 0x1022f880, and 0x103b81c0 before it) replaces " >> " with an
//    arrow picture, each new line with a line break, and these markers, letter case as written, with pictures:
//    [MAIN] [ATT] [DEF] [Good] [Evil]. ("[Main]", on one card, is not a marker: it stays as text.)
// 3. When the card has keywords (property 2), the translator puts them in front, in bold, in the property's order,
//    joined by ", ", each once; a keyword without a name in the game's keyword table (0x10302fb0, the map read by
//    0x103081b0) is left out. The Legend keyword (70407) goes last, followed by ": " and the card's subtitle
//    (property 5) when it has one. Then a line break.
// 4. Qt draws the result as rich text: <b> is bold, <br> and <p> break the line, other tags draw nothing, runs of white
//    space draw as one space, and &lt; &gt; &amp; &quot; &nbsp; are characters.
// 5. The flavor text goes through the same translator and is drawn in italics (<i>, 0x103b73d0, 0x10228c60).
// Here: steps 1, 2 and 4 make paragraphs of spans (plain, bold, a marker); step 3 makes the keyword list.
//
// --- The type line (EQCardSprite::vf36 0x1022bc80 key 78044, and vf30 0x1022dab0) ---
// The card type's name, then the card's traits (71163) joined by ", " without Light (70010) and Shadow (70011) and
// without the ones the game has no name for; the item slot (71164) is drawn apart: "Two-Hand" when the slots hold
// both Primary (70001) and Secondary (70002), else the slots' names joined by ", ".
//
// --- The numbers (the deck builder's filter, 0x1025fd60, pairs each name with its key) ---
// Cost 576, Attack 71165, Dmg Bonus 71166, Defense 71168, Health 71167, Level 71176. (Action::vf14 0x10019080 reads
// attack, defense and damage bonus from the same keys.) The card face asks "has it" (EQCardSprite::vf19 0x103acfc0:
// an int that is not 0) before it draws a number's icon, so attack, defense, damage bonus, health and level are given
// only when not 0. The cost is given whenever the card or its type holds property 576 (the Item, Ability, Unit and
// Tactic types hold it, 0 by default; Avatar and Quest do not), so a tactic that costs 0 says so.
//
// --- Names ---
// The game's own names for keywords, traits, item slots, classes and card types (the tables 0x10302fb0 fills, read
// by 0x103081b0, 0x10308460, 0x10308530, 0x10308350, 0x10308280) and for the sets (the deck builder's set filter,
// 0x1025d680, property 73). Only the short names a player sees are used.
//
// UNCONFIRMED (not shown in the window; /lon debug card shows the raw values): 71234 (a second class, by a third
// party's notes), 71169 (the artist, by name from a table in the game's library), 1221 (the loot card's item: a
// catalogue number the server maps), and the 27 keywords without a name (on 143 cards; the game shows none of them
// either). The loot card's game (1220) is lon_redeem.h's.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "lon_carddata.h"

namespace lon::detail {

// --- Property keys ---
inline constexpr std::int32_t kKeyKeywords = 2;        // a list of keyword IDs
inline constexpr std::int32_t kKeySubtitle = 5;        // a string: the Legend keyword's title
inline constexpr std::int32_t kKeyCost = 576;          // 0x240
inline constexpr std::int32_t kKeyRulesText = 630;     // 0x276
inline constexpr std::int32_t kKeyFlavorText = 643;    // 0x283
inline constexpr std::int32_t kKeyTraits = 71163;      // 0x115fb, a list of trait IDs
inline constexpr std::int32_t kKeySlots = 71164;       // 0x115fc, a list of slot IDs
inline constexpr std::int32_t kKeyAttack = 71165;      // 0x115fd
inline constexpr std::int32_t kKeyDamageBonus = 71166; // 0x115fe
inline constexpr std::int32_t kKeyHealth = 71167;      // 0x115ff
inline constexpr std::int32_t kKeyDefense = 71168;     // 0x11600
inline constexpr std::int32_t kKeyLevel = 71176;       // 0x11608
inline constexpr std::int32_t kKeyClass = 71177;       // 0x11609

inline constexpr std::int32_t kKeywordLegend = 70407; // 0x11307
inline constexpr std::int32_t kTraitLight = 70010;    // 0x1117a
inline constexpr std::int32_t kTraitShadow = 70011;   // 0x1117b
inline constexpr std::int32_t kSlotPrimary = 70001;   // 0x11171
inline constexpr std::int32_t kSlotSecondary = 70002; // 0x11172

// --- Names (nullptr when the game has none) ---
const char* keyword_name(std::int32_t id);
const char* trait_name(std::int32_t id);
const char* slot_name(std::int32_t id);
const char* class_name(std::int32_t id);
const char* card_type_name(std::int32_t id);
const char* set_name(std::int32_t set);

// --- Text ---
// plain: text; bold: <b> in the text; marker: one of the game's pictures, as its marker ("[ATT]", ">>").
enum class SpanKind { plain, bold, marker };
const char* to_string(SpanKind kind); // "plain", "bold", "marker"

struct Span {
    SpanKind kind = SpanKind::plain;
    std::string text; // printable (lon_text.h), no line breaks
    bool operator==(const Span&) const = default;
};
struct Paragraph {
    std::vector<Span> spans; // never empty
    bool operator==(const Paragraph&) const = default;
};

// Our caps: the longest real text is 385 bytes and has 4 paragraphs.
inline constexpr std::size_t kMaxTextBytes = 4096;  // longer text is cut (at a character's start) before decoding
inline constexpr std::size_t kMaxParagraphs = 32;   // more are dropped
inline constexpr std::size_t kMaxSpans = 256;       // spans in one text; the rest of the text is dropped
inline constexpr std::size_t kMaxTagBytes = 256;    // a "<" with no ">" within this many bytes is text
inline constexpr std::string_view kArrowMarker = ">>";

// A text as the game draws it (steps 1, 2 and 4 above): paragraphs of spans, empty ones dropped, white space folded.
std::vector<Paragraph> decode_text(std::string_view raw);
// A paragraph as one line of plain text.
std::string plain_text(const Paragraph& paragraph);

// --- Numbers ---
enum class StatKind { cost, attack, defense, damage_bonus, health, level };
const char* label(StatKind kind); // "Cost", "Attack", "Defense", "Damage bonus", "Health", "Level"
struct Stat {
    StatKind kind = StatKind::cost;
    std::int32_t value = 0;
    bool operator==(const Stat&) const = default;
};

// --- A card ---
// Our caps for the type line and the slot (a real card has at most 4 traits and 2 slots; each is named once, so a
// list of any length gives at most these).
inline constexpr std::size_t kMaxTraits = 8;
inline constexpr std::size_t kMaxSlots = 4;
inline constexpr std::size_t kMaxLineBytes = 160; // the type line and the slot, cut at a character's start

struct CardDetail {
    std::int32_t archetype = 0;
    std::int32_t record = 0; // the record read: the archetype's own, or a foil printing's base card's
    bool found = false;      // a record was there; nothing else is set otherwise
    std::string name;        // printable
    std::string type;        // the card type's name ("" for none, "Type <n>" for one the game does not name)
    std::string type_line;   // the type and the traits: "Unit, Orc, Undead"
    std::string slot;        // "Two-Hand", "Chest", ""
    std::string card_class;  // "Fighter" ... "Generic"; "" for none
    std::string alignment;   // "Light", "Shadow" or ""
    std::vector<std::string> keywords; // in the game's order; the Legend keyword last ("Legend: <subtitle>")
    std::vector<Stat> stats;           // in the order of StatKind
    std::vector<Paragraph> rules;
    std::vector<Paragraph> flavor;
    std::int32_t set = 0;
    std::string set_name;              // "" when the game names no such set
    std::int32_t collector_number = 0;
    std::int32_t rarity = 0;
    bool operator==(const CardDetail&) const = default;
};
CardDetail card_detail(const cards::CardDb& db, std::int32_t archetype);

// The keywords and the rules text in lower case (ASCII letters), for a search; "" for a card without either.
std::string search_text(const CardDetail& detail);

// --- /lon card <name or number> ---
// A number is an archetype ID (one with a record, or a foil printing of one). Otherwise the name, any letter case:
// an exact name first, then a name that starts with the text, then one that holds it; among equals, a card with a
// rarity before one without (the type records), then the lower ID. `others`: how many other cards matched at all.
struct Match {
    std::optional<std::int32_t> archetype;
    std::size_t others = 0;
};
inline constexpr std::size_t kMaxQueryBytes = 64;
Match find_card(const cards::CardDb& db, std::string_view query);

// --- /lon debug card <number> ---
// A head line, then the record's own properties, one a line ("Property 576: 3"), sorted by key, at most `max_lines`
// of them (then "... and N more"; no line is made for the rest), each value cut to a chat line; lists show their
// first kMaxDebugListItems. Then the parent. Empty when there is no record.
inline constexpr std::size_t kMaxDebugListItems = 16;
inline constexpr std::size_t kMaxDebugProperties = 64; // a real card has at most 26 of its own
std::vector<std::string> property_lines(const cards::CardDb& db, std::int32_t archetype,
                                        std::size_t max_lines = kMaxDebugProperties);

} // namespace lon::detail
