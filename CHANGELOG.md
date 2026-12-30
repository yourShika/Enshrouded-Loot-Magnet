# Changelog

Newest first. The full notes of each version are with its [release](https://github.com/yourShika/Enshrouded-Loot-Magnet/releases).

## 2.1.0 · 2026-12-30

The server package works without any set-up: extract it, start the server, and it collects for all players. For the game only the look
of the F9 menu on a server changed. Full notes: [RELEASE_NOTES.md](RELEASE_NOTES.md).

**Server package**

- **For everybody.** The new part `everyone` in `loot_server_settings.json` counts for every player without an entry of their own. An own
  entry wins completely, also one that is off or has a mistake.
- **No file needed.** If `loot_server_settings.json` is missing, the mod creates it: ground items, wild plants and enemy corpses for
  everybody, chests off. Before, a missing file meant that nobody was on. An existing file is never written over.
- A settings file of 2.0.0 keeps its meaning: without `everyone`, only the listed players count.
- `consent` is optional, and the key of a player may have capital letters. An entry with `"enabled": true` that was off in 2.0.0 only because
  of one of these is on now.
- The zip now contains the mod below `esl/mods/loot_mod_server/`. Extract it into the server folder, or drag it into the window of ESL
  Loader 0.12.0 or later. A newer zip over it is the whole update, because settings are never in it.
- The status says for whom it collects, and the log line of an accepted settings file has `everyone on` or `everyone off`.

**Menu (F9)**

- On a server, one line at the top now says, in the normal text colour, that the server decides there and that the switches count only
  in your own world. The rows keep their normal descriptions and the switches are drawn pale; you can still switch them for your own
  world. Before, a red line on every row looked like an error. Only checked without the game.

## 2.0.0 · 2026-12-27

The mod now stands alone, has an exclusion list and empties corpses without the old wait. It runs with Shroudtopia 0.1.1 as before,
and now also with ESL Loader. Full notes: [release 2.0.0](https://github.com/yourShika/Enshrouded-Loot-Magnet/releases/tag/v2.0.0).

**New**

- **No minimap needed.** The mod draws its own menu (F9) and recognises your player itself. If you use Enshrouded Minimap Plus, take
  2.0.0 as well.
- **Exclusion list.** What is on it is not collected any more, neither from the ground nor out of corpses, chests and plants, and not by
  the game's own automatic pickup. Pressing E always works.
- **Corpses at once.** A corpse that is ready when you reach it is opened in the third game tick (before: after 1 second), and the
  nearest one goes first.
- **Harvesting with E held.** While you hold E, the ripe crops around you are harvested, such as berry bushes and mushrooms, as
  AutolootCoop did. Needs the first switch.
- **No half stacks.** A loose stack that does not fit completely stays on the ground. Holding E still takes what fits.
- **Loose items on shelves** (`shelf_rays`, off, trial): more tries to see an item behind an edge.
- **Reasons in the log:** one line per corpse and chest with all times, and one per loose item that was left.
- **Package for dedicated servers** (experimental): collects only for players that the admin has enabled at their request.

**Changed**

- New license: free for non-commercial use only, see [LICENSE](LICENSE). Version 1.0.0 stays under the MIT License.
- Mined drops are left when another player is within 15 m.
- While you hold E, the mod keeps collecting loose items within your radius, as in 1.0.0. Within 3.5 m the game also picks up by its
  own rules, excluded items too.
- The `activity` line in the log ends with `key_held=`, `crops_refused=` and `crops_sent=`.
- `corpse_delay_s` is only used by 1.0.0. The new `extra_corpse_delay_s` (default 0) counts only for enemies that die in front of you; a
  wait above 1 second is taken over once.
- New settings: `filter_game_pickup`, `protect_partial_stacks`, `shelf_rays`, `fast_second_phase`. All others stay.

## 1.0.0 · 2026-12-09

First public release, for Shroudtopia 0.1.1. Tested on Enshrouded build 27234833.
[Download and notes](https://github.com/yourShika/Enshrouded-Loot-Magnet/releases/tag/v1.0.0) ·
[its README](https://github.com/yourShika/Enshrouded-Loot-Magnet/tree/v1.0.0)

- Four switches in the game with F9: everything from the ground, only what you mined, loot enemies, empty chests and containers.
- Only for your own player, in your own world or as host. Replaces AutolootCoop.
- Switches apply at once and are saved. Radii and the corpse delay are in `loot_settings.json`.
- Needs Enshrouded Minimap Plus 1.0.0, which draws the menu and recognises your player.
