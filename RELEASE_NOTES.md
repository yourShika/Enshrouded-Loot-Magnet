# Enshrouded Loot Magnet v2.1.0

On your own server, the mod now collects for all players without any set-up. Extract two zips into the server folder, start the server,
done: no player keys, no settings file, no profile.

**Deutsch:** Anleitung und Bilder auf der [deutschen Seite](https://github.com/yourShika/Enshrouded-Loot-Magnet/blob/main/README.de.md).

**How far it is tested:** all offline tests pass, also with simulated players and against a copy of the server program (build 27410843).
Also checked on 30 December 2026, on a copy of the server program under Windows without players: start on a clean server, update from
ESL Loader 0.11.0 with old settings kept, the loader's lines in the console output and a clean stop. On 30 December 2026, ESL Loader 0.12.0 and
Loot Magnet Server 2.1.0 ran on a real server in AMP (Linux with Wine); its owner reports that it works there. A server with
many players is not tested. Back up the world of your server first.

**If you only play with the mod on your PC:** nothing changes but how the F9 menu looks on a server.

## Server package

- **For everybody from the start:** ground items, wild plants and enemy corpses. The players install nothing.
- **Chests are off at first,** because there is one of each for all players. You can add them.
- **Exceptions for single players:** switch a player off, or give this player other items or another reach. An own entry wins completely
  over the settings for all.
- **The mod creates `loot_server_settings.json` itself** if it is missing, and never writes over an existing one. Changes still count after
  about two seconds, without a restart.
- **The zip is ready to extract:** everything is below `esl/mods/loot_mod_server/`. It never contains settings, so extracting a newer zip
  over it is the whole update.
- The status says for whom the mod collects. ESL Loader 0.12.0 also writes it to the console of the server.

### Install on a server

1. Stop the server and back up its world. Set up [ESL Loader](https://github.com/yourShika/Enshrouded-Modloader/releases) 0.12.0 or later
   for the server. Its guide has the step for AMP, Linux and Wine.
2. Extract `Enshrouded-Loot-Magnet-Server-v2.1.0-esl.zip` into the server folder, where `enshrouded_server.exe` is.
3. Start the server. The console says "Sammelt für alle Spieler."

### Coming from the server package 2.0.0

Your `loot_server_settings.json` stays and keeps its meaning: only the players listed there. One exception: an entry with
`"enabled": true` that was off in 2.0.0 only because `consent` was missing or the key had capital letters is on now. In the file that came
with ESL Loader 0.11.0 everything is off. To collect for everybody, delete the file, or set `"enabled": true` at the top
and add the part `everyone` ([how](https://github.com/yourShika/Enshrouded-Loot-Magnet/blob/main/docs/server.md#aktualisieren), in German).

**Changed:** a missing file now means "for everybody". Before, it meant "for nobody". To collect for nobody, set `"enabled": false`.

## Menu (F9)

On a server, every row said in red that the switch had no effect. That looked like an error. Now one line at the top says it once, in the
normal colour: *Hier bestimmt der Server, die Schalter gelten nur in deiner Welt* (here the server decides, the switches count only in
your own world). The rows keep their normal descriptions and the switches are drawn pale; you can still switch them for your own world.
This change of the menu was only checked without the game.

## Files

| File | For |
|---|---|
| `Enshrouded-Loot-Magnet-Server-v2.1.0-esl.zip` | a dedicated server: extract it into the server folder, or drag it into the window of ESL Loader (0.12.0 or newer) |
| `Enshrouded-Loot-Magnet-v2.1.0-esl.zip` | your PC: drag it into the window of ESL Loader (0.11.0 or newer) |
| `Enshrouded-Loot-Magnet-v2.1.0-shroudtopia.zip` | your PC with Shroudtopia 0.1.1: extract it into the game folder |

Each zip has a German guide. The SHA-256 is in the `.sha256.txt` file next to it.

## Known limits of the server package

- Loose items and plants only come to players who have the game's own automatic pickup on.
- What a player mined is not collected, because the server can't tell whose it is.
- Guests and visitors get no corpses, chests and plants.
- After a game update, the mod switches itself off if it no longer fits.

Free for non-commercial use only, see `LICENSE`. Unofficial fan project, not affiliated with Keen Games.
