# Compatibility and game updates

## Enshrouded builds

| Build | Status of 2.1.0 |
|---|---|
| 27410447 | Offline: every site and helper is found (`plan_check` 8/8 and 13/13) |
| 27234833, 27093864, 27063612, 27054636 | The same offline checks pass. 1.0.0 was used on 27234833 |
| 26430625 and older | Nothing resolves; the mod changes nothing |

How far it was tried in the running game is in the note at the top of the [README](../README.md).

The server package is made for the dedicated server build 27410843. What was checked there is in
[server.md](server.md#was-geprüft-ist), in German.

The mod doesn't go by the build number. On any build it arms every row whose checks all pass and switches the others off. A build that
passes has still not been tested.

## After a game update

1. Back up your world and character.
2. Optional, before starting the game: build `plan_check` ([how](building.md#plan_check)) and run
   `build\tests\plan_check.exe` on the new `enshrouded.exe`. Exit code 0 means every feature resolved.
3. In the log, check the `[Loot] armed` line and the build number in `[Loot] status`
   ([where the log is](troubleshooting.md#the-log)).
4. Test row 2 (mined) alone first, then row 1 (ground), then row 3 (enemies), and row 4 (chests) last.

## Loaders

| Loader | Notes |
|---|---|
| [ESL Loader](https://github.com/yourShika/Enshrouded-Modloader) 0.11.0 or later (called Enshrouded Modloader before) | package with `-esl` in its name, dragged into the window of ESL Loader |
| [Shroudtopia](https://github.com/s0t7x/shroudtopia/releases) 0.1.1 | package with `-shroudtopia` in its name, extracted into the game folder |

Never use both loaders for this mod at the same time. The server package needs ESL Loader 0.12.0 or later.

If Shroudtopia still loads its copy, ESL Loader leaves its own out. Switch the old one off on the page *Andere Loader* (other
loaders) of ESL Loader. That step was checked with copies of the real files, not in the game yet.

## Other mods

- **AutolootCoop** has to go: both mods patch the same game code. While it is loaded, Loot Magnet stays off.
  [Which files to remove](troubleshooting.md#remove-autolootcoop).
- **[Enshrouded Minimap Plus](https://github.com/yourShika/Enshrouded-Minimap-Plus)** is optional since 2.0.0. If you use it, take its
  version 2.0.0 or later: 1.x still has a loot menu of its own on F9. Version 1.0.0 of Loot Magnet still needs Minimap Plus 1.0.0.

## Going back to 1.0.0

1.0.0 runs with Shroudtopia only and reads the same `loot_settings.json`. It drops the new keys when it saves, knows no exclusion list,
and needs Enshrouded Minimap Plus 1.0.0 again. Copy your settings folder first.

## How it works

`loot_mod.dll` finds the game code it needs by system name, byte pattern and function-start checks, never by fixed addresses, and
verifies the original bytes before it patches anything. It writes the patches once, before the first world, while the other game threads
are paused for a few milliseconds.

- **Rows 1 and 2** extend the game's own item magnet: a larger search box and pickup range for the items that the switches and the list
  allow.
- **Rows 3 and 4 and wild plants** use the game's own interaction events, exactly what pressing E would send, after checks on rights,
  locks, owners, the item tables and the list.
- **The menu** is drawn through a small Vulkan layer (`loot_layer.dll`) that is only active in the game.
- **The game build** in the log comes from `<steamapps>\appmanifest_1203620.acf`, read only.
- **The item names** in the menu come from your own game files, read only, and are kept in `item_catalog.json`.

The full design, every rule and the history of each game build are in the [design notes](loot-menu.md).
