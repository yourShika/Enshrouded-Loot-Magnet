# Troubleshooting

The quickest check: ESL Loader shows on its page *Mods* whether each mod runs and what else is going on. With
Shroudtopia, look at the menu (**F9**) and the log.

## Messages in the menu

The menu text is German. On a server or in someone else's world, one line at the top says *Hier bestimmt der Server, die Schalter
gelten nur in deiner Welt* (here the server decides, the switches count only in your own world). The switches are drawn pale and can
still be switched for your own world. This is no error; what is collected there is set on the server.

Next to each switch stands why it has no effect right now:

| Message | What it means | What to do |
|---|---|---|
| *Noch ohne Wirkung – wird gestartet* | the mod is still starting | wait a moment |
| *Ohne Wirkung, bis das Spiel läuft* | nothing is simulated right now | enter a world |
| *Ohne Wirkung – Spieler nicht erkannt* | your player is not recognised yet | normal for a moment after loading. If it stays, report it with the log |
| *Wirkt erst nach Neustart des Spiels* | the mod was activated after a world was loaded | restart the game |
| *AutolootCoop entfernen* | AutolootCoop or another mod patches the same game code | [remove it](#remove-autolootcoop) |
| *Ausschlussliste beschädigt - Sammeln pausiert* | the exclusion list and its copy can't be read | make a new list in the menu, or repair the file |
| *Fehler (siehe Log)*, *Nicht sicher – deaktiviert* | a check failed, usually after a game update | the `[Loot] disabled` line in the log says which one |
| *Bitte Minimap Plus aktualisieren* | an old Minimap Plus 1.x has a loot menu of its own on F9 | update it to 2.0.0 or later. Until then F8 opens this menu |

## The menu does not open

It opens only while the game is in front, no mouse pointer is visible (so not in the inventory, on the map or in the game menu) and your
player is loaded. It is drawn with normal output (SDR) and with HDR10, not with other kinds of HDR. The log says why in the lines with
`[Loot] menu` or `[Loot] overlay`. More, in German: [menu.md](menu.md#wenn-das-menü-nicht-erscheint).

## A corpse stays full

Look at `end=` in its `[Loot] attempt` line in the log.

| `end=` | Meaning |
|---|---|
| `excluded` | something in it is on your list |
| `no_random_loot_lock` | your list has entries and the mod could not prove what is in it |
| `gave_up` | the game never confirmed. Go away and come back, or press E |

If plants, corpses and chests all stay full, you may be in an adventure or on someone else's server:
[limits](limits.md#solo-host-and-servers).

## Remove AutolootCoop

Quit the game and move these files out of the Enshrouded folder into a backup folder:

- `plugins\AutolootCoop.dll`
- `AutolootCoop.ini`, `AutolootCoop*.txt` and its logs
- `powrprof.dll`, **only** if it is AutolootCoop's plugin loader (32,768 bytes)

## The log

| Loader | File in the Enshrouded folder |
|---|---|
| Shroudtopia | `shroudtopia.log` |
| ESL Loader | `esl\logs\esl-client.log`, or *Hilfe › Protokoll* (help, log) in its window |

All lines of the mod begin with `[Loot]`. After a start there should be:

- `[Loot] status | build=... | sites=8/8 helpers=13/13 | ...` and no `[Loot] conflict` line.
- `[Loot] armed | ...` before you load a world. A `[Loot] disabled ...` line says why a part is off.

While you play:

- `[Loot] attempt kind=corpse ... accept=48 loot=564 ... end=looted`: one line per corpse or chest, with the times in ms since it came
  into reach. Plants have no line of their own; they are counted in `[Loot] activity`.
- `[Loot] item name=- id=0x... reason=...`: why a loose item was left. Common reasons:

| `reason=` | Meaning |
|---|---|
| `sight_blocked` | something is in the way between you and the item |
| `inventory_full` | the game refused it, usually because nothing of it fits into your inventory |
| `partial_stack` | the stack would fit only partly, so it stays whole |
| `excluded` | it is on your list |
| `list_paused` | the exclusion list can't be read, so nothing is collected |
| `other_player_near` | another player is near, so a mined drop is left |

The status, mode and settings lines are explained in the [design notes](loot-menu.md#5-logging). The lines for corpses, chests and loose
items shown there have the older format; what changed in 2.0.0 is in
[9.19](loot-menu.md#919-corpses-loose-items-and-the-exclusion-list-200). For the server package, see
[server.md](server.md#wenn-etwas-nicht-geht), in German.

## Report a problem

Open an [issue](https://github.com/yourShika/Enshrouded-Loot-Magnet/issues/new/choose) with the version of the mod, the loader, the
Enshrouded build number (`build=` in the `[Loot] status` line), what you did, what happened, and the `[Loot]` lines of the log.

**Remove personal data first**, for example your Windows user name in paths. A server log also shows who was where and when. Never post
`seen_players.json` or the file with the enabled players: the keys in them can be traced to Steam accounts.
