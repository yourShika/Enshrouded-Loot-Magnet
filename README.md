<p align="center">
  <img src="docs/images/icon.png" width="112" height="112" alt="Enshrouded Loot Magnet icon: a red magnet with three gold sparks">
</p>

<h1 align="center">Enshrouded Loot Magnet</h1>

<p align="center">
  Auto-loot for Enshrouded: ground items, your own mined drops, enemy corpses and world chests.<br>
  Four switches and an exclusion list in the game, on F9.
</p>

<p align="center">
  <a href="https://github.com/yourShika/Enshrouded-Loot-Magnet/releases"><b>Download</b></a> ·
  <a href="docs/README.md"><b>Documentation</b></a> ·
  <a href="README.de.md"><b>Deutsch</b></a>
</p>

<p align="center">
  <a href="https://github.com/yourShika/Enshrouded-Loot-Magnet/releases"><img alt="Latest release" src="https://img.shields.io/github/v/release/yourShika/Enshrouded-Loot-Magnet?label=release&color=D09C4E"></a>
  <img alt="Windows x64" src="https://img.shields.io/badge/platform-Windows%20x64-3F8579">
  <img alt="Loader: ESL Loader or Shroudtopia 0.1.1" src="https://img.shields.io/badge/loader-ESL%20Loader%20%7C%20Shroudtopia%200.1.1-3F8579">
  <a href="docs/compatibility.md"><img alt="Enshrouded build 27410447" src="https://img.shields.io/badge/Enshrouded%20build-27410447-3F8579"></a>
  <a href="LICENSE"><img alt="Non-commercial license" src="https://img.shields.io/badge/license-non--commercial-15211F"></a>
</p>

> [!NOTE]
> **How far it is tested:** 2.0.0 was played for several hours alone in a world of its own, with ESL Loader. Harvesting with E held
> was only tried briefly in the game, and the package for Shroudtopia was only checked without the game. For the game, 2.1.0 changes only
> how the F9 menu looks on a server, and that was only checked without the game. On 30 December 2026, ESL Loader 0.12.0 and Loot Magnet
> Server 2.1.0 ran on a real server in AMP (Linux with Wine); its owner reports that it works there. A server with many
> players is not tested. Back up your world first.

---

<p align="center">
  <img src="docs/images/menu-switches.png" width="62%" alt="The menu, page Schalter (switches): four rows for ground items, own mined drops, enemies and chests, all switched on">
</p>
<p align="center">
  <img src="docs/images/menu-exclusions.png" width="49%" alt="The menu, page Ausschlüsse (exclusions): items seen last, and three excluded items">
  <img src="docs/images/menu-search.png" width="49%" alt="The menu, page Ausschlüsse: a search for kupfer (copper) with 20 results">
</p>
<p align="center"><sub>The four switches, the exclusion list and its search. Drawn by the mod's own code outside the game. The menu text is
German only.</sub></p>

## What it does

Loot Magnet uses the game's own pickup and loot code, only from a little further away and without pressing E. It replaces
AutolootCoop, which simply collects everything while you walk around.

**Four switches**

- **Everything from the ground** (*Alles vom Boden aufsammeln*, off at first): loose things near you such as dropped items,
  twigs and stones, and wild plants. **Hold E** and the ripe crops around you are harvested too, such as berry bushes and mushrooms.
- **Only what you mined** (*Nur selbst Abgebautes*, on): ore, wood and stone that drop when you mine or chop.
- **Loot enemies** (*Gegner automatisch plündern*, on): the loot of defeated enemies. A corpse that is ready when you reach it
  is opened in the third game tick, and the nearest one goes first.
- **Empty chests and containers** (*Truhen & Behälter leeren*, off): unlocked world chests and containers from a list of 108
  kinds. Never your own storage, merchants, altars or the tombstone.

A change takes effect at once, without a restart, and is saved. The reach of each switch is a
[setting](docs/configuration.md).

**What you don't want stays there**

- **Exclusion list.** What is on it is never collected by itself, and not by the game's own automatic pickup either (you can
  turn that part off). Pressing E always works. In ESL Loader you find the same list as *Nie einsammeln* (never pick up).
- **Search by name.** The German, the English and the internal names count. The mod reads them from your own game files.

**Careful with your items**

- **One loot event per target.** Locked chests stay locked. Tamed, farm and pet animals are never touched.
- **No half stacks.** A loose stack that does not fit completely stays on the ground.
- **No guessing.** If the mod can't verify the game code that a switch needs, that switch turns itself off.
- **No game files changed.** All patches live in memory and end with the game.

**With others**

- **When you host**, it acts only for you, and the other players install nothing.
- **For your own dedicated server** there is a separate package (experimental). Extract it into the server folder, start the server,
  and it collects for all players: ground items, wild plants and enemy corpses. Chests are off at first, and single players can have
  settings of their own ([how](docs/server.md), in German).

## Install

You need **Windows 10 or 11 (x64)**, **Enshrouded** from Steam, the current **Microsoft Visual C++ 2015-2022 Redistributable
(x64)** (most PCs with Steam games have it), and one of two loaders:
[ESL Loader](https://github.com/yourShika/Enshrouded-Modloader) 0.11.0 or later (it was called Enshrouded Modloader before), or
[Shroudtopia](https://github.com/s0t7x/shroudtopia/releases) 0.1.1. Never use both loaders for this mod at the same time.

1. Back up your world and character, and quit Enshrouded.
2. Remove AutolootCoop, if you used it: [which files](docs/troubleshooting.md#remove-autolootcoop). Both mods patch the same game
   code. While AutolootCoop is loaded, Loot Magnet stays off.
3. Install one package:
   - **ESL Loader:** drag `Enshrouded-Loot-Magnet-v2.1.0-esl.zip` into its window and press *Installieren* (install). Don't
     extract it. If you use ESL Loader for the first time, press *ESL Loader einrichten* (set up) on the page *Mods* before that.
   - **Shroudtopia:** extract `Enshrouded-Loot-Magnet-v2.1.0-shroudtopia.zip` into the Enshrouded folder (the one with
     `enshrouded.exe`).
4. Start the game (in ESL Loader with *Spielen*), enter a world and press **F9**.

**On a dedicated server:** set up [ESL Loader](https://github.com/yourShika/Enshrouded-Modloader/releases) 0.12.0 or later for the server,
extract `Enshrouded-Loot-Magnet-Server-v2.1.0-esl.zip` into the server folder (the one with `enshrouded_server.exe`) and start the
server. To update, extract the newer zip over it; your settings stay.

Each zip has a German guide (`ANLEITUNG`). Your settings of 1.0.0 are kept; ESL Loader copies them over from Shroudtopia. If
Shroudtopia still loads the old Loot Magnet, switch it off on the page *Andere Loader* (other loaders) of ESL Loader.
No other mod is needed. If you use [Enshrouded Minimap Plus](https://github.com/yourShika/Enshrouded-Minimap-Plus), take
version 2.0.0 or later: 1.x still has a loot menu of its own on F9.

**Uninstall:** in ESL Loader, press *…* next to the mod and then *Entfernen …* (remove). With Shroudtopia, delete
`mods\loot_mod` while the game is closed. Your settings and the exclusion list are in that folder too.

## Keys

| Key | What it does |
|---|---|
| F9 | open and close the menu; Esc closes it too |
| Arrow up / down | select |
| Space | turn the selected switch on or off |
| Tab | change between the switches and the exclusion list |
| Letters and digits | search in the exclusion list |
| Enter | exclude the selected item, or allow it again |

While the menu is open, only its own keys are taken from the game. On the exclusion page these are also the letters, so you
can't walk with WASD there. You can choose another key than F9 ([how](docs/configuration.md#loot_menujson)). All keys and
messages: [docs/menu.md](docs/menu.md), in German.

## Good to know

- **It works where the world runs:** in your own world, alone or as host. In someone else's world
  and on a server the switches in the menu do not count: there the server decides what is collected.
- **In adventures** the game takes the needed rights from everybody, so no plants, corpses or chests are looted there.
- **Corpses, chests and plants are taken as a whole.** If one item in them is on your list, everything stays in them.
- **The mod can't see who mined an item.** If another player is within 15 m, mined drops are left.
- **While you hold E**, the mod keeps collecting within your radius. In addition, the game picks up loose items within 3.5 m
  by its own rules: excluded ones too, and of a stack only what fits, so the rest can be lost. The same goes until the mod
  has recognised your player after loading, and always for items that the game itself throws to you.
- **An item that is already flying to you** when you exclude it still arrives. Until the mod has recognised your player, the
  game picks things up as usual, excluded items too.
- **Activate the mod before you start the game.** The patches are written once, before the first world.
- **After a game update**, switches whose checks fail turn themselves off. Back up first and
  [test one switch at a time](docs/compatibility.md#after-a-game-update).

The complete list, with the finer rules: [docs/limits.md](docs/limits.md).

## Documentation

| | |
|---|---|
| [Configuration](docs/configuration.md) | every setting, its range and its file |
| [Limits](docs/limits.md) | exclusion list rules, multiplayer, what is left alone |
| [Compatibility](docs/compatibility.md) | game builds, game updates, how the mod works |
| [Troubleshooting](docs/troubleshooting.md) | menu messages, the log, reporting a problem |
| [The menu](docs/menu.md), [the server package](docs/server.md) | in German |
| [Changelog](CHANGELOG.md) | what changed in each version |

Something does not work? Try [Troubleshooting](docs/troubleshooting.md), then
[open an issue](https://github.com/yourShika/Enshrouded-Loot-Magnet/issues/new/choose).

[docs/](docs/README.md) has the rest.

## Build

You need Visual Studio 2022 with *Desktop development with C++*. This builds, tests and packs everything into `dist\`:

```powershell
powershell -ExecutionPolicy Bypass -File .\build-release.ps1
```

More in [docs/building.md](docs/building.md).

## Credits

- **AutolootCoop 1.6.0** by TakeyaSaito and **Auto Loot Plus** by cw (both MIT): the technique (the magnet hook sites and the
  use of the game's interaction events) and the corpse, creature and plant GUID tables, which are compiled in. No AutolootCoop
  code is copied.
- **[Shroudtopia](https://github.com/s0t7x/shroudtopia)** (MIT, Copyright (c) 2024 Miguel Oppermann): the mod interface header
  `include/shroudtopia.h`.
- **[Enshrouded Minimap Plus](https://github.com/yourShika/Enshrouded-Minimap-Plus)** and the
  **[Enshrouded Minimap](https://github.com/elxokker/Enshrouded-minimap)** by elxokker it builds on (MIT): menu, drawing and
  Vulkan layer come from there.
- **Keen Games** for Enshrouded.

All notices: [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md), also in every zip.

## License

Copyright (c) 2026 yourShika, [non-commercial license](LICENSE), from version 2.0.0 on:

- **Allowed:** use, copy and change it for yourself, free of charge.
- **Only with prior written permission of yourShika:** selling it, paid products or services, work for clients, SaaS and every
  other commercial use. To ask, open an issue.
- Work of others and the files in `sdk/` stay under the MIT License, and so does version 1.0.0.

**Game data:** the template GUIDs, item numbers and internal names in `tools/lootdata/` and `src/loot/loot_tables.h`, and the
code addresses and byte patterns in the sources and docs, identify data and code of Enshrouded, which are the property of Keen
Games. They are included only for interoperability and will be removed on request.

**Unofficial fan project**, not affiliated with or endorsed by Keen Games. It patches the running game in memory. Use it at your
own risk, and back up your world and character. The authors are not responsible for lost items, saves or bans.
