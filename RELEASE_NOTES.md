# Enshrouded Loot Magnet v1.0.0

First public release. Auto-loot for Enshrouded as a Shroudtopia mod (`mods\loot_mod\loot_mod.dll`)
with four switches that you toggle in game with **F9**:

| # | Row | Default |
|---|---|---|
| 1 | Everything loose on the ground, plus wild plants | off |
| 2 | Only your own mined and chopped drops | on |
| 3 | Loot defeated enemies | on |
| 4 | Empty unlocked world chests and containers (allow-list, never your own storage) | off |

It uses the game's own pickup and loot code, only for your player, and replaces AutolootCoop.
Switches apply at once and are saved; radii and the corpse delay are in
`mods\loot_mod\loot_settings.json`.

## Requirements

- Windows 10/11 x64, Enshrouded (Steam). **Tested build: 27234833.** Builds 27093864, 27063612
  and 27054636 are covered by the offline plan tests.
- The [Shroudtopia mod loader](https://github.com/s0t7x/shroudtopia/releases) (`winmm.dll` +
  `shroudtopia.dll`), tested with Shroudtopia 0.1.1.
- **Enshrouded Minimap Plus v1.0.0** (required: it draws the F9 menu and identifies your player;
  without it the loot mod collects nothing).
- Microsoft Visual C++ 2015-2022 Redistributable (x64).
- AutolootCoop removed (both patch the same game code).

## Install

1. Quit Enshrouded.
2. Install Enshrouded Minimap Plus v1.0.0, if you haven't yet.
3. If you used AutolootCoop, move its files out of the game folder (see the README; move
   `powrprof.dll` only if it is AutolootCoop's 32,768-byte plugin loader).
4. Copy the `mods` folder from `Enshrouded-Loot-Magnet-v1.0.0.zip` into the Enshrouded folder
   (the one with `enshrouded.exe`). You get `mods\loot_mod\loot_mod.dll`, `mod.json` and
   `LICENSE-THIRD-PARTY.md`. `Enshrouded-Loot-Magnet-INSTALL.txt` and
   `Enshrouded-Loot-Magnet-LICENSE.txt` in the zip root are documentation only.
5. Start the game, enter a world and press **F9**.

Uninstall: delete `mods\loot_mod` while the game is closed. No game file is changed.

## Known limits

- Only in your own world (solo, or as host, then only for you). No effect on someone else's
  server or on a dedicated server; it doesn't run on a dedicated server.
- In adventures the game removes the needed player rights, so no plants, bodies or chests are
  looted there.
- Each body, plant and chest gets one loot event; what doesn't fit stays there.
- With a nearly full inventory, rows 1 and 2 can lose the rest of a partly taken stack (the
  game does the same at close range). Keep slots free.
- Row 2 can't see who mined an item; when hosting it takes drops nearer to you than to others.
- Patches are written at game start; activating the mod after a world was loaded needs a
  game restart.
- After a game update, rows whose checks fail switch themselves off. Back up your world,
  check the `[Loot] armed` line in `shroudtopia.log`, and test row by row.
- Menu text is German only.

## Checksums (SHA256)

See the release assets; the values are also listed in the release description.
