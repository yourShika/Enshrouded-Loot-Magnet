# Enshrouded Loot Magnet auf dem eigenen Server

Der Server-Teil (`loot_server.dll`) sammelt auf einem Dedicated Server automatisch ein, aber nur für Spieler, die
das wollen und die der Verwalter dafür eingeschaltet hat. Für alle anderen ändert sich nichts. Auf den PCs der
Spieler muss nichts installiert sein.

**Stand: Versuch.** Der Teil lief bisher auf einer Kopie des Servers ohne Spieler. Das Einsammeln ist nur mit
nachgestellten Spielern geprüft, mit echten noch nicht. Was das heißt, steht unter [Was geprüft ist](#was-geprüft-ist).

## Installieren

Voraussetzung ist [ESL Loader](https://github.com/yourShika/Enshrouded-Modloader) ab Version 0.11.0, eingerichtet im
Serverordner. Der Server muss dafür beendet sein.

1. **Den Spielstand des Servers sichern**, also den ganzen Ordner `savegame`. Am besten die Mod erst mit einer Kopie der
   Welt ausprobieren.
2. ESL Loader auf dem PC öffnen, auf dem der Server liegt, und unter **Server** die Seite **Mods** wählen.
   `Enshrouded-Loot-Magnet-Server-v2.0.0-esl.zip` in das Fenster ziehen und auf „Installieren“ klicken. Nicht entpacken.
   Oder in der Eingabeaufforderung: `esl install <Zip-Datei> --install <Serverordner>`
3. Auf „Server starten“ klicken. Die Mod ist nach dem Installieren schon an, sammelt aber noch für niemanden.

**Läuft der Server woanders,** zum Beispiel in AMP, ist `ESL-Loader-v0.11.0-server-loot-magnet.zip` dafür da: Loader und Mod
zusammen, zum Entpacken in den Serverordner, mit Anleitung. Dort ist das noch nicht getestet.

Die Mod für das Spiel (`loot_mod`) gehört nicht auf den Server, und dieser Teil nicht in den Ordner des Spiels. Beide
prüfen das und tun auf der falschen Seite nichts.

## Einen Spieler einschalten

Nach der Installation ist **niemand** eingeschaltet. Die Mod schaltet auch nie von sich aus jemanden ein.

1. Der Spieler sagt dir, dass er das möchte, was gesammelt werden soll und wie weit.
2. Er verbindet sich einmal mit dem Server. Danach steht er in der Liste der gesehenen Spieler. Die Mod kennt ihn nur
   über einen Schlüssel, nicht über seinen Namen. Am einfachsten ist es, wenn in dem Moment nur er auf dem Server ist.
3. Du schaltest ihn ein. Dafür gibt es drei Wege, alle ändern dieselbe Datei:
   - **ESL Loader:** unter **Server › Mods** bei Loot Magnet Server auf „Einstellungen“ klicken, dann auf „Für wen?“. Dort hat
     jeder Spieler einen Schalter, zuerst mit einem Namen wie „Spieler auf Platz 2“. ESL Loader fragt nach: Mit „Einschalten“
     bestätigst du, dass der Spieler es möchte. Unter „Name und Einzelheiten“ gibst du ihm einen eigenen Namen und legst fest,
     was er bekommt, aus welcher Entfernung und was für ihn liegen bleibt.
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
| `enabled` (oben) | Hauptschalter für den ganzen Server; in ESL Loader „Für eingeschaltete Spieler sammeln“ |
| `observe_only` | nur prüfen, ob die Mod zu dieser Version des Servers passt; sie ändert und sammelt nichts. In ESL Loader „Nur prüfen, nichts einsammeln“ |
| `limits` | was auf diesem Server höchstens erlaubt ist; in ESL Loader „Was für alle Spieler erlaubt ist“ |
| `events_per_player_pass`, `events_per_tick` | wie viel die Mod auf einmal tut: je Spieler 1 oder 2, für alle zusammen 1 bis 8 |
| Schlüssel unter `players` | `0x` und 16 kleine Zeichen, so wie in `seen_players.json` |
| `label` | dein Name für den Spieler; die Mod liest ihn nicht |
| `categories` | was für ihn gesammelt wird; ohne diese Angabe nichts |
| `radius_m` | wie weit, 2 bis 12 m, bei Truhen höchstens 8 m; ohne Angabe 6 m |
| `exclude` | was für ihn liegen bleibt, höchstens 1024 Gegenstände; in ESL Loader „Für ihn nie einsammeln“ |
| `consent` | er hat zugestimmt, und wann; ohne das bleibt er aus |

Kategorien: `ground_pickables` (lose Gegenstände am Boden und wilde Pflanzen, bei gehaltenem E auch reife Feldpflanzen), `enemy_corpses` (Leichen von Gegnern),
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

Die Auswahl der Spieler gilt für die Welt, die mit diesem Profil läuft. Die Mod kann nicht erkennen, welche Welt der Server
lädt: `enshrouded_server.json` liest und ändert sie nicht. Nimm deshalb für jede Welt ein eigenes Profil. Am Anfang gibt es nur
„Standard“. Ein neues Profil beginnt mit den Einstellungen des jetzigen, also auch mit denselben Spielern: Sieh dort zuerst
unter „Für wen?“ nach.

## Was andere Spieler sehen

Wer keine Mod hat, tritt ganz normal bei und spielt wie immer. Niemand bekommt etwas in seinen Beutel, was er nicht selbst
aufhebt. Die Mod nimmt für die eingeschaltete Spielfigur aber dieselbe Beute, die sie auch von Hand nehmen könnte:

- Lose Gegenstände in ihrer Nähe verschwinden, Pflanzen sind geerntet, Leichen und Truhen leer.
- Truhen und Leichen gibt es in der Welt einmal. Was die Mod für einen genommen hat, ist für die anderen weg. Sprecht das
  vorher ab, vor allem bei Truhen.
- Was gerade jemand anderes offen hat, lässt die Mod in Ruhe.
- Sind zwei eingeschaltete Spieler an derselben Leiche, wird sie nur einmal geplündert, von einem der beiden.
- Liegt etwas darin, das ein eingeschalteter Spieler nie einsammeln will, lässt die Mod alles liegen. Zeigt sich
  das erst beim Öffnen, bleibt die Leiche oder Truhe für alle zum Öffnen mit **E** da, auch für ihn selbst.

Hat ein Mitspieler Enshrouded Loot Magnet auf seinem eigenen PC, sammelt die Mod dort nichts, solange er auf einem fremden
Server ist. Es sammelt also immer nur eine Seite.

## Grenzen

- **Selbst Abgebautes** sammelt der Server-Teil nicht. Auf dem Server ist nicht zu erkennen, wem es gehört.
- **Lose Gegenstände und Pflanzen** kommen nur, wenn der Spieler in seinem Spiel das automatische Aufheben an hat. So kann er
  diesen Teil auch ohne Mod selbst abschalten.
- **Gäste und Besucher** dürfen in Enshrouded keine Behälter öffnen und keine Basen verändern, Besucher auch nichts in der
  Welt außerhalb der Basen. Für beide sammelt die Mod deshalb keine Leichen, Truhen und Pflanzen. Lose Gegenstände sammelt
  sie für einen eingeschalteten Gast, soweit das Spiel es ihm erlaubt, für einen Besucher nicht. Diese Regeln lassen sich nicht
  lockern.
- **Verschlossene Truhen**, Truhen von Spielern und Haustiere rührt die Mod nicht an.
- **Felder** erntet sie nur, solange der eingeschaltete Spieler E gedrückt hält, und nur reife Pflanzen. Wem das Feld gehört, kann
  sie nicht erkennen: Es zählen die Rechte, die er auf dem Server hat.
- **Jede Truhe einmal, bis der Server neu startet.** Die Mod merkt sich für alle Spieler zusammen, welche Truhen sie schon
  geöffnet hat, auch wenn sie alles darin ließ, weil ein Spieler etwas davon nie einsammeln will. Steht später an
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
eingeschalteten Spielern deshalb wie **persönliche Daten** und veröffentliche beide nicht. Löschst du `seen_players.json` bei
beendetem Server, beginnt die Liste neu; wer eingeschaltet ist, bleibt es.

Auch im Log (`esl\logs\esl-server.log`) stehen keine Namen, Schlüssel und Adressen, aber Hinweise darauf, **wer wann wo war**.
Gib es nicht ungeprüft weiter. Ein Spieler kommt dort in mehreren Formen vor:

| Im Log | Was es ist |
|---|---|
| `player#3` | die Platznummer, wie in `seen_players.json` |
| `player=1` in Zeilen mit `attempt` | **nicht** die Platznummer, sondern eine eigene Zählung der Mod. `player=1` kann also jemand anderes sein als `player#1` |
| `player=3` in Zeilen mit `first action` | die Platznummer dessen, den die Mod zuletzt angesehen hat. Gesammelt haben kann jemand anderes |
| `player=1000.0/50.0/-300.0` in Zeilen mit `item` | die Stelle in der Welt, an der der Spieler stand. In Zeilen mit `attempt` steht hinter `pos=` die Stelle der Leiche oder Truhe |

## Wenn etwas nicht geht

| Meldung in ESL Loader | Was zu tun ist |
|---|---|
| „Ausgeschaltet. Es wird für niemanden gesammelt.“ | in den Einstellungen der Mod „Für eingeschaltete Spieler sammeln“ einschalten |
| „Es ist noch kein Spieler eingeschaltet.“, „Sammelt noch für niemanden. …“ | einen Spieler unter „Für wen?“ einschalten |
| „Nur prüfen: …“ | in den Einstellungen der Mod „Nur prüfen, nichts einsammeln“ ausschalten |
| „Die Datei mit den Spielern ist nicht lesbar. …“ | im Log steht, was falsch ist |
| „Leichen, Truhen oder Pflanzen können zurzeit nicht gesammelt werden.“, „Die Spieler auf dem Server sind nicht zu erkennen. …“ | bei Gelegenheit den Server neu starten; kommt es wieder, das Log aufheben und das Problem melden |
| „Lose Gegenstände werden bis zum Neustart des Servers nur aus der Nähe eingesammelt.“ | bei Gelegenheit den Server neu starten |
| „Diese Version des Servers wird noch nicht unterstützt. …“ | auf eine neue Version der Mod warten. Kam die Meldung ohne ein Update des Spiels, ändert vielleicht eine andere Mod dieselben Stellen |
| „Es ist ein Fehler aufgetreten. …“ | den Server neu starten; kommt es wieder, die Mod ausschalten |

Ist ein Spieler eingeschaltet und es passiert trotzdem nichts, fehlen ihm meist die Rechte auf dem Server, oder es fehlen
Kategorien bei ihm oder unter `limits`. Bleiben nur Truhen liegen, steht im Log vielleicht `the record of handled chests is full`,
oder die Mod war an dieser Stelle schon einmal: dann hilft ein Neustart des Servers, siehe [Grenzen](#grenzen).

## Entfernen

Den Server beenden und in ESL Loader bei der Mod auf „…“ und dann auf „Entfernen …“ klicken. Wer sie nur abschalten will, benutzt
den Schalter neben der Mod oder startet den Server ohne Mods. Die Mod schreibt nichts in den Spielstand; was schon eingesammelt
wurde, behalten die Spieler.

## Was geprüft ist

| Was | Stand |
|---|---|
| Windows, Server-Version 27410843: alle nötigen Stellen gefunden, Änderungen nur dort | am Programmcode geprüft; auf einer laufenden Kopie des Servers wurden alle Stellen gefunden |
| Start, Übernahme geänderter Spieler, Radien und Ausschlüsse, beschädigte Datei, geordnetes Beenden | auf einer laufenden Kopie des Servers ohne Spieler geprüft |
| Spielclient: abgelehnt, nichts geändert | am Programmcode geprüft, ohne laufendes Spiel |
| Serverdatei, in der eine der Stellen oder Funktionen anders ist, die die Mod ändert oder aufruft: abgelehnt, nichts geändert | ebenso geprüft, für jede davon einzeln |
| Regeln, eingeschaltete Spieler, Ausschlüsse, mehrere Spieler, Wiederverbinden | mit nachgestellten Spielern geprüft |
| Einsammeln auf einem laufenden Server, mit echten Mitspielern | implementiert, Live-Test offen |
| Last und Laufzeit auf einem vollen Server | implementiert, Live-Test offen |
| AMP, Linux, Wine, Proton | nicht getestet |

**AMP:** nicht getestet. Vorgesehen ist, die Dateien über die Dateiverwaltung von AMP zu bearbeiten, denn die Mod selbst braucht
weder das Fenster von ESL Loader noch .NET. Ob der Loader in einem AMP-Container überhaupt startet, ist offen. Probiere es nur mit einer
Kopie des Servers aus.

Wer selbst bauen will: `tests\server-tests.ps1` prüft diesen Teil. Für den Schritt `engine` braucht es eigene Kopien von
`enshrouded_server.exe` und `enshrouded.exe` (`-ServerExe`, `-ClientExe`); sie werden nur gelesen.
