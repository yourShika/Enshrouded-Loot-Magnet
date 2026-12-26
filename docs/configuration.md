# Configuration

The switches and the exclusion list belong into the menu (**F9**). Everything else is in ESL Loader under *Einstellungen* (settings)
next to the mod, or in the files below. The exclusion list is there too, as *Nie einsammeln* (never pick up). The mod reads the files
again about once a second, so a change needs no restart.

## Where the files are

| Loader | Folder |
|---|---|
| Shroudtopia | `mods\loot_mod\` in the Enshrouded folder |
| ESL Loader | `esl\config\<profile>\loot_mod\` in the Enshrouded folder |

| File | Contents |
|---|---|
| `loot_settings.json` | switches, reach and options |
| `loot_menu.json` | key and place of the menu |
| `loot_exclusions.json` | the exclusion list |

## `loot_settings.json`

Values out of range are clamped, with one log line. Keys the mod doesn't know are kept.

The rows are the four switches of the menu, from top to bottom.

**Switches**

| Key | Default | Meaning |
|---|---|---|
| `ground_pickables` | `false` | Row 1: everything loose on the ground, and wild plants; ripe crops while you hold E |
| `mined_drops` | `true` | Row 2: drops of what is mined or chopped |
| `enemy_corpses` | `true` | Row 3: the loot of defeated enemies |
| `world_chests` | `false` | Row 4: unlocked world chests and containers |

**Reach, in metres**

| Key | Default | Range | Meaning |
|---|---|---|---|
| `ground_radius_m` | `8.0` | 2 - 15 | Radius of row 1 |
| `drops_radius_m` | `8.0` | 2 - 15 | Radius of row 2 |
| `corpse_radius_m` | `6.0` | 2 - 12 | Radius of row 3 |
| `chest_radius_m` | `4.0` | 2 - 8 | Radius of row 4 |

**Options**

| Key | Default | Range | Meaning |
|---|---|---|---|
| `filter_game_pickup` | `true` | | The exclusion list also stops the game's own automatic pickup |
| `protect_partial_stacks` | `true` | | Leave a stack that does not fit completely, also with every switch off. Loose items then come one after the other. What can still go wrong: [design notes](loot-menu.md#919-corpses-loose-items-and-the-exclusion-list-200), "Partial stacks" |
| `hide_hold_e_prompt` | `true` | | Hide the "hold E" prompt while row 1 is on and the exclusion list is empty |
| `extra_corpse_delay_s` | `0.0` | 0 - 5 | Extra wait in seconds for enemies that die in front of you. Never for corpses that already lie there |
| `fast_second_phase` | `false` | | Trial: empty a corpse as soon as its loot is proven to be rolled, not after 0.5 s |
| `shelf_rays` | `false` | | Trial: more tries to see items on shelves and behind edges |
| `debug_logging` | `false` | | More lines in the log |

**Only for the file format and for 1.0.0**

| Key | Default | Range | Meaning |
|---|---|---|---|
| `version` | `1` | | Format version of the file; don't change it |
| `corpse_delay_s` | `1.0` | 0 - 5 | Only used by 1.0.0. A value above 1 becomes `extra_corpse_delay_s` once |

Version 1.0.0 can still read this file. When it saves, it drops the keys it doesn't know.

## `loot_menu.json`

| Key | Default | Meaning |
|---|---|---|
| `menu_key` | `"F9"` | `F2` to `F11`, `F13` to `F24`, `Insert`, `Delete`, `Home`, `End`, `PageUp`, `PageDown` or `Backspace`. `F1`, `F12` and Num `*` are not allowed |
| `position` | `"left-center"` | `left-center`, `left-top`, `left-bottom`, `center` or `right-center` |

- `F7` and `F10` work, but Enshrouded Minimap Plus uses them too. The log then has a note.
- `Delete`, `PageUp`, `PageDown` and `Backspace` already do something on the exclusion page. If one of them is your menu key, only
  **Esc** closes the menu there.
- If the file is damaged, F9 is used in this session, and the file stays as it is. If you delete it, it is created again at the next
  start.
- If there is no `loot_menu.json` yet, the mod takes over the old menu key of 1.0.0 (`loot_menu_key` in `shroudtopia.json`) once.

## `loot_exclusions.json`

Use the menu or ESL Loader (*Nie einsammeln*) for the list. The file holds at most 1024 items, and only the `id` of each one counts. The mod keeps a
last good copy next to it (`loot_exclusions.json.bak`). A damaged list never counts as empty: the mod uses that copy, or it collects
nothing until the list is repaired.

To empty the list, use *Liste zurücksetzen* in the menu. If you only delete the file, the list comes back from the copy.

The format and an example are in [menu.md](menu.md#die-datei-loot_exclusionsjson), in German.

## Switching the menu's drawing off

Set the environment variable `DISABLE_YOURSHIKA_LOOT_OVERLAY_LAYER=1`. The switches are then only in `loot_settings.json`.

## Settings of the server package

They are separate: see [server.md](server.md#die-datei), in German.
