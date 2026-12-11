#include "lon_redeem.h"

#include <algorithm>
#include <array>
#include <utility>
#include <variant>

#include "lon_messages.h"

namespace lon::redeem {

namespace {

bool product_is(const cards::CardDb& db, std::int32_t archetype, std::int32_t value) {
    return db.int_property(archetype, cards::kKeyProductType).value_or(0) == value;
}

// Fails closed: the key counts as set unless it is absent, an int 0 or a bool false. In the player's files 1155 and
// 1272 are ints (1) and 1305 is on no card, but a value of any other type (a string, a list, one this plugin skips)
// must refuse the card, never let a request go out without the address or the choice the game would ask for.
bool has_flag(const cards::CardDb& db, std::int32_t archetype, std::int32_t key) {
    const cards::Value* value = db.property(archetype, key);
    if (value == nullptr) return false;
    if (const auto* i = std::get_if<std::int32_t>(value)) return *i != 0;
    if (const auto* b = std::get_if<bool>(value)) return *b;
    return true;
}

constexpr std::string_view kCheckCollection =
    "The card may have been used up: check your collection before you try again.";

std::string copies_text(std::size_t n) { return std::to_string(n) + (n == 1 ? " copy" : " copies"); }

struct ErrorWords {
    std::int32_t code;
    const char* text;
};
constexpr std::array kErrorWords{
    ErrorWords{msg::kRedeemErrorUnknown, "the server reported an unknown error"},
    ErrorWords{msg::kRedeemErrorNotOwned, "the server says you do not own that card"},
    ErrorWords{msg::kRedeemErrorRequirements, "the requirements for this item are not met"},
    ErrorWords{msg::kRedeemErrorInvalidData, "the server found the request's data invalid"},
    ErrorWords{msg::kRedeemErrorTooManyUnclaimed, "you have too many redeemed items that are not used yet"},
    ErrorWords{msg::kRedeemErrorTimeout, "the server timed out"},
    ErrorWords{msg::kRedeemErrorNoChoice, "no item was chosen"},
    ErrorWords{msg::kRedeemErrorNotAvailableYet, "this item cannot be redeemed yet"},
    ErrorWords{msg::kRedeemErrorBlocked, "this account is blocked from redeeming loot"},
};

} // namespace

bool is_loot_card(const cards::CardDb& db, std::int32_t archetype) {
    return product_is(db, archetype, kProductLootCard);
}

bool is_redeemed(const cards::CardDb& db, std::int32_t archetype) {
    return product_is(db, archetype, kProductRedeemed);
}

Game game_of(const cards::CardDb& db, std::int32_t archetype) {
    const std::optional<std::int32_t> game = db.int_property(archetype, cards::kKeyLootGame);
    if (!game) return Game::none;
    if (*game == kGameEverQuest) return Game::everquest;
    if (*game == kGameEverQuest2) return Game::everquest2;
    return Game::other;
}

std::string game_label(const cards::CardDb& db, std::int32_t archetype) {
    switch (game_of(db, archetype)) {
    case Game::none: return {};
    case Game::everquest: return "EverQuest";
    case Game::everquest2: return "EverQuest II";
    case Game::other: break;
    }
    return "Game " + std::to_string(db.int_property(archetype, cards::kKeyLootGame).value_or(0));
}

Verdict verdict(const cards::CardDb& db, std::int32_t archetype) {
    if (is_redeemed(db, archetype)) return Verdict::redeemed;
    if (!is_loot_card(db, archetype)) return Verdict::not_loot;
    if (has_flag(db, archetype, kKeyPhysicalItem)) return Verdict::physical;
    // (the game opens its choice list only for 1305 == kChoiceDialogValue; any set value refuses here)
    if (has_flag(db, archetype, kKeyChooseItem) || has_flag(db, archetype, kKeyChoiceDialog)) return Verdict::choice;
    if (game_of(db, archetype) != Game::everquest) return Verdict::other_game;
    return Verdict::offer;
}

std::string refusal(Verdict v, std::string_view game) {
    switch (v) {
    case Verdict::offer: return {};
    case Verdict::not_loot: return "Only loot cards can be redeemed.";
    case Verdict::redeemed: return "This card shows a loot card that was already redeemed.";
    case Verdict::physical:
        return "This loot card is for a physical item, which needs a shipping address; the plugin cannot send one.";
    case Verdict::choice:
        return "This loot card lets you choose the item; the plugin cannot offer that choice yet.";
    case Verdict::other_game:
        if (game.empty()) return "This loot card does not say which game its item is for; it is not redeemed here.";
        return "This loot card's item is for " + std::string(game) + ", not EverQuest; it is not redeemed here.";
    }
    return {};
}

std::optional<bool> copy_to_use(const Copies& copies) {
    if (copies.count == 0) return std::nullopt;
    if (copies.untradable > 0) return false;
    return true;
}

std::vector<std::string> confirm_lines(std::string_view name, const Copies& copies, bool tradable_copy) {
    std::vector<std::string> lines;
    lines.push_back("Redeem " + std::string(name) + "?");
    std::string have = "You have " + copies_text(copies.count);
    if (copies.untradable > 0) have += " (" + std::to_string(copies.untradable) + " not tradable)";
    have += tradable_copy ? "; a tradable copy is used." : "; a non-tradable copy is used.";
    lines.push_back(std::move(have));
    lines.emplace_back("This uses up one copy of the card. The card service is asked to grant the item in EverQuest; "
                       "the plugin does not, and the item may not arrive. It cannot be undone.");
    return lines;
}

std::string hold_text(session::Millis left) {
    constexpr session::Millis kMillisPerSecond = 1'000;
    constexpr session::Millis kMillisPerMinute = 60'000;
    std::string when;
    if (left >= kMillisPerMinute) {
        const session::Millis minutes = (left + kMillisPerMinute - 1) / kMillisPerMinute;
        when = std::to_string(minutes) + (minutes == 1 ? " minute" : " minutes");
    } else {
        const session::Millis seconds = std::max<session::Millis>(1, (left + kMillisPerSecond - 1) / kMillisPerSecond);
        when = std::to_string(seconds) + (seconds == 1 ? " second" : " seconds");
    }
    return "An earlier redeem of this card has no known outcome, and a late answer to it could not be told from the "
           "answer to a new one; it can be redeemed again in " + when + ".";
}

bool outcome_uncertain(std::int32_t code) {
    if (code == msg::kRedeemErrorUnknown || code == msg::kRedeemErrorTimeout) return true;
    for (const ErrorWords& w : kErrorWords) {
        if (w.code == code) return false;
    }
    return true; // a code the game does not name
}

std::string error_text(std::int32_t code) {
    for (const ErrorWords& w : kErrorWords) {
        if (w.code == code) return w.text;
    }
    return "error code " + std::to_string(code);
}

std::string outcome_line(std::string_view name, session::RedeemOutcome outcome, std::int32_t code,
                         std::string_view why) {
    const std::string n(name);
    switch (outcome) {
    case session::RedeemOutcome::granted:
        return "Redeemed " + n + ": the card service accepted it. Whether the item arrives in EverQuest is up to the "
               "service; your collection changes when it sends the update.";
    case session::RedeemOutcome::refused:
        if (outcome_uncertain(code)) {
            return "The redeem of " + n + " was refused with " + error_text(code) + " (code " + std::to_string(code) +
                   "); whether the card was used is not known. " + std::string(kCheckCollection);
        }
        return n + " was not redeemed: " + error_text(code) + " (code " + std::to_string(code) + ").";
    case session::RedeemOutcome::unknown: break;
    }
    std::string line = "The redeem of " + n + " has no known outcome";
    if (!why.empty()) line += " (" + std::string(why) + ")";
    return line + ". " + std::string(kCheckCollection);
}

bool confirm_expired(const PendingConfirm& pending, session::Millis now) {
    return now - pending.since >= kConfirmLifetimeMs;
}

} // namespace lon::redeem
