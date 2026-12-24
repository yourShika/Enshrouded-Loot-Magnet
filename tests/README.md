# Offline tests

Nothing here starts the game or touches a running game process. Exe copies are read as
files and mapped by section, never loaded with `LoadLibrary`.

`build-release.ps1` in the repository root builds and runs everything below. For a release, give it
your exe copies, in one go:

```powershell
.\build-release.ps1 -LowPriority -GameExe <enshrouded.exe> -ServerExe <enshrouded_server.exe> -ExeArgs <the arguments of the full run below>
```

| Parameter | Checks that need it |
|---|---|
| `-GameExe` | `plan_check`, the changed helper functions of the client |
| `-ServerExe` | the changed helper functions of the server |
| both | the engine tests of `tests\server-tests.ps1` (`loot_server.dll` against the copies) |
| `-ExeArgs` | the full run of `loot_core_test`; it tests the helper functions of every copy itself |

All three are optional, and the copies are only read. The script passes the exes to every
`tests\*-tests.ps1` that has the parameters `-ServerExe` and `-ClientExe`; a tree without the server part
works too. At the end, "Checks that did not run" names what was left out. `-ExeArgs` is an array: from
PowerShell, separate its parts with commas.

By hand, from an "x64 Native Tools Command Prompt for VS 2022" in the repository root:

```bat
mkdir build\tests
cl /nologo /O2 /EHsc /W4 /std:c++17 /I src /I include /Fo:build\tests\ tests\loot_core_test.cpp tests\stubs\settings_v1.cpp tests\stubs\corpse_rules_v1.cpp src\loot\loot_plan.cpp src\loot\loot_magnet.cpp src\loot\loot_interact.cpp src\loot\loot_settings.cpp src\loot\loot_patch.cpp src\loot\loot_mode.cpp src\loot\loot_identity.cpp src\loot\loot_engine.cpp /Fe:build\tests\loot_core_test.exe
cl /nologo /O2 /EHsc /W4 /std:c++17 /I src /I include /Fo:build\tests\ tools\plan_check.cpp src\loot\loot_plan.cpp /Fe:build\tests\plan_check.exe
build\tests\loot_core_test.exe --no-exe
build\tests\plan_check.exe "<Enshrouded folder>\enshrouded.exe"
```

## `loot_core_test`

`docs/loot-menu.md` 2.7 and 9.x. Run it from the repository root: it reads
`tools\lootdata\chest_components.tsv` and `packaging\esl.settings.json`.

**Without exe copies (`--no-exe`)**: about 150,000 checks in about a minute. It covers the
GUID tables and the forbidden-name rules, the settings file (defaults, clamping, atomic
write, hot reload, other people's keys, and what the parser of 1.0.0 reads from it), the
toggle protocol with the menu, the row reasons, the mode machine (solo, host, remote client)
and the local-player rule, the loose-item classifier, the corpse, plant and chest state
machines, the interact key and the game's own option, two players with different rules, the
exclusion list on every way, a nearly full bag (also with hitches, a pause, an item that never goes and
two players), the settings page of the launcher, the
stubs (golden bytes, and a machine-code harness that executes them, the stub of the own
player included) and the frozen site write (`ThreadFreeze` with machine-code threads of the
test process). It says that this run is not enough for a release.

**`--entries <exe>`** (as often as you like, also with `--no-exe`): any supported client or server. It
changes single bytes at the start of every function of the game that the mod calls or relies on. Each
change must switch off exactly the rows that need the function, with its name in the message; another
address inside it must not matter. About 35 seconds per exe at idle priority.

**With exe copies**: the full run also checks the plan (every site, helper and record
offset), the conflict and drift tests, the helper functions of every copy as with `--entries`,
the old build on which nothing may resolve, and the place in `client_player_focus` that tells who the own player is (found in every client,
refused after small changes, not in the server). It needs seven files, checked by SHA256 (it
fails if one is missing or wrong):

```bat
build\tests\loot_core_test.exe <exe of 27093864> --prev <exe of 27063612> --prev <exe of 27054636> --old <exe of 26430625> --client <exe of 27234833> --client <exe of 27410447> --server <enshrouded_server.exe of 27410843> [--alc <folder>]
```

| Build | Size | SHA256 |
|---|---|---|
| 27093864 | 35,725,896 | `12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33` |
| 27063612 (first `--prev`) | 35,728,456 | `20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d` |
| 27054636 (second `--prev`) | 35,723,336 | `9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c` |
| 26430625 (`--old`, nothing may resolve) | 35,476,040 | `5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77` |
| 27234833 (first `--client`) | 35,728,968 | `598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6` |
| 27410447 (second `--client`) | 35,510,216 | `189a2b130a91ebcd87a5735c48e54ec6f6e29f8c91db6d49c3fece672add8478` |
| 27410843 (`--server`) | 22,924,232 | `8fbc801bcbe6645cf0a37f8f98a7d9352e475506bb7118640f55e9037814a427` |

`--alc <folder>` points to AutolootCoop's live patch bytes (`rva_*.bin`) for the old exe.
The game files are not part of this repository and must never be committed: get them
from your own Steam installation (Steam keeps only the current build, so older copies
have to be saved before an update).

The run also prints the **corpse simulation**: the same traces with the rules of 1.0.0, with
the current ones and with `fast_second_phase`, with median, 95th percentile and maximum of the
time in reach until the accept and the loot event. It fails if the current rules are slower,
miss more bodies or send a second loot event.

`tests/stubs/ui_stub.cpp` stands in for the menu while `src/menu/loot_ui.cpp` does not exist
(`loot_mod.vcxproj` picks one of the two). `tests/stubs/settings_v1.*` is the settings parser
as it was released in 1.0.0, `tests/stubs/corpse_rules_v1.*` are its rules for corpses. Do not
change them.

## `plan_check`

Runs the mod's own site and helper resolution (`LootPlan::ResolvePlan`) against any
`enshrouded.exe`, for example right after a game update, and prints what resolved:

```
sites=8/8 helpers=13/13 conflict=no
  ok   entry  (magnet entry hook: every row)
  ...
result: every feature resolved
```

Exit code 0 means the mod will arm every row on that build (as far as an offline check
can tell: the in-game checks still apply). Exit code 1 means the mod will switch the
affected rows off by itself; the messages say which check failed.

## `tools/gen_loot_tables.py`

`python -I tools\gen_loot_tables.py` regenerates `src\loot\loot_tables.h` from
`tools\lootdata\` and fails on any inconsistency (counts, duplicate GUIDs, forbidden
names). `build-release.ps1` checks that the committed header is up to date.

`tools/rebuild_lootdata.py` (with `tools/read_kfc_chunks.js`) rebuilds and checks the
chest, pet and bait lists and the items of the wild plants from the game's template data after a
game update. It needs
decompressed chunks of the game's `enshrouded.kfc_resources`; see the header of the script.

## `tools/version_check.cpp` and the other test scripts

`build-release.ps1` also loads the finished `loot_mod.dll` with `version_check`, which starts
nothing, and compares the version it reports with `assets\loot_mod\mod.json`. Then it runs every
`tests\*-tests.ps1`: the menu side and the mod as a whole (`ui-tests.ps1`), the server, and which exe
tests `build-release.ps1` itself runs and reports (`release-script-tests.ps1`).
