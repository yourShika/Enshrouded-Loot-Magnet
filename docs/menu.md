# Das Menü von Loot Magnet

Diese Seite beschreibt Version 2.1.0. Wie weit sie im Spiel ausprobiert ist, steht oben in der
[README](../README.de.md).

<p align="center">
  <img src="images/menu-switches.png" width="62%" alt="Das Menü, Seite Schalter: vier Zeilen für Boden, selbst Abgebautes, Gegner und Truhen, alle eingeschaltet">
</p>
<p align="center">
  <img src="images/menu-exclusions.png" width="49%" alt="Das Menü, Seite Ausschlüsse: zuletzt gesehene und drei ausgeschlossene Gegenstände">
  <img src="images/menu-search.png" width="49%" alt="Das Menü, Seite Ausschlüsse: die Suche nach kupfer mit 20 Treffern">
</p>
<p align="center"><sub>Von der Mod selbst gezeichnet, außerhalb des Spiels.</sub></p>

Seit Version 2.0.0 zeichnet Loot Magnet sein Menü selbst. Enshrouded Minimap Plus wird
dafür nicht mehr gebraucht. Beide Mods laufen auch zusammen.

## Öffnen und schließen

**F9** öffnet das Menü, **F9** oder **Esc** schließt es. Es öffnet sich nur, wenn

- das Spiel im Vordergrund ist,
- kein Mauszeiger zu sehen ist (also nicht im Inventar, auf der Karte oder im Spielmenü),
- dein Spieler geladen ist.

Es schließt sich von selbst, wenn du das Fenster wechselst oder ein Fenster des Spiels
mit Mauszeiger öffnest. Laufen und Umsehen geht auch bei offenem Menü.

Die Schalter gelten in deiner eigenen Welt, allein oder als Gastgeber. Bist du auf einem Server,
bestimmt er, was gesammelt wird. Das Menü sagt das oben in einer Zeile: „Hier bestimmt der
Server, die Schalter gelten nur in deiner Welt“. Die Schalter sind dann blass gezeichnet, für
deine eigene Welt kannst du sie trotzdem umstellen. Es ist kein Fehler.

## Tasten

| Taste | Wirkung |
|---|---|
| Pfeil hoch / runter, Num 8 / Num 2 | Zeile auswählen |
| Leertaste, Num 5 | Seite „Schalter“: ein oder aus |
| Enter, Num 5 | Seite „Ausschlüsse“: Gegenstand ausschließen oder wieder erlauben |
| Pfeil rechts / links | Seite „Ausschlüsse“: alle Gegenstände mit diesem Namen ausschließen / erlauben |
| Entf | Seite „Ausschlüsse“: Gegenstand wieder erlauben |
| Bild auf / Bild ab | Seite „Ausschlüsse“: blättern |
| Tab | zwischen „Schalter“ und „Ausschlüsse“ wechseln |
| A bis Z, 0 bis 9, Leertaste | Text im Suchfeld der Seite „Ausschlüsse“ |
| Rücktaste | letztes Zeichen im Suchfeld löschen |
| F9, Esc | schließen |

Solange das Menü offen ist, bekommt das Spiel diese Tasten nicht. Alle anderen
Tasten gehen weiter an das Spiel, auch F7 und F10 der Minimap sowie Plus und Minus. Nur auf
der Seite „Ausschlüsse“ gehören auch die Buchstaben und Ziffern dem Menü, dort kannst du
also nicht mit WASD laufen.

Ist das Menü zu, nimmt die Mod nur die Menü-Taste an sich, und auch die nur, wenn sich das
Menü gerade öffnen lässt. In Fenstern des Spiels mit Mauszeiger bekommt das Spiel sie.

Die Tasten 1 bis 4 schalten nichts mehr direkt um. Umlaute lassen sich im Suchfeld nicht
eingeben, gefunden werden sie trotzdem (siehe unten).

## Seite „Ausschlüsse“

Was hier steht, sammelt die Mod nicht mehr von selbst ein. Mit **E** kannst du es immer
aufheben, und es wird nie etwas gelöscht. In ESL Loader findest du dieselbe Liste bei
Loot Magnet unter „Einstellungen“, dort heißt sie „Nie einsammeln“.

- **Suchen:** Tippe einen Teil des Namens. Es zählen der deutsche, der englische und der
  interne Name sowie die Nummer. Mehrere Wörter dürfen in beliebiger Reihenfolge stehen. Für
  „Bücher“ geht `bucher` und `buecher`. Enter schließt den gewählten Gegenstand aus.
- **Zuletzt gesehen:** Gegenstände, die die Mod zuletzt gesehen hat. Dieser Teil ändert sich
  nicht, solange das Menü offen ist.
- **Ausgeschlossen:** deine Liste. Darüber steht, wie viele Gegenstände darin sind und wie
  viele Funde die Mod seit dem Spielstart ihretwegen liegen gelassen hat.
- **Liste zurücksetzen:** erlaubt wieder alles. Enter fragt nach, ein zweites Enter innerhalb
  von 5 Sekunden führt es aus.

Mehrere Gegenstände können gleich heißen. Dann steht der interne Name daneben. Enter gilt nur
für den gewählten Gegenstand, Pfeil rechts für alle mit diesem Namen.

Gut zu wissen:

- Liegt in einer Leiche oder Truhe ein ausgeschlossener Gegenstand, bleibt sie ganz liegen.
- Was beim Ausschließen schon zu dir fliegt, kommt noch an.
- Bis die Mod nach dem Laden deinen Spieler erkannt hat, sammelt das Spiel wie gewohnt, auch
  Ausgeschlossenes.
- Solange die Liste nicht leer ist, bleibt der Hinweis „E halten“ sichtbar.

### Die Datei `loot_exclusions.json`

```json
{
  "schema": 1,
  "revision": 7,
  "items": [
    { "id": "0x12345678", "name": "Notiz", "added": "2026-12-24T12:10:00Z" }
  ]
}
```

Es zählt nur `id`. `name` ist eine Notiz, die Sprache des Spiels spielt also keine Rolle.
Höchstens 1024 Einträge sind möglich. Nummern, die die Mod nicht kennt, bleiben stehen und
heißen im Menü „Unbekannter Gegenstand 0x…“. Änderungen von außen, etwa durch ESL Loader,
gelten nach etwa einer Sekunde.

- **Beschädigt:** Die Mod nimmt die letzte gute Kopie (`loot_exclusions.json.bak`) und hebt
  die beschädigte Datei als `.bad` auf. Ist auch die Kopie unbrauchbar, sammelt sie **nichts**
  mehr von selbst, bis du im Menü eine neue Liste anlegst oder die Datei reparierst. Eine
  Datei über 1 MB gilt auch als beschädigt.
- **Leeren:** Nimm dafür „Liste zurücksetzen“. Löschst du nur die Datei, kommt die Liste aus
  der Kopie zurück.
- **Kein Speicherplatz:** Die Änderung gilt trotzdem. Die Mod versucht alle 10 Sekunden, sie
  zu speichern. Gelingt das nicht, ist sie nach dem Spielende weg.
- **Neuere Version:** Eine Liste von einer neueren Version wird benutzt, aber nicht geändert.

### Die Namen: `item_catalog.json`

Die Namen liest die Mod im Hintergrund aus deinen eigenen Spieldateien und merkt sie sich in
`item_catalog.json`. Nach einem Update des Spiels liest sie die Namen neu. Du kannst die Datei
jederzeit löschen. Lassen sich die Namen nicht lesen, zeigt das Menü Nummern. Deine Liste
gilt dann genauso.

## Einstellungen: `loot_menu.json`

Die Datei liegt neben den anderen Einstellungen von Loot Magnet und wird beim ersten Start
angelegt. Änderungen gelten nach etwa einer Sekunde, ohne Neustart.

```json
{
  "schema": 1,
  "menu_key": "F9",
  "position": "left-center",
  "migrated_from": "default"
}
```

- **`menu_key`**: `F2` bis `F11`, `F13` bis `F24`, `Insert`, `Delete`, `Home`, `End`,
  `PageUp`, `PageDown` oder `Backspace`. `F1`, `F12` und Num `*` sind nicht erlaubt.
  `F7` und `F10` gehen, gehören aber auch der Minimap; im Log steht dann ein Hinweis.
  `Delete`, `PageUp`, `PageDown` und `Backspace` haben auf der Seite „Ausschlüsse“ schon eine
  Aufgabe. Ist eine davon deine Menü-Taste, schließt dort nur **Esc** das Menü.
- **`position`**: `left-center` (Standard), `left-top`, `left-bottom`, `center` oder
  `right-center`.

Ist die Datei beschädigt, gilt für diese Sitzung F9. Die Datei bleibt, wie sie ist. Wenn
du sie löschst, wird sie beim nächsten Start neu angelegt.

## Umstieg von Version 1

Gibt es noch keine `loot_menu.json`, übernimmt die Mod einmal die alte Menü-Taste
(`loot_menu_key`) aus `shroudtopia.json`. Diese alte Datei wird nur gelesen. Danach zählt
nur noch `loot_menu.json`.

Läuft noch eine alte Minimap Plus, die selbst ein Loot-Menü auf F9 hat, erkennt die Mod
das beim ersten Tastendruck. Sie zeigt „Bitte Minimap Plus aktualisieren“ und nimmt für
diese Sitzung **F8**. Bei diesem ersten Druck können beide Menüs aufgehen. Auf einem
Server steht oben stattdessen die Zeile zum Server, der Hinweis steht dann nur im Log.

## Wenn das Menü nicht erscheint

Im Log der Mod steht der Grund, in Zeilen mit `[Loot] menu` oder `[Loot] overlay`.

- **Mod abgeschaltet:** Ist Loot Magnet in ESL Loader oder in `shroudtopia.json` aus, gibt es
  auch kein Menü, und das Spiel bekommt F9 selbst.
- **Fehler beim Zeichnen:** Das Menü schließt sich und gibt die Tasten zurück. Das Spiel
  läuft weiter, das Sammeln auch. Nach einem Wechsel der Auflösung, des Fenstermodus oder
  nach einem Neustart versucht die Mod es wieder.
- **Bildausgabe:** Gezeichnet wird bei normaler Ausgabe (SDR) und bei HDR10, bei anderen
  HDR-Arten nicht. Dann öffnet sich das Menü auch nicht.
- **Zeichnen ganz abschalten:** Umgebungsvariable `DISABLE_YOURSHIKA_LOOT_OVERLAY_LAYER=1`.
  Die Schalter stehen dann weiter in `loot_settings.json`.

## Für Entwickler

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tests\ui-tests.ps1
```

Das braucht Visual Studio 2022 und für die Probedaten node ab 22.15. Es baut die Layer-DLL
und alle Tests der Menü-Seite und führt sie aus, ohne Spiel und ohne Grafikkarte.
`tests/ui/two_layers_gpu.cpp` wird dabei nur übersetzt. Das Programm prüft
zwei echte Layer auf einer echten Grafikkarte und wird von Hand gestartet; wie, steht am
Anfang der Datei.

Mit `-Only catalog -GameDir <Ordner von enshrouded.exe>` liest der Test auch die echten
Spieldateien (nur lesend) und vergleicht die entpackten Blöcke mit denen von node. `-Names
<names.pkl>` vergleicht zusätzlich alle Namen mit der Datenanalyse. Die Ergebnisse liegen in
`build\tests-ui` und gehören nicht ins Repository, weil sie Spieltexte enthalten.
