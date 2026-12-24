# Building from source

## What you need

- Visual Studio 2022 with *Desktop development with C++* (MSVC v143, Windows 10/11 SDK).
- Optional: Python 3 (checks the generated tables) and node 22.15 or later (test of the item names). Without them these checks are left
  out, and the end of the output says so.

## Build, test and pack

```powershell
git clone https://github.com/yourShika/Enshrouded-Loot-Magnet.git
cd Enshrouded-Loot-Magnet
powershell -ExecutionPolicy Bypass -File .\build-release.ps1            # build, test, pack
powershell -ExecutionPolicy Bypass -File .\build-release.ps1 -LowPriority -GameExe "<Enshrouded folder>\enshrouded.exe"
```

The script builds every `loot_*.vcxproj`, checks versions, imports and local paths, runs the offline tests and writes the zips with
their SHA-256 to `dist\`:

| File | For |
|---|---|
| `Enshrouded-Loot-Magnet-v2.0.0-esl.zip` | the launcher of the Enshrouded Modloader |
| `Enshrouded-Loot-Magnet-v2.0.0-shroudtopia.zip` | Shroudtopia, to extract into the Enshrouded folder |
| `Enshrouded-Loot-Magnet-Server-v2.0.0-esl.zip` | a dedicated server with the Enshrouded Modloader |

With the same compiler version, the same commit gives the same zips, byte by byte, in any folder.

| Option | Effect |
|---|---|
| `-LowPriority` | build with one core at idle priority |
| `-SkipTests` | build and pack only |
| `-NoZip` | do not pack |
| `-GameExe`, `-ServerExe`, `-ExeArgs` | more tests with your own copies of the game files, which are only read ([tests](../tests/README.md)) |

The game files are not part of this repository and must never be committed.

## `plan_check`

This tool runs the mod's own search for its game code on an `enshrouded.exe`. It only reads the file. `build-release.ps1` builds it to
`build\tests\plan_check.exe` and runs it when you give `-GameExe`. By hand:

```powershell
.\build\tests\plan_check.exe "<Enshrouded folder>\enshrouded.exe"
```

Exit code 0 means every feature resolved, 1 that something did not, 2 that the file could not be read.
[tests/README.md](../tests/README.md) shows how to build it alone.

## Repository map

| Path | Contents |
|---|---|
| `src/loot/` | The engine (sites, patches, magnet hooks, interaction pass) and the client mod |
| `src/menu/`, `src/overlay/`, `src/layer/`, `src/config/`, `src/catalog/` | Menu, drawing, Vulkan layer, exclusion list, item names |
| `src/server/` | The mod for dedicated servers |
| `src/loot/loot_tables.h` | Generated tables (corpses, creatures, plants and what they give, chests) |
| `include/`, `sdk/` | Interfaces of the two loaders |
| `packaging/` | Manifests, settings pages and guides of the packages |
| `tools/` | `plan_check`, table generators and their sources |
| `tests/` | Offline tests, see [tests/README.md](../tests/README.md) |
