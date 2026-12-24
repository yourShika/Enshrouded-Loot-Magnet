# Enshrouded Loot Magnet auf dem eigenen Server

Der Server-Teil (`loot_server.dll`) sammelt auf einem Dedicated Server automatisch ein, aber nur für Spieler, die
das wollen und die der Verwalter dafür freigegeben hat. Für alle anderen ändert sich nichts. Auf den PCs der
Spieler muss nichts installiert sein.

**Stand: Versuch.** Der Teil lief bisher auf einer Kopie des Servers ohne Spieler. Das Einsammeln ist nur mit
nachgestellten Spielern geprüft, mit echten noch nicht. Was das heißt, steht unter [Was geprüft ist](#was-geprüft-ist).

## Installieren

Voraussetzung ist der Enshrouded Modloader im Serverordner. Der Server muss dafür beendet sein.

1. **Den Spielstand des Servers sichern**, also den ganzen Ordner `savegame`. Am besten den Mod erst mit einer Kopie der
   Welt ausprobieren.
2. Im Enshrouded Launcher den Serverordner auswählen, „Paket installieren“ wählen und
   `Enshrouded-Loot-Magnet-Server-v….zip` angeben. Oder in einem Fenster ohne Launcher:
   `esl install <Zip-Datei> --install <Serverordner>`
3. Den Server mit einem Profil starten, in dem „Enshrouded Loot Magnet Server“ an ist.

Der Client-Mod (`loot_mod`) gehört nicht auf den Server, und dieser Teil nicht in den Ordner des Spiels. Beide
prüfen das und tun auf der falschen Seite nichts.

## Einen Spieler freigeben

Nach der Installation ist **niemand** freigegeben. Der Mod schaltet auch nie von sich aus jemanden ein.

1. Der Spieler sagt dir, dass er das möchte, was gesammelt werden soll und wie weit.
2. Er verbindet sich einmal mit dem Server. Danach steht er in der Liste der gesehenen Spieler. Der Mod kennt ihn nur
   über einen Schlüssel, nicht über seinen Namen. Am einfachsten ist es, wenn in dem Moment nur er auf dem Server ist.
3. Du gibst ihn frei. Dafür gibt es drei Wege, alle ändern dieselbe Datei:
   - **Launcher:** Seite „Freigaben“, den Spieler einschalten und bestätigen, dass er zugestimmt hat.
   - **Befehle:** `esl players list --side server`, dann
     `esl players enable <Schlüssel> --confirmed-by-player --categories ground_pickables,enemy_corpses --side server`
   - **Von Hand:** die Datei unten bearbeiten.

Eine Änderung wirkt ohne Neustart nach ein bis zwei Sekunden. Will der Spieler nicht mehr, schaltest du ihn genauso
wieder aus. Auch ein schon begonnenes Einsammeln wird dann abgebrochen.

**Im Spiel selbst kann niemand etwas verstellen.** Es gibt keine Chatbefehle und keine Fernsteuerung. Die Verwaltung
ist nur auf dem Server möglich.

### Die Datei

`esl\config\<Profil>\loot_mod_server\loot_server_settings.json`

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
  "players": {
    "0x0123456789abcdef": {
      "enabled": true,
      "label": "Beispiel",
      "categories": ["ground_pickables", "enemy_corpses"],
      "radius_m": { "enemy_corpses": 6.0 },
      "exclude": ["0xACB994B8"],
      "consent": { "confirmed_by_player": true, "at": "2026-12-24T12:00:00Z" }
    }
  }
}
```

| Angabe | Bedeutung |
|---|---|
| `enabled` (oben) | Hauptschalter für den ganzen Server |
| `observe_only` | nur prüfen, ob der Mod zu dieser Version des Servers passt; er ändert und sammelt nichts |
| `limits` | was auf diesem Server höchstens erlaubt ist |
| `events_per_player_pass`, `events_per_tick` | wie viel der Mod auf einmal tut: je Spieler 1 oder 2, für alle zusammen 1 bis 8 |
| Schlüssel unter `players` | `0x` und 16 kleine Zeichen, so wie in `seen_players.json` |
| `label` | dein Name für den Spieler; der Mod liest ihn nicht |
| `categories` | was für ihn gesammelt wird; ohne diese Angabe nichts |
| `radius_m` | wie weit, 2 bis 12 m, bei Truhen höchstens 8 m; ohne Angabe 6 m |
| `exclude` | seine Ausschlussliste, höchstens 1024 Gegenstände |
| `consent` | er hat zugestimmt, und wann; ohne das bleibt er aus |

Kategorien: `ground_pickables` (lose Gegenstände am Boden und wilde Pflanzen), `enemy_corpses` (Leichen von Gegnern),
`world_chests` (Truhen und Behälter in der Welt). `mined_drops` (selbst Abgebautes) darf in der Datei stehen,
wird aber nicht beachtet, siehe unten.

Zwischen der Vorgabe unter `limits` und dem Wunsch des Spielers zählt immer das Strengere. Das Log nennt es, wenn die
Vorgabe einen Wunsch kürzt.

**Ob der Server die Datei angenommen hat,** steht nach höchstens zwei Sekunden in `esl\logs\esl-server.log`:

| Zeile im Log | Was sie heißt |
|---|---|
| `loot_server_settings.json accepted: revision 1, 1 of 1 players on` | angenommen, einer von einem Spieler ist an |
| `loot_server_settings.json NOT accepted: …` | die ganze Datei ist falsch, dahinter steht wo. Bis sie stimmt, gelten die letzten gültigen Angaben, nach einem Neustart niemand |
| `player entry 2 invalid: radius_m.enemy_corpses` | nur der zweite Spieler in der Datei ist aus, die anderen laufen weiter |
| `no loot_server_settings.json: everybody is off` | es gibt keine Datei |

### Eine Welt, ein Profil

Eine Freigabe gilt für die Welt, die mit diesem Profil läuft. Der Mod kann nicht erkennen, welche Welt der Server lädt:
`enshrouded_server.json` liest und ändert er nicht. Nimm deshalb für jede Welt ein eigenes Profil.

## Was andere Spieler sehen

Wer keinen Mod hat, tritt ganz normal bei und spielt wie immer. Niemand bekommt etwas in seinen Beutel, was er nicht selbst
aufhebt. Der Mod nimmt für die freigegebene Spielfigur aber dieselbe Beute, die sie auch von Hand nehmen könnte:

- Lose Gegenstände in ihrer Nähe verschwinden, Pflanzen sind geerntet, Leichen und Truhen leer.
- Truhen und Leichen gibt es in der Welt einmal. Was der Mod für einen genommen hat, ist für die anderen weg. Sprecht das
  vorher ab, vor allem bei Truhen.
- Was gerade jemand anderes offen hat, lässt der Mod in Ruhe.
- Sind zwei freigegebene Spieler an derselben Leiche, wird sie nur einmal geplündert, von einem der beiden.
- Liegt etwas darin, das auf der Ausschlussliste eines freigegebenen Spielers steht, lässt der Mod alles liegen. Zeigt sich
  das erst beim Öffnen, bleibt die Leiche oder Truhe für alle zum Öffnen mit **E** da, auch für ihn selbst.

Hat ein Mitspieler Enshrouded Loot Magnet auf seinem eigenen PC, sammelt der dort nichts, solange er auf einem fremden
Server ist. Es sammelt also immer nur eine Seite.

## Grenzen

- **Selbst Abgebautes** sammelt der Server-Teil nicht. Auf dem Server ist nicht zu erkennen, wem es gehört.
- **Lose Gegenstände und Pflanzen** kommen nur, wenn der Spieler in seinem Spiel das automatische Aufheben an hat. So kann er
  diesen Teil auch ohne Mod selbst abschalten.
- **Gäste und Besucher** dürfen in Enshrouded keine Behälter öffnen und keine Basen verändern, Besucher auch nichts in der
  Welt außerhalb der Basen. Für beide sammelt der Mod deshalb keine Leichen, Truhen und Pflanzen. Lose Gegenstände sammelt
  er für einen freigegebenen Gast, soweit das Spiel es ihm erlaubt, für einen Besucher nicht. Diese Regeln lassen sich nicht
  lockern.
- **Verschlossene Truhen**, Truhen von Spielern, Felder und Haustiere rührt der Mod nicht an.
- **Jede Truhe einmal, bis der Server neu startet.** Der Mod merkt sich für alle Spieler zusammen, welche Truhen er schon
  geöffnet hat, auch wenn er wegen einer Ausschlussliste alles darin ließ. Steht später an derselben Stelle wieder eine
  gleiche Truhe, lässt er sie liegen, auch wenn der Spieler sich neu verbindet. Der Speicher reicht für 4096 Einträge. Ist er
  voll, sammelt der Mod keine neuen Truhen mehr; der Launcher zeigt das nicht an, nur das Log. Von Hand öffnen geht immer, und
  ein Neustart des Servers leert den Speicher.
- **Nach einem Update des Spiels** passt der Mod vielleicht nicht mehr. Dann ändert er nichts am Server, meldet „Diese Version
  des Servers wird noch nicht unterstützt“, und alle spielen ohne ihn weiter. Er vergleicht dafür den Programmcode der
  Funktionen, die er ändert oder aufruft. Was diese Funktionen selbst wieder aufrufen, vergleicht er nicht. Wer ganz sicher
  gehen will, schaltet den Mod nach einem Update aus, bis die neue Version des Servers hier als geprüft steht.
- **AutolootCoop** und dieser Teil vertragen sich nicht. Läuft beides, schaltet sich dieser Teil ab.

## Welche Daten der Mod speichert

`esl\data\loot_mod_server\seen_players.json` enthält je Spieler: Schlüssel, Platznummer, Rechte auf dem Server, wann er zuerst und
zuletzt da war und ob er gerade spielt. Höchstens 64 Spieler, die ältesten fallen heraus. Namen, Steam-Nummern und
IP-Adressen stehen nicht darin.

Der Schlüssel lässt sich aber durch Ausprobieren auf ein Steam-Konto zurückführen. Behandle ihn und die Datei mit den
Freigaben deshalb wie **persönliche Daten** und veröffentliche beide nicht. Löschst du `seen_players.json` bei beendetem
Server, beginnt die Liste neu; die Freigaben bleiben.

Auch im Log (`esl\logs\esl-server.log`) stehen keine Namen, Schlüssel und Adressen, aber Hinweise darauf, **wer wann wo war**.
Gib es nicht ungeprüft weiter. Ein Spieler kommt dort in mehreren Formen vor:

| Im Log | Was es ist |
|---|---|
| `player#3` | die Platznummer, wie in `seen_players.json` |
| `player=1` in Zeilen mit `attempt` | **nicht** die Platznummer, sondern eine eigene Zählung des Mods. `player=1` kann also jemand anderes sein als `player#1` |
| `player=3` in Zeilen mit `first action` | die Platznummer dessen, den der Mod zuletzt angesehen hat. Gesammelt haben kann jemand anderes |
| `player=1000.0/50.0/-300.0` in Zeilen mit `item` | die Stelle in der Welt, an der der Spieler stand. In Zeilen mit `attempt` steht hinter `pos=` die Stelle der Leiche oder Truhe |

## Wenn etwas nicht geht

| Meldung im Launcher | Was zu tun ist |
|---|---|
| „Ausgeschaltet. Es wird für niemanden gesammelt.“ | den Hauptschalter unter „Freigaben“ einschalten |
| „Es ist noch niemand freigegeben.“ | einen Spieler freigeben |
| „Nur beobachten: …“ | „Nur beobachten“ ausschalten |
| „Die Datei mit den Freigaben ist nicht lesbar. …“ | im Log steht, was falsch ist |
| „Leichen, Truhen oder Pflanzen können zurzeit nicht gesammelt werden.“, „Die Spieler auf dem Server sind nicht zu erkennen. …“ | bei Gelegenheit den Server neu starten; kommt es wieder, das Log aufheben und das Problem melden |
| „Lose Gegenstände werden bis zum Neustart des Servers nur aus der Nähe eingesammelt.“ | bei Gelegenheit den Server neu starten |
| „Diese Version des Servers wird noch nicht unterstützt. …“ | auf eine neue Version des Mods warten. Kam die Meldung ohne ein Update des Spiels, ändert vielleicht ein anderer Mod dieselben Stellen |
| „Es ist ein Fehler aufgetreten. …“ | den Server neu starten; kommt es wieder, den Mod ausschalten |

Ist ein Spieler freigegeben und es passiert trotzdem nichts, fehlen ihm meist die Rechte auf dem Server, oder es fehlen
Kategorien bei ihm oder unter `limits`. Bleiben nur Truhen liegen, steht im Log vielleicht `the record of handled chests is full`,
oder der Mod war an dieser Stelle schon einmal: dann hilft ein Neustart des Servers, siehe [Grenzen](#grenzen).

## Entfernen

Den Server beenden und den Mod im Launcher entfernen. Wer ihn nur abschalten will, nimmt das Häkchen im Profil weg oder startet
den Server ohne Mods. Der Mod schreibt nichts in den Spielstand; was schon eingesammelt wurde, behalten die Spieler.

## Was geprüft ist

| Was | Stand |
|---|---|
| Windows, Server-Version 27410843: alle nötigen Stellen gefunden, Änderungen nur dort | am Programmcode geprüft; auf einer laufenden Kopie des Servers wurden alle Stellen gefunden |
| Start, Übernahme geänderter Freigaben, Radien und Ausschlüsse, beschädigte Datei, geordnetes Beenden | auf einer laufenden Kopie des Servers ohne Spieler geprüft |
| Spielclient: abgelehnt, nichts geändert | am Programmcode geprüft, ohne laufendes Spiel |
| Serverdatei, in der eine der Stellen oder Funktionen anders ist, die der Mod ändert oder aufruft: abgelehnt, nichts geändert | ebenso geprüft, für jede davon einzeln |
| Regeln, Freigaben, Ausschlusslisten, mehrere Spieler, Wiederverbinden | mit nachgestellten Spielern geprüft |
| Einsammeln auf einem laufenden Server, mit echten Mitspielern | implementiert, Live-Test offen |
| Last und Laufzeit auf einem vollen Server | implementiert, Live-Test offen |
| AMP, Linux, Wine, Proton | nicht getestet |

**AMP:** nicht getestet. Vorgesehen ist, die Dateien über die Dateiverwaltung von AMP zu bearbeiten, denn der Mod selbst braucht
weder Launcher noch .NET. Ob der Modloader in einem AMP-Container überhaupt startet, ist offen. Probiere es nur mit einer
Kopie des Servers aus.

Wer selbst bauen will: `tests\server-tests.ps1` prüft diesen Teil. Für den Schritt `engine` braucht es eigene Kopien von
`enshrouded_server.exe` und `enshrouded.exe` (`-ServerExe`, `-ClientExe`); sie werden nur gelesen.
