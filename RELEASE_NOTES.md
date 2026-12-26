# Enshrouded Loot Magnet v2.0.0

The loot mod now stands alone, has an exclusion list and empties corpses without the old wait. It runs
with [Shroudtopia](https://github.com/s0t7x/shroudtopia/releases) 0.1.1 as before, and now also with the
ESL Loader.

**How far it is tested:** all offline tests pass, and it was played for several hours alone in a world of its own, with
ESL Loader. Harvesting with E held was only tried briefly in the game. Not tried in the game: the package for
Shroudtopia, and the package for servers with real players. Linux, Wine, Proton and AMP are not tested. Back up your
world first.

**New license:** from 2.0.0 on, free for non-commercial use only. Selling it or any other commercial use needs the prior
written permission of yourShika, see `LICENSE`. Version 1.0.0 stays under the MIT License.

## What is new

- **No minimap needed.** The mod draws its own menu (F9) and recognises your player itself. If you use
  Enshrouded Minimap Plus, take 2.0.0 as well: 1.x still has a loot menu of its own.
- **Exclusion list.** What is on it is not collected any more, neither from the ground nor out of corpses,
  chests and plants, and not by the game's own automatic pickup. Pressing E always works.
- **Corpses at once.** A corpse that is ready when you reach it is opened in the third game tick (before:
  after 1 second). The nearest one goes first, and one that is not ready no longer holds up the others.
  In the offline simulation, 30 corpses at once took 0.9 s instead of 4.2 s.
- **Harvesting with E held.** With the first switch on, hold E and the ripe crops around you are harvested, such
  as berry bushes and mushrooms. Growing ones stay. AutolootCoop could do this, 1.0.0 could not.
- **No half stacks.** A loose stack that does not fit completely stays on the ground, also with a menu open
  or every switch off. Before, the rest of it could be lost. Holding E still takes what fits.
- **Loose items on shelves** (`shelf_rays`, off, trial): more tries to see an item behind an edge.
- **Reasons in the log.** One line per corpse and chest with all times, and one line per loose item
  that was left, with the reason.
- **Better with friends.** Mined drops are left when another player is within 15 m.
- **Holding E** adds the game's own pickup within 3.5 m, excluded items too. The mod keeps collecting within
  your radius.
- **Package for dedicated servers** (experimental): collects only for players that the admin has enabled at
  their request.

## Changed settings

`corpse_delay_s` is only used by 1.0.0. The new `extra_corpse_delay_s` (default 0) counts only for enemies
that die in front of you; a wait above 1 second is taken over once. All other settings stay. New:
`filter_game_pickup`, `protect_partial_stacks`, `shelf_rays`, `fast_second_phase`.

## Files

| File | For |
|---|---|
| `Enshrouded-Loot-Magnet-v2.0.0-shroudtopia.zip` | extract into the game folder |
| `Enshrouded-Loot-Magnet-v2.0.0-esl.zip` | drag it into the window of ESL Loader (0.11.0 or newer) |
| `Enshrouded-Loot-Magnet-Server-v2.0.0-esl.zip` | the same for a dedicated server |

Each zip has a German guide. The SHA-256 is in the `.sha256.txt` file next to it. Remove AutolootCoop first.

## Going back to 1.0.0

1.0.0 reads the same `loot_settings.json` and drops the new keys when it saves. It knows no exclusion list
and needs Enshrouded Minimap Plus 1.0.0 again.

## Known limits

- Corpses, chests and plants are taken as a whole: one excluded item in it, and everything stays.
- While the list has entries, a corpse or chest is also left when the mod can't prove what is in it.
- An item that is already flying to you when you exclude it still arrives. Until the mod has recognised your
  player after loading, the game's own pickup is not filtered.
- On someone else's server the mod has no effect. In adventures the game takes the needed rights away, so no
  plants, corpses or chests are looted.
- Row 2 can't see who mined an item.
- Patches are written at game start; activating the mod after a world was loaded needs a game restart.
- After a game update, rows whose checks fail switch themselves off. Back up your world and test row by row.
- The menu text is German only.
