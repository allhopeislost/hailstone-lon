// Redeeming a loot card (lon_redeem.h): which cards are offered, which copy is used, the words for the player, and
// how the window's detail, the cells and the command line show it. Every card here is made up.
#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "lon_messages.h"
#include "lon_redeem.h"
#include "lon_text.h"
#include "lon_view.h"

using namespace lon;
using namespace lon::redeem;

namespace {

constexpr std::int32_t kItemGrant = 9000;   // the parent: product type 7, game EverQuest by default
constexpr std::int32_t kEqLoot = 9001;
constexpr std::int32_t kEq2Loot = 9002;
constexpr std::int32_t kPhysical = 9003;
constexpr std::int32_t kChoose = 9004;
constexpr std::int32_t kChoiceList = 9005;
constexpr std::int32_t kOddGame = 9006;
constexpr std::int32_t kTwin = 9101;        // kEqLoot's redeemed twin
constexpr std::int32_t kPlainCard = 9200;
constexpr std::int32_t kOddGameValue = 7;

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
    cards::CardRecord grant = record(kItemGrant, "Grant Parent", 0);
    grant.properties[cards::kKeyProductType] = kProductLootCard;
    grant.properties[cards::kKeyLootGame] = kGameEverQuest;
    db.add(grant);
    db.add(record(kEqLoot, "Example Lantern", kItemGrant));
    cards::CardRecord eq2 = record(kEq2Loot, "Example Kite", kItemGrant);
    eq2.properties[cards::kKeyLootGame] = kGameEverQuest2;
    db.add(eq2);
    cards::CardRecord physical = record(kPhysical, "Example Poster", kItemGrant);
    physical.properties[kKeyPhysicalItem] = 1;
    db.add(physical);
    cards::CardRecord choose = record(kChoose, "Example Choice", kItemGrant);
    choose.properties[kKeyChooseItem] = 1;
    db.add(choose);
    cards::CardRecord list = record(kChoiceList, "Example List", kItemGrant);
    list.properties[kKeyChoiceDialog] = kChoiceDialogValue;
    db.add(list);
    cards::CardRecord odd = record(kOddGame, "Example Odd", kItemGrant);
    odd.properties[cards::kKeyLootGame] = kOddGameValue;
    db.add(odd);
    cards::CardRecord twin = record(kTwin, "Example Lantern", kEqLoot);
    twin.properties[cards::kKeyProductType] = kProductRedeemed;
    db.add(twin);
    db.add(record(kPlainCard, "Example Wolf", 0));
    return db;
}

bool has(const std::vector<std::string>& lines, const std::string& part) {
    for (const std::string& l : lines) {
        if (l.find(part) != std::string::npos) return true;
    }
    return false;
}

} // namespace

TEST_CASE("redeem: which cards are offered") {
    const cards::CardDb db = make_db();
    CHECK(is_loot_card(db, kEqLoot));
    CHECK_FALSE(is_redeemed(db, kEqLoot));
    CHECK(is_redeemed(db, kTwin));
    CHECK_FALSE(is_loot_card(db, kTwin));
    CHECK_FALSE(is_loot_card(db, kPlainCard));

    CHECK(verdict(db, kEqLoot) == Verdict::offer);
    CHECK(verdict(db, kEq2Loot) == Verdict::other_game);
    CHECK(verdict(db, kOddGame) == Verdict::other_game);
    CHECK(verdict(db, kPhysical) == Verdict::physical);
    CHECK(verdict(db, kChoose) == Verdict::choice);
    CHECK(verdict(db, kChoiceList) == Verdict::choice);
    CHECK(verdict(db, kTwin) == Verdict::redeemed);
    CHECK(verdict(db, kPlainCard) == Verdict::not_loot);
    CHECK(verdict(db, 123) == Verdict::not_loot); // no record

    CHECK(game_of(db, kEqLoot) == Game::everquest);
    CHECK(game_label(db, kEqLoot) == "EverQuest");
    CHECK(game_label(db, kEq2Loot) == "EverQuest II");
    CHECK(game_label(db, kTwin) == "EverQuest"); // inherited from its loot card
    CHECK(game_label(db, kOddGame) == "Game 7");
    CHECK(game_label(db, kPlainCard).empty());

    CHECK(refusal(Verdict::offer, "EverQuest").empty());
    CHECK(refusal(Verdict::other_game, "EverQuest II").find("EverQuest II, not EverQuest") != std::string::npos);
    CHECK(refusal(Verdict::physical, "").find("shipping address") != std::string::npos);
    CHECK(refusal(Verdict::choice, "").find("choose") != std::string::npos);
    CHECK(refusal(Verdict::other_game, "").find("does not say which game") != std::string::npos);
}

TEST_CASE("redeem: the physical and choice keys refuse whatever their value's type") {
    // In the player's files 1155 and 1272 are int values of 1 and no card has 1305; any other stored type must
    // refuse too, and only an absent key, an int 0 or a bool false lets the card through.
    const std::vector<cards::Value> set_values = {
        cards::Value{true},
        cards::Value{std::int32_t{1}},
        cards::Value{std::int32_t{-1}},
        cards::Value{std::string("1")},
        cards::Value{std::string()},
        cards::Value{std::vector<std::int32_t>{1}},
        cards::Value{std::vector<std::int32_t>{}},
        cards::Value{std::vector<std::string>{"x"}},
        cards::Value{cards::SkippedValue{5}},
    };
    const std::vector<cards::Value> unset_values = {cards::Value{false}, cards::Value{std::int32_t{0}}};
    for (const auto& [key, refused] : std::vector<std::pair<std::int32_t, Verdict>>{
             {kKeyPhysicalItem, Verdict::physical}, {kKeyChooseItem, Verdict::choice},
             {kKeyChoiceDialog, Verdict::choice}}) {
        for (std::size_t i = 0; i < set_values.size(); ++i) {
            INFO("key " << key << ", set value " << i);
            cards::CardDb db = make_db();
            cards::CardRecord r = record(kEqLoot, "Example Lantern", kItemGrant);
            // (copy-constructed in place: copy-assigning a variant that holds a string or a list made GCC warn
            // -Wfree-nonheap-object inside libstdc++; the record has no such key yet, so emplace inserts)
            REQUIRE(r.properties.emplace(key, set_values[i]).second);
            db.add(r);
            CHECK(verdict(db, kEqLoot) == refused);
        }
        for (std::size_t i = 0; i < unset_values.size(); ++i) {
            INFO("key " << key << ", unset value " << i);
            cards::CardDb db = make_db();
            cards::CardRecord r = record(kEqLoot, "Example Lantern", kItemGrant);
            REQUIRE(r.properties.emplace(key, unset_values[i]).second);
            db.add(r);
            CHECK(verdict(db, kEqLoot) == Verdict::offer);
        }
        // Inherited from the parent counts too.
        INFO("key " << key << " on the parent");
        cards::CardDb db = make_db();
        cards::CardRecord parent = record(kItemGrant, "Grant Parent", 0);
        parent.properties[cards::kKeyProductType] = kProductLootCard;
        parent.properties[cards::kKeyLootGame] = kGameEverQuest;
        REQUIRE(parent.properties.emplace(key, true).second);
        db.add(parent);
        CHECK(verdict(db, kEqLoot) == refused);
    }
}

TEST_CASE("redeem: which copy, the confirmation, the outcome") {
    CHECK_FALSE(copy_to_use(Copies{0, 0}));
    CHECK(copy_to_use(Copies{3, 0}) == std::optional<bool>(true));
    CHECK(copy_to_use(Copies{3, 1}) == std::optional<bool>(false)); // a non-tradable copy first
    CHECK(copy_to_use(Copies{1, 1}) == std::optional<bool>(false));

    const std::vector<std::string> ask = confirm_lines("Example Lantern", Copies{3, 1}, false);
    REQUIRE(ask.size() == 3);
    CHECK(ask[0] == "Redeem Example Lantern?");
    CHECK(ask[1] == "You have 3 copies (1 not tradable); a non-tradable copy is used.");
    CHECK(has(ask, "uses up one copy"));
    CHECK(has(ask, "cannot be undone"));
    CHECK(has(ask, "is asked to grant the item"));
    CHECK(has(ask, "may not arrive"));
    CHECK(confirm_lines("X", Copies{1, 0}, true)[1] == "You have 1 copy; a tradable copy is used.");

    for (const std::int32_t code :
         {msg::kRedeemErrorUnknown, msg::kRedeemErrorNotOwned, msg::kRedeemErrorRequirements,
          msg::kRedeemErrorInvalidData, msg::kRedeemErrorTooManyUnclaimed, msg::kRedeemErrorTimeout,
          msg::kRedeemErrorNoChoice, msg::kRedeemErrorNotAvailableYet, msg::kRedeemErrorBlocked}) {
        INFO("code " << code);
        CHECK(error_text(code).find("error code") == std::string::npos); // each one has its words
    }
    CHECK(error_text(1) == "error code 1");

    // Codes after which the plugin cannot say whether the card was used: the line says so, as for an unknown outcome.
    for (const std::int32_t code : {msg::kRedeemErrorUnknown, msg::kRedeemErrorTimeout, 1, 9999}) {
        INFO("code " << code);
        CHECK(outcome_uncertain(code));
        const std::string line = outcome_line("Example Lantern", session::RedeemOutcome::refused, code, "");
        CHECK(line.find("was not redeemed") == std::string::npos);
        CHECK(line.find("not known") != std::string::npos);
        CHECK(line.find("check your collection before you try again") != std::string::npos);
    }
    for (const std::int32_t code : {msg::kRedeemErrorNotOwned, msg::kRedeemErrorRequirements,
                                    msg::kRedeemErrorInvalidData, msg::kRedeemErrorTooManyUnclaimed,
                                    msg::kRedeemErrorNoChoice, msg::kRedeemErrorNotAvailableYet,
                                    msg::kRedeemErrorBlocked}) {
        INFO("code " << code);
        CHECK_FALSE(outcome_uncertain(code));
        CHECK(outcome_line("X", session::RedeemOutcome::refused, code, "").find("was not redeemed") !=
              std::string::npos);
    }

    using session::RedeemOutcome;
    const std::string granted = outcome_line("Example Lantern", RedeemOutcome::granted, 0, "");
    CHECK(granted.rfind("Redeemed Example Lantern: the card service accepted it.", 0) == 0);
    CHECK(granted.find("grants") == std::string::npos); // no promise that the item arrives
    CHECK(outcome_line("Example Lantern", RedeemOutcome::refused, msg::kRedeemErrorBlocked, "") ==
          "Example Lantern was not redeemed: this account is blocked from redeeming loot (code 152).");
    const std::string unknown = outcome_line("Example Lantern", RedeemOutcome::unknown, 0, "no answer came in time");
    CHECK(unknown.find("no known outcome (no answer came in time)") != std::string::npos);
    CHECK(unknown.find("check your collection") != std::string::npos);

    const PendingConfirm p{kEqLoot, false, 1'000};
    CHECK_FALSE(confirm_expired(p, 1'000 + kConfirmLifetimeMs - 1));
    CHECK(confirm_expired(p, 1'000 + kConfirmLifetimeMs));
}

TEST_CASE("redeem: the detail, the cells and the chat lines") {
    const cards::CardDb db = make_db();
    view::Owned none_known;
    view::Owned two{true, 2, 0};

    const view::DetailView offer = view::detail_view(&db, kEqLoot, two, {});
    CHECK(offer.loot);
    CHECK_FALSE(offer.redeemed);
    CHECK_FALSE(offer.foil);
    CHECK(offer.game == "EverQuest");
    CHECK(offer.can_redeem);
    CHECK(offer.redeem_tradable);
    CHECK(offer.redeem_note.empty());
    REQUIRE_FALSE(offer.redeem_confirm.empty());
    CHECK(offer.redeem_confirm[0] == "Redeem Example Lantern?");

    const view::DetailView offline = view::detail_view(&db, kEqLoot, none_known, {});
    CHECK_FALSE(offline.can_redeem);
    CHECK(offline.redeem_note.find("Connect") != std::string::npos);
    const view::DetailView unowned = view::detail_view(&db, kEqLoot, view::Owned{true, 0, 0}, {});
    CHECK_FALSE(unowned.can_redeem);
    CHECK(unowned.redeem_note.find("no copy") != std::string::npos);
    const view::DetailView eq2 = view::detail_view(&db, kEq2Loot, two, {});
    CHECK_FALSE(eq2.can_redeem);
    CHECK(eq2.game == "EverQuest II");
    CHECK(eq2.redeem_note.find("not EverQuest") != std::string::npos);
    CHECK_FALSE(view::detail_view(&db, kPhysical, two, {}).can_redeem);
    CHECK_FALSE(view::detail_view(&db, kChoose, two, {}).can_redeem);

    // The redeemed twin: tagged Redeemed, not loot and not foil (product type 8 counts as a foil to the game's foil
    // test), no Redeem.
    const view::DetailView twin = view::detail_view(&db, kTwin, two, {});
    CHECK(twin.redeemed);
    CHECK_FALSE(twin.loot);
    CHECK_FALSE(twin.foil);
    CHECK_FALSE(twin.can_redeem);
    CHECK(twin.redeem_note.empty());
    CHECK(twin.game == "EverQuest");
    const std::vector<std::string> lines = view::card_lines(twin, 0);
    REQUIRE_FALSE(lines.empty());
    CHECK(lines[0].find("redeemed") != std::string::npos);
    CHECK(lines[0].find("loot") == std::string::npos);
    CHECK(has(lines, "Loot for EverQuest."));
    CHECK(has(view::card_lines(eq2, 0), "not EverQuest"));

    // A plain card has none of it.
    const view::DetailView plain = view::detail_view(&db, kPlainCard, two, {});
    CHECK(plain.game.empty());
    CHECK(plain.redeem_note.empty());
    CHECK_FALSE(plain.can_redeem);

    // Cells and the kind filter.
    session::Archetypes owned;
    owned[kEqLoot][session::InstanceKey{0, 1}] = true;
    owned[kTwin][session::InstanceKey{0, 2}] = true;
    owned[kPlainCard][session::InstanceKey{0, 3}] = true;
    const std::vector<view::CollectionEntry> entries = view::collection_entries(owned, &db);
    view::Filter all;
    const std::vector<std::size_t> order = view::select(entries, all);
    const std::vector<view::Cell> cells = view::cells(entries, order, 0, order.size(), {});
    REQUIRE(cells.size() == 3);
    for (const view::Cell& c : cells) {
        INFO("archetype " << c.archetype);
        CHECK(c.loot == (c.archetype == kEqLoot));
        CHECK(c.redeemed == (c.archetype == kTwin));
        CHECK_FALSE(c.foil);
        if (c.archetype == kTwin) CHECK(c.tip.find("Redeemed") != std::string::npos);
    }
    view::Filter loot;
    loot.kind = view::KindFilter::loot;
    CHECK(view::select(entries, loot).size() == 2); // the loot card and its twin
    view::Filter plain_cards;
    plain_cards.kind = view::KindFilter::cards;
    CHECK(view::select(entries, plain_cards).size() == 1);

    CHECK(text::card_label(&db, kTwin).find("[redeemed]") != std::string::npos);
    CHECK(text::card_label(&db, kEqLoot).find("[loot]") != std::string::npos);
}

TEST_CASE("redeem: a held card says why and for how long") {
    CHECK(hold_text(300'000).find("again in 5 minutes.") != std::string::npos);
    CHECK(hold_text(240'001).find("again in 5 minutes.") != std::string::npos); // rounded up
    CHECK(hold_text(60'000).find("again in 1 minute.") != std::string::npos);
    CHECK(hold_text(59'001).find("again in 60 seconds.") != std::string::npos);
    CHECK(hold_text(1).find("again in 1 second.") != std::string::npos);
    CHECK(hold_text(0).find("again in 1 second.") != std::string::npos);
    CHECK(hold_text(300'000).find("no known outcome") != std::string::npos);
    CHECK(hold_text(300'000).find("connect") == std::string::npos);

    const cards::CardDb db = make_db();
    const view::DetailView held = view::detail_view(&db, kEqLoot, view::Owned{true, 2, 0}, {}, 120'000);
    CHECK_FALSE(held.can_redeem);
    CHECK(held.redeem_confirm.empty());
    CHECK(held.redeem_note == hold_text(120'000));
    CHECK(held.held); // the window asks again while it is set, so the note and Redeem follow the hold's end
    const view::DetailView unheld = view::detail_view(&db, kEqLoot, view::Owned{true, 2, 0}, {}, std::nullopt);
    CHECK(unheld.can_redeem);
    CHECK_FALSE(unheld.held);
    // Only a card Redeem would otherwise be offered for is marked: no re-asking for a card that is refused anyway.
    CHECK_FALSE(view::detail_view(&db, kEq2Loot, view::Owned{true, 2, 0}, {}, 120'000).held);
    CHECK_FALSE(view::detail_view(&db, kPlainCard, view::Owned{true, 2, 0}, {}, 120'000).held);
    // A card that is refused anyway keeps its own reason.
    CHECK(view::detail_view(&db, kEq2Loot, view::Owned{true, 2, 0}, {}, 120'000).redeem_note.find("not EverQuest") !=
          std::string::npos);
}

TEST_CASE("redeem: the command line") {
    const text::Command ask = text::parse_command("redeem Example Lantern");
    CHECK(ask.action == text::Action::redeem);
    CHECK(ask.value == "Example Lantern");
    CHECK(text::parse_command("REDEEM 9001").value == "9001");
    CHECK(text::parse_command("redeem confirm").action == text::Action::redeem_confirm);
    CHECK(text::parse_command("redeem  Confirm ").action == text::Action::redeem_confirm);
    CHECK(text::parse_command("redeem").action == text::Action::invalid);
    CHECK(view::action_from("redeem") == view::Action::redeem);
    CHECK(std::string(view::to_string(view::Action::redeem)) == "redeem");
}

TEST_CASE("redeem: the notice stays while the request waits") {
    const view::Notice n{"Redeeming Example Lantern...", view::NoticeKind::redeeming, 0};
    constexpr session::Millis kLater = 50'000;
    CHECK(view::current_notice(n, session::Phase::ready, kLater, false, true) == n.text);
    CHECK(view::current_notice(n, session::Phase::ready, kLater, false, false).empty());
}
