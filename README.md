# Enshrouded Loot Magnet

**Auto-loot for Enshrouded with four live switches and an exclusion list: ground items, your own mined drops, enemy corpses and world chests. Its own menu opens with F9.**

[![License: MIT](https://img.shields.io/badge/license-MIT-green.svg)](LICENSE)
[![Enshrouded build](https://img.shields.io/badge/Enshrouded%20build-27410447-8a6d3b.svg)](#compatibility-and-game-updates)
[![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078d6.svg)](#requirements)
[![Loader](https://img.shields.io/badge/loader-Shroudtopia%200.1.1%20or%20Enshrouded%20Modloader-5b4636.svg)](#requirements)

Loot Magnet uses the game's own pickup and loot code, only from a little further away and without
pressing E, and only for **your** player. Every switch takes effect at once, without a restart, and
is saved. It replaces AutolootCoop, which simply collects everything while you walk around.

Since version 2.0.0 it needs no other mod: it draws its menu and recognises your player itself.

> **Version 2.0.0 is not tested in the game yet.** The offline tests pass; the game test is open.
> Back up your world and character first.

## Contents

- [Features](#features)
- [Requirements](#requirements)
- [Installation](#installation)
- [Controls](#controls)
- [Exclusion list](#exclusion-list)
- [Configuration](#configuration)
- [Solo, host and servers](#solo-host-and-servers)
- [Known limits](#known-limits)
- [How it works](#how-it-works)
- [Compatibility and game updates](#compatibility-and-game-updates)
- [Building from source](#building-from-source)
- [Troubleshooting](#troubleshooting)
- [Credits](#credits)
- [License, game data and disclaimer](#license-game-data-and-disclaimer)
- [Deutsch](#deutsch)

## Features

| # | Row (menu label) | What it collects | Default |
|---|---|---|---|
| 1 | **Alles vom Boden aufsammeln** (everything from the ground) | Everything loose on the ground near you (dropped items, twigs, stones, ...) and wild plants | off |
| 2 | **Nur selbst Abgebautes** (only what you mined) | Ore, wood and stone that drop when you mine or chop, within the drop radius | **on** |
| 3 | **Gegner automatisch plündern** (loot enemies) | The loot of defeated enemies | **on** |
| 4 | **Truhen & Behälter leeren** (empty chests and containers) | Unlocked world chests and containers from an allow-list of 108 templates; never your own storage, merchants, altars or the tombstone | off |

- **Exclusion list:** what is on it is never collected by itself, not by the mod and, if you want,
  not by the game's own automatic pickup either. Pressing E always works.
- **Corpses without waiting:** a corpse that is ready when you reach it is opened in the third game
  tick instead of after a second, and the nearest one goes first.
- **Item safety first:** every target gets at most one loot event, locked chests stay locked,
  tamed, farm and pet animals are never touched, a stack that does not fit completely stays on the
  ground, and a row whose game code can't be verified switches itself off instead of guessing.
- **Multiplayer aware:** when you host, it acts only for you.
- **No game files changed:** all patches live in memory and end with the game.

The menu text is German only.

## Requirements

- **Windows 10/11 x64** and **Enshrouded** (Steam). See [Compatibility](#compatibility-and-game-updates).
- One of the two loaders:
  - the **Enshrouded Modloader** (0.9.0 or later) with its launcher, or
  - **[Shroudtopia](https://github.com/s0t7x/shroudtopia/releases)** 0.1.1.
- **Microsoft Visual C++ 2015-2022 Redistributable (x64)**, current version. Most PCs with Steam games have it.
- **AutolootCoop removed.** Both mods patch the same game code. While AutolootCoop is loaded, Loot
  Magnet stays off.
- **Enshrouded Minimap Plus** is optional. If you use it, take version 2.0.0: 1.x still has a loot menu
  of its own on F9.

## Installation

| File | For |
|---|---|
| `Enshrouded-Loot-Magnet-v2.0.0-esl.zip` | the launcher of the Enshrouded Modloader: *Paket installieren*, choose the zip, don't extract it |
| `Enshrouded-Loot-Magnet-v2.0.0-shroudtopia.zip` | Shroudtopia: extract into the Enshrouded folder (the one with `enshrouded.exe`) |
| `Enshrouded-Loot-Magnet-Server-v2.0.0-esl.zip` | a dedicated server, see [below](#solo-host-and-servers) |

1. Quit Enshrouded.
2. Remove AutolootCoop, if you used it. Move these files into a backup folder:
   `plugins\AutolootCoop.dll`, `AutolootCoop.ini`, `AutolootCoop*.txt`, the logs, and `powrprof.dll`
   **only** if it is AutolootCoop's plugin loader (32,768 bytes).
3. Install one of the two client packages. Never use both loaders for this mod at the same time.
4. Start the game, enter a world and press **F9**.

Each zip has a German guide (`ANLEITUNG`). Your settings of 1.0.0 are kept; the launcher copies them
over from Shroudtopia.

**Uninstall:** in the launcher, or delete `mods\loot_mod` while the game is closed.

## Controls

**F9** opens and closes the menu, Esc closes it. The arrow keys select, Space switches a row, Tab
changes between the switches and the exclusion list. While the menu is open, only its own keys are
taken from the game. All keys, the search field and the messages are described in
[`docs/menu.md`](docs/menu.md) (German).

## Exclusion list

- Corpses and chests can only be taken as a whole. If one item in them is on the list, **everything
  stays in them**. The game rolls random loot only when a corpse or chest is opened, so the mod may
  have to open it first; it then takes nothing. The same source is not tried again, even if you
  change the list later. E works.
- For wild plants the mod knows what each one gives. Those it doesn't know are left while the list has
  entries.
- What can't be read counts as excluded while the list has entries.
- An item that is already flying to you when you add it still arrives.
- Until the mod has recognised your player after loading, the game's own pickup is not filtered.
- While you **hold E**, loose items follow only the game's own rules.
- A damaged list never counts as empty: the mod uses the last good copy, or collects nothing.

## Configuration

The switches and the list belong into the menu. Everything else is in the launcher under
*Einstellungen*, or in the files: `mods\loot_mod\` with Shroudtopia, `esl\config\<profile>\loot_mod\`
with the Enshrouded Modloader. They are re-read about once a second.

### `loot_settings.json`

Values out of range are clamped, with one log line. Keys the mod doesn't know are kept.

| Key | Default | Range | Meaning |
|---|---|---|---|
| `version` | `1` | | Format version of the file; don't change it |
| `ground_pickables` | `false` | | Row 1 |
| `mined_drops` | `true` | | Row 2 |
| `enemy_corpses` | `true` | | Row 3 |
| `world_chests` | `false` | | Row 4 |
| `ground_radius_m` | `8.0` | 2 - 15 | Radius of row 1, in metres |
| `drops_radius_m` | `8.0` | 2 - 15 | Radius of row 2 |
| `corpse_radius_m` | `6.0` | 2 - 12 | Radius of row 3 |
| `chest_radius_m` | `4.0` | 2 - 8 | Radius of row 4 |
| `extra_corpse_delay_s` | `0.0` | 0 - 5 | Extra wait for enemies that die in front of you. Never for corpses that already lie there |
| `filter_game_pickup` | `true` | | The exclusion list also stops the game's own automatic pickup |
| `protect_partial_stacks` | `true` | | Leave a stack that does not fit completely, also with every switch off. Loose items then come one after the other. What can still go wrong: [design notes](docs/loot-menu.md), 9.19 |
| `hide_hold_e_prompt` | `true` | | Hide the "hold E" prompt while row 1 is on and the exclusion list is empty |
| `fast_second_phase` | `false` | | Trial: empty a corpse as soon as its loot is proven to be rolled, not after 0.5 s |
| `shelf_rays` | `false` | | Trial: more tries to see items on shelves and behind edges |
| `debug_logging` | `false` | | More lines in the log |
| `corpse_delay_s` | `1.0` | 0 - 5 | Only used by 1.0.0. A value above 1 becomes `extra_corpse_delay_s` once |

Version 1.0.0 can still read this file. When it saves, it drops the keys it doesn't know.

`loot_menu.json` (key and place of the menu) and `loot_exclusions.json` are described in
[`docs/menu.md`](docs/menu.md).

## Solo, host and servers

- **Solo and hosting:** the game simulates the world on your PC, so the mod works. It only ever acts
  for your own player.
- **Rights:** plants, corpses and chests need three of the game's player rights (AccessInventories,
  EditBase, EditWorld). Without them nothing is looted there, so the mod never takes what the game
  wouldn't let you take with E. In **adventures** the game takes these rights from everybody.
- **Someone else's world or a dedicated server:** the server does the looting, so the rows have no
  effect there. You can still change the switches.
- **Your own dedicated server:** the server package (experimental) collects for players that the admin
  has enabled **at their request**. Nobody is enabled at first, the players install nothing, and nothing
  changes for the others. See its guide.

## Known limits

- **Row 2 can't see who mined an item.** If another player is within 15 m, mined drops are left.
- **One loot event per target.** What doesn't fit into your inventory stays there; take it with E. If
  opening a corpse is never confirmed, the mod gives up after three tries and tries again only after you
  have left its radius.
- **Row 3** never touches a corpse another player has open, and leaves tamed, farm and pet animals, fish
  and two kinds of skeleton bones to you.
- **Row 4** doesn't open chests with a key, water, toggle, buff or daytime lock, or whose lock needs a
  right you don't have. It may take items that you put into a world chest yourself, once per chest and
  world session.
- If you press E on the same corpse or chest, the mod may empty it first and the loot screen may close.
- Stones and twigs close to a base are not picked up (the game skips them there). Thrown torches, taming
  bait, item stacks with their own inventory and live fish are left to the game.
- The game takes a stack that fits only partly, and the rest can be lost. The mod prevents that, also while
  a menu or the map is open and with every switch off. The game's rule applies while you hold E, until the
  mod has recognised your player after loading, and always to items that the game itself throws to you.
- If the mod can't read the interact key (never seen), the list no longer holds for the game's own pickup
  until you restart the game. The menu then shows an error on the first two switches.
- **Patches are written once, at game start, before the first world.** If the mod is activated later,
  restart the game.

## How it works

`loot_mod.dll` finds the game code it needs by system name, byte pattern and function-start checks,
never by fixed addresses, and verifies the original bytes before it patches anything. It writes the
patches once, before the first world, while the other game threads are paused for a few milliseconds.

- **Rows 1 and 2** extend the game's own item magnet: a larger search box and pickup range for the items
  that the switches and the list allow.
- **Rows 3 and 4 and wild plants** use the game's own interaction events, exactly what pressing E would
  send, after checks on rights, locks, owners, the item tables and the list.
- The menu is drawn through a small Vulkan layer (`loot_layer.dll`) that is only active in the game.
- To log the game build, the DLL reads `<steamapps>\appmanifest_1203620.acf`, read only.

The full design, every rule and the history of each game build are in [`docs/loot-menu.md`](docs/loot-menu.md).

## Compatibility and game updates

| Enshrouded build | Status |
|---|---|
| 27410447 | Offline: every site and helper is found (`plan_check` 8/8 and 13/13). **Game test open** |
| 27234833, 27093864, 27063612, 27054636 | The same offline checks pass. 1.0.0 was used on 27234833 |
| 26430625 and older | Nothing resolves; the mod changes nothing |

The mod doesn't go by the build number. On any build it arms every row whose checks all pass and switches
the others off. A build that passes has still not been tested. **After every game update:**

1. Back up your world and character.
2. Optional, before starting the game: build `tools\plan_check.exe` and run it on the new
   `enshrouded.exe`. Exit code 0 means every feature resolved.
3. In the log, check the `[Loot] armed` line and the build number in `[Loot] status`.
4. Test row 2 alone first, then row 1, then row 3, and row 4 last.

## Building from source

Visual Studio 2022 with *Desktop development with C++* (MSVC v143, Windows 10/11 SDK). Optional:
Python 3 (checks the generated tables), node 22.15 or later (test of the item names). Without them
these checks are left out, and the end of the output says so.

```powershell
git clone https://github.com/yourShika/Enshrouded-Loot-Magnet.git
cd Enshrouded-Loot-Magnet
powershell -ExecutionPolicy Bypass -File .\build-release.ps1            # build, test, pack
powershell -ExecutionPolicy Bypass -File .\build-release.ps1 -LowPriority -GameExe "<Enshrouded folder>\enshrouded.exe"
```

It builds every `loot_*.vcxproj`, checks versions, imports and local paths, runs the offline tests and
writes the zips with their SHA-256 to `dist\`. With the same compiler version, the
same commit gives the same zips, byte by byte, in any folder.

| Path | Contents |
|---|---|
| `src/loot/` | The engine (sites, patches, magnet hooks, interaction pass) and the client mod |
| `src/menu/`, `src/overlay/`, `src/layer/`, `src/config/`, `src/catalog/` | Menu, drawing, Vulkan layer, exclusion list, item names |
| `src/server/` | The mod for dedicated servers |
| `src/loot/loot_tables.h` | Generated tables (corpses, creatures, plants and what they give, chests) |
| `include/`, `sdk/` | Interfaces of the two loaders |
| `packaging/` | Manifests, settings pages and guides of the packages |
| `tools/` | `plan_check`, table generators and their sources |
| `tests/` | Offline tests, see [`tests/README.md`](tests/README.md) |

## Troubleshooting

The log is `shroudtopia.log` in the Enshrouded folder, or `esl\logs\esl-client.log`. After a start:

- `[Loot] status | build=... | sites=8/8 helpers=13/13 | ...` and no `[Loot] conflict` line.
- `[Loot] armed | ...` before you load a world. A `[Loot] disabled ...` line says why a part is off.
- `[Loot] attempt kind=corpse ... accept=48 loot=564 ... end=looted`: one line per corpse, chest or
  plant, with the times in ms since it came into reach.
- `[Loot] item name=- id=0x... reason=...`: why a loose item was left.

**"Fehler (siehe Log)" or "Nicht sicher – deaktiviert".** A check failed, usually after a game update.
The `[Loot] disabled` line says which one.

**A corpse stays full.** Look at `end=` of its line. `excluded`: something in it is on your list.
`no_random_loot_lock`: your list has entries and the mod could not prove what is in it. `gave_up`: the
game never confirmed; go away and come back, or press E.

**Report a problem:** open an [issue](https://github.com/yourShika/Enshrouded-Loot-Magnet/issues) with
the Enshrouded build number, what you did, what happened, and the `[Loot]` lines of the log. Remove
anything personal first (for example your Windows user name in paths).

## Credits

- **AutolootCoop 1.6.0** by TakeyaSaito and **Auto Loot Plus** by cw (both MIT): the technique (the
  magnet hook sites and the use of the game's interaction events) and the corpse, creature and plant
  GUID tables, which are compiled in. No AutolootCoop code is copied.
- **[Shroudtopia](https://github.com/s0t7x/shroudtopia)** (MIT, Copyright (c) 2024 Miguel Oppermann):
  the mod interface header `include/shroudtopia.h`.
- **[Enshrouded Minimap Plus](https://github.com/yourShika/Enshrouded-Minimap-Plus)** and the
  **[Enshrouded Minimap](https://github.com/elxokker/Enshrouded-minimap)** by elxokker it builds on
  (MIT): menu, drawing and Vulkan layer come from there.
- **Keen Games** for Enshrouded.

All notices: [`docs/LICENSE-THIRD-PARTY.md`](docs/LICENSE-THIRD-PARTY.md), also in every zip.

## License, game data and disclaimer

- Code: [MIT](LICENSE), Copyright (c) 2026 yourShika.
- **Game data:** the template GUIDs, item numbers and internal names in `tools/lootdata/` and
  `src/loot/loot_tables.h`, and the code addresses and byte patterns in the sources and docs, identify
  data and code of Enshrouded, which are the property of Keen Games. They are included only for
  interoperability and will be removed on request.
- **Disclaimer:** this is an unofficial fan project, not affiliated with or endorsed by Keen Games. It
  patches the running game in memory. Use it at your own risk, and back up your world and character. The
  authors are not responsible for lost items, saves or bans.

## Deutsch

**Enshrouded Loot Magnet** sammelt in Enshrouded automatisch ein, mit vier Schaltern: alles vom Boden
(aus), nur selbst Abgebautes (an), Gegner plündern (an) und Truhen und Behälter leeren (aus). Das Menü
öffnest du mit **F9**. Was du nicht haben willst, setzt du dort auf die Ausschlussliste. Andere Mods
sind seit Version 2.0.0 nicht mehr nötig.

**Version 2.0.0 ist im Spiel noch nicht getestet.** Sichere vorher Welt und Charakter.

**Installieren:** Spiel beenden und AutolootCoop entfernen. Mit dem Enshrouded Modloader: im Launcher
„Paket installieren“ wählen und `Enshrouded-Loot-Magnet-v2.0.0-esl.zip` auswählen. Mit Shroudtopia:
`Enshrouded-Loot-Magnet-v2.0.0-shroudtopia.zip` in den Spielordner entpacken. Nie beides zusammen. In
jeder Zip-Datei liegt eine Anleitung.

**Gut zu wissen**

- Der Mod wirkt in deiner eigenen Welt, allein oder als Gastgeber, und nur für dich. Auf fremden Servern
  wirkt er nicht. In Abenteuern gibt es keine Pflanzen, Leichen und Truhen, weil das Spiel dort die
  Rechte entzieht.
- Liegt in einer Leiche, Truhe oder Pflanze etwas Ausgeschlossenes, bleibt sie ganz liegen. Mit E kannst
  du sie immer leeren.
- Was beim Ausschließen schon zu dir fliegt, kommt noch an. Bis der Mod nach dem Laden deinen Spieler
  erkannt hat, sammelt das Spiel wie gewohnt, auch Ausgeschlossenes.
- Hältst du E gedrückt, gelten für lose Gegenstände nur die Regeln des Spiels.
- Passt ein Stapel nicht ganz in den Rucksack, bleibt er liegen, auch bei offenem Menü oder offener Karte
  und wenn alle Schalter aus sind. Hältst du E, nimmt das Spiel, was passt, und der Rest kann verloren
  gehen. Dasselbe gilt, bis der Mod nach dem Laden deinen Spieler erkannt hat, und immer für Dinge, die
  das Spiel selbst zu dir fliegen lässt.
- Für eigene Server gibt es ein Zusatzpaket (Versuch): Es sammelt nur für Spieler, die der Verwalter auf
  deren Wunsch freigegeben hat.

Probleme bitte als [Issue](https://github.com/yourShika/Enshrouded-Loot-Magnet/issues) mit den
`[Loot]`-Zeilen aus dem Protokoll melden. Inoffizielles Fanprojekt, nicht mit Keen Games verbunden.
Nutzung auf eigene Gefahr.
