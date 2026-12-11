// A card made readable (lon_carddetail.h): the text decoder, the names, the numbers, the type line, the keywords, the
// search and /lon card's match, and the player's real card data when LON_CLIENT_DIR names the card game's folder.
// Real card text is never written here: the real-data test checks structure and numbers only.
#include <doctest/doctest.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "lon_carddetail.h"

using namespace lon;
using namespace lon::detail;

namespace {

constexpr std::int32_t kUnitType = 100004294;
constexpr std::int32_t kUnitValue = 70064;
constexpr std::int32_t kItemType = 100004291;
constexpr std::int32_t kItemValue = 70061;
constexpr std::int32_t kQuestType = 100004293;
constexpr std::int32_t kQuestValue = 70063;
constexpr std::int32_t kUncommon = 70036;
constexpr std::int32_t kWolf = 4001;
constexpr std::int32_t kSword = 4002;
constexpr std::int32_t kQuest = 4003;
constexpr std::int32_t kLegend = 4004;
constexpr std::int32_t kStrange = 4005;
constexpr std::int32_t kOrc = 70001;
constexpr std::int32_t kAnimal = 70005;
constexpr std::int32_t kUnnamedTrait = 71046;
constexpr std::int32_t kChest = 70009;
constexpr std::int32_t kFrenzy = 70403;
constexpr std::int32_t kGuardian = 70404;
constexpr std::int32_t kUnnamedKeyword = 70460;
constexpr std::int32_t kFighter = 70001;

Span plain(std::string text) { return Span{SpanKind::plain, std::move(text)}; }
Span bold(std::string text) { return Span{SpanKind::bold, std::move(text)}; }
Span marker(std::string text) { return Span{SpanKind::marker, std::move(text)}; }

cards::CardRecord record(std::int32_t id, const std::string& name, std::int32_t parent) {
    cards::CardRecord r;
    r.id = id;
    r.has_properties = true;
    r.properties[cards::kKeyName] = name;
    if (parent != 0) r.properties[cards::kKeyParent] = parent;
    return r;
}

cards::CardDb make_db() {
    cards::CardDb db;
    // The type records hold their defaults, as in the real file: the Unit and the Item type 0 for the numbers.
    cards::CardRecord unit = record(kUnitType, "Unit", 0);
    unit.properties[cards::kKeyCardType] = kUnitValue;
    for (std::int32_t key : {kKeyCost, kKeyAttack, kKeyDefense, kKeyDamageBonus, kKeyHealth}) unit.properties[key] = 0;
    db.add(unit);
    cards::CardRecord item = record(kItemType, "Item", 0);
    item.properties[cards::kKeyCardType] = kItemValue;
    item.properties[kKeyCost] = 0;
    db.add(item);
    cards::CardRecord quest = record(kQuestType, "Quest", 0);
    quest.properties[cards::kKeyCardType] = kQuestValue;
    quest.properties[kKeyLevel] = 0;
    db.add(quest);

    cards::CardRecord wolf = record(kWolf, "Gray Wolf", kUnitType);
    wolf.properties[cards::kKeyCardType] = kUnitValue;
    wolf.properties[cards::kKeySet] = 2;
    wolf.properties[cards::kKeyCollectorNumber] = 183;
    wolf.properties[cards::kKeyRarity] = kUncommon;
    wolf.properties[kKeyCost] = 1;
    wolf.properties[kKeyAttack] = 2;
    wolf.properties[kKeyDefense] = 1;
    wolf.properties[kKeyHealth] = 1;
    wolf.properties[kKeyDamageBonus] = 0; // not shown: the face draws a number only when it is not 0
    wolf.properties[kKeyClass] = kFighter;
    wolf.properties[kKeyTraits] = std::vector<std::int32_t>{kTraitShadow, kOrc, kUnnamedTrait, kAnimal};
    wolf.properties[kKeyKeywords] = std::vector<std::int32_t>{kGuardian, kUnnamedKeyword, kFrenzy, kGuardian};
    wolf.properties[kKeyRulesText] = std::string("[ATT] Exert it >> <b>Hit</b> it.\nAgain.");
    wolf.properties[kKeyFlavorText] = std::string("Grr.<br>Grr!");
    db.add(wolf);

    cards::CardRecord sword = record(kSword, "Sword", kItemType);
    sword.properties[cards::kKeyCardType] = kItemValue;
    sword.properties[kKeySlots] = std::vector<std::int32_t>{kSlotSecondary, kSlotPrimary};
    db.add(sword);

    cards::CardRecord chest = record(kQuest, "A Quest", kQuestType);
    chest.properties[cards::kKeyCardType] = kQuestValue;
    chest.properties[kKeyLevel] = 3;
    chest.properties[kKeySlots] = std::vector<std::int32_t>{kChest, 70099}; // the second has no name
    db.add(chest);

    cards::CardRecord legend = record(kLegend, "Gray Wolf Pup", kUnitType);
    legend.properties[cards::kKeyCardType] = kUnitValue;
    legend.properties[kKeyKeywords] = std::vector<std::int32_t>{kKeywordLegend, kFrenzy};
    legend.properties[kKeySubtitle] = std::string("Den\x01Mother");
    db.add(legend);

    cards::CardRecord strange = record(kStrange, "Strange", 0);
    strange.properties[cards::kKeyCardType] = 70099; // a type the game does not name
    strange.properties[cards::kKeySet] = 99;
    strange.properties[kKeyRulesText] = 5; // not a string: no rules text
    db.add(strange);
    return db;
}

} // namespace

TEST_CASE("carddetail: names") {
    CHECK(std::string(keyword_name(kKeywordLegend)) == "Legend");
    CHECK(std::string(keyword_name(kFrenzy)) == "Frenzy");
    CHECK(keyword_name(kUnnamedKeyword) == nullptr);
    CHECK(std::string(trait_name(kTraitLight)) == "Light");
    CHECK(std::string(slot_name(kSlotPrimary)) == "Primary");
    CHECK(std::string(class_name(kFighter)) == "Fighter");
    CHECK(std::string(card_type_name(kUnitValue)) == "Unit");
    CHECK(std::string(set_name(1)) == "Oathbound");
    CHECK(std::string(set_name(15)) == "Debt of the Ratonga");
    CHECK(set_name(0) == nullptr);
    CHECK(set_name(16) == nullptr);
    CHECK(std::string(label(StatKind::damage_bonus)) == "Damage bonus");
    CHECK(std::string(to_string(SpanKind::marker)) == "marker");
}

TEST_CASE("carddetail: decoding text") {
    using P = std::vector<Paragraph>;
    CHECK(decode_text("").empty());
    CHECK(decode_text("   \n \n<br>").empty());
    CHECK(decode_text("Plain text.") == P{{{plain("Plain text.")}}});

    SUBCASE("markers and the arrow") {
        CHECK(decode_text("[ATT][DEF] Pay >> Win.") ==
              P{{{marker("[ATT]"), marker("[DEF]"), plain(" Pay "), marker(">>"), plain(" Win.")}}});
        CHECK(decode_text("[MAIN] a [Good] b [Evil]") ==
              P{{{marker("[MAIN]"), plain(" a "), marker("[Good]"), plain(" b "), marker("[Evil]")}}});
        // markers count only as written; ">>" only with a space either side
        CHECK(decode_text("[Main] x>>y") == P{{{plain("[Main] x>>y")}}});
    }
    SUBCASE("bold, paragraphs and folded white space") {
        CHECK(decode_text("All  <b>light</b>\tunits.\r\nNext <B>one</B>") ==
              P{{{plain("All "), bold("light "), plain("units.")}}, {{plain("Next "), bold("one")}}});
        CHECK(decode_text("a<br>b<BR/>c<p>d</p>") ==
              P{{{plain("a")}}, {{plain("b")}}, {{plain("c")}}, {{plain("d")}}});
    }
    SUBCASE("links, documents and other tags draw nothing") {
        CHECK(decode_text("<link target=\"msg:14679\">Search</link> it.") == P{{{plain("Search it.")}}});
        CHECK(decode_text("<link target=\"\"msg:1\"\">Link</link> it.") == P{{{plain("Link it.")}}});
        CHECK(decode_text("<html><head><meta name=\"q\" content=\"1\" /></head><body style=\"x\">\n<p>[ATT] Hit.</p>\n"
                          "</body></html>\n") == P{{{marker("[ATT]"), plain(" Hit.")}}});
        CHECK(decode_text("a <font color=red>b</font> c") == P{{{plain("a b c")}}});
    }
    SUBCASE("entities and odd characters") {
        // (a space and a &nbsp; are two spaces, as rich text draws them)
        CHECK(decode_text("1 &lt; 2 &amp;&amp; &quot;x&quot; &gt; &nbsp;y &bogus; &") ==
              P{{{plain("1 < 2 && \"x\" >  y &bogus; &")}}});
        CHECK(decode_text("a < b") == P{{{plain("a < b")}}});           // a "<" with no ">" is text
        CHECK(decode_text("x\x07y") == P{{{plain("x?y")}}});           // control characters are made printable
        CHECK(decode_text("literal \\n stays") == P{{{plain("literal \\n stays")}}});
    }
    SUBCASE("caps") {
        std::string many;
        for (std::size_t i = 0; i < kMaxParagraphs + 10; ++i) many += "p\n";
        CHECK(decode_text(many).size() == kMaxParagraphs);
        std::string markers;
        for (std::size_t i = 0; i < kMaxSpans + 10; ++i) markers += "[ATT]";
        const P one = decode_text(markers);
        REQUIRE(one.size() == 1);
        CHECK(one[0].spans.size() == kMaxSpans);
        const std::string huge(kMaxTextBytes * 4, 'x');
        const P cut = decode_text(huge);
        REQUIRE(cut.size() == 1);
        CHECK(plain_text(cut[0]).size() == kMaxTextBytes);
        const std::string open_tag = "a <" + std::string(kMaxTagBytes * 2, 'b') + "> c";
        CHECK(plain_text(decode_text(open_tag).at(0)).size() == open_tag.size()); // too long for a tag: text
        // a cut never splits a character: 3-byte characters across the limit
        std::string wide;
        while (wide.size() < kMaxTextBytes + 6) wide += "\xe2\x82\xac";
        const std::string kept = plain_text(decode_text(wide).at(0));
        CHECK(kept.size() % 3 == 0);
        CHECK(kept.size() <= kMaxTextBytes);
    }
}

TEST_CASE("carddetail: a card") {
    const cards::CardDb db = make_db();

    const CardDetail wolf = card_detail(db, kWolf);
    REQUIRE(wolf.found);
    CHECK(wolf.record == kWolf);
    CHECK(wolf.name == "Gray Wolf");
    CHECK(wolf.type == "Unit");
    CHECK(wolf.type_line == "Unit, Orc, Animal"); // Shadow is the alignment; a trait without a name is left out
    CHECK(wolf.alignment == "Shadow");
    CHECK(wolf.card_class == "Fighter");
    CHECK(wolf.slot.empty());
    CHECK(wolf.keywords == std::vector<std::string>{"Guardian", "Frenzy"}); // each once, unnamed ones left out
    CHECK(wolf.stats == std::vector<Stat>{{StatKind::cost, 1}, {StatKind::attack, 2}, {StatKind::defense, 1},
                                          {StatKind::health, 1}});
    REQUIRE(wolf.rules.size() == 2);
    // (a folded space goes at the end of the text before it, or stands alone after a marker)
    CHECK(wolf.rules[0] == Paragraph{{marker("[ATT]"), plain(" Exert it "), marker(">>"), plain(" "), bold("Hit "),
                                      plain("it.")}});
    CHECK(wolf.flavor.size() == 2);
    CHECK(wolf.set == 2);
    CHECK(wolf.set_name == "Forsworn");
    CHECK(wolf.collector_number == 183);
    CHECK(wolf.rarity == kUncommon);

    const CardDetail sword = card_detail(db, kSword);
    CHECK(sword.slot == "Two-Hand");
    CHECK(sword.stats == std::vector<Stat>{{StatKind::cost, 0}}); // the Item type holds a cost of 0
    CHECK(sword.rules.empty());

    const CardDetail quest = card_detail(db, kQuest);
    CHECK(quest.slot == "Chest");
    CHECK(quest.stats == std::vector<Stat>{{StatKind::level, 3}}); // no cost on the Quest type

    const CardDetail legend = card_detail(db, kLegend);
    CHECK(legend.keywords == std::vector<std::string>{"Frenzy", "Legend: Den?Mother"}); // Legend last

    const CardDetail strange = card_detail(db, kStrange);
    CHECK(strange.type == "Type 70099");
    CHECK(strange.set_name.empty());
    CHECK(strange.rules.empty());

    // a foil printing without a record of its own reads its base card
    const CardDetail foil = card_detail(db, kWolf + cards::kFoilOffset);
    CHECK(foil.found);
    CHECK(foil.archetype == kWolf + cards::kFoilOffset);
    CHECK(foil.record == kWolf);
    CHECK(foil.name == "Gray Wolf");

    CHECK_FALSE(card_detail(db, 12345).found);

    CHECK(search_text(wolf) == "guardian\nfrenzy\n[att] exert it >> hit it.\nagain.");
    CHECK(search_text(sword).empty());
}

TEST_CASE("carddetail: a huge or repeated trait and slot list gives a bounded line, each name once") {
    cards::CardDb db;
    constexpr std::size_t kHuge = 200'000;
    cards::CardRecord r = record(kWolf, "Many", 0);
    r.properties[cards::kKeyCardType] = kUnitValue;
    std::vector<std::int32_t> traits;
    for (std::size_t i = 0; i < kHuge; ++i) traits.push_back(70001 + static_cast<std::int32_t>(i % 150));
    traits.push_back(kTraitLight); // (the list holds Light and Shadow too; the first one is the alignment)
    r.properties[kKeyTraits] = traits;
    std::vector<std::int32_t> slots;
    for (std::size_t i = 0; i < kHuge; ++i) slots.push_back(70003 + static_cast<std::int32_t>(i % 20));
    r.properties[kKeySlots] = slots;
    db.add(r);
    const CardDetail d = card_detail(db, kWolf);
    CHECK(d.type_line.size() <= kMaxLineBytes);
    CHECK(d.type_line.rfind("Unit, Orc, Gnoll, Dwarf", 0) == 0);
    CHECK(d.alignment == "Light");
    CHECK(d.slot.size() <= kMaxLineBytes);
    CHECK(d.slot == "Ranged, Head, Back, Feet"); // the first kMaxSlots names

    cards::CardRecord repeated = record(kSword, "Repeats", 0);
    repeated.properties[cards::kKeyCardType] = kUnitValue;
    repeated.properties[kKeyTraits] = std::vector<std::int32_t>(kHuge, kOrc);
    repeated.properties[kKeySlots] = std::vector<std::int32_t>(kHuge, kChest);
    db.add(repeated);
    const CardDetail once = card_detail(db, kSword);
    CHECK(once.type_line == "Unit, Orc");
    CHECK(once.slot == "Chest");

    // kMaxTraits names whether or not the card has a type (the type does not take a trait's place).
    auto names_in = [](const std::string& line) {
        std::size_t n = line.empty() ? 0 : 1;
        for (std::size_t at = line.find(", "); at != std::string::npos; at = line.find(", ", at + 1)) ++n;
        return n;
    };
    CHECK(names_in(d.type_line) == kMaxTraits + 1); // the type and kMaxTraits traits
    cards::CardRecord untyped = record(kQuest, "No type", 0);
    untyped.properties[kKeyTraits] = traits;
    db.add(untyped);
    const CardDetail no_type = card_detail(db, kQuest);
    CHECK(no_type.type.empty());
    CHECK(names_in(no_type.type_line) == kMaxTraits);
    CHECK(no_type.type_line.rfind("Orc, Gnoll, Dwarf", 0) == 0);
}

TEST_CASE("carddetail: /lon card's match and the raw properties") {
    const cards::CardDb db = make_db();
    Match m = find_card(db, "gray wolf");
    CHECK(m.archetype == kWolf); // the exact name before "Gray Wolf Pup"
    CHECK(m.others == 1);
    m = find_card(db, "  GRAY  ");
    CHECK(m.archetype == kWolf); // both start with it: the one with a rarity first
    m = find_card(db, "pup");
    CHECK(m.archetype == kLegend);
    CHECK(m.others == 0);
    CHECK(find_card(db, std::to_string(kSword)).archetype == kSword);
    CHECK(find_card(db, std::to_string(kWolf + cards::kFoilOffset)).archetype == kWolf + cards::kFoilOffset);
    CHECK_FALSE(find_card(db, "zzz").archetype);
    CHECK_FALSE(find_card(db, "").archetype);
    CHECK_FALSE(find_card(db, "99999999999").archetype); // too large for an ID, and no name holds it

    const std::vector<std::string> lines = property_lines(db, kWolf);
    REQUIRE(lines.size() >= 3);
    CHECK(lines.front().find("Archetype 4001") == 0);
    CHECK(lines.back() == "Parent: " + std::to_string(kUnitType));
    bool cost = false;
    for (const std::string& line : lines) cost = cost || line == "Property 576: 1";
    CHECK(cost);
    CHECK(property_lines(db, 12345).empty());

    // at most max_lines properties, the rest counted
    const std::vector<std::string> two = property_lines(db, kWolf, 2);
    REQUIRE(two.size() == 5); // head, two properties, "... and N more", parent
    CHECK(two[3].rfind("... and ", 0) == 0);
    CHECK(two[4] == "Parent: " + std::to_string(kUnitType));
}

TEST_CASE("carddetail: the card game's files") {
    const char* dir = std::getenv("LON_CLIENT_DIR");
    if (dir == nullptr || *dir == '\0') {
        MESSAGE("LON_CLIENT_DIR is not set: the game's card text is not checked");
        return;
    }
    cards::CardDb::LoadResult loaded = cards::CardDb::load(std::filesystem::path(dir) / "data" / "archetypes");
    REQUIRE(loaded.db);
    const cards::CardDb& db = *loaded.db;

    // Every card decodes: no empty paragraph or span, no tag left in a span, and markers only as markers.
    std::size_t with_rules = 0, with_flavor = 0, with_keywords = 0;
    for (const auto& [id, card] : db.cards()) {
        const CardDetail d = card_detail(db, id);
        REQUIRE(d.found);
        if (!d.rules.empty()) ++with_rules;
        if (!d.flavor.empty()) ++with_flavor;
        if (!d.keywords.empty()) ++with_keywords;
        for (const std::vector<Paragraph>* text : {&d.rules, &d.flavor}) {
            for (const Paragraph& p : *text) {
                REQUIRE_FALSE(p.spans.empty());
                for (const Span& s : p.spans) {
                    INFO("archetype " << id);
                    CHECK_FALSE(s.text.empty());
                    if (s.kind == SpanKind::marker) continue;
                    CHECK(s.text.find('<') == std::string::npos);
                    CHECK(s.text.find('>') == std::string::npos);
                    CHECK(s.text.find('\n') == std::string::npos);
                    CHECK(s.text.find("[ATT]") == std::string::npos);
                }
            }
        }
    }
    CHECK(with_rules == 5798); // 5079 of their own, 719 loot cards from the loot card they are a copy of
    CHECK(with_flavor == 4087);
    CHECK(with_keywords > 0);

    // The numbers of two known cards (the same ones lon_carddata's real-data test names).
    const CardDetail wolf = card_detail(db, 100005656);
    CHECK(wolf.name == "Gray Wolf");
    CHECK(wolf.type == "Unit");
    CHECK(wolf.set_name == "Forsworn");
    CHECK(wolf.stats == std::vector<Stat>{{StatKind::cost, 1}, {StatKind::attack, 2}, {StatKind::defense, 1},
                                          {StatKind::health, 1}});
    const CardDetail avatar = card_detail(db, 100021120);
    CHECK(avatar.type == "Avatar");
    CHECK(avatar.stats == std::vector<Stat>{{StatKind::attack, 2}, {StatKind::defense, 2},
                                            {StatKind::damage_bonus, 1}, {StatKind::health, 10}});
    CHECK(avatar.rules.size() == 1);

    // a name matches itself
    const Match m = find_card(db, "gray wolf");
    REQUIRE(m.archetype);
    CHECK(card_detail(db, *m.archetype).name == "Gray Wolf");
}
