<p align="center">
  <img src="docs/images/icon.png" width="112" height="112" alt="Symbol von Enshrouded Loot Magnet: ein roter Magnet mit drei goldenen Funken">
</p>

<h1 align="center">Enshrouded Loot Magnet</h1>

<p align="center">
  Automatisch sammeln in Enshrouded: Dinge am Boden, selbst Abgebautes, Leichen von Gegnern und Truhen der Welt.<br>
  Vier Schalter und eine Ausschlussliste, im Spiel mit F9.
</p>

<p align="center">
  <a href="https://github.com/yourShika/Enshrouded-Loot-Magnet/releases"><b>Download</b></a> ·
  <a href="docs/README.md"><b>Dokumentation</b></a> ·
  <a href="README.md"><b>English</b></a>
</p>

<p align="center">
  <a href="https://github.com/yourShika/Enshrouded-Loot-Magnet/releases"><img alt="Neueste Version" src="https://img.shields.io/github/v/release/yourShika/Enshrouded-Loot-Magnet?label=Version&color=D09C4E"></a>
  <img alt="Windows x64" src="https://img.shields.io/badge/Plattform-Windows%20x64-3F8579">
  <img alt="Loader: ESL Loader oder Shroudtopia 0.1.1" src="https://img.shields.io/badge/Loader-ESL%20Loader%20%7C%20Shroudtopia%200.1.1-3F8579">
  <a href="docs/compatibility.md"><img alt="Enshrouded-Build 27410447" src="https://img.shields.io/badge/Enshrouded--Build-27410447-3F8579"></a>
  <a href="LICENSE"><img alt="Nicht-kommerzielle Lizenz" src="https://img.shields.io/badge/Lizenz-nicht--kommerziell-15211F"></a>
</p>

> [!NOTE]
> **So weit ist die Mod getestet:** 2.0.0 wurde mehrere Stunden allein in einer eigenen Welt gespielt, mit ESL Loader. Das Ernten mit
> gehaltenem E ist im Spiel nur kurz ausprobiert, das Paket für Shroudtopia nur ohne das Spiel geprüft. Im Spiel ändert 2.1.0 nur, wie
> das F9-Menü auf einem Server aussieht; das ist nur ohne das Spiel geprüft. Am 30.12.2026 liefen ESL Loader 0.12.0 und Loot Magnet
> Server 2.1.0 auf einem echten Server in AMP (Linux mit Wine); laut Betreiber funktioniert es dort. Ein Server
> mit vielen Spielern ist nicht getestet. Sichere vorher deine Welt.

---

<p align="center">
  <img src="docs/images/menu-switches.png" width="62%" alt="Das Menü, Seite Schalter: vier Zeilen für Boden, selbst Abgebautes, Gegner und Truhen, alle eingeschaltet">
</p>
<p align="center">
  <img src="docs/images/menu-exclusions.png" width="49%" alt="Das Menü, Seite Ausschlüsse: zuletzt gesehene und drei ausgeschlossene Gegenstände">
  <img src="docs/images/menu-search.png" width="49%" alt="Das Menü, Seite Ausschlüsse: die Suche nach kupfer mit 20 Treffern">
</p>
<p align="center"><sub>Die vier Schalter, die Ausschlussliste und ihre Suche. Von der Mod selbst gezeichnet, außerhalb des Spiels.</sub></p>

## Was sie kann

Loot Magnet benutzt die Sammelfunktionen des Spiels selbst, nur aus etwas größerer Entfernung und ohne Druck auf E. Die Mod ersetzt
AutolootCoop, das beim Herumlaufen einfach alles einsammelt.

**Vier Schalter**

- **Alles vom Boden aufsammeln** (zu Beginn aus): Loses in deiner Nähe, etwa fallen gelassene Gegenstände, Zweige und Steine, dazu
  wilde Pflanzen. **Hältst du E gedrückt**, erntet die Mod auch reife Feldpflanzen um dich herum, etwa Beerenbüsche und Pilze.
- **Nur selbst Abgebautes** (an): Erz, Holz und Stein, die beim Abbauen und Fällen herunterfallen.
- **Gegner automatisch plündern** (an): die Beute besiegter Gegner. Ist eine Leiche schon bereit, wenn du ankommst, öffnet die Mod sie
  im dritten Spieltakt, die nächstgelegene zuerst.
- **Truhen & Behälter leeren** (aus): unverschlossene Truhen und Behälter der Welt aus einer Liste von 108 Arten. Nie deine eigenen
  Lager, Händler, Altäre oder den Grabstein.

Eine Änderung wirkt sofort, ohne Neustart, und wird gespeichert. Wie weit jeder Schalter reicht, kannst du
[einstellen](docs/configuration.md).

**Was du nicht willst, bleibt liegen**

- **Ausschlussliste.** Was darauf steht, wird nicht mehr von selbst gesammelt, auch nicht vom automatischen Aufheben des Spiels (das
  lässt sich abschalten). Mit E geht es immer. In ESL Loader heißt dieselbe Liste „Nie einsammeln“.
- **Suche nach Namen.** Es zählen der deutsche, der englische und der interne Name. Die Mod liest sie aus deinen eigenen Spieldateien.

**Vorsichtig mit deinen Sachen**

- **Jedes Ziel wird höchstens einmal geplündert.** Verschlossene Truhen bleiben zu. Zahme Tiere, Nutztiere und Haustiere rührt die Mod
  nicht an.
- **Keine halben Stapel.** Ein loser Stapel, der nicht ganz in den Rucksack passt, bleibt liegen.
- **Kein Raten.** Kann die Mod eine nötige Stelle im Spiel nicht sicher erkennen, schaltet sich der betroffene Schalter ab.
- **Keine Spieldatei wird geändert.** Alle Änderungen liegen im Arbeitsspeicher und enden mit dem Spiel.

**Mit anderen zusammen**

- **Bist du der Gastgeber**, wirkt die Mod nur für dich, und die Mitspieler installieren nichts.
- **Für deinen eigenen Dedicated Server** gibt es ein eigenes Paket (Versuch). In den Serverordner entpacken, Server starten, und es sammelt
  für alle Spieler: Loses am Boden, wilde Pflanzen und Leichen von Gegnern. Truhen sind am Anfang aus, und einzelne Spieler können
  eigene Einstellungen bekommen ([Anleitung](docs/server.md)).

## Installieren

Du brauchst **Windows 10 oder 11 (x64)**, **Enshrouded** von Steam, die aktuelle **Microsoft Visual C++ 2015-2022 Redistributable
(x64)** (auf den meisten PCs mit Steam-Spielen schon da) und einen von zwei Loadern:
[ESL Loader](https://github.com/yourShika/Enshrouded-Modloader) ab 0.11.0 (hieß vorher Enshrouded Modloader) oder
[Shroudtopia](https://github.com/s0t7x/shroudtopia/releases) 0.1.1. Benutze für diese Mod nie beide zugleich.

1. Sichere deine Welt und deinen Charakter und beende Enshrouded.
2. Entferne AutolootCoop, falls du es benutzt: `plugins\AutolootCoop.dll`, `AutolootCoop.ini`, `AutolootCoop*.txt` und die Protokolle
   davon in einen Sicherungsordner verschieben. Die Datei `powrprof.dll` **nur**, wenn sie von AutolootCoop stammt (32.768 Bytes).
   Beide Mods ändern dieselben Stellen im Spiel. Solange AutolootCoop geladen ist, bleibt Loot Magnet aus.
3. Installiere eines der Pakete:
   - **ESL Loader:** `Enshrouded-Loot-Magnet-v2.1.0-esl.zip` in das Fenster ziehen und auf „Installieren“ klicken. Nicht entpacken.
     Benutzt du ESL Loader zum ersten Mal, klicke vorher auf der Seite „Mods“ auf „ESL Loader einrichten“.
   - **Shroudtopia:** `Enshrouded-Loot-Magnet-v2.1.0-shroudtopia.zip` in den Spielordner entpacken (dort liegt `enshrouded.exe`).
4. Starte das Spiel (in ESL Loader mit „Spielen“), geh in eine Welt und drücke **F9**.

**Auf einem Dedicated Server:** [ESL Loader](https://github.com/yourShika/Enshrouded-Modloader/releases) ab 0.12.0 für den Server
einrichten, `Enshrouded-Loot-Magnet-Server-v2.1.0-esl.zip` in den Serverordner entpacken (dort liegt `enshrouded_server.exe`) und den
Server starten. Zum Aktualisieren entpackst du die neuere Zip-Datei darüber; deine Einstellungen bleiben.

In jeder Zip-Datei liegt eine Anleitung. Deine Einstellungen aus 1.0.0 bleiben; ESL Loader übernimmt sie von Shroudtopia.
Lädt Shroudtopia noch die alte Version von Loot Magnet, schalte sie in ESL Loader auf der Seite „Andere Loader“ aus.

Andere Mods sind nicht nötig. Benutzt du [Enshrouded Minimap Plus](https://github.com/yourShika/Enshrouded-Minimap-Plus), nimm Version 2.0.0
oder neuer: 1.x hat noch ein eigenes Loot-Menü auf F9.

**Entfernen:** in ESL Loader bei der Mod auf „…“ und dann auf „Entfernen …“. Bei Shroudtopia den Ordner `mods\loot_mod` bei
beendetem Spiel löschen. Darin liegen auch deine Einstellungen und die Ausschlussliste.

## Tasten

| Taste | Wirkung |
|---|---|
| F9 | Menü öffnen und schließen; Esc schließt es auch |
| Pfeil hoch / runter | auswählen |
| Leertaste | den gewählten Schalter ein- oder ausschalten |
| Tab | zwischen Schaltern und Ausschlussliste wechseln |
| Buchstaben und Ziffern | in der Ausschlussliste suchen |
| Enter | den gewählten Gegenstand ausschließen oder wieder erlauben |

Solange das Menü offen ist, nimmt es dem Spiel nur seine eigenen Tasten weg. Auf der Seite „Ausschlüsse“ sind das auch die Buchstaben, dort
kannst du also nicht mit WASD laufen. Statt F9 kannst du eine andere Taste wählen. Alle Tasten, die Suche und die Dateien dazu:
[docs/menu.md](docs/menu.md).

## Gut zu wissen

- **Die Mod wirkt dort, wo die Welt läuft:** in deiner eigenen Welt, allein oder als Gastgeber. In der Welt eines
  anderen und auf einem Server zählen die Schalter im Menü nicht: Dort bestimmt der Server, was gesammelt wird.
- **In Abenteuern** entzieht das Spiel allen die nötigen Rechte. Dort sammelt die Mod keine Pflanzen, Leichen und Truhen.
- **Leichen, Truhen und Pflanzen gibt es nur ganz.** Liegt etwas Ausgeschlossenes darin, bleibt alles liegen. Mit E kannst du sie immer
  leeren.
- **Wer etwas abgebaut hat, kann die Mod nicht erkennen.** Ist ein anderer Spieler näher als 15 Meter, bleibt Abgebautes liegen.
- **Hältst du E gedrückt**, sammelt die Mod weiter in deiner eingestellten Reichweite. Dazu hebt das Spiel lose Gegenstände bis 3,5
  Meter nach seinen eigenen Regeln auf: auch Ausgeschlossenes, und von einem Stapel nur, was passt. Der Rest kann verloren gehen.
  Dasselbe gilt, bis die Mod nach dem Laden deinen Spieler erkannt hat, und immer für Dinge, die das Spiel selbst zu dir fliegen
  lässt.
- **Was beim Ausschließen schon zu dir fliegt**, kommt noch an. Bis die Mod deinen Spieler erkannt hat, sammelt das Spiel wie gewohnt,
  auch Ausgeschlossenes.
- **Schalte die Mod vor dem Spielstart ein.** Sie ändert das Spiel nur einmal, vor der ersten Welt.
- **Nach einem Update des Spiels** schalten sich Schalter ab, deren Prüfung nicht mehr passt. Sichere vorher alles und probiere einen
  Schalter nach dem anderen aus: zuerst Abgebautes, dann Boden, dann Gegner, zuletzt Truhen.

Die ganze Liste mit den feineren Regeln steht auf Englisch in [docs/limits.md](docs/limits.md).

## Dokumentation

| | |
|---|---|
| [Das Menü](docs/menu.md) | alle Tasten, die Ausschlussliste und ihre Datei |
| [Server-Paket](docs/server.md) | installieren, Ausnahmen für Spieler, Grenzen |
| [Einstellungen](docs/configuration.md) | jeder Wert mit Bereich und Datei (Englisch) |
| [Grenzen](docs/limits.md), [Verträglichkeit](docs/compatibility.md) | feinere Regeln, Spielversionen, andere Mods (Englisch) |
| [Hilfe bei Problemen](docs/troubleshooting.md) | Meldungen im Menü, das Protokoll (Englisch) |
| [Änderungen](CHANGELOG.md) | was sich in jeder Version geändert hat (Englisch) |

Ein Problem gefunden? Öffne ein [Issue](https://github.com/yourShika/Enshrouded-Loot-Magnet/issues/new/choose), gern auf Deutsch, mit den
`[Loot]`-Zeilen aus dem Protokoll: `esl\logs\esl-client.log`, bei Shroudtopia `shroudtopia.log`. Entferne vorher alles Persönliche, zum
Beispiel deinen Windows-Benutzernamen in Pfaden.

## Selbst bauen

Du brauchst Visual Studio 2022 mit „Desktopentwicklung mit C++“. Dieser Befehl baut, testet und packt alles nach `dist\`:

```powershell
powershell -ExecutionPolicy Bypass -File .\build-release.ps1
```

Mehr auf Englisch in [docs/building.md](docs/building.md).

## Dank

- **AutolootCoop 1.6.0** von TakeyaSaito und **Auto Loot Plus** von cw (beide MIT): die Technik (die Stellen im Sammel-Magneten und die
  Benutzung der Aktionen des Spiels) und die Tabellen mit den GUIDs von Leichen, Kreaturen und Pflanzen, die mit eingebaut sind. Es ist
  kein Code von AutolootCoop übernommen.
- **[Shroudtopia](https://github.com/s0t7x/shroudtopia)** (MIT, Copyright (c) 2024 Miguel Oppermann): die Schnittstelle
  `include/shroudtopia.h`.
- **[Enshrouded Minimap Plus](https://github.com/yourShika/Enshrouded-Minimap-Plus)** und die
  **[Enshrouded Minimap](https://github.com/elxokker/Enshrouded-minimap)** von elxokker, auf der sie aufbaut (MIT): Menü, Zeichnen und
  Vulkan-Layer kommen von dort.
- **Keen Games** für Enshrouded.

Alle Hinweise: [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md), auch in jeder Zip-Datei.

## Lizenz

Copyright (c) 2026 yourShika, [nicht-kommerzielle Lizenz](LICENSE) (englisch), ab Version 2.0.0:

- **Erlaubt:** für dich selbst kostenlos nutzen, kopieren und ändern.
- **Nur mit vorheriger schriftlicher Erlaubnis von yourShika:** Verkauf, bezahlte Produkte und Dienste, Arbeit für Kunden, SaaS und
  jede andere kommerzielle Nutzung. Zum Fragen öffne ein Issue.
- Arbeit von anderen und die Dateien in `sdk/` bleiben unter der MIT-Lizenz, Version 1.0.0 ebenfalls.

**Spieldaten:** Die GUIDs, Gegenstandsnummern und internen Namen in `tools/lootdata/` und `src/loot/loot_tables.h` sowie die
Code-Adressen und Bytemuster in Quelltext und Dokumentation bezeichnen Daten und Code von Enshrouded und gehören Keen Games. Sie sind
nur für das Zusammenspiel mit dem Spiel enthalten und werden auf Wunsch entfernt.

**Inoffizielles Fanprojekt**, nicht mit Keen Games verbunden und nicht von Keen Games unterstützt. Die Mod ändert das laufende Spiel im
Arbeitsspeicher. Nutzung auf eigene Gefahr; sichere Welt und Charakter. Die Autoren haften nicht für verlorene Gegenstände, Spielstände
oder Sperren.
