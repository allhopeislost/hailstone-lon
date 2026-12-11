# lon: how it works, and how to build it

For players, the [README](../README.md) says what the plugin does and how to use it. This page has the rest: what
happens under the window, what is confirmed and what is not, the commands in full, and how to build and release it.

The plugin is written from scratch and speaks the card game's protocol itself. It does not contain, load or start the
original game or any program of its own.

## What it does

1. The server tells the client where its card game service is with a packet when you log in (or later). The plugin
   keeps the newest usable one for this login. It does not change or drop that packet.
2. When you type `/lon` (or one of the commands below), and only then, the plugin connects to that service and logs
   in with the session the server handed out. No password is asked or stored. It gets there one of two ways (see
   "How it connects").
3. The service sends your collection. Then `/lon packs` lists what you can open and `/lon open` opens it. The cards
   arrive as a delivery and are listed in the chat window.

Logging out to the login screen ends the connection and forgets the announcement; the next login brings a new one.

## The card window

`/lon`, or Legends of Norrath in the EQ menu's Plugins list, opens it (Modern UI pack only, for now). Drag its edges
or corner to resize it; the size is kept. It has:

- a status line: whether the server announced a card service, the connection, how far the collection has come in,
  and why it failed; Connect or Disconnect beside it. What an action refused or reported is shown under it (and in
  the chat window): "Connecting..." and "Opening..." until that is done or has failed, anything else for 10 seconds;
- **Packs**: your unopened packs and decks with how many you have, each with an Open button (one at a time);
- **Last opened**: the newest delivery as a grid of cards, five across, each with its picture, name (whole in a
  tooltip), rarity, and a FOIL, LOOT or REDEEMED tag. The rarity names are the game's own (Common, Uncommon, Rare, Ultra
  Rare, Promo, Fixed, Raid, EQ, EQII, EQP, EQIIP). The border shows the rarity: dark grey common, silver uncommon,
  gold rare, a bright gradient for a foil, a mid grey for anything else. Above it, what was opened and how many came;
  below it, Open another (the same product, when you have one left), To packs, and the counts. At most 60 cards are
  in the grid; the rest are counted;
- **Collection**: every card, pack and deck you own, as the same cells with how many you have ("x3"), five across
  and scrolling. Above it: a search on the name, the keywords and the rules text, filters by kind (cards, loot, packs
  and decks), rarity (Common, Uncommon, Rare, Ultra Rare, Promo, Fixed, Raid, or other), foil only and set, and the
  sort (set and collector number, name, rarity, count), with the totals. A card's tooltip gives its whole name, set
  and number, rarity, type, and how many you have and how many of those are not tradable. Sets have the names the
  game's own set filter gives them (Oathbound ... Debt of the Ratonga); a set it does not name shows as "Set 16".
  Filters and sort last for the session (they are not saved). Without a Legends of Norrath folder the tab still
  lists your cards, by archetype number and without pictures, and says so (it asks for `/lon set client_dir` only when
  no folder was set or found; a folder whose card data did not load points to `/lon status`).
- **A card's detail**: a click on a card in Last opened or Collection shows it over the grid (below). For an
  EverQuest loot card you own it has a Redeem button (see "Redeeming a loot card").

The pictures come from your own `cards.rcc` (in the Legends of Norrath folder). The plugin copies the ones the window shows, as they
are in that file, into `ui/modern/cache/` in its own folder, where the window can load them: at most 400 files and
64 MB, the least recently shown removed first, one written per pulse. Deleting the folder is safe; it is made again.

## The card detail

A click on a card in the Last opened or Collection grid shows that card in place of the grid: its picture larger, its
name, its type line ("Unit, Orc, Undead"), its item slot, class and alignment (Light or Shadow), its numbers with their
names (Cost, Attack, Defense, Damage bonus, Health, Level), the set, collector number and rarity, and how many you have;
under those its keywords, its rules text in paragraphs and its flavor text, all wrapped to the window's width and
scrolling inside it when long. Keywords are drawn in the link colour, the rules text's bold words in the heading colour,
the game's pictures in it as their markers ([MAIN], [ATT], [DEF], [Good], [Evil], and ">>" for the arrow) in gold, and
the flavor text quieter. Previous and Next (or the left and right arrow keys) step through the grid's list in its
current order; Close or Esc goes back to the grid. It is drawn over the grid, in the tab it was opened from, the way
the Modern pack shows an item's or a spell's details in a card of their own over what was clicked; a pane beside the
grid would leave too little width for five cards at the window's smallest size. When the list is built again (a
delivery, a sync, between the grid's last answer and the click too) and another card is at its place, or its place is
no longer in the list, the detail closes. If "Close with Esc" is ticked for the window
(its right-click menu), Esc closes the window too.

Everything comes from your own card files, read when you ask:

- the rules text is the card's own text property (or, for 719 loot cards, the loot card's they copy); there are no
  message numbers or placeholders in it. It is decoded the way the game decodes it: the glossary links are taken out,
  `<b>` is bold, line breaks make paragraphs, the five markers and the arrow are the game's pictures, other tags show
  nothing, and runs of spaces are one space. All 5798 rules texts and 4087 flavor texts in the files decode this way;
  the only odd characters left are the game's own: one card's "[Main]" (not a marker, so the game shows it as text),
  three flavor texts with a literal "\n", and five whose flavor text is a note in brackets;
- keywords come in the card's order, each once, by the game's own names; the Legend keyword goes last with the card's
  title ("Legend: <the title>"). 27 keyword numbers (on 143 cards) have no name in the game, which shows none of them, so
  neither does the detail;
- a number is shown only when it is not 0, as the card face draws it; the cost whenever the card's type has one (a
  tactic that costs 0 says Cost 0; avatars and quests have none);
- the type line is the card type and the traits without Light and Shadow; the slot is "Two-Hand" for an item that takes
  both Primary and Secondary, else the slots' names.

`/lon card <name or number>` prints the same in the chat, at most 16 lines. `/lon debug card <number>` prints the
card's own properties as they are in the file, with their numbers.

A loot card's detail also says which game its item is for ("Loot for EverQuest" or "Loot for EverQuest II", property
1220: the game's own loot preference dialog gives these two games the values 3 and 2). A loot card's redeemed twin
(the copy the game stamps "redeemed") is tagged Redeemed, not LOOT.

UNCONFIRMED, and therefore not shown (only `/lon debug card` shows the raw values): a second class (property 71234),
the artist (71169, a number the game turns into a name from a table of its own), the loot card's item number (1221: a
catalogue number the server maps, not an EverQuest item ID; the client never sends it), and the keywords without a
name.

Not there yet: the card drawn as the game draws it. That would take the frame pieces in `cards.rcc`
(`/images/card/template_<class>_<light|dark|neutral>[_ur].png` and the type, stat and text icons), the art placed in
the frame's window, the game's Vera fonts from the same bundle, the stat numbers at their spots, and the rules text laid
out in the frame's text box with the pictures inline (the game's layout, 0x10228c60, leaves the flavor text out when
the text does not fit the box). None of it is needed to read a card.

## Redeeming a loot card

> **Not yet tried against a live card service.** The request is built exactly as the game's library builds it, but
> no server has answered one from this plugin yet. A redeem uses up a loot card, and the item may never arrive.
> Status: UNCONFIRMED against a live server. <!-- maintainer: replace this line once a live redeem has been tried -->

A loot card stands for an item in EverQuest. Redeeming it asks the card service to grant that item: the card service
does the granting, not this plugin and not the EverQuest client. The plugin sends the game's own request
(class 441, version 3) and shows the answer.

- **Which cards.** Redeem is offered only for a loot card you own that the game itself offers it for (product type
  797 = 7), whose item is for EverQuest (property 1220 = 3). It is refused, with the reason, for EverQuest II loot (the
  request carries no game, and nothing shows what the service does with an EverQuest II card asked for from inside
  EverQuest), for the four physical items (they need a shipping address) and for the "choose a loot" cards (the
  choice list's source is not known). Those two keys refuse whatever type their value is stored as, unless it is 0 or
  false (in the card files they are whole numbers). A redeemed twin (797 = 8) offers nothing.
- **In the window.** The card's detail has a Redeem button. It first shows what will happen, with the card's name and
  how many you have: one copy is used up, the card service is asked to grant the item (it may not arrive), and it
  cannot be undone. Only
  Redeem under that sends it. One request at a time: the button is off while one waits.
- **In the chat.** `/lon redeem <name or number>` shows the same confirmation; `/lon redeem confirm` sends it. The
  confirmation expires after 60 seconds. It is never one command.
- **Which copy.** The game shows the tradable and the non-tradable copies as two stacks and sends which one was
  clicked. The plugin uses a non-tradable copy when you have one (keeping the tradable ones), else a tradable one, and
  says which in the confirmation.
- **The answer.** Success and each error the game names (unknown error, not owned, requirements not met, invalid data,
  too many redeemed items not yet used, timeout, no choice made, not available yet, blocked from redeeming) give a
  line in the window and in the chat. No answer within 60 seconds, a connection that ends first, an answer that
  cannot be read, or the service's own "unknown error", "timeout" or an error it does not name gives "not known":
  check your collection before you try again. Nothing is ever sent again by itself.
- **A late answer.** The answer names only the card, not the request, so a late answer to a request that timed out
  could not be told from the answer to a new request for the same card. So after an unknown outcome the plugin
  refuses to redeem that card again for 5 minutes, also after a reconnect (nothing confirms that a late answer cannot
  reach a later connection). The refusal and the card's detail say how long is left. An answer nobody waits for is
  never counted as a success or a refusal; it is only logged.
- **The collection** is not changed by the plugin. Whatever the service changes (probably the card replaced by its
  redeemed twin) arrives as its usual updates.
- **The log** gets one line when a request is sent (the archetype and the copy's flag), one when it ends ("redeem
  ended": the archetype, the outcome and the response code; also when the plugin is unloaded with a request out), and
  a warning for every redeem answer not matched to a request (its archetype, response and code). No account or
  session data.

UNCONFIRMED until a live try: whether the card service answers this request at all (it may ignore it or end the
connection); what it does with the copy's flag (tradable_state: the plugin sends 1 for a tradable copy and 0 for a
non-tradable one, as the game does for the stack clicked); what it changes in the collection; and how, and whether,
the item reaches your character in EverQuest.

## How it connects

- **The server's relay** (`wss://`, a TLS WebSocket), when the server offers one, through the client's WebSockets for
  plugins. The system's TLS checks the relay's certificate and host name (the client's `docs/plugins.md`, "WebSocket
  connections"). Every connection goes to the relay address the server announced.
- **Raw TCP** to the host and port the server announced, through the client's own connections.

`/lon set transport auto` (the default) takes the relay when the server offers one, else raw TCP. On a client without
WebSockets for plugins, a relay cannot be used: `/lon` says so in one line and tries nothing else, since a server with
a relay may have its TCP port closed, which would only cost a wait. `/lon set transport tcp` tries raw TCP anyway;
`relay` asks for the relay only.

## What you need

- A server that announces a card game service and allows the plugin's permissions (below).
- For a server that offers its card game only through its relay: a Hailstone version with WebSocket support for
  plugins (`ws_open`, added later in ABI 4). On Linux and macOS that support uses the system's libcurl, 8.14.0 or
  later with `ws`/`wss` support; on Windows, WinHTTP. An older client still runs the plugin, with raw TCP only.
- For card names: your own copy of the Legends of Norrath folder (the one with `data/archetypes/index.dat`), found by
  itself or set with `/lon set client_dir` (below). Without it the plugin still works, but shows archetype numbers
  instead of names, and cannot tell packs from cards, so `/lon packs` and `/lon open` need it.

The plugin only reads that folder; it never writes into it.

## Finding the Legends of Norrath folder

`lon_finddir` chooses the folder, once when it is first needed (the window, a command, the card data) and again after
`/lon set client_dir`; never per frame:

1. `client_dir`, when the player set it, always wins, as it is.
2. Else the EverQuest folder the player picked in Hailstone. The SDK has no host function for it (nor has the
   windows' Lua; `${MacroQuest.Path[...]}` answers only `config` and `resources`). The client keeps it as
   `assets.path` in `hailstone.ini`, in its data folder, which also holds `plugins/<name>/`, the folder
   `host->config_dir` gives. So the plugin reads the head of `<config_dir>/../../hailstone.ini` (at most 256 KiB,
   read-only), takes that one key out of it the way the client reads it (`key=value` lines, trimmed, comments and
   section lines skipped, the last one wins; a line cut by the bound is dropped), and uses nothing else from it. The
   value is UTF-8 on every platform (the client's Windows build runs with the UTF-8 code page).
3. That value must pass what a typed `client_dir` passes (no control characters, at most 4096 bytes, a full path, an
   existing folder). Inside it the plugin looks for `LegendsOfNorrath` with `data/archetypes/index.dat` in it: by that
   name first, then in any letter case on a case-sensitive file system, comparing the names of no more than 65,536
   entries (a real EverQuest folder has thousands). When that many were looked at without a match and there
   are more, it says the folder has too many entries to search, not that there is none. The folder found passes the
   same checks. A value that cannot be a path (on Windows, text that is not UTF-8) counts as an unusable EverQuest
   folder; an entry whose name cannot be read as text is skipped.

What it does not see: an EverQuest folder given to the client with `--game-dir` or `EQ_GAME_DIR` (not saved), and a
data folder laid out otherwise than `<data>/plugins/<name>/` beside `<data>/hailstone.ini`. Then nothing is found, and
`/lon set client_dir` still works.

`/lon status` and `/lon debug` say which folder is in use and whether it was set or found, or why none was found (the
path is the player's own, shown only in their chat window). The log says only which of the three it was, never the
path. The window's status line asks for `/lon set client_dir` only when nothing was set or found.

## Commands

| Command | |
|---|---|
| `/lon` | open the card window (above); connects when not connected. Without the plugin windows (no `ui` capability) it does what `/lon status` does |
| `/lon status` | whether the server announced a card service; the connection; how far the collection has come in; how many cards and unopened packs and decks you have; the Legends of Norrath folder in use, set or found, or why none was found. Connects when not connected |
| `/lon packs` | your unopened packs and decks, numbered, with their names and how many you have |
| `/lon collection [text]` | how many cards you have, and the first ones whose name, keywords or rules text hold the text (all of them without a text) |
| `/lon card <name or number>` | a card's detail in the chat (above): the exact name first, then a name that starts with the text, then one that holds it; an archetype number works too. Says how many other cards matched |
| `/lon open <index> [count]` | open `count` (default 1, at most 4) of the product with that number in the last `/lon packs` list |
| `/lon redeem <name or number>` | the confirmation for redeeming that loot card (above); nothing is sent yet |
| `/lon redeem confirm` | sends the redeem `/lon redeem` asked about, within 60 seconds of it |
| `/lon set client_dir <path>` | the Legends of Norrath folder, as a full path; `/lon set client_dir` alone clears it, and the plugin finds the folder by itself again |
| `/lon set transport auto\|relay\|tcp` | how to reach the card service (above); counts from the next connection |
| `/lon close` | end the connection |
| `/lon help` | list the commands |
| `/lon debug` | diagnostics: the announcement (host, port, flags, the relay's address without any query), the transport (relay over WebSocket or raw TCP) and its last error, messages the plugin skipped, the last failure, the Legends of Norrath folder (as `/lon status`), the card data |
| `/lon debug card <number>` | the card's own properties as the file holds them, at most 64, and its parent |

Long lists are cut short with "... and N more". When the connection fails, one line says why; the plugin does not
reconnect by itself. Type `/lon` again.

## Settings

`client_dir` and `transport`, saved as `lon.ini` in the plugin's own folder (the folder the client gives the plugin for its
files). Nothing secret is ever written: the session the server hands out is kept in memory only, never logged and never
shown, not even by `/lon debug`. An empty `client_dir` means: find the folder (above).

`host->config_dir` is `<data>/plugins/lon/` whether the add-on manager installed the plugin or it was copied by hand.
The add-on manager replaces and removes only the files a release shipped (`lon.so` or `lon.dll`, `ui/modern/lon.lua`):
`lon.ini` and `ui/modern/cache/` stay through an update and a removal, and an install goes in beside them when the
folder holds no library. It refuses to install over a hand copy that still has its library; deleting just the library
keeps the settings. The client has no other place meant for a plugin's own settings (`server_config_dir` and
`character_config_dir` are per server and per character), so `lon.ini` stays where it is.

## Permissions

The plugin uses `commands` (to add `/lon`), `packets` (to see the server's announcement), `net` (raw TCP and WebSocket
connections through the client), `read` (to tell which server the announcement came from) and `ui` (the card window
and its menu entry). A server must allow them for a player's plugin (the client's `docs/plugins.md`, "Capabilities");
without `ui` the text commands still work.

## Building

On its own, against a checkout of the client (its `sdk/` is the only part used):

```sh
cmake -S . -B build -G Ninja -DHAILSTONE_CLIENT_DIR=../hailstone-client
cmake --build build
ctest --test-dir build          # or build/lon_tests
```

The `sdk/` must have the plugins' WebSockets (`ws_open` in `hailstone_plugin.h`); the configure step stops with a
clear message otherwise.

This gives `build/lon/lon.so` (`lon.dll` on Windows) with the window's Lua beside it in `build/lon/ui/`, and
`build/lon_tests`. zlib is needed. The tests fetch doctest
at the commit the client uses; to build without the network, add `-DFETCHCONTENT_SOURCE_DIR_DOCTEST=<a local doctest
checkout>`, or `-DHAILSTONE_LON_BUILD_TESTS=OFF` to leave the tests out.

Some tests read your own copy of the card game when `LON_CLIENT_DIR` names its folder, and say they skipped the check
otherwise:

```sh
LON_CLIENT_DIR=/path/to/LegendsOfNorrath build/lon_tests
```

Inside the client's tree, as `plugins/lon`, the `CMakeLists.txt` already sets what the client expects of a plugin
folder (`HAILSTONE_LON_LOGIC`, `HAILSTONE_LON_TESTS`, `HAILSTONE_LON_DIR`), but the client does not pick the folder up
today. It would need, beside its blocks for `plugins/nms`: an `add_subdirectory(plugins/lon)` when
`plugins/lon/CMakeLists.txt` exists, `${HAILSTONE_LON_TESTS}` and `${HAILSTONE_LON_LOGIC}` in the `hailstone_tests`
sources, `${HAILSTONE_LON_DIR}` (the folder's `src/`) on its include path, and `plugins/lon/` in its `.gitignore`.

### Layout

```
CMakeLists.txt   the build, on its own or inside the client's tree
src/             the plugin's sources and headers (lon_*.cpp, lon_*.h), flat
tests/           the tests (lon_*_test.cpp, the fake card game server, the test runner's main)
ui/modern/       the card window's Lua (Modern pack), copied beside the library at build time
docs/            this file
```

The sources include each other by name (`#include "lon_wire.h"`); the build puts `src/` on the include path, for the
tests as well.

### The parts

Each part is a `.cpp` and `.h` pair in `src/` (`lon_plugin` is a `.cpp` alone); most have their tests in
`tests/` under the same name (`tests/lon_wire_test.cpp`).

| File | |
|---|---|
| `lon_wire` | the card game's encoding: compact integers, strings, object headers, instance IDs, frames |
| `lon_messages` | the messages the plugin sends and reads |
| `lon_session` | the connection's state machine: login, collection, opening, redeeming |
| `lon_announce` | the server's announcement packet and its relay address |
| `lon_inflate`, `lon_rcc`, `lon_carddata` | the card names and properties from the game's own files |
| `lon_carddetail` | a card made readable: numbers, type line, keywords, rules and flavor text as paragraphs, set names |
| `lon_redeem` | which loot cards may be redeemed, which copy, and the confirmation and answer texts |
| `lon_finddir` | which Legends of Norrath folder is read: the player's `client_dir`, else the one in the EverQuest folder Hailstone's settings name |
| `lon_collection` | a saved collection file |
| `lon_text` | the `/lon` command line and the chat lines |
| `lon_view` | what the card window shows: rows, cards, the collection's filtered and sorted list, counts, the status line, and a revision |
| `lon_artcache` | the window's picture files in `ui/modern/cache/` and their bounds |
| `ui/modern/lon.lua` | the card window (Modern pack): layout only, its data from `lon_view` |
| `lon_transport_host`, `lon_transport_ws`, `lon_plugin` | the glue to the client (not unit tested) |

## Releasing

The add-on's manifest, `hailstone-addon.txt`, is made at release time with the client's tools, not by hand:

```sh
../hailstone-client/tools/make_addon.py --name lon --kind plugin --version <version> --caps commands,packets,net,read,ui \
    --required-tlos none --suggested-tlos none \
    --description "Open your Legends of Norrath card packs from the chat window." \
    --platform linux-x64=build-linux/lon --platform windows-x64=build-win/lon --out release/
../hailstone-client/build/hailstone_sign sign <secret-key-file> release/hailstone-addon.txt
```

The signing key never goes into this repository or onto GitHub.

## Not there yet

- The card face as the game draws it, frame and all (see "The card detail").
- The window in the Gamepad pack.
- Three rarities the game uses have no name in its card filter (70040, 70041, 70047); they show as "Rarity <n>".
- The EQ account name: the client's plugin interface does not give it, so the login sends an empty user name. The
  character name is not sent either.
- Playing matches, trading, the store, challenges between players.
- Redeeming physical items, "choose a loot" cards and EverQuest II loot (see "Redeeming a loot card").
- Saving the collection between sessions: it is received fresh on every connection.
- Sound, macOS.

## Licence

MIT, see [LICENSE](../LICENSE).
