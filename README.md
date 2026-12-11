# Legends of Norrath for Hailstone

Open your Legends of Norrath card packs and look through your cards without leaving EverQuest.

This is a plugin for the [Hailstone](https://github.com/projecthailstone/hailstone-client) client. Type `/lon` in the
game and a card window opens.

> **This is early work.** You can open packs, browse your collection and read your cards. You cannot play matches
> yet. See "What it cannot do yet" below.

## What you can do

- **Open packs and decks.** See which ones you have and open them with one click.
- **See what you got.** The cards from your last pack are shown with their pictures.
- **Browse your collection.** Search by name or by card text, filter by rarity or set, and sort the list.
- **Read a card.** Click a card to see its cost, numbers, keywords, rules text and flavor text.
- **Redeem a loot card** for an item in EverQuest. Read the warning below first.

## What you need

1. **The Hailstone client.**
2. **A server that runs the card game.** Not every server does. If yours does not, `/lon` tells you so.
   Your server must also allow player plugins. If `/lon` is an unknown command, it does not.
3. **Your own copy of Legends of Norrath.** This is the `LegendsOfNorrath` folder that came with EverQuest. The
   plugin reads the card names, texts and pictures from it. It finds the folder by itself. It never changes anything
   in that folder.

Good to know:

- Some servers offer the card game only through a secure web connection. That needs a newer Hailstone version
  that can make this kind of connection for plugins. At the time of writing, no released version of Hailstone can.
- The card window is made for the Modern UI pack. With another pack you can still use the chat commands.

## Installing

> **This is a test version, for Linux and Windows.** The Linux version has been tried in the game. The
> Windows version has only been built: nobody has run it yet.

**With Hailstone's add-on manager**

1. Start Hailstone. On the login screen, open **Add-ons**.
2. Paste this link in the link box under the list of add-ons, then press **Look**:
   `https://github.com/allhopeislost/hailstone-lon`
3. Read what the plugin asks to do, then press **Install**.

**By hand**, if you built the plugin yourself. [docs/development.md](docs/development.md) explains how. Building
needs Hailstone source code that is not in a release yet.

1. Close Hailstone.
2. Copy the `lon` folder from inside the `build` folder (`build/lon`) into the `plugins` folder of your Hailstone
   folder.

**From a copy by hand to the add-on manager.** The add-on manager does not install over a copy you put in by hand.
Delete only `lon.so` (`lon.dll` on Windows) from `plugins/lon` in your Hailstone folder, then install. Your settings
in that folder are kept.

**Updates** keep your settings.

## Your Legends of Norrath folder

You normally do not have to type anything. The plugin looks in the EverQuest folder you picked in Hailstone, and
uses the `LegendsOfNorrath` folder in it. `/lon status` shows which folder it uses.

If your Legends of Norrath folder is somewhere else, the plugin cannot find it. `/lon status` then says "not found".
Tell the plugin where it is. That is the folder with a `data` folder and `cards.rcc` in it. Type this in the chat
window, with your own folder:

```
/lon set client_dir /home/you/Games/LegendsOfNorrath
```

On Windows a folder looks like `C:\Games\LegendsOfNorrath`.

A folder you set always wins. To let the plugin find it by itself again, type `/lon set client_dir` with nothing
after it.

## Using it

Type `/lon` in the chat window. You can also pick Legends of Norrath from the Plugins list in the EQ menu.

The window connects by itself. It does not ask for a password: the server already knows who you are.

The window has three tabs:

| Tab | What it shows |
|---|---|
| **Packs** | Your unopened packs and decks. Click Open to open one. |
| **Last opened** | The cards from the pack you just opened. |
| **Collection** | Everything you own, with a search box, filters and sorting. |

**Reading a card.** Click any card to see it in full. Use Previous and Next, or the left and right arrow keys, to
step through the list. Close or Esc brings you back.

**The coloured borders** show how rare a card is: dark grey is common, silver is uncommon, gold is rare, and a
bright border is a foil (shiny) card.

**Resizing.** Drag an edge or corner of the window. The size is remembered.

## Redeeming a loot card

A loot card stands for an item in EverQuest. Redeeming it asks the server to give you that item.

> **Warning: this has not been tried on a live server yet.** Redeeming uses up one copy of the card and cannot be
> undone. It is possible that you lose the card and get no item. Try it first with a card you can miss.

How it works:

1. Click a loot card in your collection.
2. Click **Redeem**. The window tells you exactly what will happen.
3. Click Redeem again to confirm. Nothing is sent before that.

What to expect:

- The plugin tells you whether the server accepted or refused it.
- If no clear answer comes, the plugin says the outcome is **not known**. Check your collection before you try again.
  That one card is then locked for 5 minutes, so the same request cannot go out twice by accident.
- The plugin never retries by itself.
- If you have copies you can trade and copies you cannot, a copy you cannot trade is used first.

Only loot cards for EverQuest can be redeemed. Cards for EverQuest II, cards for physical items and "choose a loot"
cards are refused, and the window says why.

## Chat commands

Most things the window does can also be done from the chat window. `<number>`, `<text>` and `<name>` are
placeholders: type your own, without the `<` and `>`.

| Command | What it does |
|---|---|
| `/lon` | Open the card window. |
| `/lon status` | Show whether you are connected and how many cards and packs you have. |
| `/lon packs` | List your unopened packs and decks, numbered. |
| `/lon open <number>` | Open the pack with that number. Type `/lon packs` first to see the numbers. |
| `/lon collection <text>` | Search your collection. |
| `/lon card <name>` | Show a card's details in the chat. |
| `/lon redeem <name>` | Ask to redeem a loot card. Nothing is sent yet. |
| `/lon redeem confirm` | Confirm the redeem, within 60 seconds. |
| `/lon close` | Disconnect. |
| `/lon help` | List the commands. |

## If something does not work

| What you see | What to do |
|---|---|
| "This server has not announced a card game service" | Your server does not run the card game, or has not told the client about it yet. Log in again and retry. |
| "The card service is reached through its wss:// relay, which needs a Hailstone version with WebSocket support for plugins" | Your server offers the card game only through a secure web connection, and your Hailstone version cannot make one for plugins. You need a newer version. |
| Numbers instead of card names, and no pictures | The plugin did not find your Legends of Norrath folder. `/lon status` says why. Set it with `/lon set client_dir <your folder>` (see "Your Legends of Norrath folder"). |
| The connection failed | The plugin does not reconnect by itself. Type `/lon` again. |
| The window does not open | The card window needs the Modern UI pack. The chat commands work without it. |

For a closer look, `/lon debug` prints details you can pass on when you report a problem. It never shows your
login details or any password.

## Your privacy

- The plugin asks for no password and stores none.
- It connects only to the card game service your server announces, and to the address that service sends it on to.
  It does this only after you type `/lon` or open the card window.
- It reads one setting from Hailstone's own settings file (`hailstone.ini`): where your EverQuest folder is. It uses
  that only to look for the Legends of Norrath folder in it. It uses nothing else from that file and never changes
  it.
- It saves two settings in its own folder: where your Legends of Norrath folder is, if you set it, and how to
  connect.
- It keeps copies of the card pictures in a `cache` folder (`ui/modern/cache` in the plugin's folder). You can delete
  the `cache` folder; it is made again.

## What it cannot do yet

- Play matches, against the computer or against other players.
- Build or edit decks.
- Trade cards, or use the store.
- Show a card the way the original game draws it, with its frame.
- Redeem EverQuest II loot, physical items or "choose a loot" cards.
- Work in the Gamepad UI pack.
- Run on macOS.

## For developers

How it works inside, what is confirmed and what is not, the full command list, and how to build and release it:
[docs/development.md](docs/development.md).

The plugin is written from scratch. It does not contain, load or start the original game.

## Licence

MIT, see [LICENSE](LICENSE).
