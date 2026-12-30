# Enshrouded Loot Magnet auf dem eigenen Server

Der Server-Teil (`loot_server.dll`) sammelt auf einem Dedicated Server automatisch ein, von Anfang an für alle Spieler: lose
Gegenstände, wilde Pflanzen und die Beute besiegter Gegner. Ausnahmen für einzelne Spieler sind möglich. Auf den PCs der Spieler
muss nichts installiert sein.

**Stand: Versuch.** Am 30.12.2026 liefen ESL Loader 0.12.0 und Loot Magnet Server 2.1.0 auf einem echten Server in AMP (Linux mit
Wine); laut Betreiber funktioniert es dort. Ein Server mit vielen Spielern ist nicht getestet. Mehr unter
[Was geprüft ist](#was-geprüft-ist).

## Installieren

1. **Den Server beenden und seinen Spielstand sichern**, also den ganzen Ordner `savegame`.
2. [ESL Loader](https://github.com/yourShika/Enshrouded-Modloader/releases) für den Server einrichten, ab Version 0.12.0. Wie das geht,
   auch in AMP, unter Linux und mit Wine, steht in seiner Anleitung.
3. `Enshrouded-Loot-Magnet-Server-v2.1.0-esl.zip` in den Serverordner entpacken, also dorthin, wo `enshrouded_server.exe` liegt. Der
   Ordner `esl` kommt zu dem, der schon da ist.
4. Den Server starten. Fertig.

In der Konsole des Servers und in ESL Loader steht dann „Sammelt für alle Spieler.“

Läuft der Server auf diesem PC, kannst du die Zip-Datei auch in das Fenster von ESL Loader ziehen, unter **Server › Mods**. Oder in der
Eingabeaufforderung: `esl install <Zip-Datei> --install <Serverordner>`

Die Mod für das Spiel (`loot_mod`) gehört nicht auf den Server, und dieser Teil nicht in den Ordner des Spiels. Beide
prüfen das und tun auf der falschen Seite nichts.

### Aktualisieren

Den Server beenden, die neue Zip-Datei darüber entpacken, den Server starten. Deine Einstellungen sind nicht in der Zip-Datei und
bleiben, wie sie sind.

**Von Version 2.0.0:** Deine `loot_server_settings.json` bleibt und gilt weiter, also nur für die Spieler, die du dort eingetragen
hast. In der Datei aus dem Paket mit ESL Loader ist noch alles aus. Soll die Mod für alle sammeln, gibt es zwei Wege:

- die Datei löschen; die Mod legt sie neu an und sammelt für alle,
- oder oben `"enabled": true` setzen und `everyone` ergänzen wie im Beispiel unten; dann bleiben deine Spieler eingetragen.

Eine Ausnahme: War ein Spieler mit `"enabled": true` in 2.0.0 nur deshalb aus, weil `consent` fehlte oder sein Schlüssel
Großbuchstaben hatte, ist er jetzt an.

## Ändern, was gesammelt wird und für wen

Am Anfang sammelt die Mod für alle Spieler lose Gegenstände, wilde Pflanzen und Leichen von Gegnern, bis 6 Meter weit. **Truhen sind
aus**, denn jede gibt es nur einmal für alle. Du kannst sie dazunehmen.

Es gibt drei Wege, alle ändern dieselbe Datei:

- **ESL Loader:** unter **Server › Mods** bei Loot Magnet Server auf „Einstellungen“ klicken, dann auf „Für wen?“. Oben steht, was für
  alle Spieler gilt, darunter die Spieler mit eigenen Einstellungen.
- **Befehle:** `esl players everyone on --categories ground_pickables,enemy_corpses,world_chests --side server` für alle, für
  einen Spieler zum Beispiel `esl players disable <Schlüssel> --side server`
- **Von Hand:** die Datei unten bearbeiten.

Eine Änderung wirkt ohne Neustart nach ein bis zwei Sekunden. Auch ein schon begonnenes Einsammeln wird abgebrochen, wenn du es
ausschaltest.

**Eigene Einstellungen für einen Spieler:** Ein eigener Eintrag gilt ganz statt der Angaben für alle. So kannst du einen Spieler
ausnehmen, ihm andere Dinge sammeln lassen oder nur für einzelne Spieler sammeln (`everyone` aus, die Spieler an). Die Mod
kennt einen Spieler nur über einen Schlüssel, nicht über seinen Namen. Hat er sich einmal verbunden, steht er in der Liste der
gesehenen Spieler. Am einfachsten ist es, wenn in dem Moment nur er auf dem Server ist.

**Im Spiel selbst kann niemand etwas verstellen.** Es gibt keine Chatbefehle und keine Fernsteuerung. Die Verwaltung
ist nur auf dem Server möglich.

### Die Datei

`esl\config\<Profil>\loot_mod_server\loot_server_settings.json`, ohne eigenes Profil also `esl\config\standard\…`. Gibt es sie nicht,
legt die Mod sie mit den Angaben vom Anfang an. Eine vorhandene Datei überschreibt sie nie.

```json
{
  "schema": 1,
  "revision": 1,
  "enabled": true,
  "observe_only": false,
  "limits": {
    "categories": ["ground_pickables", "enemy_corpses", "world_chests"],
    "max_radius_m": 8.0,
    "events_per_player_pass": 2,
    "events_per_tick": 4
  },
  "everyone": {
    "enabled": true,
    "categories": ["ground_pickables", "enemy_corpses"],
    "radius_m": { "enemy_corpses": 6.0 },
    "exclude": ["0xACB994B8"]
  },
  "players": {
    "0x0123456789abcdef": {
      "enabled": false,
      "label": "Beispiel"
    }
  }
}
```

| Angabe | Bedeutung |
|---|---|
| `enabled` (oben) | Hauptschalter für den ganzen Server |
| `observe_only` | nur prüfen, ob die Mod zu dieser Version des Servers passt; sie ändert und sammelt nichts. In ESL Loader „Nur prüfen, nichts einsammeln“ |
| `limits` | was auf diesem Server höchstens erlaubt ist |
| `events_per_player_pass`, `events_per_tick` | wie viel die Mod auf einmal tut: je Spieler 1 oder 2, für alle zusammen 1 bis 8 |
| `everyone` | gilt für jeden Spieler ohne eigenen Eintrag. Fehlt es, sammelt die Mod nur für die eingetragenen Spieler |
| `players` | Spieler mit eigenen Einstellungen. Der Schlüssel ist `0x` und 16 Zeichen, so wie in `seen_players.json`; Großbuchstaben gehen auch |
| `enabled` (bei `everyone` und einem Spieler) | an oder aus; muss immer dastehen |
| `categories` | was gesammelt wird; ohne diese Angabe nichts |
| `radius_m` | wie weit, 2 bis 12 m, bei Truhen höchstens 8 m; ohne Angabe 6 m |
| `exclude` | was liegen bleibt, höchstens 1024 Gegenstände |
| `label` (nur bei einem Spieler) | dein Name für ihn; die Mod liest ihn nicht |
| `consent` (nur bei einem Spieler) | aus Version 2.0.0, nicht mehr nötig: Der Eintrag gilt auch ohne diese Angabe. Steht dort `"confirmed_by_player": false`, bleibt er aus |

Kategorien: `ground_pickables` (lose Gegenstände am Boden und wilde Pflanzen, bei gehaltenem E auch reife Feldpflanzen), `enemy_corpses` (Leichen von Gegnern),
`world_chests` (Truhen und Behälter in der Welt). `mined_drops` (selbst Abgebautes) darf in der Datei stehen,
wird aber nicht beachtet, siehe unten.

Zwischen der Vorgabe unter `limits` und den Angaben bei `everyone` oder einem Spieler zählt immer das Strengere. Das Log nennt es, wenn
die Vorgabe etwas kürzt.

**Ob der Server die Datei angenommen hat,** steht nach höchstens zwei Sekunden in `esl\logs\esl-server.log`:

| Zeile im Log | Was sie heißt |
|---|---|
| `loot_server_settings.json accepted: revision 1, everyone on, 0 of 1 players with own settings on` | angenommen; an für alle, der eine Spieler mit eigenem Eintrag ist aus |
| `loot_server_settings.json NOT accepted: …` | die ganze Datei ist falsch, dahinter steht wo. Bis sie stimmt, gelten die letzten gültigen Angaben, nach einem Neustart niemand |
| `everyone invalid: categories` | nur die Angaben für alle sind falsch und damit aus; die eingetragenen Spieler laufen weiter |
| `player entry 2 invalid: radius_m.enemy_corpses` | nur der zweite Spieler in der Datei ist aus, alle anderen laufen weiter |
| `player entry 2 invalid: key` | der Schlüssel stimmt nicht. Die Mod weiß dann nicht, wer gemeint ist, und für ihn gelten die Angaben für alle |
| `player entry 2 invalid: key used twice` | derselbe Spieler steht mehrmals in der Datei, zum Beispiel einmal mit Großbuchstaben. Er ist aus, bis nur noch ein Eintrag da ist |
| `everyone: no categories are left, nothing is collected` | an für alle, aber `categories` fehlt oder `limits` lässt nichts davon übrig |
| `no loot_server_settings.json: created, it collects for everybody` | es gab keine Datei, die Mod hat sie angelegt |

### Eine Welt, ein Profil

Die Einstellungen gelten für die Welt, die mit diesem Profil läuft. Die Mod kann nicht erkennen, welche Welt der Server
lädt: `enshrouded_server.json` liest und ändert sie nicht. Sollen in einer anderen Welt andere Einstellungen gelten, nimm dafür ein
eigenes Profil. Am Anfang gibt es nur „Standard“. Ein neues Profil beginnt mit den Einstellungen des jetzigen: Sieh dort zuerst
unter „Für wen?“ nach.

## Was andere Spieler sehen

Alle treten ganz normal bei, ohne etwas zu installieren. Die Mod nimmt für jeden Spieler, für den sie sammelt, dieselbe Beute, die er
auch von Hand nehmen könnte. Sag deinen Mitspielern am besten vorher Bescheid:

- Lose Gegenstände in seiner Nähe verschwinden, Pflanzen sind geerntet, Leichen und Truhen leer.
- Truhen und Leichen gibt es in der Welt einmal. Was die Mod für einen genommen hat, ist für die anderen weg. Sprecht das
  vorher ab, wenn du Truhen einschaltest.
- Was gerade jemand anderes offen hat, lässt die Mod in Ruhe.
- Sind zwei Spieler an derselben Leiche, wird sie nur einmal geplündert, von einem der beiden.
- Liegt etwas darin, das für diesen Spieler liegen bleiben soll, lässt die Mod alles liegen. Zeigt sich
  das erst beim Öffnen, bleibt die Leiche oder Truhe für alle zum Öffnen mit **E** da, auch für ihn selbst.

Hat ein Mitspieler Enshrouded Loot Magnet auf seinem eigenen PC, sammelt die Mod dort nichts, solange er auf einem fremden
Server ist. Es sammelt also immer nur eine Seite.

## Grenzen

- **Selbst Abgebautes** sammelt der Server-Teil nicht. Auf dem Server ist nicht zu erkennen, wem es gehört.
- **Lose Gegenstände und Pflanzen** kommen nur, wenn der Spieler in seinem Spiel das automatische Aufheben an hat. So kann er
  diesen Teil auch ohne Mod selbst abschalten.
- **Gäste und Besucher** dürfen in Enshrouded keine Behälter öffnen und keine Basen verändern, Besucher auch nichts in der
  Welt außerhalb der Basen. Für beide sammelt die Mod deshalb keine Leichen, Truhen und Pflanzen. Lose Gegenstände sammelt
  sie für einen Gast, soweit das Spiel es ihm erlaubt, für einen Besucher nicht. Diese Regeln lassen sich nicht
  lockern.
- **Verschlossene Truhen**, Truhen von Spielern und Haustiere rührt die Mod nicht an.
- **Felder** erntet sie nur, solange der Spieler E gedrückt hält, und nur reife Pflanzen. Wem das Feld gehört, kann
  sie nicht erkennen: Es zählen die Rechte, die er auf dem Server hat.
- **Jede Truhe einmal, bis der Server neu startet.** Die Mod merkt sich für alle Spieler zusammen, welche Truhen sie schon
  geöffnet hat, auch wenn sie alles darin ließ, weil etwas davon für einen Spieler liegen bleiben soll. Steht später an
  derselben Stelle wieder eine gleiche Truhe, lässt die Mod sie liegen, auch wenn der Spieler sich neu verbindet. Der Speicher
  reicht für 4096 Einträge. Ist er voll, sammelt die Mod keine neuen Truhen mehr; ESL Loader zeigt das nicht an, nur das Log.
  Von Hand öffnen geht immer, und ein Neustart des Servers leert den Speicher.
- **Nach einem Update des Spiels** passt die Mod vielleicht nicht mehr. Dann ändert sie nichts am Server, meldet „Diese Version
  des Servers wird noch nicht unterstützt“, und alle spielen ohne sie weiter. Sie vergleicht dafür den Programmcode der
  Funktionen, die sie ändert oder aufruft. Was diese Funktionen selbst wieder aufrufen, vergleicht sie nicht. Wer ganz sicher
  gehen will, schaltet die Mod nach einem Update aus, bis die neue Version des Servers hier als geprüft steht.
- **AutolootCoop** und dieser Teil vertragen sich nicht. Läuft beides, schaltet sich dieser Teil ab.

## Welche Daten die Mod speichert

`esl\data\loot_mod_server\seen_players.json` enthält je Spieler: Schlüssel, Platznummer, Rechte auf dem Server, wann er zuerst und
zuletzt da war und ob er gerade spielt. Höchstens 64 Spieler, die ältesten fallen heraus. Namen, Steam-Nummern und
IP-Adressen stehen nicht darin.

Der Schlüssel lässt sich aber durch Ausprobieren auf ein Steam-Konto zurückführen. Behandle ihn und die Datei mit den
Einstellungen deshalb wie **persönliche Daten** und veröffentliche beide nicht. Löschst du `seen_players.json` bei
beendetem Server, beginnt die Liste neu; die Einstellungen bleiben.

Auch im Log (`esl\logs\esl-server.log`) stehen keine Namen, Schlüssel und Adressen, aber Hinweise darauf, **wer wann wo war**.
Gib es nicht ungeprüft weiter. Ein Spieler kommt dort in mehreren Formen vor:

| Im Log | Was es ist |
|---|---|
| `player#3` | die Platznummer, wie in `seen_players.json` |
| `player=1` in Zeilen mit `attempt` | **nicht** die Platznummer, sondern eine eigene Zählung der Mod. `player=1` kann also jemand anderes sein als `player#1` |
| `player=3` in Zeilen mit `first action` | die Platznummer dessen, den die Mod zuletzt angesehen hat. Gesammelt haben kann jemand anderes |
| `player=1000.0/50.0/-300.0` in Zeilen mit `item` | die Stelle in der Welt, an der der Spieler stand. In Zeilen mit `attempt` steht hinter `pos=` die Stelle der Leiche oder Truhe |

## Wenn etwas nicht geht

| Meldung in ESL Loader und in der Konsole | Was zu tun ist |
|---|---|
| „Ausgeschaltet. Es wird für niemanden gesammelt.“ | der Hauptschalter ist aus: in der Datei oben `"enabled": true` setzen. Kommst du von Version 2.0.0, siehe [Aktualisieren](#aktualisieren) |
| „Es ist noch kein Spieler eingeschaltet.“ | unter „Für wen?“ das Sammeln für alle Spieler einschalten, oder einzelne Spieler |
| „Eingeschaltet, aber es ist nichts zum Sammeln gewählt.“ | unter „Für wen?“ auswählen, was gesammelt wird; in der Datei sind das die `categories` bei `everyone`, beim Spieler und unter `limits` |
| „Nur prüfen: …“ | in den Einstellungen der Mod „Nur prüfen, nichts einsammeln“ ausschalten |
| „Die Datei mit den Spielern ist nicht lesbar. …“ | im Log steht, was falsch ist |
| „Leichen, Truhen oder Pflanzen können zurzeit nicht gesammelt werden.“, „Die Spieler auf dem Server sind nicht zu erkennen. …“ | bei Gelegenheit den Server neu starten; kommt es wieder, das Log aufheben und das Problem melden |
| „Lose Gegenstände werden bis zum Neustart des Servers nur aus der Nähe eingesammelt.“ | bei Gelegenheit den Server neu starten |
| „Diese Version des Servers wird noch nicht unterstützt. …“ | auf eine neue Version der Mod warten. Kam die Meldung ohne ein Update des Spiels, ändert vielleicht eine andere Mod dieselben Stellen |
| „Es ist ein Fehler aufgetreten. …“ | den Server neu starten; kommt es wieder, die Mod ausschalten |

Steht dort „Sammelt für …“ und es passiert bei einem Spieler trotzdem nichts, fehlen ihm meist die Rechte auf dem Server, oder es
fehlen Kategorien bei `everyone`, bei ihm selbst oder unter `limits`. Kommen nur lose Gegenstände und Pflanzen nicht, hat er in seinem
Spiel vielleicht das automatische Aufheben aus. Bleiben nur Truhen liegen, steht im Log vielleicht `the record of handled chests is full`,
oder die Mod war an dieser Stelle schon einmal: dann hilft ein Neustart des Servers, siehe [Grenzen](#grenzen).

## Entfernen

Den Server beenden und den Ordner `esl\mods\loot_mod_server` löschen, oder in ESL Loader bei der Mod auf „…“ und dann auf
„Entfernen …“ klicken. Wer sie nur abschalten will, benutzt
den Schalter neben der Mod oder startet den Server ohne Mods. Die Mod schreibt nichts in den Spielstand; was schon eingesammelt
wurde, behalten die Spieler.

## Was geprüft ist

| Was | Stand |
|---|---|
| Windows, Server-Version 27410843: alle nötigen Stellen gefunden, Änderungen nur dort | 2.1.0 am Programmcode geprüft; auf einer laufenden Kopie des Servers fand 2.0.0 alle Stellen |
| Start auf einem frischen Server, Update von ESL Loader 0.11.0 mit alten Einstellungen, Zeilen des Loaders in der Konsole, geordnetes Beenden | am 30.12.2026 auf einer Kopie des Serverprogramms unter Windows ohne Spieler geprüft |
| Übernahme geänderter Spieler, Radien und Ausschlüsse, beschädigte Datei | 2.0.0 auf einer laufenden Kopie des Servers ohne Spieler geprüft, 2.1.0 nur ohne laufenden Server |
| Sammeln für alle, Datei selbst anlegen, Umstieg von einer Datei aus 2.0.0 | 2.1.0 mit nachgestellten Spielern und Dateien geprüft |
| Echter Server in AMP (Linux mit Wine) | am 30.12.2026 liefen dort ESL Loader 0.12.0 und Loot Magnet Server 2.1.0; laut Betreiber funktioniert es dort. Ein Server mit vielen Spielern ist nicht getestet |
| Spielclient: abgelehnt, nichts geändert | am Programmcode geprüft, ohne laufendes Spiel |
| Serverdatei, in der eine der Stellen oder Funktionen anders ist, die die Mod ändert oder aufruft: abgelehnt, nichts geändert | ebenso geprüft, für jede davon einzeln |
| Regeln, eigene Einstellungen, Ausschlüsse, mehrere Spieler, Wiederverbinden | mit nachgestellten Spielern geprüft |
| Last und Laufzeit auf einem vollen Server | implementiert, Live-Test offen |
| Server unter Linux ohne AMP, Proton | nicht getestet |

In AMP bearbeitest du die Dateien über seine Dateiverwaltung. Die Mod selbst braucht weder das Fenster von ESL Loader noch .NET.

Wer selbst bauen will: `tests\server-tests.ps1` prüft diesen Teil. Für den Schritt `engine` braucht es eigene Kopien von
`enshrouded_server.exe` und `enshrouded.exe` (`-ServerExe`, `-ClientExe`); sie werden nur gelesen.
