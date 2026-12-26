# Changelog

Newest first. The full notes of each version are with its [release](https://github.com/yourShika/Enshrouded-Loot-Magnet/releases).

## 2.0.0 · 2026-12-27

The mod now stands alone, has an exclusion list and empties corpses without the old wait. It runs with Shroudtopia 0.1.1 as before,
and now also with ESL Loader. Full notes: [RELEASE_NOTES.md](RELEASE_NOTES.md).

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
