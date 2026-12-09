# Offline tests

Nothing here starts the game or touches a running game process. Exe copies are read as
files and mapped by section, never loaded with `LoadLibrary`.

`build-release.ps1` in the repository root builds and runs everything below. By hand, from
an "x64 Native Tools Command Prompt for VS 2022" in the repository root:

```bat
mkdir build\tests
cl /nologo /O2 /EHsc /W4 /std:c++17 /I src /I include /Fo:build\tests\ tests\loot_core_test.cpp src\loot\loot_plan.cpp src\loot\loot_magnet.cpp src\loot\loot_interact.cpp src\loot\loot_settings.cpp src\loot\loot_patch.cpp src\loot\loot_mode.cpp /Fe:build\tests\loot_core_test.exe
cl /nologo /O2 /EHsc /W4 /std:c++17 /I src /I include /Fo:build\tests\ tools\plan_check.cpp src\loot\loot_plan.cpp /Fe:build\tests\plan_check.exe
build\tests\loot_core_test.exe --no-exe
build\tests\plan_check.exe "<Enshrouded folder>\enshrouded.exe"
```

## `loot_core_test`

`docs/loot-menu.md` 2.7 and 9.x. Run it from the repository root: it reads
`tools\lootdata\chest_components.tsv`.

**Without exe copies (`--no-exe`)**: about 52,800 checks in under a minute. It covers the
GUID tables and the forbidden-name rules, the settings file (defaults, clamping, atomic
write, hot reload), the toggle protocol with the minimap's menu, the row reasons, the mode
machine (solo, host, remote client) and the local-player rule, the loose-item classifier,
the corpse, plant and chest state machines, the stubs (golden bytes, and a machine-code
harness that executes them) and the frozen site write (`ThreadFreeze` with machine-code
threads of the test process). It says that this run is not enough for a release.

**With exe copies**: the full run (about 68,000 checks) also checks the plan (every site,
helper and record offset), the conflict and drift tests and the old build on which nothing
may resolve. It needs four copies of `enshrouded.exe`, checked by SHA256 (it fails if one
is missing or wrong):

```bat
build\tests\loot_core_test.exe <exe of 27093864> --prev <exe of 27063612> --prev <exe of 27054636> --old <exe of 26430625> [--alc <folder>]
```

| Build | Size | SHA256 |
|---|---|---|
| 27093864 | 35,725,896 | `12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33` |
| 27063612 (first `--prev`) | 35,728,456 | `20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d` |
| 27054636 (second `--prev`) | 35,723,336 | `9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c` |
| 26430625 (`--old`, nothing may resolve) | 35,476,040 | `5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77` |

`--alc <folder>` points to AutolootCoop's live patch bytes (`rva_*.bin`) for the old exe.
The game files are not part of this repository and must never be committed: get them
from your own Steam installation (Steam keeps only the current build, so older copies
have to be saved before an update).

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
chest, pet and bait lists from the game's template data after a game update. It needs
decompressed chunks of the game's `enshrouded.kfc_resources`; see the header of the script.
