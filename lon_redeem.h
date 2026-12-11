#pragma once

// Redeeming a loot card: which cards the plugin offers it for, which copy it uses, and the words for the player.
// Pure: no host, file or network access, so all of it is unit tested. The request itself is lon_session's redeem()
// and lon_messages.h's RedeemItemGrant.
//
// --- What the game does (LegendsOfNorrath.dll) ---
// A card's right-click menu (0x103c8d50) and a double-click (0x103ca480) offer "Redeem" for an archetype whose product
// type (property 797, Archetype vf23 0x100372b0) is 7 (0x10035560); that opens the redemption detail dialog
// (0x103c8140, 0x1049df80) and its Redeem button the confirm dialog (0x1049e530). Property 797 = 8 marks the
// "redeemed" twin each loot card has (its parent, property 569, is the loot card); the collection draws a stamp on it
// (0x103b01f0) and offers nothing. In the player's card files: 841 archetypes have 797 = 7 and 824 have 797 = 8, and
// every one of them has property 1220.
//
// The confirm dialog asks for more on some cards before it sends (0x1049cce0); those checks are the client's own:
//   - property 1155: a shipping address (a physical item: four in the files, posters and art books);
//   - property 1272: the item to choose ("Choose a Loot" cards: 23 in the files), sent as the alternate archetype;
//   - property 1305 = 1 sends the card to another dialog with a list to choose from (0x1044dda0; no card has it).
// This plugin refuses all three for now: it has no address form, and where the choice list comes from is not known.
// It refuses whatever the stored value's type: only an absent key, an int 0 or a bool false lets a card through (in
// the player's files 1155 and 1272 are int values of 1, and no card has 1305).
//
// Property 1220 is the game the loot is for: 3 EverQuest, 2 EverQuest II (the loot preference dialog 0x103c9960 gives
// its radio buttons these IDs; the files hold 430 and 411 such loot cards). The client sends no game with the request,
// only the archetype; nothing in the client says what the server does with an EverQuest II card asked for from
// inside EverQuest. So the plugin offers Redeem only for EverQuest loot cards.
//
// --- Which copy ---
// The game shows the tradable and the non-tradable copies of a loot card as two stacks and sends the flag of the one
// clicked (lon_messages.h, tradable_state). This plugin uses a non-tradable copy when the player has one (it keeps
// the copies that can still be traded), else a tradable one, and says which in the confirmation.
//
// UNCONFIRMED (needs a live server): whether a server answers this request at all; what it does with tradable_state;
// what it changes in the collection (the 797 = 8 twin suggests the card is replaced by its redeemed twin); how the item
// reaches the character in EverQuest.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "lon_carddata.h"
#include "lon_session.h"

namespace lon::redeem {

// --- Property keys and values ---
inline constexpr std::int32_t kProductLootCard = cards::kProductFoilA;   // 797 = 7: a loot card that can be redeemed
inline constexpr std::int32_t kProductRedeemed = cards::kProductFoilB;   // 797 = 8: its redeemed twin
inline constexpr std::int32_t kKeyPhysicalItem = 1155;  // 0x483, 0x1049a910
inline constexpr std::int32_t kKeyChooseItem = 1272;    // 0x4f8, 0x1049a860
inline constexpr std::int32_t kKeyChoiceDialog = 1305;  // 0x519, 0x1049e530
inline constexpr std::int32_t kChoiceDialogValue = 1;
inline constexpr std::int32_t kGameEverQuest = 3;
inline constexpr std::int32_t kGameEverQuest2 = 2;

// A loot card that can be redeemed (797 = 7), and its redeemed twin (797 = 8), own or inherited.
bool is_loot_card(const cards::CardDb& db, std::int32_t archetype);
bool is_redeemed(const cards::CardDb& db, std::int32_t archetype);

// The game a loot card's item is for (property 1220); "" when the card has none, "Game <n>" for another value.
enum class Game { none, everquest, everquest2, other };
Game game_of(const cards::CardDb& db, std::int32_t archetype);
std::string game_label(const cards::CardDb& db, std::int32_t archetype); // "EverQuest", "EverQuest II"

// --- Whether the plugin offers Redeem for a card ---
enum class Verdict { offer, not_loot, redeemed, physical, choice, other_game };
Verdict verdict(const cards::CardDb& db, std::int32_t archetype);
// Why it is not offered, as one sentence; "" for offer.
std::string refusal(Verdict verdict, std::string_view game);

// How many copies the player has (lon_view.h Owned, without the dependency).
struct Copies {
    std::size_t count = 0;
    std::size_t untradable = 0;
};
// The copy to use: false for a non-tradable one (first), true for a tradable one; none when there is no copy.
std::optional<bool> copy_to_use(const Copies& copies);

// The confirmation, in plain words: what it does and that it cannot be undone, with the card's name, how many the
// player has and which copy goes. Lines, the first the question.
std::vector<std::string> confirm_lines(std::string_view name, const Copies& copies, bool tradable_copy);

// --- The answer ---
// The game's message for an error code, in our words; "error code <n>" for one it does not name.
std::string error_text(std::int32_t code);
// A refusal code after which the plugin cannot say whether the card was used: the server's unknown error, its
// timeout, and any code the game does not name. Its line says so, as an unknown outcome's does.
bool outcome_uncertain(std::int32_t code);
// Why a card is held after an unknown outcome (lon_session.h kRedeemHoldMs) and how long still: "... again in 5
// minutes" (whole minutes rounded up; seconds, rounded up, under one minute).
std::string hold_text(session::Millis left);
// One line for the chat and the window: how the redeem of `name` ended.
std::string outcome_line(std::string_view name, session::RedeemOutcome outcome, std::int32_t code,
                         std::string_view why);

// --- /lon redeem confirm ---
// A /lon redeem <card> waits this long for /lon redeem confirm (our bound).
inline constexpr session::Millis kConfirmLifetimeMs = 60'000;
struct PendingConfirm {
    std::int32_t archetype = 0;
    bool tradable_copy = false;
    session::Millis since = 0;
};
bool confirm_expired(const PendingConfirm& pending, session::Millis now);

} // namespace lon::redeem
