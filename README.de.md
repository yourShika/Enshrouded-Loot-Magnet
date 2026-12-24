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
  <img alt="Loader: Enshrouded Modloader oder Shroudtopia 0.1.1" src="https://img.shields.io/badge/Loader-Enshrouded%20Modloader%20%7C%20Shroudtopia%200.1.1-3F8579">
  <a href="docs/compatibility.md"><img alt="Enshrouded-Build 27410447" src="https://img.shields.io/badge/Enshrouded--Build-27410447-3F8579"></a>
  <a href="LICENSE"><img alt="MIT-Lizenz" src="https://img.shields.io/badge/Lizenz-MIT-15211F"></a>
</p>

> [!NOTE]
> **Version 2.0.0 ist noch nicht veröffentlicht, und diese Seite beschreibt sie.** Die Tests ohne Spiel sind bestanden, und das
> Spiel lief damit bis ins Hauptmenü. Das Spielen in einer Welt ist noch offen, das Server-Paket lief nie mit echten Spielern, und
> Linux, Wine, Proton und AMP sind nicht getestet. Bis zur Veröffentlichung kannst du 2.0.0 nur
> [selbst bauen](docs/building.md). Der neueste Download ist
> [1.0.0](https://github.com/yourShika/Enshrouded-Loot-Magnet/releases/tag/v1.0.0), nur für Shroudtopia 0.1.1: Halte dich dafür an
> [die Seite dieser Version](https://github.com/yourShika/Enshrouded-Loot-Magnet/tree/v1.0.0). Den Enshrouded Modloader 0.9.0 gibt
> es noch nicht zum Herunterladen.

---

<p align="center">
  <img src="docs/images/menu-switches.png" width="62%" alt="Das Menü, Seite Schalter: vier Zeilen für Boden, selbst Abgebautes, Gegner und Truhen, alle eingeschaltet">
</p>
<p align="center">
  <img src="docs/images/menu-exclusions.png" width="49%" alt="Das Menü, Seite Ausschlüsse: zuletzt gesehene und drei ausgeschlossene Gegenstände">
  <img src="docs/images/menu-search.png" width="49%" alt="Das Menü, Seite Ausschlüsse: die Suche nach kupfer mit 20 Treffern">
</p>
<p align="center"><sub>Die vier Schalter, die Ausschlussliste und ihre Suche. Vom Mod selbst gezeichnet, außerhalb des Spiels.</sub></p>

## Was er kann

Loot Magnet benutzt die Sammelfunktionen des Spiels selbst, nur aus etwas größerer Entfernung und ohne Druck auf E. Er ersetzt
AutolootCoop, das beim Herumlaufen einfach alles einsammelt.

**Vier Schalter**

- **Alles vom Boden aufsammeln** (zu Beginn aus): Loses in deiner Nähe, etwa fallen gelassene Gegenstände, Zweige und Steine, dazu
  wilde Pflanzen.
- **Nur selbst Abgebautes** (an): Erz, Holz und Stein, die beim Abbauen und Fällen herunterfallen.
- **Gegner automatisch plündern** (an): die Beute besiegter Gegner. Ist eine Leiche schon bereit, wenn du ankommst, öffnet der Mod sie
  im dritten Spieltakt, die nächstgelegene zuerst.
- **Truhen & Behälter leeren** (aus): unverschlossene Truhen und Behälter der Welt aus einer Liste von 108 Arten. Nie deine eigenen
  Lager, Händler, Altäre oder den Grabstein.

Eine Änderung wirkt sofort, ohne Neustart, und wird gespeichert. Wie weit jeder Schalter reicht, kannst du
[einstellen](docs/configuration.md).

**Was du nicht willst, bleibt liegen**

- **Ausschlussliste.** Was darauf steht, wird nicht mehr von selbst gesammelt, auch nicht vom automatischen Aufheben des Spiels (das
  lässt sich abschalten). Mit E geht es immer.
- **Suche nach Namen.** Es zählen der deutsche, der englische und der interne Name. Der Mod liest sie aus deinen eigenen Spieldateien.

**Vorsichtig mit deinen Sachen**

- **Jedes Ziel wird höchstens einmal geplündert.** Verschlossene Truhen bleiben zu. Zahme Tiere, Nutztiere und Haustiere rührt der Mod
  nicht an.
- **Keine halben Stapel.** Ein loser Stapel, der nicht ganz in den Rucksack passt, bleibt liegen.
- **Kein Raten.** Kann der Mod eine nötige Stelle im Spiel nicht sicher erkennen, schaltet sich der betroffene Schalter ab.
- **Keine Spieldatei wird geändert.** Alle Änderungen liegen im Arbeitsspeicher und enden mit dem Spiel.

**Mit anderen zusammen**

- **Bist du der Gastgeber**, wirkt der Mod nur für dich, und die Mitspieler installieren nichts.
- **Für deinen eigenen Dedicated Server** gibt es ein eigenes Paket (Versuch). Es sammelt nur für Spieler, die der Verwalter auf
  deren Wunsch freigegeben hat. Zu Beginn ist niemand freigegeben ([Anleitung](docs/server.md)).

## Installieren

Du brauchst **Windows 10 oder 11 (x64)**, **Enshrouded** von Steam, die aktuelle **Microsoft Visual C++ 2015-2022 Redistributable
(x64)** (auf den meisten PCs mit Steam-Spielen schon da) und einen von zwei Loadern: den
[Enshrouded Modloader](https://github.com/yourShika/Enshrouded-Modloader) ab 0.9.0 mit seinem Launcher oder
[Shroudtopia](https://github.com/s0t7x/shroudtopia/releases) 0.1.1. Benutze für diesen Mod nie beide zugleich.

1. Sichere deine Welt und deinen Charakter und beende Enshrouded.
2. Entferne AutolootCoop, falls du es benutzt: `plugins\AutolootCoop.dll`, `AutolootCoop.ini`, `AutolootCoop*.txt` und die Protokolle
   davon in einen Sicherungsordner verschieben. Die Datei `powrprof.dll` **nur**, wenn sie von AutolootCoop stammt (32.768 Bytes).
   Beide Mods ändern dieselben Stellen im Spiel. Solange AutolootCoop geladen ist, bleibt Loot Magnet aus.
3. Installiere eines der Pakete:
   - **Enshrouded Modloader:** im Launcher „Paket installieren“ wählen und `Enshrouded-Loot-Magnet-v2.0.0-esl.zip` angeben. Nicht
     entpacken.
   - **Shroudtopia:** `Enshrouded-Loot-Magnet-v2.0.0-shroudtopia.zip` in den Spielordner entpacken (dort liegt `enshrouded.exe`).
4. Starte das Spiel, geh in eine Welt und drücke **F9**.

In jeder Zip-Datei liegt eine Anleitung. Deine Einstellungen aus 1.0.0 bleiben; der Launcher übernimmt sie von Shroudtopia. Andere
Mods sind nicht nötig. Benutzt du [Enshrouded Minimap Plus](https://github.com/yourShika/Enshrouded-Minimap-Plus), nimm Version 2.0.0:
1.x hat noch ein eigenes Loot-Menü auf F9.

**Entfernen:** im Launcher, oder den Ordner `mods\loot_mod` bei beendetem Spiel löschen. Bei Shroudtopia liegen darin auch deine
Einstellungen und die Ausschlussliste.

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

- **Der Mod wirkt dort, wo die Welt läuft:** in deiner eigenen Welt, allein oder als Gastgeber. In fremden Welten und auf fremden
  Servern haben die Schalter keine Wirkung.
- **In Abenteuern** entzieht das Spiel allen die nötigen Rechte. Dort sammelt der Mod keine Pflanzen, Leichen und Truhen.
- **Leichen, Truhen und Pflanzen gibt es nur ganz.** Liegt etwas Ausgeschlossenes darin, bleibt alles liegen. Mit E kannst du sie immer
  leeren.
- **Wer etwas abgebaut hat, kann der Mod nicht erkennen.** Ist ein anderer Spieler näher als 15 Meter, bleibt Abgebautes liegen.
- **Hältst du E gedrückt**, gelten für lose Gegenstände nur die Regeln des Spiels. Es nimmt von einem Stapel, was passt, und der Rest
  kann verloren gehen. Dasselbe gilt, bis der Mod nach dem Laden deinen Spieler erkannt hat, und immer für Dinge, die das Spiel selbst
  zu dir fliegen lässt.
- **Was beim Ausschließen schon zu dir fliegt**, kommt noch an. Bis der Mod deinen Spieler erkannt hat, sammelt das Spiel wie gewohnt,
  auch Ausgeschlossenes.
- **Schalte den Mod vor dem Spielstart ein.** Er ändert das Spiel nur einmal, vor der ersten Welt.
- **Nach einem Update des Spiels** schalten sich Schalter ab, deren Prüfung nicht mehr passt. Sichere vorher alles und probiere einen
  Schalter nach dem anderen aus: zuerst Abgebautes, dann Boden, dann Gegner, zuletzt Truhen.

Die ganze Liste mit den feineren Regeln steht auf Englisch in [docs/limits.md](docs/limits.md).

## Dokumentation

| | |
|---|---|
| [Das Menü](docs/menu.md) | alle Tasten, die Ausschlussliste und ihre Datei |
| [Server-Paket](docs/server.md) | installieren, Spieler freigeben, Grenzen |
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

Alle Hinweise: [docs/LICENSE-THIRD-PARTY.md](docs/LICENSE-THIRD-PARTY.md), auch in jeder Zip-Datei.

## Lizenz

Code: [MIT](LICENSE), Copyright (c) 2026 yourShika.

**Spieldaten:** Die GUIDs, Gegenstandsnummern und internen Namen in `tools/lootdata/` und `src/loot/loot_tables.h` sowie die
Code-Adressen und Bytemuster in Quelltext und Dokumentation bezeichnen Daten und Code von Enshrouded und gehören Keen Games. Sie sind
nur für das Zusammenspiel mit dem Spiel enthalten und werden auf Wunsch entfernt.

**Inoffizielles Fanprojekt**, nicht mit Keen Games verbunden und nicht von Keen Games unterstützt. Der Mod ändert das laufende Spiel im
Arbeitsspeicher. Nutzung auf eigene Gefahr; sichere Welt und Charakter. Die Autoren haften nicht für verlorene Gegenstände, Spielstände
oder Sperren.
