# Enshrouded Loot Magnet

**Auto-loot for Enshrouded with four live switches: ground items, your own mined drops, enemy corpses and world chests, toggled in game with F9.**

[![License: MIT](https://img.shields.io/badge/license-MIT-green.svg)](LICENSE)
[![Enshrouded build](https://img.shields.io/badge/Enshrouded%20build-27234833-8a6d3b.svg)](#compatibility-and-game-updates)
[![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078d6.svg)](#requirements)
[![Shroudtopia mod](https://img.shields.io/badge/loader-Shroudtopia-5b4636.svg)](#requirements)

<p align="center">
  <img src="docs/images/loot-menu.png" alt="The F9 loot menu with its four rows" width="600">
</p>

Loot Magnet is a [Shroudtopia](#requirements) mod (`mods\loot_mod\loot_mod.dll`). It uses
the game's own pickup and loot code, only from a little further away and without pressing E,
and only for **your** player. Every switch takes effect at once, without a restart, and is
saved. It replaces AutolootCoop, which simply collects everything while you walk around.

The menu is drawn by its companion mod
**[Enshrouded Minimap Plus](https://github.com/yourShika/Enshrouded-Minimap-Plus)**, which is
**required** (see [Without the minimap](#without-the-minimap)).

## Contents

- [Features](#features)
- [Requirements](#requirements)
- [Installation](#installation)
- [Controls](#controls)
- [Configuration](#configuration)
- [Solo, host and online servers](#solo-host-and-online-servers)
- [Known limits](#known-limits)
- [How it works](#how-it-works)
- [Compatibility and game updates](#compatibility-and-game-updates)
- [Building from source](#building-from-source)
- [Troubleshooting and FAQ](#troubleshooting-and-faq)
- [Credits](#credits)
- [License, game data and disclaimer](#license-game-data-and-disclaimer)
- [Deutsch](#deutsch)

## Features

| # | Row (menu label) | What it collects | Default |
|---|---|---|---|
| 1 | **Alles vom Boden aufsammeln** (everything from the ground) | Everything loose on the ground near you (dropped items, twigs, stones, ...) and wild plants | off |
| 2 | **Nur selbst Abgebautes** (only what you mined) | Ore, wood and stone that drop when you mine or chop, within the drop radius | **on** |
| 3 | **Gegner automatisch plündern** (loot enemies) | The loot of defeated enemies, a short moment after they die | **on** |
| 4 | **Truhen & Behälter leeren** (empty chests and containers) | Unlocked world chests and containers from an allow-list of 108 templates; never your own storage, merchants, altars or the tombstone | off |

- **Live switches:** F9 opens the menu next to the minimap; changes apply within about 0.1 s.
- **Item safety first:** every target gets at most one loot event, locked chests stay locked,
  tamed, farm and pet animals are never touched, and a row whose game code can't be verified
  switches itself off instead of guessing ("fail closed").
- **Multiplayer aware:** when you host, it acts only for you, and in row 2 only for drops that
  are nearer to you than to any other player.
- **Settings file** with radii and the corpse delay, re-read once a second.
- **No game files changed:** all patches live in memory and end with the game. The only
  file the mod writes is its own `loot_settings.json`.

<p align="center">
  <img src="docs/images/loot-menu-with-minimap.png" alt="The loot menu above the minimap of Enshrouded Minimap Plus" width="420">
</p>

The menu shows why a row has no effect right now, for example when the minimap hasn't seen
your player yet, on an online server, or when a row was switched off because a check failed:

<p align="center">
  <img src="docs/images/loot-menu-states.png" alt="Three menu states: player not recognised, online server, and rows switched off after a failed check" width="900">
</p>

The menu text is German only in v1.0.0 (the pictures are offline renders of the in-game menu).

## Requirements

- **Windows 10/11 x64** and **Enshrouded** (Steam). Tested on build **27234833**; see
  [Compatibility](#compatibility-and-game-updates).
- The **[Shroudtopia mod loader](https://github.com/s0t7x/shroudtopia/releases)**
  (`winmm.dll` and `shroudtopia.dll` in the Enshrouded folder, plus its `shroudtopia.json`).
  Tested with Shroudtopia **0.1.1**.
- **[Enshrouded Minimap Plus](https://github.com/yourShika/Enshrouded-Minimap-Plus) v1.0.0**
  (`mods\minimap_mod`). Both DLLs must come from the same release generation (shared block
  layout 4).
- **Microsoft Visual C++ 2015-2022 Redistributable (x64)**. Most PCs with Steam games have it.
- **AutolootCoop removed.** Both mods patch the same game code. While AutolootCoop is loaded,
  Loot Magnet stays off and every row shows "AutolootCoop entfernen".

## Installation

1. **Quit Enshrouded** (check that no `enshrouded.exe` is left in Task Manager).
2. **Install Enshrouded Minimap Plus** first, if you haven't yet (see its README).
3. **Remove AutolootCoop**, if you used it. Move, don't delete, these files out of the
   Enshrouded folder into a backup folder:
   `plugins\AutolootCoop.dll` (then the empty `plugins` folder), `AutolootCoop.ini`,
   `AutolootCoop.log`, `AutolootCoop-README.txt`, `AutolootCoop-LootList.txt`,
   `PluginLoader.log` and `powrprof.dll`. Move `powrprof.dll` **only** if it is AutolootCoop's
   plugin loader (32,768 bytes, the same file as in the AutolootCoop download). Windows has a
   system DLL with the same name. Don't touch `winmm.dll`, `shroudtopia.dll` or `shroudtopia.json`.
4. **Download** `Enshrouded-Loot-Magnet-v1.0.0.zip` from the
   [Releases](https://github.com/yourShika/Enshrouded-Loot-Magnet/releases) page.
5. **Copy the `mods` folder** from the zip into the Enshrouded folder (the one with
   `enshrouded.exe`; in Steam: right-click Enshrouded, *Manage*, *Browse local files*):

   ```text
   <Enshrouded folder>\
   ├── enshrouded.exe
   ├── winmm.dll                 Shroudtopia loader
   ├── shroudtopia.dll           Shroudtopia loader
   ├── shroudtopia.json          loader settings (the loader adds the loot_mod block)
   ├── shroudtopia.log           log of the loader and all mods
   └── mods\
       ├── minimap_mod\          Enshrouded Minimap Plus
       │   └── ...
       └── loot_mod\
           ├── loot_mod.dll
           ├── mod.json
           ├── LICENSE-THIRD-PARTY.md
           └── loot_settings.json   (created on the first start)
   ```

   The zip also has `Enshrouded-Loot-Magnet-INSTALL.txt` (short install guide) and
   `Enshrouded-Loot-Magnet-LICENSE.txt` in its root. They are only documentation and don't
   need to be copied; the prefix keeps them apart from other mods' files if you extract
   the whole zip into the game folder.

6. **Start the game.** On the first start the loader adds this block to `shroudtopia.json`,
   and the mod writes `loot_settings.json` with the defaults:

   ```json
   "loot_mod": { "active": true }
   ```

7. In a world, press **F9**. Check the rows, then play. Look at
   [What the log should show](#what-the-log-should-show) once.

**Uninstall:** quit the game and delete `mods\loot_mod`. The menu then shows "Beute-Mod nicht
geladen" on every row; the minimap keeps working.

## Controls

| Key | Action |
|---|---|
| **F9** | Open or close the loot menu (key set by Minimap Plus, see below) |
| Up / Down (Numpad 8 / 2) | Select a row |
| Space or Enter (Numpad 5) | Switch the selected row |
| 1 - 4 | Switch a row directly |
| Esc | Close the menu |

While the menu is open only these keys are taken from the game; WASD and the mouse keep
working. The menu closes by itself when the world map, the inventory or any other screen
with a mouse cursor opens, on a loading screen and when the game loses focus. Change the
switches during play.

## Configuration

### `mods\loot_mod\loot_settings.json`

Owned by the mod, created on the first start, re-read once a second (edits apply live).
The four switches are normally set with the menu, which writes them back to this file.
Values out of range are clamped, with one log line.

| Key | Default | Range | Meaning |
|---|---|---|---|
| `version` | `1` | | Format version of the file. The mod always writes 1; don't change it |
| `ground_pickables` | `false` | | Row 1: everything loose on the ground, plus wild plants |
| `mined_drops` | `true` | | Row 2: drops of mined or chopped resources near you |
| `enemy_corpses` | `true` | | Row 3: loot defeated enemies |
| `world_chests` | `false` | | Row 4: unlocked world chests and containers (allow-list) |
| `ground_radius_m` | `8.0` | 2 - 15 | Pickup radius of row 1, in metres |
| `drops_radius_m` | `8.0` | 2 - 15 | Pickup radius of row 2 |
| `corpse_radius_m` | `6.0` | 2 - 12 | Radius of row 3 |
| `chest_radius_m` | `4.0` | 2 - 8 | Radius of row 4 |
| `corpse_delay_s` | `1.0` | 0 - 5 | Wait before a corpse is opened; its loot follows about 0.5 s later |
| `hide_hold_e_prompt` | `true` | | Hide the "hold E" prompt for loose items while row 1 is on |
| `debug_logging` | `false` | | Timing and count lines in the log every 15 s |

### `shroudtopia.json`

| Block | Key | Default | Meaning |
|---|---|---|---|
| `loot_mod` | `active` | `true` | `false` turns the mod off (the menu shows "Beute-Mod nicht geladen") |
| `minimap_mod` | `loot_menu_key` | `"F9"` | Key that opens the menu. F1, F12, the minimap toggle key (`toggle_key`, F10), Numpad * and unknown names fall back to F9 (or F8 if the minimap uses F9) |

### Without the minimap

Loot Magnet can't work alone in v1.0.0. Minimap Plus draws the menu **and** tells the loot
mod which player in the world is yours (from the game's local-player data); the loot mod
never acts for a player it hasn't proven to be you. Without Minimap Plus:

- `loot_mod.dll` still loads, writes its status to the log, creates `loot_settings.json` and
  re-reads it once a second. The switches can only be changed in that file.
- It can still write its patches during the first 45 s after the game starts (there is no
  minimap heartbeat to wait for).
- As soon as you are in a world, every row stays paused, so **nothing is collected**. The
  log says `[Loot] mode solo ... rows paused: no current sample of our own player`.

## Solo, host and online servers

- **Solo and hosting:** the game simulates the world on your PC, so the mod works. It only
  ever acts for your own player. When you host with guests, row 2 takes only drops that are
  nearer to you than to any other player, and the menu says "Host – gilt nur für dich".
- **Rights check:** wild plants and rows 3 and 4 need three of the game's player rights
  (AccessInventories, EditBase, EditWorld). Without all of them, or if they aren't known,
  nothing is looted there, so the mod never takes what the game wouldn't let you take with E.
  In **adventures** the game takes these rights from everybody, so the mod loots no plants,
  bodies or chests there.
- **Online servers** (someone else's, or a dedicated server, your own too): the server does
  the looting, and this mod only runs in your game, so the rows have no effect ("Hier ohne
  Wirkung – nur in deiner Welt"). You can still change and save the switches. The mod doesn't
  run on a dedicated server.
- **Many players:** if more than 16 different players show up within seconds, every row
  pauses for 10 minutes, because guests can no longer be told apart.

## Known limits

- **Row 2 can't see who mined an item.** It takes drop-class items within `drops_radius_m`
  (when hosting: only those nearer to you than to any other player).
- **One try per target.** Each body, plant and chest gets at most one loot event (chests: once
  per world session, also if opening fails). What doesn't fit into your inventory stays there;
  take it with E.
- **Nearly full inventory, rows 1 and 2:** the game takes a loose item if at least part of
  the stack fits, and then removes the whole item. The unmodded game does the same at close
  range; these rows do it from further away. Keep some slots free.
- **Row 3** never loots a corpse another player has open, never touches tamed, farm or pet
  animals, and leaves fish and two kinds of skeleton bones to you.
- **Row 4** doesn't open chests with a key, water, toggle, buff or daytime lock, or whose lock
  needs a right you don't have (a key lock is fine once unlocked). It takes random loot only
  after the game has created it. It may take items that you put into a world chest yourself,
  once per chest and world session.
- If you press E on the same body or chest, the mod may empty it first and the loot screen
  may close.
- Stones and twigs close to a base are not picked up (the game skips them there). Thrown
  torches, thrown taming bait, item stacks with their own inventory and live fish are left
  to the game.
- **Patches are written once, at game start, before the first world.** If the mod is
  activated after a world was loaded, the rows show "Wirkt erst nach Neustart des Spiels":
  restart the game.
- The menu text is German only.

## How it works

`loot_mod.dll` finds the game code it needs by system name, byte pattern and function-start
checks, never by fixed addresses, and verifies the original bytes before it patches anything.
It writes the patches once, before the first world, while the other game threads are paused
for a few milliseconds.

- **Rows 1 and 2** extend the game's own item magnet (the code that pulls items in when you
  walk over them): a larger search box and pickup range for the item classes the row allows.
- **Rows 3 and 4 and wild plants** use the game's own interaction events
  (AcceptOfferedInteractionEvent and LootInteractionEvent), exactly what pressing E would
  send, after checks on rights, locks, owners and the item tables.
- The two DLLs talk through a small named shared-memory block (`include/embervale_loot_shared.h`):
  the minimap sends key presses and your player's position, the loot mod answers with the
  saved, available and active rows and the reason for each.
- To log the game build (`build=` in the `[Loot] status` line), the DLL reads
  `<steamapps>\appmanifest_1203620.acf`, Steam's manifest for Enshrouded, read only. If it
  isn't there (for example outside Steam), the build is logged as unknown; nothing else
  depends on it.

The full design, every rule and the history of each game-build port are in
[`docs/loot-menu.md`](docs/loot-menu.md).

## Compatibility and game updates

| Enshrouded build | Status |
|---|---|
| 27234833 | Used in game with the same sources (rows armed with sites 8/8, ground items and mined drops collected); the release binary differs only in name and version metadata. `plan_check` resolves every feature (sites 8/8, helpers 13/13) |
| 27093864, 27063612, 27054636 | Supported; covered by the offline plan tests (`tests/README.md`) |
| 26430625 and older | Nothing resolves; the mod changes nothing |

The mod doesn't go by the build number. On any build it arms every row whose checks all
pass and switches the others off ("Fehler (siehe Log)"). A build that passes has still not
been tested. **After every game update:**

1. Back up your world and character.
2. Optional, before starting the game: build `tools\plan_check.exe` (see
   [Building](#building-from-source)) and run it on the new `enshrouded.exe`. Exit code 0
   means every feature resolved.
3. In the log, check the `[Loot] armed` line and the build number in `[Loot] status`.
4. Test row 2 alone first, then row 1 with one plant of each kind, then row 3, and row 4
   last. Switch a row off as soon as something looks wrong, and report it.

## Building from source

Requirements: Visual Studio 2022 with *Desktop development with C++* (MSVC v143, Windows 10/11
SDK). Optional: Python 3 (checks the generated tables).

```powershell
git clone https://github.com/yourShika/Enshrouded-Loot-Magnet.git
cd Enshrouded-Loot-Magnet
powershell -ExecutionPolicy Bypass -File .\build-release.ps1            # build, test, pack
powershell -ExecutionPolicy Bypass -File .\build-release.ps1 -LowPriority -GameExe "<Enshrouded folder>\enshrouded.exe"
```

`build-release.ps1` builds `build\x64\Release\mods\loot_mod.dll`, runs the offline tests
(`loot_core_test --no-exe`, the table generator check and, with `-GameExe`, `plan_check`),
checks that the DLL contains no local paths, packs `dist\Enshrouded-Loot-Magnet-v1.0.0.zip` and
writes the SHA256 of the zip and the DLL to `dist\Enshrouded-Loot-Magnet-v1.0.0.sha256.txt`.
Only MSBuild:

```powershell
MSBuild loot_mod.vcxproj /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=v143
```

| Path | Contents |
|---|---|
| `src/loot/` | The mod: plan (site resolution), patches, magnet hooks, interaction pass, mode and settings |
| `src/loot/loot_tables.h` | Generated GUID tables (corpses, creatures, plants, chests) |
| `include/` | Shroudtopia mod interface, shared block with the minimap |
| `tools/lootdata/` | Table sources; `tools/gen_loot_tables.py` generates `loot_tables.h` |
| `tools/rebuild_lootdata.py`, `tools/read_kfc_chunks.js` | Rebuild and check the chest, pet and bait lists from the game data after an update |
| `tools/plan_check.cpp` | Offline check of a game exe |
| `tests/` | Offline tests, see [`tests/README.md`](tests/README.md) |
| `docs/loot-menu.md` | Design notes and implementation log |

The full core test (about 68,000 checks) needs copies of four specific `enshrouded.exe`
builds, which are not part of this repository; `tests/README.md` lists them.

## Troubleshooting and FAQ

### What the log should show

The log is `<Enshrouded folder>\shroudtopia.log`. After a start with Minimap Plus:

- `[Loot] status | build=27234833 ... | sites=8/8 helpers=13/13 | ...` and no `[Loot] conflict` line.
- `[Loot] armed | magnet=0x... | loose=ok pass=ok lock=ok prompt=ok body=ok roll=ok ...` before
  you load a world. A `[Loot] disabled ...` line says why a part is off.
- After spawning: `[Loot] mode solo ... proof=id`, and with a row on
  `[Loot] rights=0x3F may_loot=1`. In a local world, `[Loot] mode client` must never appear.
- `[Minimap] loot menu | ... | shared=ok` from Minimap Plus.

**Every row says "Beute-Mod nicht geladen".** `loot_mod` isn't loaded or is inactive: check that
`mods\loot_mod\loot_mod.dll` exists, that `"active": true` is set for `loot_mod`, and that the
log has `[Loot]` lines. `[Loot] shared block layout mismatch` means that the two mods come from
different releases.

**"AutolootCoop entfernen".** AutolootCoop (or its `powrprof.dll` loader) is still in the game
folder. See [Installation](#installation), step 3.

**"Ohne Wirkung – Spieler nicht erkannt".** Normal for a fraction of a second after spawning.
If it stays, check that Minimap Plus shows your player and that its log has
`local_player_filter=` with a value (not `unknown`).

**"Wirkt erst nach Neustart des Spiels".** The mod was activated after a world was loaded.
Restart the game.

**"Fehler (siehe Log)" or "Nicht sicher – deaktiviert".** A check failed, usually after a game
update. The `[Loot] disabled` line says which one. Please report it.

**Does it work in multiplayer?** When you host, yes, for you only. On someone else's server or
a dedicated server, no (the server loots).

**Can it lose items?** It uses the game's own pickup and loot code. Known edge cases are listed
in [Known limits](#known-limits). Keep inventory space free and back up your world after a game
update.

**How do I report a problem?** Open an
[issue](https://github.com/yourShika/Enshrouded-Loot-Magnet/issues) with the Enshrouded build
number, what you did, what happened, and the `[Loot]` and `[Minimap]` lines of
`shroudtopia.log`. Remove anything personal from the log first (for example your Windows user
name in paths).

## Credits

- **AutolootCoop 1.6.0** by TakeyaSaito and **Auto Loot Plus** by cw (both MIT): the technique
  (the magnet hook sites and the use of the game's interaction events) and the corpse, creature
  and plant GUID tables, which are compiled in. No AutolootCoop code is copied. Notices:
  [`docs/LICENSE-THIRD-PARTY.md`](docs/LICENSE-THIRD-PARTY.md).
- **[Shroudtopia](https://github.com/s0t7x/shroudtopia)** (MIT, Copyright (c) 2024 Miguel
  Oppermann): the mod loader that loads this mod, and its mod interface header
  `include/shroudtopia.h`. Notice: [`docs/LICENSE-THIRD-PARTY.md`](docs/LICENSE-THIRD-PARTY.md).
- **[Enshrouded-minimap](https://github.com/elxokker/Enshrouded-minimap)** by elxokker (MIT):
  the minimap that Enshrouded Minimap Plus builds on.
- **Keen Games** for Enshrouded.

## License, game data and disclaimer

- Code: [MIT](LICENSE), Copyright (c) 2026 yourShika. Third-party notices:
  [`docs/LICENSE-THIRD-PARTY.md`](docs/LICENSE-THIRD-PARTY.md) (also in the release zip).
- **Game data:** the template GUIDs and internal names in `tools/lootdata/` and
  `src/loot/loot_tables.h`, and the code addresses and byte patterns in the sources and docs,
  identify data and code of Enshrouded, which are the property of Keen Games. They are
  included only for interoperability and will be removed on request. The picture of the
  minimap shows map data from the game.
- **Disclaimer:** this is an unofficial fan project, not affiliated with or endorsed by Keen
  Games. It patches the running game in memory. Use it at your own risk, in single-player or
  in worlds you host, and back up your world and character. The authors are not responsible
  for lost items, saves or bans.

## Deutsch

**Enshrouded Loot Magnet** sammelt in Enshrouded automatisch ein, mit vier Schaltern, die du
im Spiel mit **F9** umschaltest: alles vom Boden (aus), nur selbst Abgebautes (an), Gegner
plündern (an) und Truhen & Behälter leeren (aus). Die Änderung wirkt sofort und wird
gespeichert.

**Voraussetzungen:** Windows x64, Enshrouded (getestet mit Build 27234833), der
[Shroudtopia-Mod-Loader](https://github.com/s0t7x/shroudtopia/releases) (getestet mit 0.1.1) und **[Enshrouded Minimap Plus](https://github.com/yourShika/Enshrouded-Minimap-Plus)
v1.0.0** (zeichnet das Menü und erkennt deinen Spieler; ohne sie sammelt der Mod nichts).
AutolootCoop muss entfernt sein.

**Installation:** Spiel beenden, AutolootCoop-Dateien aus dem Spielordner in einen
Sicherungsordner verschieben, den Ordner `mods` aus `Enshrouded-Loot-Magnet-v1.0.0.zip` in den
Enshrouded-Ordner kopieren (dort, wo `enshrouded.exe` liegt), Spiel starten, in der Welt **F9**
drücken. Einstellungen (Radien, Verzögerung) stehen in `mods\loot_mod\loot_settings.json`.

**Gut zu wissen:** Der Mod wirkt nur in deiner eigenen Welt (Solo oder als Host, dann nur für
dich), nicht auf fremden oder dedizierten Servern. Abenteuer-Welten: keine Pflanzen, Leichen
oder Truhen (das Spiel entzieht dort die Rechte). Halte Inventarplätze frei und sichere nach
einem Spiel-Update zuerst Welt und Charakter. Probleme bitte als
[Issue](https://github.com/yourShika/Enshrouded-Loot-Magnet/issues) mit den `[Loot]`-Zeilen aus
`shroudtopia.log` melden. Inoffizielles Fan-Projekt, nicht mit Keen Games verbunden; Nutzung auf
eigene Gefahr.
