# Loot mod: design notes and implementation log

These are the design notes of `loot_mod.dll`. Sections 1 to 6 are written as rules, and
section 9 records what was built and why, in order, including every port to a new game
build. Keep them as a reference when you port the mod to a new Enshrouded build: every
rule in the code points to a section here. **To install and use the mod, read the [README](../README.md).**

Game builds: the mod was ported to Enshrouded client builds 27054636, 27063612 and
27093864 (sections 9.11, 9.15 and 9.17), was used on 27234833 and
27410447. On the old build
26430625, on which it was first researched, nothing arms any more. Vulkan; Shroudtopia, and
since 2.0.0 also ESL Loader.

Up to 1.0.0, the in-game menu (F9) was drawn by
[Enshrouded Minimap Plus](https://github.com/yourShika/Enshrouded-Minimap-Plus), not by this
mod. Paths in these notes that are not in this repository belong to that project:
`src/dllmain.cpp`, `src/rework/*` (except `exe_image.h` and `local_player_layout.h`),
`shaders/*`, `assets/mod.json`, `install.ps1`, `build-release.ps1`, `tests/loot_menu_test.cpp`,
`tools/gpu_offscreen_test.cpp` and the `docs/pergament-*` and `docs/minimap-*` notes. Some of
them were internal notes and were not published. `docs/loot-install.md` is now the
[README](../README.md).

**Since 2.0.0 there is only one DLL.** The menu is part of this mod, and the shared-memory
block (section 1.4) and its header are gone. Section 9.18 says what replaced them. The text
before it describes 1.0.0 where it talks about two DLLs. Section 9.19 has the rules of 2.0.0 for
corpses, loose items and the exclusion list; where the text before it says something else, 9.19 is
right.

This replaces AutolootCoop 1.6.0, which collects everything while you just walk
around. The goal: four switches that work live in
game, without a restart:

| # | Key in `loot_settings.json` | German menu label | Default |
|---|---|---|---|
| 1 | `ground_pickables` | Alles vom Boden aufsammeln | off |
| 2 | `mined_drops` | Nur selbst Abgebautes | **on** |
| 3 | `enemy_corpses` | Gegner automatisch plündern | **on** |
| 4 | `world_chests` | Truhen & Behälter leeren | off |

Two pieces of code are involved:

- A new Shroudtopia mod, `loot_mod.dll`. It holds every game patch and all loot logic.
- The existing `minimap_mod.dll`. It draws the menu in its Vulkan overlay and reads the
  keys.

The two DLLs talk through a small named shared-memory block (section 1.4).

The research inputs (the AutolootCoop analysis, disassembly listings, game data dumps
and the exe copies) are not part of this repository. `<work>` below refers to them.

All RVAs are for image base 0x140000000. In sections 2, 5, 6.4, 9.10 and 9.11, they are for
build 27054636, unless the text says otherwise. Below 0x816700 they are the same on 27063612.
From 0x816700 up, they are for 27054636 only, and the code there didn't all move by the same
amount: the helpers moved by -0x90, the rights code of 9.11 at 0x85AD93 by -0x40 and the code
above 0xE66FC0 (0xE6EC40, ...) by +0xAE0. 9.15 lists the 27063612 addresses of the helpers and
of the rights evidence (0x85AD53, 0xE6F720, 0xE6F72E); 9.11's other addresses from 0x816700 up
(such as 0xA7BB38) were not looked up again on 27063612. On 27093864, the code from 0x1EA730
to 0x84C1B0 (below 0x816700: every site, branch target, gate, the pickup resolver and the
rights function) is 0x130 higher than on 27063612, and the helpers above it moved by other
amounts; 9.17 lists the 27093864 addresses. Sections 9.1 to 9.9 describe older versions
and keep the RVAs of build 26430625. RVAs appear **only** in logs, tests and this
document. At runtime the code finds every site again by system name, byte pattern and
function-start check. If any check fails, that feature switches itself off (section 2.0).

---

## 1. Module layout, settings, live switching

### 1.1 New and changed files

| Path | Project | Purpose |
|---|---|---|
| `loot_mod.vcxproj`, `loot_mod.vcxproj.filters` | loot mod | New DLL project. Release x64, v143, `/std:c++17`, static CRT like the minimap. Output `build\x64\Release\mods\loot_mod.dll`. Links only kernel32/user32. |
| `include/embervale_loot_shared.h` | loot mod (verbatim from 1.4) | Shared-memory struct and helpers. It is included by both DLLs. |
| `src/loot/loot_mod.cpp` | loot mod | `Mod` subclass, `CreateModInstance`, worker thread, status logging. |
| `src/loot/loot_plan.h/.cpp` | loot mod | **Pure** site and helper resolution from a `MinimapImage::ImageView`. It runs both offline against the exe copy and in process. |
| `src/loot/loot_patch.h/.cpp` | loot mod | Near-page allocation, stub assembly, verified code writes, the entry trampoline. |
| `src/loot/loot_magnet.h/.cpp` | loot mod | Magnet entry wrapper, the C side of hooks A, B and N, the loose-item classifier, the repeat filter. |
| `src/loot/loot_interact.h/.cpp` | loot mod | Post-magnet pass for corpses, wild plants and chests, with its per-entity state machine. |
| `src/loot/loot_tables.h` (generated) | loot mod | GUID tables: corpses, creatures, plants (with crop/pick flags), chests. |
| `tools/lootdata/alc_tables.tsv`, `tools/lootdata/chest_allowlist.tsv` | loot mod | Copied from `<work>\alc\tables.tsv` and `<work>\chests\chest_allowlist.tsv`. |
| `tools/lootdata/chest_components.tsv` | loot mod | What the 108 chest templates carry. Its last column splits them into 21 fixed and 87 random ones (2.4). |
| `tools/lootdata/bait_templates.txt` | loot mod | The 12 thrown-bait templates that rows 1 and 2 never extend (2.1). |
| `tools/gen_loot_tables.py` | loot mod | TSV to `loot_tables.h`. Sorted, deduplicated, and it refuses forbidden names (2.6). |
| `src/loot/loot_settings.h/.cpp` | loot mod | Reads and writes `loot_settings.json`, clamps values, hot-reloads. |
| `assets/loot_mod/mod.json` | loot mod | Shroudtopia metadata. Default block `{"active": true}` only. |
| `tests/loot_core_test.cpp` (+ `.vcxproj` or a `cl` line in `tests/README.md`) | loot mod | Offline tests (2.7). |
| `THIRD-PARTY-NOTICES.md` | loot mod | Both MIT notices (AutolootCoop by TakeyaSaito; Auto Loot Plus by cw), copied verbatim from `AutolootCoop-LICENSE.txt`. We reuse AutolootCoop's technique and its corpse/creature/plant GUID tables. |
| `src/rework/game_input.h/.cpp` | Minimap Plus (menu) | Window-procedure subclass, key edges, swallow policy, fallback polling. |
| `src/rework/loot_menu.h/.cpp` | Minimap Plus (menu) | Menu state machine, shared-memory client, `BuildMenuFrame`. |
| `src/rework/menu_labels.h/.cpp` | Minimap Plus (menu) | GDI label-strip baker, run on the loader thread. |
| `src/rework/gpu_menu.h/.cpp` | Minimap Plus (menu) | `MinimapGpu::MenuRenderer`. |
| `shaders/pergament_sprite.hlsl`, `src/rework/minimap_shaders_spv.h` | Minimap Plus (menu) | New sprite modes 8 (panel) and 9 (pill). The header is regenerated with `tools/build_shaders.ps1`. |
| `minimap_mod.vcxproj`, `.filters` | Minimap Plus (menu) | Add the new `ClCompile` entries only. |
| `tools/gpu_offscreen_test.cpp` | Minimap Plus (menu) | New `--menu` cases (4.6). |
| `tests/loot_menu_test.cpp` | Minimap Plus (menu) | CPU test of the menu state machine and labels. |
| `src/dllmain.cpp`, `assets/mod.json`, `install.ps1`, `build-release.ps1`, `tests/README.md`, `docs/pergament-install.md` | Minimap Plus (wiring) | Wiring, the `loot_menu_key` default, install, docs. |

The loot mod includes `src/rework/exe_image.h`, which is header-only
(`FindNamedSystemFunctionRva`, `FindPatternRvas`, `IsFunctionStartRva`,
`IsFunctionStartInProcess`, `SafeRead`). It must not modify that header. If it needs
more helpers, it adds them in `src/loot/`.

The minimap mod version stays at 0.4.46. `loot_mod` starts at version 0.1.0 in its
own `mod.json`.

### 1.2 Settings: `mods\loot_mod\loot_settings.json`

The loot mod owns this file. It sits next to the DLL; the path comes from
`GetModuleFileNameW` on the mod's own module. The mod **never** writes
`shroudtopia.json`, because the loader writes and watches that file itself.

```json
{
  "version": 1,
  "ground_pickables": false,
  "mined_drops": true,
  "enemy_corpses": true,
  "world_chests": false,
  "ground_radius_m": 8.0,
  "drops_radius_m": 8.0,
  "corpse_radius_m": 6.0,
  "chest_radius_m": 4.0,
  "corpse_delay_s": 1.0,
  "hide_hold_e_prompt": true,
  "debug_logging": false
}
```

**Value ranges.** Out-of-range values are clamped and logged once.

| Setting | Range |
|---|---|
| `ground_radius_m`, `drops_radius_m` | 2–15 |
| `corpse_radius_m` | 2–12 |
| `chest_radius_m` | 2–8 |
| `corpse_delay_s` | 0–5 |

The vanilla loose-item ranges are 1.75 m (passive) and 3.5 m (holding E). Every
setting only ever *raises* a vanilla range, never lowers it.

**First run.** If the file is missing, the defaults above are written once.

**Parsing.** A tiny tolerant parser reads flat key/value pairs (bool, number). An
unknown key is ignored, whatever its value is. A malformed file keeps the last
good values (at the start: the defaults), logs once, and is not overwritten until the player changes something in the menu.

**Writing.** The file is written only on a change. Writes are debounced by 500 ms and
done on the worker thread, atomically: `loot_settings.json.tmp` followed by
`MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH)`. ESL Loader writes the same file, so
both hold `loot_settings.json.lock` (opened without sharing, deleted on close) from the
reading to the writing. While ESL Loader has it, the switches wait; they already count.

**Hot reload.** The worker checks the file's mtime at 1 Hz and ignores the mtime of
its own last write. So radii, delay, `hide_hold_e_prompt` and `debug_logging` can be
edited live in a text editor. The four toggles also change live through the menu.

### 1.3 Live switching model

Patches are installed **once**, at arm time, whatever the toggle states are. With
every toggle off, each stub behaves exactly like the vanilla instructions it
replaced.

The hooks read the toggles from plain `std::atomic<std::uint32_t>` flags that the
worker publishes:

- `g_effective`: bit per row (ground, drops, corpses, chests);
- `g_ext`: loose-item extension active, meaning row 1 or row 2 is effective;
- the radii, as `std::atomic<float>`;
- the float block of section 2.1.

A toggle change is a single store. Hooks pick it up on their next call. Code bytes
change at runtime in one case only: the optional one-byte "Hold E" prompt patch
(2.1.5).

**Effective rows.**

- Row r is effective when `enabled(r) && available(r)`.
- Loose **DROP** items are extended when row 1 **or** row 2 is effective, with radius
  `max` of the effective rows. "Everything from the ground" includes the player's own
  drops.
- When row 1 is effective, the menu shows row 2 as "inbegriffen" ("included"). Row 2
  keeps its own saved state and can still be switched.

### 1.4 Shared state between the DLLs (`include/embervale_loot_shared.h`)

Both DLLs include this file unchanged.

```cpp
#pragma once
// Live state exchange between loot_mod.dll (owner of the loot hooks) and
// minimap_mod.dll (owner of the menu). docs/loot-menu.md section 1.4.
// Every field has exactly one writing DLL. All accesses use Interlocked* or the
// seqlock below. Readers validate every value: any process in the session can open
// a Local\ mapping.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <cwchar>

namespace EmbervaleLoot
{
    constexpr LONG kMagic = 0x54534C45;            // 'ELST'
    constexpr LONG kMagicInitializing = 1;
    constexpr LONG kLayout = 4;                    // 4: kReasonRestart; 3: localPlayerId, kReasonWaiting (docs/loot-menu.md 9.9)
    constexpr int kRowCount = 4;
    constexpr LONG kRowMask = 0xF;
    enum Row : int { kRowGround = 0, kRowMinedDrops = 1, kRowEnemyCorpses = 2, kRowWorldChests = 3 };
    enum Reason : LONG
    {
        kReasonOk = 0,
        kReasonClient = 1,          // remote client: looting runs on the server, not here
        kReasonSiteFailed = 2,      // pattern/layout/gate check failed (see log)
        kReasonConflict = 3,        // AutolootCoop.dll loaded or its patches present
        kReasonStarting = 4,        // not armed yet
        kReasonUnsafe = 5,          // disabled in code (section 2.x explains why)
        kReasonNoLocalPlayer = 6,   // server world, but the local player is not proven yet
        kReasonWaiting = 7,         // hint only: nothing is simulated here now (pause, menu, loading);
                                    // the row stays available
        kReasonRestart = 8,         // not armed, and a world was already loaded in this game session:
                                    // only a game restart arms the mod
    };
    constexpr LONG kReasonLast = kReasonRestart;
    // May the saved choice of a row be changed? Only hard failures lock a row: with any other
    // reason the choice is saved and works once the reason is gone. Both DLLs use this rule.
    inline bool ReasonAllowsEdit(Reason reason)
    {
        switch (reason)
        {
        case kReasonOk:
        case kReasonClient:
        case kReasonStarting:
        case kReasonNoLocalPlayer:
        case kReasonWaiting:
        case kReasonRestart:
            return true;
        default:
            return false;
        }
    }
    enum Mode : LONG { kModeUnknown = 0, kModeSolo = 1, kModeHost = 2, kModeClient = 3 };

    struct alignas(64) LootShared
    {
        // header: written once by whichever side creates the block
        volatile LONG magic;
        volatile LONG layout;
        volatile LONG size;
        volatile LONG reserved0;
        // written by loot_mod only
        volatile LONG lootHeartbeat;               // GetTickCount() every 250 ms
        volatile LONG enabledMask;                 // user intent per row (persisted)
        volatile LONG availableMask;               // row can run now
        volatile LONG effectiveMask;               // what the hooks currently do
        volatile LONG reasons;                     // 4 bits per row (Reason), row r at bits 4r..4r+3
        volatile LONG stateSeq;                    // ++ after any loot_mod field above changes
        volatile LONG ackedRequests[kRowCount];    // last toggleRequests[r] value processed
        volatile LONG mode;                        // Mode
        volatile LONG reserved1[3];
        // written by minimap_mod only
        volatile LONG toggleRequests[kRowCount];   // InterlockedIncrement per key press
        volatile LONG menuOpen;
        volatile LONG minimapHeartbeat;            // GetTickCount() at <= 10 Hz
        volatile LONG worldMapOrCursorUi;          // 1 while the world map or any cursor UI is open
        volatile LONG localPosSeq;                 // seqlock: odd while writing
        volatile LONG localPosTick;                // GetTickCount() when the game produced the sample (not the publish time)
        volatile LONG localPlayerId;               // entity id of the local player in that sample (LocalPlayerData)
        volatile LONG64 localPos[3];               // its raw int64 fixed-point position, as the minimap captures it
        volatile LONG minimapWorldSeen;            // 1 once the minimap had a player position in this process (never cleared)
        volatile LONG reserved3[29];
    };
    static_assert(sizeof(LootShared) == 256, "LootShared layout");
    static_assert(offsetof(LootShared, toggleRequests) == 72, "LootShared layout");
    static_assert(offsetof(LootShared, localPlayerId) == 108, "LootShared layout");
    static_assert(offsetof(LootShared, localPos) == 112, "LootShared layout");
    static_assert(offsetof(LootShared, minimapWorldSeen) == 136, "LootShared layout");

    inline void FormatMappingName(wchar_t (&name)[64])
    {
        swprintf_s(name, L"Local\\EmbervaleLootState-%lu", GetCurrentProcessId());
    }

    // Opens or creates the block. Returns nullptr on failure; call again later.
    // The creator initialises the header: CAS magic 0 -> kMagicInitializing, write layout
    // and size, then InterlockedExchange(magic, kMagic). A reader treats the block as
    // unusable until magic == kMagic && layout == kLayout && size == sizeof(LootShared).
    inline LootShared* OpenShared(HANDLE& mapping)
    {
        wchar_t name[64];
        FormatMappingName(name);
        mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
            static_cast<DWORD>(4096), name);
        if (mapping == nullptr)
            return nullptr;
        void* view = MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 4096);
        if (view == nullptr) { CloseHandle(mapping); mapping = nullptr; return nullptr; }
        auto* shared = static_cast<LootShared*>(view);
        if (InterlockedCompareExchange(&shared->magic, kMagicInitializing, 0) == 0)
        {
            InterlockedExchange(&shared->layout, kLayout);
            InterlockedExchange(&shared->size, static_cast<LONG>(sizeof(LootShared)));
            InterlockedExchange(&shared->magic, kMagic);
        }
        return shared;
    }
    inline bool IsReady(const LootShared* s)
    {
        return s != nullptr && s->magic == kMagic && s->layout == kLayout &&
            s->size == static_cast<LONG>(sizeof(LootShared));
    }
    inline void CloseShared(LootShared*& shared, HANDLE& mapping)
    {
        if (shared != nullptr) UnmapViewOfFile(shared);
        if (mapping != nullptr) CloseHandle(mapping);
        shared = nullptr; mapping = nullptr;
    }
    inline Reason RowReason(LONG reasons, int row) { return static_cast<Reason>((reasons >> (4 * row)) & 0xF); }
}
```

**Toggle protocol.** Each field has a single writer, so no press is lost.

1. The menu does `InterlockedIncrement(&toggleRequests[r])` once per press. It never
   sends a request for a locked row. `ReasonAllowsEdit` decides that for both DLLs: only
   hard failures lock a row (9.9).
2. The loot worker (every 50 ms) computes `delta = toggleRequests[r] - ackedRequests[r]`
   as an unsigned 32-bit value.
3. If `delta` is between 1 and 16, the worker flips `enabledMask` bit r once if `delta`
   is odd, and leaves it as it is if `delta` is even.
4. If `delta > 16`, the request is garbage: it is acked without effect and logged once.
5. Requests on locked rows are acked without effect. A press on a row that is only
   without effect right now is saved. It never makes the row effective
   (`effective = enabled & available`).
6. The worker then sets `ackedRequests[r] = toggleRequests[r]` and increments `stateSeq`.

The latency from key press to the hooks is at most about 50 ms.

**Local player sample.** The minimap publishes the local player's position and entity
id at ≤ 10 Hz with a seqlock:

1. increment `localPosSeq` (it becomes odd);
2. write `localPos[0..2]` with `InterlockedExchange64`, then `localPlayerId`, then
   `localPosTick`;
3. increment `localPosSeq` again (it becomes even).

- `localPosTick` is when the game produced the sample, not when it was published. The
  minimap draws a cached position for up to 15 s, so the publish time would make an
  old position look current.
- Only a **verified** sample is written: its camera record belongs to the entity that
  `LocalPlayerData` names (9.9). Any position, verified or not, latches
  `minimapWorldSeen`.

The loot side retries up to 2 times if the sequence number was odd or changed during
the read. The position is the same raw int64 fixed-point value that
`CapturedPlayerPosition` holds. Whether that is the same scale as the magnet's
`[record+0x28]` is checked in game (`d=` in the mode line, 5.2).

---

## 2. The toggles: sites, methods, rules

### 2.0 Arming and fail-closed rules (apply to every toggle)

**Startup.** The worker thread is started in `Load`. It:

1. Waits until `CurrentProcessImage()` is valid and the named system
   `player_control_action_sequence` resolves. It polls at 4 Hz, for at most 120 s.
2. Refuses to arm, with reason 3 on all rows and one log line, if
   `GetModuleHandleW(L"AutolootCoop.dll")` is loaded or any site byte differs from the
   vanilla bytes below. It re-checks for AutolootCoop every 5 s.
3. Refuses on `ModContext.game.isServer` (dedicated server, `_server.exe`): reason 5,
   "dedicated server not supported in v1".
4. Resolves the **plan** (`loot_plan.cpp`, pure, offline-testable). The plan holds every
   site, the expected vanilla bytes, the helper functions and the record offsets.
5. Gates every patched site: `IsFunctionStartRva` plus `IsFunctionStartInProcess`
   (RtlLookupFunctionEntry, following chained unwind entries to the primary function)
   must report that the site lies inside the expected primary function. The magnet
   0x2F4960 has chunks at 0x2F4996, 0x2F4C54, 0x2F5751 and 0x2F5776, which chain back to
   it. The HUD function is 0x2BB1F0.
6. Installs the patches. Each site is compared with `memcmp` to its vanilla bytes
   immediately before the write. Each write is `VirtualProtect`, copy, restore
   protection, `FlushInstructionCache`. A rel32 jump is written as one 8-byte aligned
   store where alignment allows; otherwise the tail is written first and the 5-byte
   jmp last. The jump sites overlap two instructions each, so they are written with
   every other thread of the game suspended and only when none of them is stopped
   between those two instructions (9.8). Arming also waits until no world was seen in
   this process (9.8).
7. Pins `loot_mod.dll` with `GetModuleHandleExW(FROM_ADDRESS | PIN)` in `Load`, before
   the worker thread exists, so neither the worker nor the C targets of the stubs can
   outlive the module's code (9.7, R2-5).
8. **Fail closed.** A check failing for one feature disables only the rows that need
   it (reason 2) and logs one line naming the check, the RVA found and the expected
   bytes. The game keeps running. This also holds at runtime: an access fault in the
   loose-item classifier (hook A) ends the extension at once (box back to 7 m, the prompt
   restored). Row 1 then keeps only its plant part and row 2 is locked. The exclusion
   list and the whole-stack rule go on (9.19).
9. **Unload / Deactivate.** Sets every effective flag to 0, which makes the stubs
   pass-through, and restores the prompt byte. The menu closes at once, and the worker
   gives the window its own procedure back: a switched-off mod has no menu, keeps no key
   and draws nothing. It is set up by the first Activate. It never removes jumps while game
   threads may be inside a stub. Unload waits up to 5 s for the worker; if it has not
   stopped, nothing it uses is freed (9.7).

**Stub rules.**

- All stubs live in one 0x1000 page allocated within ±1.8 GB of the exe, PAGE_EXECUTE_READ
  after assembly. A separate RW data page holds the float block and flags.
- Every stub that calls C:
  - saves rax, rcx, rdx, r8–r11 and xmm0–xmm5;
  - aligns rsp to 16 and reserves 0x20 bytes of shadow space;
  - restores everything afterwards.
- On exit, every register, other than those the replaced vanilla instructions write,
  holds exactly what the vanilla instructions would leave. The C functions are MSVC
  x64 ABI (xmm6–15 preserved).
- Each stub has an inline **fast path**: `cmp byte [rip+g_extActiveByte], 0` followed
  by the vanilla instructions. With rows 1 and 2 off, no C call ever happens on the
  magnet's per-candidate path.

**Thread safety in hooks.**

- No locks and no heap allocation. Fixed tables only.
- The wrapper takes a non-blocking owner flag
  (`InterlockedCompareExchange(&g_passOwner, tid, 0)`). If another thread holds it, this
  magnet call runs pure vanilla. So every table is touched by one thread at a time.

**Rate limits.** Loose-item extension and the interactable pass each run at most every
100 ms (10 Hz) for the local player. All other magnet calls are vanilla.

**World map and cursor UI.** No extension and no pass while
`worldMapOrCursorUi == 1`. The calls are still counted and the players still recorded
then (9.9); otherwise an open menu would look like a stopped server. If the minimap heartbeat is older than 3 s, the worker uses
`GetCursorInfo` showing state at 10 Hz as a fallback. While the world map is open,
the work is exactly what the game already does.

### 2.0.1 Shared magnet entry hook (needed by all four rows)

**Target.** The vanilla area-loot ("magnet") function 0x2F4960, `void(record*, bool holdE)`.
It is called once per player per tick from the named system
`player_control_action_sequence` (update function 0x2DFC40) at 0x2E146E.

**Resolution.**

1. `FindNamedSystemFunctionRva(image, "player_control_action_sequence")` gives 0x2DFC40.
2. Pattern `9908` (in `<work>\alc\patterns.txt`) must be unique in `.text`. Its match is
   the magnet entry.
3. The magnet must be the target of exactly one `E8` call inside the system function
   (scan 0x4000 bytes).
4. Its body must contain `BA 6D B5 0A 73 41 B8 80 00 00 00`
   (`mov edx, 0x730AB56D; mov r8d, 0x80`: the LootInteractionEvent allocation).

**Patch.** Steal the first 12 bytes, `88 54 24 10 48 89 4C 24 08 55 53 57`. They are
position-independent. The trampoline runs them and then jumps to entry+12. The entry
is replaced by `jmp rel32` to `MagnetWrapper` plus 7 NOPs.

**`MagnetWrapper(record, holdE)`** (the order changed in 9.9):

1. Read `ctx = *record`, `frame = *ctx`, the world role, and for a server world the tick
   and the simulation pointer, under SEH. `ctx` is a `{frame*, index}` pair on the job's
   stack. The helpers take it as `world`, but its address says nothing about which world
   it is. A read fault runs vanilla and turns all rows off.
2. Role 1 (the client's prediction): count the call and run vanilla. Any other role
   except 0: run vanilla and record nothing.
3. Role 0 (server world): read the player id and position. Under a short try-lock,
   detect a new world, record the player in the ring and count the call. If the lock is
   busy, run vanilla and record nothing.
4. If a cursor UI is open, run vanilla.
5. Try to take `g_passOwner`. If that fails, run vanilla. In a new world, clear the
   loose cache and the pass tables first.
6. `local` = this call's (world generation, player id) pair equals `g_localIdentity`.
7. `extendNow = local && row 1 or 2 effective && (now - g_lastExt >= 100 ms)`, and no
   accessor that the classifier needs is missing, and the player isn't known to lack
   EditWorld (2.1). If set:
   - write the box float (2.1.1) to `max(7.0, Rext + 1.0)`;
   - set `g_extThreadId = GetCurrentThreadId()` and `g_extActiveByte = 1`;
   - clear the per-call scratch slot `{entityId = 0, range = 0}`.
   Otherwise write the box float back to 7.0.
8. `trampoline(record, holdE)`, which runs the vanilla magnet plus hooks A, B and N.
9. Set `g_extActiveByte = 0` and `g_extThreadId = 0`.
10. If `local && (now - g_lastPass >= 100 ms) && (rows 1, 3 or 4 effective)`: run
    `InteractPass(record)` (2.3, 2.4, 2.2.2), then the result check (5.2). The pass reads
   the player's rights first. Without them, it sends nothing (2.2.2).
11. Release `g_passOwner`. Account timing (5.3).

The C side of hooks A, B and N also checks `GetCurrentThreadId() == g_extThreadId`.
This covers a guest's magnet call on another thread reading the shared byte.

### 2.1 Row 1 `ground_pickables` and row 2 `mined_drops`: loose items

**What they cover.**

- Loose items are entities with `RuntimePickupItem`. The vanilla magnet's box query only
  ever returns those (type hash `0x334F689A`, read from `[0x14155A838]`). In build
  26430625, it was `PickupItem` (`0x08775A90`), which no entity has any more (9.11).
- **Row 1** covers every loose item (stones, twigs, logs, world key items) plus the
  wild plants of 2.2.2.
- **Row 2** covers only the class DROP: items that a resource node or a broken object
  spawned.

**Classifier.**

- It runs in hook A's C side, on the first sight of an entity id.
- Results are cached in a 1024-entry open-addressing table. Each entry has the id, the
  class, the times, the back-off and the last result (2.1.3, 9.13). Linear probing is
  capped at 16 probes. Entries expire 60 s after last seen. On overflow, the oldest
  entry in the probe window is evicted.
- Classes:

| Condition at first sight (first match wins) | Class |
|---|---|
| own `Inventory` (record[0x510]): a generic item stack or a thrown torch | VANILLA_ONLY |
| `Actor` (record[0x4E8]): a live fish, tame or wild | VANILLA_ONLY |
| template GUID in `kThrownBaits`: thrown taming bait | VANILLA_ONLY |
| `AreaLootOverride` present (record[0x478]) and byte `exclude` != 0 | VANILLA_ONLY: never extended |
| `AreaLootOverride` present and `exclude` == 0 | DROP (resource node: mined, chopped, broken rock) |
| `Velocity` present (record[0x4E0]), \|v\| > 0.1 m/s and no `AreaLoot` (record[0x470]) | DROP (fresh spawn from a pot, crate or destructible) |
| anything else, `DespawnLink` with parent != 0 included | GROUND |

- Being pulled by the vanilla magnet also adds Velocity, which is why "no AreaLoot" is
  required. An item misclassified while being pulled is already within vanilla range,
  so the error is harmless.
- Row 2 effective extends DROP. Row 1 effective extends DROP and GROUND. VANILLA_ONLY is
  never extended.
- **Put down or alive.** The first three rules exist because hook B lets extended items
  past the collect gate (2.1.3). Without them, a thrown torch or bait would come straight
  back, even with auto-collect off, and fish would be taken from 8 m. The game still
  decides about these items, within its own ranges. In the template data (532
  templates with `RuntimePickupItem`: 252 with `exclude` = 1, 147 with 0, 133 without
  `AreaLootOverride`):
  - Exactly 6 have their own `Inventory`: `Base_LootPickup_Gravity_Inventory` and the 5
    `Pickup_Tool_ThrowableTorch_*`. No mined-drop template is among them. The data that
    was searched lists the generic one only in the table of all templates, so nothing
    there spawns it. The torches' pickup data names no item, so `canTake` probably
    refuses them anyway (not tested in game).
  - Exactly the 28 fish have `Actor`.
  - 12 have `FoodBait`. The other rules do not cover them: they have `RuntimePickupItem`
    and `Velocity` but no `Inventory` or `AreaLootOverride`, exactly like mined drops, and
    their pickup data names the bait item. The magnet's system cannot read `FoodBait`,
    so these go by GUID (`tools/lootdata/bait_templates.txt`). An entity without a
    template GUID is not bait.
- **A missing accessor is never "not there".** If the world doesn't know one of these
  component types, its accessor in the record is null. The game's functions then return
  null, as if only this item didn't have the component. A put-down item or a fish would
  look like a plain drop. So if the accessor of `Inventory`, `Actor`, `AreaLootOverride`,
  `Velocity`, `AreaLoot` or `CurrentTransform` is missing, the call isn't extended
  (`MayExtendCall`), and the classifier says VANILLA_ONLY. The log names it once (5.2).
- **Rights.** The game's magnet itself refuses an item without EditWorld (8), and near a
  base without EditBase (4). No hook skips these checks (below). If the player is known to
  have no EditWorld, the call isn't extended, because the game would refuse every item.
  If the rights are unknown, the call is extended as usual: the game still checks
  every item.
- **Order of the game's checks** for one item: `exclude` (0x2F4D61), building zone
  (0x2F4DAE), distance with **hook A** (0x2F4F1B), sight (0x2F4F42 to 0x2F5135, skipped for
  items with `AreaLoot`), pickup data (0x2F513B), EditWorld (0x2F51A2), EditBase or not in a
  base (0x2F51AA to 0x2F523D), the pull range with **hook B** (0x2F52B8), the collect gate
  (0x2F52C1), `canTake` (0x2F52D5), **hook N** (0x2F52E2). Hook B skips only the 13 bytes of
  the gate, so everything from 0x2F513B to 0x2F5243 always runs first. The plan checks
  that the pickup data check lies between hooks A and B, and that `canTake` comes right
  after the gate.
- **Radius per class.** DROP uses `max(drops_radius if row 2, ground_radius if row 1)`.
  GROUND uses `ground_radius`.
- **"Items I produced".** v1 approximates this as DROP items within `drops_radius` of
  the **local** player, in the local player's magnet call only.
  - **Hosting with guests:** a DROP item is extended only when it is nearer to the
    local player than to every other player the magnet saw in the last 2 s (positions
    from the player ring, snapshotted at the start of the extended call; a tie goes to
    the other player). The item position is the same `CurrentTransform` the magnet
    reads. So ore a friend mines next to them stays for the friend; drops between two
    players go to the nearer one. If the position cannot be read, the item is left to
    vanilla. This applies to DROP items whichever row extends them. The debug line
    counts it as `drops_yielded`.
  - The exact v2 variant would hook after the spawn calls in `mining_node_events`
    (0x40DE68 / 0x40DF42) and record `newEntityId → HitEvent.sourceId ([rbp-70h])`. It
    is not in v1.

#### 2.1.1 Box size (data patch, no code at runtime)

| | |
|---|---|
| Site | `movss xmm5, [rip+disp32]` at 0x2F49BF (disp32 at 0x2F49C3, vanilla `05 12 11 01`, constant 7.0 at 0x141405BCC). Pattern `9908` ends with its `F3 0F 10 2D`, at entry+5Fh. |
| Patch | Point the disp32 at our float `F_box` in the RW data page. It must be reachable with rel32; otherwise the box feature fails, reason 2 for rows 1 and 2. |
| Live | The wrapper stores 7.0 (vanilla) or `max(7, Rext + 1)` per call, as an aligned 4-byte store. |
| Rule | Never edit the shared constant at 0x141405BCC. |

#### 2.1.2 Hook A, max-distance site (22 bytes at 0x2F4F1B to 0x2F4F31)

**Vanilla bytes** (pattern `9ad0` plus the `ja` that pattern `a450` starts with):
`F3 0F 5C C6 41 0F 28 FB F3 0F 5F F8 41 0F 2F FD 0F 87 <rel32 skip>`.
That is `subss xmm0,xmm6; movaps xmm7,xmm11; maxss xmm7,xmm0; comiss xmm7,xmm13; ja skip`.

- The skip target is read from the rel32 (0x2F56BA). It must equal the skip targets
  of B and N.
- xmm11 is 0 here (`45 0F 57 DB` earlier) and xmm13 = 3.5. xmm10 is now the position
  scale, 2^-32. In build 26430625, xmm10 was 0 and xmm11 was the scale. With the old
  stub, distances would be wrong by almost nothing.

**Stub.**

1. Replay the three arithmetic instructions. The stub copies the checked bytes of the
   site, so the zero register can't differ from the one in the exe.
2. If `g_extActiveByte == 0`, run `comiss xmm7, xmm13; ja skip; jmp 0x2F4F31`.
3. Otherwise call `float ExtRangeA(void* record /*rbx*/, void* entityInfo /*[rsp+50h] of the caller frame*/, uint32_t id /*edi*/, float distance /*xmm7, passed in xmm3*/)`.
   It returns 0 when the item is not extended.
4. Compare xmm7 with `max(xmm13, range)` using a stack temp. xmm13 and xmm0 must not
   change.

**`ExtRangeA`:**

1. Thread check. End the try of the item before this one (9.13), which also clears the
   scratch slot. Classify (also when out of reach, because the class depends on the
   first sight). Update the distance band for the quick retries (2.1.3). Pick the class
   radius.
2. **Reach:** if the distance is greater than the radius (or NaN), return 0. The box
   reaches 1 m farther than the radius on each axis, and more at its corners, so many
   items in it are out of reach. They use no candidate slot, do not count as `found` and
   get no back-off. If the radius is set below the vanilla range, the game alone decides
   about items beyond the radius.
3. Cap: at most 24 extended candidates per call. The 25th and later get 0. This bounds
   the extra line-of-sight raycasts that the vanilla code runs next.
4. Back-off (2.1.3), then the host attribution for drops.
5. Only when `range > 0`: keep what is known about this try (9.13), set `stage` = 0, then
   the scratch id, and the scratch range last.

The mod adds no way around the sight test for loose items. The game itself skips it for
items that already have `AreaLoot`, as before. Corpses and plants need no line of sight in
our own pass.

#### 2.1.3 Hook B, pull-range compare (9 bytes at 0x2F52B8)

| | |
|---|---|
| Vanilla | `0F 2F F8 0F 87 <rel32 skip>` (`comiss xmm7,xmm0; ja skip`), found as the tail of pattern `9b08` at 0x2F52AE. |
| Stub | Fast path is vanilla. With extension active: if `scratch.id == edi && scratch.range > 0`, compare xmm7 with `max(xmm0, scratch.range)` without changing xmm0. Since 9.13, right after the thread and id checks: `mov dword [rip+stage], 1`. |
| Return | 0x2F52C1 (the game's collect gate), or 0x2F52CE for an extended item in range. |

**The collect gate.** At 0x2F52C1 the game tests the magnet's second argument
(`cmp byte [rbp+5C8h], 0; je skip`). The caller computes it **before** the call
(0x2C2540): `PlayerState` bit 0x80 AND (the game option `AutoCollectLooseLoot` OR the
AreaLoot key is held). Bit 0x80 means that the previous magnet call saw a loose item
in reach. With 60 calls per second and 10 extended ones, the vanilla calls in between
clear that bit, so beyond 3.5 m the gate was always closed (9.9). An extended item in
range now continues behind the gate. `canTake`, line of sight, hook N and the repeat
filter still apply, and every other item still meets the gate. Items that were
put down or are alive are never extended (2.1). The plan accepts this only if those 13
bytes are exactly this gate and the `canTake` call follows them. Otherwise the
loose-item feature is off (reason 2).

**Where the argument comes from.** Skipping the gate is only safe while its argument
means exactly what is described above. The plan (`CheckGateArgument`) therefore also
checks:

- **the call:** the code from 0x2E1454 to the magnet call is
  `mov rdx,[rbp+..]; mov r8,r13; mov rcx,[rbp+..]; call helper; movzx edx,al;
  lea rcx,[rbp+..]; call magnet`;
- **the helper:** every byte of its body (0x2C2540 to 0x2C2563);
- **the magnet's use of the same data:** its range selection (0x2F5287), except the
  displacement of its input accessor, and its update of `PlayerState` bit 0x80
  (0x2F57B3). The helper must use the same component, flag offset (+5B8h), `PlayerState`
  and key function (0x47F890). These checks cover the bytes that the patterns leave open.

If anything differs, only the loose-item feature is off (reason 2). One thing is not
checked: which input accessor the caller keeps in r13. The call site only shows that
r13 is passed on.

**Vanilla limit.** Near a building zone (actor state 54) the game skips loose items
without `AreaLootOverride` (0x2F4DAE). Stones and twigs next to a base are never taken.

**Back-off.** An item **in reach** that was extended 5 times without reaching hook N
(behind a wall, or it does not fit) is extended only once per second after that. Time
spent out of reach does not count: an item that comes into reach is extended by the next
extended call. When the player comes closer, after a confirmed sight block, an item gets
quick retries: at most 5 fast tries per band, from 3.5 m and from 2.0 m (9.13).

#### 2.1.4 Hook N, near test / instant take (10 bytes at 0x2F52E2)

**Vanilla:** `44 0F 2F E7 0F 86 <rel32 pull>`, that is `comiss xmm12(0.5),xmm7; jbe 0x2F5393`.
Found as pattern `9c08` + 8. Fall-through to 0x2F52EC is the vanilla "take": it sends a
LootInteractionEvent through record[0x568].

The site is **after** the vanilla `canTake` call 0x2C5040 at 0x2F52D5. That is the
game's own "fits into the inventory" check, so a full inventory never reaches here.

**Stub.**

- Fast path is vanilla.
- With extension active and `scratch.id == edi && scratch.range > 0`, call
  `int NearDecision(uint32_t id)`. After its own thread, id and range checks, it sets
  `stage` = 2 (9.13):
  - it returns 1 (take: `jmp 0x2F52EC`) unless the repeat filter fires;
  - it returns 0 (skip: `jmp 0x2F56BA`) when the repeat filter fires;
  - extended items are **never** sent down the pull path, so `area_loot` needs no patch.

**Repeat filter.** `lastTakeMs` in the classifier table. Skip if the same id was taken
less than 1500 ms ago. This avoids duplicate LootInteractionEvents while the server
has not yet removed the item.

**Before install, verify:** `dword [0x2F52EC] == 0x68838B48` and `dword [0x2F52EF] == 0x568`
(the bytes of `mov rax, [rbx+568h]`).

#### 2.1.5 "Hold E" prompt (optional, 1 byte at 0x2BE71B)

- Pattern `9d28` + 0xB inside HUD function 0x2BB1F0: `74` (`je` after `test byte [rax+34h], 80h`).
- While row 1 is effective (and the loose-item patches are installed and fault free)
  and `hide_hold_e_prompt` is true, write `EB`; otherwise write `74`. Row 2 alone keeps
  the vanilla prompt: with row 1 off, "Hold E" is how stones and twigs are gathered,
  and row 2 only extends drops, which hook N takes at once.
- The worker writes it only on a change, as a single-byte write under `VirtualProtect`.
  Both forms are valid 2-byte instructions.
- Before writing, the byte must be `74` or `EB`. Anything else: reason 2 for the prompt
  feature only; the rows keep working.
- Why the patch exists: with larger ranges, more items pass line of sight, and the
  magnet keeps setting HUD bit 0x80 ("Hold E").

#### 2.1.6 Rows 1 and 2: offline and in-game verification

| Check | Where |
|---|---|
| Patterns unique, offsets, vanilla bytes, skip targets identical (0x2F56BA), function-start gates, record offsets 0x478/0x480 differ by 8 (from the disp32 at 0x2F4D37+3 and 0x2F4DC5+3), Velocity/DespawnLink names adjacent in the descriptor list | Offline, `loot_core_test` with both exe copies (2.7) |
| Stub byte sequences (assemble, then disassemble with the tests' decoder or compare to golden bytes) | Offline |
| Classifier truth table, table expiry, 24-candidate cap, repeat filter with a fake clock | Offline |
| Every stage and result, one result for each try, item data, quick retries, log lines (9.13) | Offline, with the real stubs |
| Which result lockpicks and potions on tables get | **In game**, 6.4 |
| Class counts (DROP/GROUND/VANILLA_ONLY) while mining and walking; that trees and rocks really produce `AreaLootOverride{0}` drops | **In game**, debug line 5.3 |
| Full inventory: extended items stay on the ground | **In game** (T3 in 6.4) |

### 2.2 Row 1 continued: wild plants (part of `ground_pickables`)

#### 2.2.1 Why plants are separate

Wild plants (herbs, flowers, mushrooms, bushes, `Scatter_Loot_*`,
`LootPickup_Material_Wood_Bush_*`) are interactables with
`DefaultInventory` and an `InteractionOfferRuntime`; 247 of the 249 have no `Inventory`
(9.10). Vanilla harvests them with E. 210 of them have no `RuntimePickupItem`, so the
magnet never finds them.

The other 39 are "pick" plants: mushrooms, night flowers and pumpkins. They **do have
`RuntimePickupItem`**, no `Inventory`, and `AreaLootOverride` with `exclude` = 1 (read from the
template data for all 39). The game's magnet leaves out every entity with `exclude` != 0
(0x2F4D61), and the mod's classifier never extends one (2.1). **This must stay so:** an
extended pickup would be a second source for the same items, next to the plant's own loot
event. With two crops, there are 41 pick plants, and 29 of them have both a pickup item and
real default items. So two handlers of the game can react to **one** loot event, with E
as well. That is why one event per plant must stay, too.

**Identification.** Template GUID only (`*(GUID16**)(entityInfo+0x28)`), looked up in
`alc_tables.tsv` rows of kind `plant` with `crop == 0`. That is 249 wild plants, of which
39 have `pick == 1` (two crops have it as well).

- **Crops** (`crop == 1`, 25 entries, player-planted, ripe stage only) are harvested only
  while the player holds E (2.2.3). There is no toggle of its own for crops.
- Without a table hit, nothing happens.

#### 2.2.2 Method (inside `InteractPass`, shared with 2.3 and 2.4)

The pass uses only the game's own events, as an E press would. These are the steps for
plants. Corpses and chests need more before each of them (2.3, 2.4):

1. **Phase 1.** Emit `AcceptOfferedInteractionEvent` (0x82E404B2, 0x18 bytes) through
   `alloc_2C32C0(record[0x550])`. Fields:
   - +0 = `*helper_9CB500(world, tmp)` (time / header);
   - +8 = player id (`*helper_9C6120(world, tmp)`, the same shape as at 0x2CEC12);
   - +0xC = entity;
   - +0x10 = `offer+0x28`.
   The game's `interaction_attempt` validates it. A declined accept does nothing. An
   accept moves no items; on an entity with `RandomLootContainer` it starts the roll.
2. **Phase 2**, ≥ 500 ms later on the pass clock (below), only if the entity still exists
   and `offer+0x18 == player && offer+0x24 == sentId`. Allocate a LootInteractionEvent:
   ```
   q = record[0x568]
   ev = helper_967BB0(helper_9CBAB0(q), 0x730AB56D, 0x80, helper_9C9EA0(q))
   zero ev
   +8 player, +0xC entity, +0x10 sentId, +0x14 = 1, +0x78 = 0
   knowledge: helper_21B8B0(&{ev+0x18, 8}, world, record[0x4B0], entity)
   +0x78 = 0 again, last
   ```
   `+0x14` is `lootAll`: 1 means full stacks from every slot. `+0x78` is
   `bypassInteraction`. With 0, the game's `immediate_loot_action` repeats the
   offer-ownership check. The mod can't send 1 for anything (9.10).
3. **Plants.** One loot event per plant, for as long as the plant exists. A visit (until
   10 s unseen) ends after that event or a declined accept; only a plant that got no
   loot event is tried again on a later visit. Plants without an offer are skipped. 9.10
   explains why a second event could give the items twice.

AutolootCoop used the bypass, and up to 10 repeats, for plants and corpses.

**Rights.** E refuses most of our targets to a player without certain rights (9.11). So the
pass needs three of them: AccessInventories (2), EditBase (4) and EditWorld (8),
`kPassRights` = 0x0E. Which one E needs depends on the build zone and the target, and the
magnet's system can't read the build zones.

- Once per pass, before anything else, `ReadRights` calls the game's own function
  (0x3BD4E0) with this call's player id and `BasicPlayerInfos` (record[0x3C8]). The plan
  checks the function, the player id and the slot. Null pointers, a fault or a function
  that isn't proven mean **unknown**, and unknown is never enough.
- Without the three rights, no plant, body or chest gets an event. The check comes right
  before each target's rules, after its record and its place were updated. It uses up no
  attempt: before the first accept, the waits start again as long as the rights are
  missing. Between the accept and the loot event, the existing time limits go on.
- The queries, the record, the places of chests, the rule for placed corpses and the pass
  clock go on as usual.
- A fault turns off only this reader, until the game is restarted. The pass then sends
  nothing. The log shows the rights when they are first read in a world and when they
  change (5.2).

**Pass clock.** All waits of the pass run on a clock that each pass moves on by the real
time since the last pass, but by at most 200 ms. Two passes in the same game tick count
as one. So a wait needs real time **and** server passes: a pause, an open menu or a lag
spike can't use it up, and the 10 s "unseen" can't pass during one.

**Queries.** Each runs only if some row needs it:

- `query_9E5000(world, &list, record[0x408] EntityGrid, &aabb, typeHash, 0)`;
- typeHash `Inventory` 0xB19528A9 (plants with an inventory, corpse containers, chests);
- typeHash `DestroyOnLoot` 0x6158772C (plants without Inventory; rows 1 and 3 only);
- typeHash `DisableColliderModeChanges` 0x761CCA43 (creatures changed into loot, row 3);
- typeHash `RandomLootLock` 0x53F8DF2D (which containers have been rolled). It runs at
  most once per pass: only while a chest that meets all other rules is waiting, and after
  a body's loot event, for the log (2.4, 9.10).

**List lifetime.** The result list (16-byte entries, entity id u32 at +0, inline
capacity 0x20, growable) must be built and destroyed exactly as the magnet does it
around its own query at 0x2F4B4B–0x2F4C38 and after its loop (0x2F57C1). The plan also
checks that the magnet loads its record from its home slot there (`mov rbx,[rbp+5C0h]`):
before that, rbx holds `BasicPlayerInfos`. The loot mod derives the
construction and cleanup sequence from `<work>\pickables\dis_magnet.txt`, and an
offline test asserts it. If the cleanup cannot be identified, the pass is disabled:
reason 2 for rows 3, 4 and the plant part of row 1.

**Box.** The box is centred on `[record+0x28]`. Its half extent is the largest radius
among the effective pass rows + 2 m.

**Per-result checks, in this order:**

1. `ent = lookup_9B8D10(world, id)`; read the template GUID.
2. The GUID must be in a table for an effective row.
3. Distance from `CurrentTransform` (record[0x480], i64 32.32) to the player must be
   within the row radius.
4. The UI flag and the rights (above).
5. Per-row rules (2.3, 2.4).
6. The state machine.

**Budgets per pass:**

- at most 64 results examined per query;
- at most **2 events** emitted per pass (≤ 20 events/s);
- at most 256 tracked entities (open addressing, 10 s unseen expiry);
- at most 4 lookups to keep the record of handled entities up to date, one more for each
  placed corpse whose attempt has started but not ended, and 4 chests in the box whose
  place is compared with it (9.10).

The pass runs at ≤ 10 Hz. **Line of sight:** none for plants and corpses (AutolootCoop
behaviour). Chests rely on the game's own offer-active state.

#### 2.2.3 Ripe crops while E is held

AutolootCoop had this too (`HarvestOwnCrops`), and 1.0.0 did not. The 25 ripe crops, among them the berry bush
(`T2_Plant_Growth_BerryBush_3_harvest`) and the mushrooms, are built like wild plants: `DefaultInventory`, an offer and
`DestroyOnLoot`, no `Inventory`, no lock, no random loot. So the method of 2.2.2 holds for them, with row 1, its radius,
the rights and the exclusion list. These rules come on top:

- **Really held.** The key must be readable (`InputKnown`; otherwise `interactHeld` is true by definition) and held for
  400 ms without a break (`HoldsKey`). A short press stays what it is in the game: one plant.
- **Released in between.** A crop with our accept still gets its loot event. No other one is started.
- **The player's own E.** Holding E also accepts the offer of the crop they look at. An accept of ours would make that one
  invalid. So a crop that is theirs by an accept that is not ours is left alone for 1 s (`OwnPress`). If it is still
  there afterwards, it is harvested. If their accept comes after ours, the crop is tried again, three times at most. The two can never give the items twice: a loot event counts only with the id of
  the last accept.
- **Growing crops** are not in any table. They also have `DestroyOnLoot`, because the game gives the seedling back. In a
  field they fill the first 64 results of the box query, so with the key held it reads up to 4096.
- **A field never holds up anything else.** Crops have a table of their own, with at most 32 in progress per player. A crop
  that had its loot event (full bag) or that the exclusion list does not allow takes no place in it. Every other target of the
  player comes first, and while any player's corpse, chest or wild plant waits for an event, crops leave it the last one of
  the game tick.

Not covered: fruit trees that the player has planted (`..._PlayerPlanted_Refill`). They keep their place, refill and have
a lock. AutolootCoop left them as well.

### 2.3 Row 3 `enemy_corpses`

**Allow-list.** These are AutolootCoop's tables (reused under MIT):

- **corpse containers**: `alc_tables.tsv` kind `corpse` (95, `LootContainer_Enemy_*`,
  plus a few `LootPickup_Material_Skeleton/Critter`), from the `Inventory` or
  `DestroyOnLoot` query;
- **dead creatures**: kind `creature` (857: `Enemy_*`, `Base_Enemy_*`,
  `Animal_Wildlife_*`; 850 from AutolootCoop and the 7 of 9.12), accepted **only** when returned by the
  `DisableColliderModeChanges` query. Only `transform_to_loot` sets that marker. It means
  "changed into loot", and bodies without any loot have it too. In the game data, all
  105 transformations are in sequences used or named as death sequences (9.10). Each
  event also needs the `Dead` state (below), so living creatures never qualify.
- **never touched**: the 27 creature templates with the `AnimalSaved` component
  (tameable, farm and pet animals: `Base_Animal_Wildlife_Tameable_*`, the
  `Animal_Wildlife_*_AG2` dogs, cats, goats, yak, turkey, capybara and others), listed in
  `tools/lootdata/pet_templates.txt` and flagged `kFlagPet`. `Admit` refuses them even
  from the dead-marker query, because their inventories hold the produce of the player's
  own animals.

**The body rule** (`BodyReady`), checked on the live entity in the same pass, just before
the accept and again just before the loot event. It doesn't depend on which query found
the body. The body must have:

- an offer with `isOffered` (+0x2D) set, `isDisabled` (+0x2E) not set, and no other player
  as its owner;
- its own `Inventory` (record[0x510]). Without one, the game would give out the whole
  `DefaultInventory` for every event and never empty it. This excludes the two bones
  pickups (`LootPickup_Material_Skeleton_Weakling_Bones` and `..._Hound_Bones`, but not
  their `_Dungeon` versions) and bodies that are still being set up;
- **neither** pickup component, and both must be known types: `RuntimePickupItem` (static,
  record[0x468]) and `DynamicRuntimePickupItem` (record[0x4D0]). In the data, only the 11
  fish have the static one. The game's own magnet takes them, possibly before their random
  loot is rolled. `hasComponent` (0x9CE180) tests the same bit of the entity for both
  kinds. The item id doesn't matter. `getComponent` never gets the accessor of a static
  component. A missing accessor means unknown, so the body isn't ready;
- `InventorySetup` (record[0x520]) with `isInitialized` (+0x53) set;
- no `Actor` (record[0x4E8]; its accessor must not be missing), or one in the actor state
  `Dead` (7). The game rolls the
  random loot of an Actor only in that state (0x40F65F). We call the same function
  (0x220960) as the roll.

If the body doesn't meet the rule, the mod waits for up to 30 s of passes and uses no
attempt. An ordinary body meets it within a few server ticks of its transformation.

**State machine per entity:**

1. First seen: `firstSeen = now`. Wait `corpse_delay_s`, by default 1.0 s.
2. After 3 passes in a row that meet the body rule: send Accept. If it isn't confirmed,
   up to 3 in total, ≥ 3 s apart, and only while the offer id stays the same. Opening
   the corpse this way creates the special loot (trophies, runes), like E.
3. Once accepted (`offer+0x18 == player && offer+0x24 == sentId`): after 3 more passes in
   a row that meet the body rule, and ≥ 500 ms after the accept, send **one** loot event.
   Then DONE. What doesn't fit into the inventory stays for the player. If the game can't
   provide an event, the mod doesn't try again.
4. If the offer disappears, or its id or accept changes after our accept (the player's
   own E too): DONE. There is no fallback. Without an offer, the old bypass did nothing.
   In the other cases it could take the items before the random loot was rolled.
5. **Other players' offers.** If `offer+0x18` (owner) is another player the magnet has
   seen (any id in the player ring other than the local player), a guest has the
   corpse open: state DONE at once, with no accept (an accept would take the offer
   over). The same rule leaves guest-owned plants alone and keeps chests
   from being accepted while a guest owns them. Owners that are not known players
   (for example 0 before the first open) do not count, so solo play is unchanged. The
   debug line counts it as `foreign_owned`.
6. After 3 declined accepts, or 30 s in total: state DONE until 10 s unseen.
7. **Record.** From its first accept on, a body is in the record of handled bodies (9.10)
   until the game says that it is gone. Once it has got its loot event, or its attempt has
   ended in any other way (steps 3 to 6, also if an event couldn't be sent), it gets
   nothing more.
   The only exception: it was left between the accept and the loot event, and not seen
   for more than 10 s. Then the **same attempt goes on** when it is seen again, from
   step 3 and with new waits. The accept isn't sent again if it is still ours
   (`offer+0x18 == player && offer+0x24 == sentId`). If it was never confirmed and the
   offer id is still the same, step 2 goes on, with at most 3 accepts for one body over
   all visits. Anything else ends it for good. If the game took our accept, the player's
   own E changes `offer+0x24`, so a body the player opened in between is left alone. If it
   declined our accept, E can use the same offer id. That looks like our own accept, so
   the attempt goes on. Even then, the body gets at most one loot event.
   **A corpse container placed in the world** (kind `corpse`, id with bit 31) stays in the
   record until the server world changes. For such an entity, a failed lookup only means
   that it isn't loaded. It is known by `id & 0xFFF3FFFF` and its template, however often
   it is loaded again. Once it was unloaded after its accept, it gets nothing more, even
   if it never got its loot event. The same goes if no pass ran for 10 s in between, for
   example with a menu open, because then nobody looked. Creatures (also ones that the
   game spawns again), the remains that enemies leave behind and plants don't use this
   rule. If the plan can't confirm how the ids are made, the mod leaves placed corpse
   containers alone, and row 3 goes on without them.

**`+0x2E` is `isDisabled`, not "empty".** None of the 95 corpse container templates has
the component that sets it, and for bodies with random loot it follows
`RandomLootLock.isEmpty`, which our event never updates. An emptied body can keep 0 for
ever. So `+0x2E = 1` blocks an event, but never counts as a result (5.2, 9.10).

**Verification.**

- Offline: table sizes 95/857, sorted, unique, no forbidden names (2.6). Each part of the
  body rule, pauses at every step, and one event per body, with a model of the game's
  loot code that counts the items the player gets.
- In game: the special loot arrives, nothing is lost with a full inventory (T4), and
  the corpse disappears when empty.

### 2.4 Row 4 `world_chests`

**Allow-list.** `chest_allowlist.tsv`, class `chest` only (108 GUIDs). It was built from
the game data, not from AutolootCoop. A template qualifies when:

- its name is `LootChest_*` or `LootContainer_Prop_*`;
- it has none of the excluded name parts (locked, cheat, deprecated, test, `_bad_`,
  `_empty$`, `^base_`, donotuse, notfinished);
- it has InventorySetup, InteractionOfferRuntime and RemoveInteractionOnEmptyInventory;
- it has none of: DestroyOnLoot, CreateItemLoot, TransformToLoot, CommerceInventory,
  UpgradeStorage(Config), InventoryCraftingStock, CraftingInteraction, PickupItem,
  NpcSetup, ShroudForge, FlameAltarAction.

The 16 `chest_trigger` templates (opening fires a logic signal: ambush or quest step)
are **excluded in v1** and are not in the generated header.

**Runtime checks**, before Accept:

1. GUID hit, and an `Inventory` of its own.
2. Offer exists with `[offer+0x2D] != 0` (`isOffered`) and `[offer+0x2E] == 0` (not
   `isDisabled`), and its owner is not another player.
3. **Locks** (`ChestLockOk`). Whatever isn't known counts as locked:
   - The accessors of `InteractionLock` (record[0x458]) and `DynamicInteractionLock`
     (record[0x498]) must not be missing.
   - Only if `hasComponent(ent, record[0x458])` is false does the chest have no lock. If it
     is true, but `static_9C63E0` gives no data, the chest counts as locked.
   - No key needed (`requiredItem`, +0x10, is 0), or already used (`itemUsed`, +1 of the
     dynamic part). So we never spend a key or lockpick.
   - No water (+0x19), toggle (+0x3C), buff (+0x64) or daytime lock (+0xA0).
   - The player has all rights in `requiredPermission` (+0x14), and they are known. 87
     of the 108 chests need 0x0C (EditBase and EditWorld), the other 21 have no lock.

   The plan compares these offsets with the game's type data (`kFeatureLock`). 66 of the
   108 chests need an item (65 random, 1 fixed), so the mod leaves them alone until
   `itemUsed` is set.
4. Within `chest_radius_m`.
5. The pass has a complete answer to which entities nearby have a `RandomLootLock`.
   Otherwise no chest gets any event in that pass.

**Sequence.** After 3 passes in a row that meet these checks: Accept. Then the loot event
with `+0x78 = 0`, ≥ 500 ms later, if all of these are true in that pass:

- `offer+0x18 == player && offer+0x24 == sentId`;
- the checks above have been met for 3 passes in a row;
- **the roll is proven**: the chest has a `RandomLootLock`, or is one of the 21 fixed
  ones.

Rules:

- **One accept and one loot event per physical chest and server world.** The chest goes
  into the record (9.10) before the accept. It stays there, whatever happens next: also
  after a declined accept, a timeout, a partial transfer or a lost check, and if it is
  loaded again with a new entity id. 86 of the 87 random chests fall and can slide when
  the ground below them is gone. So the record also knows the places a handled chest
  moves to. 9.10 says what is left.
- **Proof of the roll.** On the first accept, the game rolls the random loot into the
  chest (`random_loot_on_interaction`), as with E. The roll first clears the chest and,
  for `keepOnRandomLoot = 1` (86 of the 87 random templates), fills in the default items
  again. If our event took them after a failed or skipped roll, a later successful roll,
  also one started by the player's own E, would create them again. The game adds the
  `RandomLootLock` only after a successful roll, and a lock blocks any further roll.
  It proves nothing about which items were moved. Changed contents prove no roll, so
  they never replace the lock.
- **Which chests are fixed** comes from `kFlagFixedLoot`. The generator sets it for the
  21 templates without `RandomLootContainer` (`chest_components.tsv`) and fails unless the
  split is exactly 21 fixed and 87 random. A chest without the flag, or an unknown
  template, counts as random.
- **After the accept** the mod stops for good, with no loot event, if:
  - the accept isn't confirmed within 2 s;
  - the offer is gone, or its id or accept has changed;
  - the chest is disabled or locked, or another player owns the offer;
  - the loot event couldn't be sent within 2 s of the confirmation, for example because
    the roll wasn't proven.
- **Never `+0x78 = 1`.** With that flag, any inventory entity is emptied,
  player storage and the tombstone included.
- The mod never writes the lock, the offer or any inventory state to make a chest look
  emptied. Our event doesn't update `RandomLootLock.isEmpty`. So an emptied random chest
  keeps `+0x2E = 0` and stays offered. Waiting longer doesn't change that.
- The loot event moves the 8 slots of the chest's own inventory, each in its own
  transaction. What doesn't fit stays in its slot.
- It can also take items the player left in a chest they opened earlier, once per chest
  and server world.

**Query.** `Admit` takes chests **only** from the `Inventory` query.

- **Spawning:** only 20 of the 108 chest templates list an `Inventory`. All 108 have
  `InventorySetup` with 8 slots; on the 88 that also have an `InventorySetupOverwrite`,
  that is 8 too (`tools/lootdata/chest_components.tsv`). `inventory_setup` (0x40C0E0)
  reads the slot count at `InventorySetup+51h` and calls 0x401A50 with type 4. For 8
  slots, that function uses the chest's own `Inventory`, or adds one (hash 0xB19528A9,
  60h bytes). It then links the chest to itself. Only other sizes use linked entities.
- **Query:** the box query tests the same current component bits of the entity
  (0x9E53C7) as `getComponent` (0x9C5C94), not the template. So it also finds chests
  whose `Inventory` was added when they spawned.
- **Safety:** a chest without an `Inventory` must never get an event.
  `immediate_loot_action` would then take its other path (0x40940F to 0x4096CE) and
  give out the stacks of the chest's `DefaultInventory`. Without `DestroyOnLoot` (no
  chest template has it), it commits without emptying anything, so every event could
  duplicate the items. The `Inventory` query rules this out for both the accept and the
  loot event, because a chest only gets an event in a pass where that query has just
  returned it. Since 9.10, the live entity must also have its `Inventory` in that pass.

The `InventorySetup` query of the first 9.9 version was removed. It could only have added
chests without an `Inventory`. The hash at `[0x14155A838]` is not used. The chest research
quoted the old one, but it is the one of pickup items (2.1), which chests do not have.
Confirm in game that the Inventory query returns chests; the debug line counts chest hits.

**Known limit.** `offer+0x2D` may only be active while the player is inside the chest's
own trigger range (open question O2). The usable radius could then be close to the
vanilla interaction range, whatever `chest_radius_m` says. The default of 4 m is chosen
for that reason.

**Verification.**

- Offline: allow-list size 108, generated from the TSV, forbidden-name test, lock-check
  truth table, the 21/87 split, every random template with and without a roll, and the
  record (9.10).
- In game: that loot arrives; the lid/animation look (cosmetic); that coop partners can
  still open the chest; full inventory (T5); that a locked chest is skipped (T6).

### 2.5 Multiplayer and the local player

Rewritten in 9.9. The code is `loot_mode.cpp` (mode) and `IdentifyLocalPlayer` in
`loot_magnet.cpp` (identity). Both are pure and replayed offline.

**Two kinds of calls.** The game runs the magnet in the server world (role 0) and in
the client's prediction (role 1). In a local or hosted world, both run in this
process. On a remote server, only role 1 does, and there the vanilla magnet returns at
once. So:

- a role-0 call proves that this process runs a server world;
- a role-1 call only proves that a client plays here;
- both stop together for any length of time in the offline pause and on loading
  screens, so missing calls prove nothing.

**Mode** (counters, sampled by the worker every 50 ms):

| Seen | Result |
|---|---|
| New server-world calls (with or without client calls) | server world: solo or host |
| Only new client-world calls | client play time goes up by the time since the last call of either kind, at most 1 s per step |
| No new calls | everything is kept |

- Client needs 5 s of that time if nothing was known before. After a server world it
  needs 10 s, and only after a gap of 2 s without any call; a world change always has
  one. Without a gap it needs 60 s.
- Once in client, gaps of any length change nothing. One server-world call ends it.
- The minimap's position, its heartbeat and call ages never decide the mode.
- In client mode all four rows get reason 1, nobody is identified, and the saved
  choices are kept.

**Worlds.** A role-0 call starts a new world if its simulation pointer differs from
the last one or its tick is lower. The simulation sits at a fixed place in its world
object (0xE195C0), and a world's tick only rises. A new world:

- takes every right away in the same call, because the hooks compare one atomic
  (world, player id) pair;
- empties the player ring (the 16-player overflow latch stays), the loose cache and
  the pass tables.

Three world changes within 10 s mean that the worlds cannot be told apart. Nobody is
local for 10 min, with one log line.

**Identification.** Nobody is local without positive proof in the current world,
including the first player of a world (R2-1).

- **Proof:** the server-world player whose entity id equals the minimap's fresh
  (< 1 s) verified sample. The game builds a player's entity id from the session
  handle, `(handle & 3Fh) + 1`, with the same function (0x3BB1A0) for
  `LocalPlayerData+4` (0x3B318B) and for the server's list of players (0x4A8459). The
  camera system compares it with the id from 0x9C6120, the helper that also gives the
  magnet its player id.
- **A position can only veto.** If positions have matched within 3 m before, the player
  with our id must be within 20 m of the sample. When hosting, that player must also
  have been within 3 m once (`idProven`). A position alone, even 1 m away, is never a
  proof.
- **Solo feed gap:** the player proven in this world is kept for as long as no fresh
  sample says otherwise. If world changes cannot be detected, for 10 s at most.
- **Hosting feed gap,** or within 10 min of a second player: for 1 s.
- A fresh sample with another id ends a kept identity at once.
- The mode is solo for one player seen in the last 2 s with no second one in the last
  10 min, otherwise host. If a ring slot of a player seen in the last 10 s has to be
  reused, every row pauses for 10 min (9.7, R2-4).
- If nobody is proven, rows 1–4 get reason 6 and the mod does nothing. Guests are never
  looted for. The mode line says why (5.2).
- Without the minimap there is no sample, so nobody is identified. `loot_mod` needs the
  minimap from the same build.

**Remote server.** A remote client cannot loot through this mod. Looting would need
code on the server, and v1 refuses to run on a dedicated server (2.0).

### 2.6 Item safety rules (top priority)

1. **No item or inventory memory is ever written.** The mod only emits the game's own
   events (AcceptOfferedInteractionEvent and LootInteractionEvent), or lets the vanilla
   magnet take an item. Their handlers move items transactionally:
   - what fits is committed;
   - the rest stays in the source (container or corpse), and the game raises
     InventoryFull;
   - DefaultInventory-only containers transfer all or nothing (rollback).

   **Loose items are different, with and without the mod.** Their handler (0x400FD0)
   refuses only if **nothing** fits (0x4012B3). Otherwise, it commits what fits and then
   removes the whole item (0x4012DC). No code there keeps the rest. So if only part of a
   stack fits, the rest is probably lost. This is the game's own rule, also for its own
   magnet, but the mod's larger range triggers it more often. It hasn't been tried in
   game (6.4).
2. **Loose items** are always behind the vanilla `canTake` check (0x2C5040). Hook N
   sits after it. If nothing fits, the item stays on the ground. `canTake` also accepts an
   item of which only a part fits (see 1). Items that were put
   down (with their own `Inventory`, or thrown bait) and living things are never
   extended (2.1).
   Chests get events only while they have an `Inventory` of their own (2.4).
   Plants, bodies and chests get events only with the rights of 2.2.2.
3. **The mod never sends `+0x78 = 1` (bypass).** `EmitLoot` has no parameter for it and
   clears the byte last. The attempt line shows the byte that was sent. Only the game's
   own magnet uses the bypass, for loose items.
4. **Allow-lists only.** Every interactable action needs a template-GUID hit in a
   generated table. There is no deny-list logic. So the following are never touched:
   - player-built storage (`Base_Chest_Player_Storage*`);
   - the player's tombstone (`LootContainer_Player_LootCorpse_Tombstone`);
   - crafting stations, altars (FlameAltar), NPC and merchant inventories;
   - seedlings and growing crops; ripe crops need the held key (2.2.3);
   - tameable, farm and pet animals (`kFlagPet`, 2.3);
   - anything with a `Base_` prefix (player-placed).
   `gen_loot_tables.py` and `loot_core_test` both fail if a table name matches one of
   these case-insensitive rules:

   | Rule | Applies to |
   |---|---|
   | `player\|tombstone\|storage\|npc\|merchant\|vendor\|trader\|altar\|crafting\|workbench\|^base_(?!enemy_)` | every table |
   | `lock\|trigger\|cheat\|test\|deprecated` | the chest table |
   | `_harvest\|plant_growth` | every table except crop-flagged plant rows |

   Crop-flagged rows are emitted with the flag, and the code refuses them without the held key. A match
   that is a false positive (for example a creature part name) can only be accepted
   through `tools/lootdata/name_exceptions.txt`, one GUID per line with a reason. The
   generator prints every exception it applies.
5. **Keys and lockpicks** are never spent: the lock rules of 2.4.
6. **Repeats.** 1500 ms per loose item. **At most one loot event** per body, per wild
   plant and per physical chest, as long as it exists (chests: in this server world). A
   record that never evicts anything enforces this (9.10). Each entity gets at most one
   event per pass.
7. **Fail closed** (2.0). Any check failing turns the affected rows off with reason 2.
   AutolootCoop present turns all rows off with reason 3.
8. **In-game proof.** The first-start tests T3–T7 (6.4) are part of the release. Rows 2
   and 3 are on by default because their mechanics already ran in game
   under AutolootCoop: the vanilla take after canTake, and the corpse accept/loot.
   Rows 1 and 4 are off by default.
   - If T4 shows item loss on corpses, the player switches row 3 off in the menu. There is
     no constant for it: `kCorpseBypassAllowed` was removed with the bypass.
   - If T7 shows item loss on plants, `kPlantsAllowed` is set to false.
   - If T5 shows item loss on chests, `kChestsAllowed` is set to false.

   A part switched off this way shows reason 5, "Nicht sicher – deaktiviert", in the
   menu.

### 2.7 Offline tests (`tests/loot_core_test.cpp`)

Build:
`cl /nologo /O2 /EHsc /W4 /std:c++17 /I src /I include tests\loot_core_test.cpp src\loot\loot_plan.cpp src\loot\loot_magnet.cpp src\loot\loot_interact.cpp src\loot\loot_settings.cpp src\loot\loot_patch.cpp src\loot\loot_mode.cpp /Fe:build\tests\loot_core_test.exe`.

Run: `build\tests\loot_core_test.exe <exe of 27093864> --prev <exe of 27063612> --prev <exe of 27054636> --old <exe of 26430625>`.
All four copies are needed for a release, and their SHA256 is checked: 27093864
(`12360f80...`), 27063612 (`20f1d447...`), 27054636 (`9dc2f50d...`) and 26430625
(`5d9ef2f1...`); `tests/README.md` has the full hashes. The two `--prev` are taken in that
order (the order of the table in `tests/README.md`). The three supported builds get the
same plan, conflict and drift tests, with their own addresses (`kBuilds`, 9.17); nothing
may resolve on the old one. If one is missing or wrong, the run fails, also when no
path is given. Only `--no-exe` (and no path) skips the parts that need them, and the run says
that this is not enough for a release. With the old exe, AutolootCoop's ten `rva_*.bin` are
required too (`--alc`), and `tools\lootdata\chest_components.tsv` always (from the current
folder or from the test exe in `build\tests`). The exes are loaded as **file** images (no
`LoadLibrary`) through `ImageView` with section mapping.

The tests cover:

- **plan resolution** (new exe): every site RVA, vanilla byte, branch target, helper and
  record offset (9.11 has the list), from code anchors and descriptor slot names, the
  pdata gates, and all 7 features;
- **the old exe:** nothing resolves, nothing can be assembled or written. The same with
  AutolootCoop's live bytes from that build, if they are there;
- **layout drift:** copies of the new exe with one change at a time. This includes every
  fixed byte of the new patterns and functions, wrong but valid targets, slots and
  offsets, functions that start in the middle of another one, second matches, and the
  type data. Each case has its own expected result;
- **foreign patches** in the new exe (conflict or site failure). They need no dumps, so
  nothing can skip them;
- **stubs:** golden bytes, rel32 reach, NOP fill;
- **tables:** counts (95/857/249 + 25 crops/108), sort order, FNV-1a32 hashes of the
  four component names, the forbidden-name rules;
- **classifier, repeat filter, interactable state machine** (fake clock, and since 9.10 a
  model of the game's loot, roll, setup and removal code), toggle protocol (deltas
  0/1/2/17), settings parse/clamp/round-trip, the local-player rule.

---

## 3. Item safety and multiplayer: summary

Sections 2.5 and 2.6 are normative. In one paragraph: we only raise ranges and emit
the events the game itself emits for an E press. Loose items stay behind the game's
own inventory-fit check. Interactables need a template-GUID allow-list hit. The
bypass flag is never sent. Every body, plant and chest gets at most one loot event.
Bodies must be completely set up, and the random loot of a chest must be proven to have
been rolled. Chests are opened only through
the game's accept/offer check and never cost a key. Ripe crops are harvested only while the
player holds E. Growing crops, player storage, the tombstone, stations, altars, NPCs and merchants are not in any list, and tamed or pet
animals are refused. An offer another player owns is never accepted over them. Nothing
runs for guests or on a remote client.

---

## 4. Menu UX (minimap side)

### 4.1 Keys

The keys are read by a window-procedure subclass on the game window (class
`localWindowClass`, found by EnumWindows for our pid). It is installed with
`SetWindowLongPtrW(GWLP_WNDPROC)` and retried at 1 Hz from `Update`. The game never
subclasses its own window and uses legacy WM_KEYDOWN messages plus raw input (flags 0),
so the subclass sees exactly what the game sees, and only while the game has focus.

| Key | Effect |
|---|---|
| **F9** | Open/close. Configurable as `mods.minimap_mod.loot_menu_key`, parsed like `toggle_key`. F1, F12, Numpad * and the minimap toggle key are rejected; it falls back to F9 with a log line, or to F8 when F9 is the minimap toggle key, so the two never share a key. |
| ↑ / ↓ | Select a row (wraps). Auto-repeat (lParam bit 30) is honoured for these keys only. |
| Space / Enter | Toggle the selected row. |
| 1 – 4 | Toggle that row directly. |
| Esc / F9 | Close. |
| Numpad 8 / 2, 5, 1 – 4 | Same as ↑/↓, Space, 1–4. Always active while the menu is open, and the only keys in fallback mode. Numpad Enter is **not** used: it is VK_RETURN and opens the chat. |

**Swallowing.**

- While the menu is open, the menu keys above are swallowed. WM_KEYDOWN/WM_KEYUP/WM_CHAR
  return 0. A WM_INPUT keyboard message for a menu key returns `DefWindowProcW`
  without calling the game procedure.
- A key-up is swallowed only if its key-down was swallowed, so no key gets stuck.
- WASD, the mouse and every other key always pass through, so the player can keep
  walking.
- On WM_KILLFOCUS or WM_ACTIVATEAPP(false), the held-key state is cleared.
- While the menu is closed, the subclass looks only at WM_KEYDOWN/WM_SYSKEYDOWN for the
  open key and passes everything else through. It never calls `GetRawInputData` while
  closed. While open, it calls it with RID_HEADER first and RID_INPUT for keyboard
  messages only, into a stack buffer.

**Single consumer.** The subclass pushes key edges into an atomic 256-bit set.
`LootMenu::Pump()` consumes them on the present thread only (once per frame). The menu
state has one writer.

**Fallback mode** (window not found, or the subclass failed): F9 and the Numpad keys
only. They are read by edge detection on the `GetAsyncKeyState` high bit in `Pump()`,
throttled to 60 Hz, and only when `GetForegroundWindow()` belongs to our process.
Nothing is swallowed. The footer shows the Numpad variant.

**Auto-close.** The menu closes when:

- the cursor becomes visible (world map, inventory, any cursor UI);
- `HasFreshPlayerPosition()` goes false (loading, main menu);
- the game loses focus.

The minimap's F10 hide does **not** close the menu. The menu draws without the minimap.

**Unload.** Restore the original procedure only if `GetWindowLongPtrW(GWLP_WNDPROC)`
still points at ours. Otherwise leave it, since the DLL is pinned.

### 4.2 Rows and states

German text, written in source as `\u` escapes: `ä`=`\u00E4`, `ö`=`\u00F6`,
`ü`=`\u00FC`, `ß`=`\u00DF`, `…`=`\u2026`, `–`=`\u2013`.

- Title: **Automatisch sammeln**
- Mode line, from `mode`:
  - "Solo"
  - "Host – gilt nur für dich" ("applies only to you")
  - "Hier bestimmt der Server, die Schalter gelten nur in deiner Welt" ("here the server
    decides, the switches count only in your own world"), in the normal text colour; in
    2.0.0 "Online-Server – die Schalter wirken nur in deiner Welt", in muted ink
  - "…" when unknown

| Row | Label | Subtitle |
|---|---|---|
| 1 | Alles vom Boden aufsammeln | Pflanzen, Zweige, Steine … |
| 2 | Nur selbst Abgebautes | Erz, Holz und Gestein nach dem Abbauen |
| 3 | Gegner automatisch plündern | Beute besiegter Gegner |
| 4 | Truhen & Behälter leeren | Keine eigenen Kisten, Händler oder Altäre |

**State per row** (9.9). Only a missing loot mod and the hard failures **lock** a row.
Every other reason is a **hint**. It replaces the subtitle; the row keeps its normal
look, shows the saved state and can be switched. Reason 1 is the exception: the mode line
says it once, the row keeps its subtitle and only the switch is drawn pale.

| Condition | Text | Row |
|---|---|---|
| `lootHeartbeat` older than 3 s or block not ready | "Beute-Mod nicht geladen" | locked, no pill |
| reason 3 (conflict) | "AutolootCoop entfernen" | locked |
| reason 5 (unsafe) | "Nicht sicher – deaktiviert" | locked |
| reason 2 (failed check or fault) | "Fehler (siehe Log)" | locked |
| reason 4 (starting) | "Noch ohne Wirkung – wird gestartet" | hint |
| reason 8 (not armed, and a world was already loaded: needs a game restart) | "Wirkt erst nach Neustart des Spiels" | hint |
| reason 1 (remote server) | none, the mode line says it once (2.0.0 had a hint on every row) | subtitle kept, pill at 45 %, state text in muted ink; can be switched |
| reason 6 (not identified) | "Ohne Wirkung – Spieler nicht erkannt" | hint |
| reason 7 (no server-world call for 2 s: pause, menu, loading; or no world yet) | "Ohne Wirkung, bis das Spiel läuft" | hint; the row stays available |
| otherwise | subtitle | normal |

State text of every row that is not locked: "An" (green pill, knob right), "Aus"
(grey-brown, knob left), or "inbegriffen" on row 2 while row 1 is on.

- `ComputeRows` checks the hard failures first, so a hint never hides one.
- **Locked rows** are drawn at 45 %. They can be selected but not toggled, and a toggle
  attempt flashes the state text for 300 ms.
- **Pending.** After a press, the menu shows the flipped state with the knob sliding
  over 120 ms. It keeps it while `ackedRequests[r]` has not reached the count it sent.
  If the ack does not arrive within 1.5 s, it falls back to the shared state.
- The menu reads the shared block at ≤ 10 Hz while open, and not at all while closed.
  It validates `mask & 0xF` and reason values ≤ 8 (`kReasonLast`).

**Footer:** "F9 Schließen   ▲▼ Auswählen   Leertaste Ein/Aus   1–4 direkt". The arrows
are mode-7 chevrons, not text glyphs, because Palatino has no ↑↓. The fallback footer
reads "F9 Schließen   Num 8/2 Auswählen   Num 5 Ein/Aus   Num 1–4 direkt".

### 4.3 Look (Pergament style)

All sizes are in 1080p units, multiplied by `s = swapchainHeight / 1080`:

| Element | Size |
|---|---|
| Panel | 560 × 330, corner radius 10, soft drop shadow 8 |
| Title band | 56 |
| Mode line | 22 |
| Rows | 4 × 52 |
| Footer | 36 |
| Padding | 16 |
| Toggle pill | 44 × 22, right-aligned, 20 from the panel edge |

**Colours** (sRGB):

| Use | RGB |
|---|---|
| Parchment fill | 236,218,176 |
| Border | 120,88,50 (2 px × s) |
| Ink | 46,26,12 |
| Muted ink | 96,73,46 |
| Gold divider | 178,140,88 |
| Selected row band | 200,170,115, alpha 0.45 |
| Pill on | 74,110,52 |
| Pill off | 150,130,104 |
| Knob | 246,236,210 |

**Sizes at common resolutions:**

| Resolution | s | Panel |
|---|---|---|
| 1920 × 1080 | 1.0 | 560 × 330 |
| 2560 × 1440 | 1.333 | 747 × 440 |
| 3840 × 2160 | 2.0 | 1120 × 660 |

**Position.**

- The panel sits on the same side as the minimap (`position`, default bottom-right),
  32·s from the side edge, and vertically centred.
- If it would overlap the minimap rectangle, it moves to 16·s above the minimap (for a
  bottom-* position) or below it (for a top-* position).
- It is clamped to a 32·s screen margin.

**Fonts** (GDI, ANTIALIASED_QUALITY, greyscale), all in px at 1080:

| Text | Font |
|---|---|
| Title | "Palatino Linotype" bold 26 |
| Row labels | regular 20 |
| Subtitles | 15 |
| State text | 16 |
| Mode line and footer | 14 |

The fallback order is Palatino Linotype, then Georgia, then Segoe UI. Each face is
confirmed with `GetTextFaceW`. Each string is checked with
`GetGlyphIndicesW(GGI_MARK_NONEXISTING_GLYPHS)`; a string with a missing glyph is
re-baked with the next face.

### 4.4 Rendering

**`MinimapGpu::MenuRenderer`** (`gpu_menu.*`) is a separate small class. It reuses the
sprite SPIR-V and pipeline layout and has its own pipeline, descriptor set and one
RGBA8 label atlas (2048 × 1024, alpha in A, shelf-packed).

- It is created and destroyed next to the Pergament renderer, but independently. If
  creation fails, the menu is off (one log line) and the minimap is unaffected. It also
  works with `map_style = classic`.
- **Shader modes** added to `pergament_sprite.hlsl`:
  - mode 8, panel: rounded-box SDF with fill, border and shadow, also used for the row
    band and the divider;
  - mode 9, pill: pill SDF plus knob; the knob position is in `uv.x`.
  - Text uses the existing mode 1 (atlas alpha × colour, premultiplied).
  - Chevrons use mode 7.
- **Per frame while open:** ≤ 64 sprite draws from a fixed `std::array<SpritePush, 64>`,
  with no allocations.
- **While closed:** nothing is recorded and nothing is uploaded.
- **Labels** are baked with GDI on the loader thread (in `Load`, retried in `Update`),
  for pixel size `round(base_px · s)`. They are published through an atomic pointer and
  uploaded at the renderer's next upload.
  - If the swapchain height changes by more than 10 %, the present path only stores an
    atomic "wanted height", and `Update` re-bakes.
  - Measured cost 12–21 ms, which is never on the present thread.
  - If GDI fails, the panel, pills and number badges still draw, and one line is logged.
- **Present gating** (minimap side, in `TrySubmitVulkanMinimap` / `RecordVulkanMinimapCommandLocked`):
  - `drawMap = ShouldDrawMinimapInWorld()`;
  - `drawMenu = LootMenu::IsOpen() && !cursorVisible && HasFreshPlayerPosition()`;
  - return early only if both are false, and record both in the same render pass, the
    menu last.
  - The world map path is unchanged. The menu is closed whenever the cursor is visible,
    so the world map costs nothing extra.

### 4.5 Integration API (menu code, called by the minimap)

```cpp
namespace LootMenu {
  void Initialize(LogSink log, UINT openVk);           // Load
  void OnUpdate(std::uint32_t nowMs);                  // Mod::Update: input install retry, label bake, shared open
  void Pump(std::uint32_t nowMs, bool cursorVisible, bool hasPlayer); // present thread, once per frame
  bool IsOpen();
  void PublishWorld(std::uint32_t nowMs, bool worldMapOrCursorUi,
                    const std::int64_t* pos /*x,y,z or nullptr*/); // present/Update, <= 10 Hz internally
  bool BuildMenuFrame(const MenuViewport& vp, MenuFrame& out); // fixed-size output for MenuRenderer
  void Shutdown();                                     // Unload: restore wndproc, close shared
}
```

### 4.6 Offscreen and CPU tests

`tools/gpu_offscreen_test.exe --gpu <adapter> --no-extra --menu [outdir]` (links gdi32 and
user32). The default output is `<outdir>\menu`. The cases run at 1920×1080, 2560×1440
and 3840×2160:

| File | State |
|---|---|
| `menu_all_off_sel1_*.png` | all off, row 1 selected |
| `menu_defaults_sel3_*.png` | defaults (2 and 3 on), row 3 selected |
| `menu_ground_on_sel2_*.png` | row 1 on, so row 2 shows "inbegriffen" |
| `menu_client_*.png`, `menu_client_all_on_sel4_*.png` | reason 1 on all rows: hints, rows can be switched; all four on ("inbegriffen" next to a hint) |
| `menu_client_mixed_locked_*.png` | row 1 locked (reason 2) next to three hints, fallback keys |
| `menu_waiting_*.png`, `menu_starting_*.png`, `menu_restart_*.png` | reasons 7, 4 and 8 |
| `menu_no_player_press_*.png` | reason 6 right after an accepted press on row 2 |
| `menu_mixed_locked_sel4_*.png` | rows 3 and 4 locked (reasons 2 and 5), a refused press on row 4 |
| `menu_conflict_*.png` | reason 3 on all rows |
| `menu_missing_*.png` | heartbeat stale ("Beute-Mod nicht geladen") |
| `menu_fallback_footer_*.png` | fallback keys |
| `menu_only_*.png` | minimap hidden, menu drawn |
| `menu_with_minimap_*.png` | minimap bottom-right plus the menu, no overlap |

**Checks:**

- the swapchain alpha stays 255;
- the panel's bounding box is fully on screen and does not intersect the minimap
  rectangle;
- every label strip is non-empty;
- the strips containing ä/ü/ß/… have glyph coverage (no missing-glyph boxes);
- sprite count ≤ 64.

`tests/loot_menu_test.cpp` (CPU only) covers:

- keys to toggle requests, swallow decisions (a key-up swallowed only after a swallowed
  key-down), auto-repeat only for ↑/↓;
- locked rows ignore toggles; every other row accepts and keeps them (all reasons);
- every hint fits next to the widest state text at all three sizes;
- `PublishWorld`: sample time, verified samples only; the pending state and its 1.5 s timeout; the 3 s
  heartbeat timeout;
- `mask`/reason validation;
- label rasterisation: non-empty, monotonic with size, glyph check;
- key-name parsing and rejection of F1/F12/the toggle key.

---

## 5. Logging

All loot lines go through `ModContext::Log` (shroudtopia.log) with the prefix `[Loot]`.
Menu lines use `[Minimap] loot menu`.

### 5.1 Status line

Logged once when armed, then again only when a mode, availability or effective state
changes. It is rate-limited to one line per 10 s; the last change always wins and is
logged when the window ends.

```
[Loot] status | build=27093864 exe=35725896 | mode=solo | ground_pickables=off(ok) mined_drops=on(ok) enemy_corpses=on(ok) world_chests=off(ok) | sites=8/8 helpers=13/13 | prompt=hidden | radii=8.0/8.0/6.0/4.0 delay=1.0
```

A row's state is `on`, `off`, `on(client)`, `off(site)` and so on: the saved switch,
then the reason in brackets.

### 5.2 Per-toggle and failure lines

- `[Loot] toggle mined_drops -> off (menu)`. Settings-file changes say `(settings)`.
- **Failures** are logged once per process, per feature. Examples:
  - `[Loot] disabled world_chests: record offset InteractionLock (code 0x0, name 0x0, slot name '')`
  - `[Loot] disabled rows ground_pickables,mined_drops: hook A bytes at 0x2F4F1B differ (want F3 0F 5C C6 ...)`
- **Conflict:** `[Loot] conflict: AutolootCoop.dll is loaded - all rows off. Remove AutolootCoop (docs/loot-menu.md 6.2).`
- **Armed:** the line ends with
  `loose=ok pass=ok lock=ok prompt=ok body=ok roll=ok slots=ok placed=ok rights=ok rightsTest=ok`.
  `rights=off` means that the function that reads the rights isn't proven; `pass` is `off`
  then. `rightsTest=unknown` (the magnet's own test of the rights isn't the known one)
  turns no row off. There are no quick retries, and the log can't say that an item was
  blocked from sight (9.13). `body=off` locks
  only row 3, `lock=off` and `roll=off` only row 4. With `slots=unknown`, the results of
  rows 3 and 4 stay `unknown`. With `placed=off`, row 3 leaves corpse containers placed in
  the world alone (`[Loot] the ids of entities placed in the world have another layout: ...`), and
  row 4 is off as well. A second line gives the decoded frame offsets:
  `[Loot] world evidence | role=frame+0xA1 | world changes=detected (tick +0x6C, sim +0x30)`
- **Mode and identity changes** (9.9): one line with the evidence, at most one per 5 s.
  A suffix `| N earlier changes not logged` counts the skipped ones.

  ```
  [Loot] mode solo (was unknown) | server_calls=3 age=16ms client_calls=3 age=0ms client_only=0ms | world=1 players=1 player=1 proof=id d=0.4m | minimap id=1 age=47ms | ui=0
  ```

  - `server_calls`/`client_calls` count the magnet calls of both worlds since the game
    started; `client_only` is the client play time (2.5).
  - `proof` is `id`, `held` (proven earlier in this world) or `none`. `d` is the
    distance between the server position and the minimap sample.
  - Paused rows add the reason, for example
    `| rows paused: no current sample of our own player`.
  - A remote server adds `| this game only plays here: looting runs on the server, the rows have no effect`.
- **Rights** (2.2.2): when they are first read in a world and when they change, at most one
  line per 5 s. The rows themselves stay on (`ok`) in the menu and the status line:

  ```
  [Loot] rights=0x3F may_loot=1 | world=1 player=1 | wild plants, enemy_corpses and world_chests allowed | loose items left to the game's own check
  [Loot] rights=0x01 may_loot=0 | world=1 player=1 | wild plants, enemy_corpses and world_chests BLOCKED: they need 0x0E (AccessInventories, EditBase, EditWorld) | loose items not extended (no EditWorld, 0x08)
  ```

  `rights=unknown` also blocks wild plants and rows 3 and 4, but not loose items. After a
  fault in the reader, there is one more line:
  `[Loot] access fault while reading the player's rights: ... send nothing until the game is restarted`.
- **Missing accessors** (2.1, 2.3, 2.4), once for each type and game session:
  `[Loot] the world had no accessor for Actor when it was needed: no loose items extended and no bodies looted`.
  Without one of the two pickup types: `no bodies looted, and the data of loose items can't be read`.
- **Loose items** (9.13, with a table for reading them): item lines, and the totals of this
  game session (here in several lines). Both come at most every 30 s, only if a total has
  changed, and once more when the mod stops. The item lines come just before the totals. Lines
  that aren't written are counted as in the attempt lines (limits: 200 per game session, 16 in the
  buffer):

  ```
  [Loot] loose item sight_blocked | id=4321 guid=00112233445566778899aabbccddeeff world=1 player=1000.5/50.0/-300.0
    | class=ground d=1.75 | stage=0 events=0 | rights=0x3F | data=live item=0xC9B66BB7 amount=1 area_loot=0
  [Loot] loose gates (tries/items) | before_hook_b=12: no_pickup_data=0/0 sight_blocked=12/2 sight_or_base_rights=0/0 unknown=0/0
    | refused by can_take=0: inventory=0/0 no_item_id=0/0 unknown=0/0 | hook_n_reached=9/8 takes=8 repeats=1
    | quick_retries=5 | calls not extended: rights=0 accessor=0 | item lines skipped=0 repeated=0 lost=0
  ```

  - Each extended item is one try in each call, with exactly one result. So the results add
    up to the number of tries. `items` counts an item once for each result. After 60 s
    unseen or an eviction, it counts again. An item can have several results.
  - Plants, bodies and chests aren't included. Neither are calls that weren't extended. Those
    are counted separately, and only the ones that weren't extended because of rights or a
    missing accessor.
  - Unreadable values are shown as `unreadable`, `unknown` or `-`. `d` is the magnet's distance
    to the item, and `player` is our position when it was tried. `guid` is in memory order.
    `stage`: 0 = hook B not reached, 1 = hook B reached, 2 = hook N reached. `events` counts the
    loot events that the mod let through for this item so far.
  - `hook_n_reached` = `takes` + `repeats`, except for tries whose entry was evicted.
  - After a read fault, there is one more line, and each line of totals ends with
    `| item data off (fault)`:
    `[Loot] access fault while reading a loose item's data: ... Items are still collected as before`.
- **Activity** (counted by the hooks, logged by the worker):
  - `[Loot] first action | row=mined_drops | loot event sent | mode=solo world=1 player=1`,
    once per row.
  - `[Loot] first result | row=mined_drops | gone 130 ms after the loot event`, once for
    row 1 and row 2. For rows 3 and 4 it says `slots changed ...`, and only if there was
    something in them before the event.
  - At most one per 30 s while a count changes, and one when the mod stops (here in
    several lines). The counts cover the whole game session.

    ```
    [Loot] activity | ground found=.. accepts=.. sent=.. gone=.. still_there=.. dropped=.. | drops ...
      | corpses found=.. accepts=.. sent=.. gone=.. all_empty=.. some_moved=.. unchanged=.. unknown=.. dropped=..
      | chests ... | handled bodies=.. chests=.. | lines skipped=.. repeated=.. lost=.. | faults e/l/p=0/0/0
      | key_held=.. crops_refused=.. crops_sent=..
    ```
  - `key_held` counts the magnet calls of a player with rules while they hold the interact key (or it can't be
    read), `crops_refused` the ripe crops nearby while E is not held, again in every pass. A change of only these two
    writes no line. `crops_sent` counts the loot events for crops, which are also part of `ground sent`.
  - `found`: rows 1 and 2 count an item when it is first extended, so it was in reach.
    Rows 3 and 4 and the plants count a target when it is first tracked, but not one that
    is already in the record. A target that got no event (for example an emptied
    cupboard) counts again after it wasn't seen for 10 s.
  - `handled chests` counts entries. A chest that moved or has a second id has several.
    `handled bodies` only falls when bodies are gone. Corpse containers placed in the world
    stay in it until the server world changes.
  - `accepts` and `sent` count events that the mod sent. They don't prove that the game
    processed them.
  - Each loot event gets exactly one result. So for each row, the results and the checks
    that are still running (at most about 2 s) add up to `sent`. No result ever
    causes or blocks an event, and none proves who got the items:

    | Result | Meaning |
    |---|---|
    | `gone` | The entity no longer exists, or its id belongs to another template. If it is placed in the world, it may only have been unloaded. This says nothing about the items. Bodies and chests: they were not seen empty before. |
    | `still_there` | Rows 1 and 2 and plants: it still exists after 2 s. |
    | `all_empty` | Bodies and chests: all 8 slots are empty in a later game tick. They may have been empty before; the attempt line has the counts from just before the event. |
    | `some_moved` | After 2 s the slots are not all empty, but they have changed. |
    | `unchanged` | After 2 s the slots are the same as just before the event. |
    | `unknown` | The slots couldn't be read before or after the event, or the game tick didn't change. |
    | `dropped` | Not checked: no calls for 1 s (pause, menu), another world, no room for the check, or the same item was still being checked. |

    Neither `+0x2E` nor a missing entity counts as emptied.
- **Attempt lines** for rows 3 and 4: one per attempt, up to 400 per game session (here in
  several lines). A body that was left between the accept and the loot event (2.3) has one
  for each time it was left (`end=unseen_10s accepts=1 loots=0`) and one for the end. In
  that last one, `accepts` includes the accepts of the earlier visits, and the first tick
  is 0 if none was sent in this one:

  ```
  [Loot] attempt | creature Enemy_Scavenger_ColdHeights_Melee07 id=4711 world=1 pos=1000.5/50.0/-300.0 via=dead_marker
    | end=loot_sent accepts=1 loots=1 | offer sent=1 accepted=1 now=2 2D=1 2E=0 present=1
    | inventory=1 pickup_known=1 pickup_item=0 setup=1 dead=1 unlocked=1 random_loot_lock=yes
    | bypass=0 ticks=1000/1034/1041 | result=all_empty ms=110 slots=5,1,0,0,0,0,0,0 -> 0,0,0,0,0,0,0,0
  ```

  - It is written when the result is known, or when the attempt ends without a loot
    event. Each of the two steps is sent at most once, except for up to 3 accepts for a
    body that the game declines.
  - `end`: `loot_sent`, `send_failed`, `not_accepted`, `offer_changed`, `other_player`,
    `not_ready`, `no_random_loot_lock`, `disabled_or_locked`, `offer_gone`,
    `already_handled`, `record_full`, `unseen_10s`, `entity_gone` or `world_change`. If an
    entity is placed in the world (`id` 2147483648 or more), `entity_gone` may only mean
    that it was unloaded. A placed corpse container also gets `unseen_10s` if no pass ran
    for 10 s after its accept (9.10). It gets no new line after that, or when it is loaded
    again.
  - `offer`: the id we sent and accepted, the id now, and `2D`/`2E`
    (`isOffered`/`isDisabled`), all from the last look before the event.
    `inventory` to `unlocked` are from the same look. `pickup_known` (both pickup
    components are known types), `pickup_item` (the body has at least one of them), `setup`
    and `dead` are only read for bodies, and the locks (`unlocked`, all of 2.4 point 3) only
    for chests.
  - `random_loot_lock`: `yes`, `no` or `unknown`. For chests it decides the loot event.
    For bodies it is only logged, after the event.
  - `bypass`: the byte that was sent, always 0. `ticks`: game ticks of the last accept,
    the loot event and the result.
  - `slots`: the counts of all 8 slots just before the event and at the result.
- `[Loot] no event | ...` has the same fields, for a body or chest that the mod left
  without any event. `end` and the flags say why. Bodies and chests each have their own
  limit of 60 per game session. The same target (world, id and template) is only written
  once for each `end`; coming back to it is counted as `repeated`.
- Lines over these limits are counted as `skipped`. Lines that didn't fit into the buffer
  between the game thread and the worker (64) are counted as `lost`.
- **Full record** (9.10), once per game session:
  `[Loot] the record of handled bodies and plants is full (4096): ...`, or the same for
  chests.
- **Fault in the `RandomLootLock` query**, once:
  `[Loot] disabled world_chests: access fault in the RandomLootLock query`. The other
  rows go on.
- **Wrong pair of DLLs:** `[Loot] shared block layout mismatch (...) - install minimap_mod.dll and loot_mod.dll from the same build`.
- The minimap's `named camera lookup` line ends with `local_player_filter=0x838` (0x830 on
  build 26430625).
  `unknown` there means that no sample is ever verified and nobody is identified.
- **Deactivated** (`"active": false` for `loot_mod`): the status line says
  `mode=<mode> (deactivated)`, every row is unavailable, and there is no menu.
- **Settings:** `[Loot] settings: corpse_radius_m 40 clamped to 12`, and
  `[Loot] settings: loot_settings.json malformed - keeping last values`
  (at the start: `- defaults in use until it is repaired`).
- **Minimap side**, once:
  `[Minimap] loot menu | input=subclass key=F9 | labels=Palatino Linotype 1440p 19 ms | renderer=ok | shared=ok`.
  Failures, once each: `input=fallback (no window)`, `renderer=failed (...)`,
  `labels=failed`.

There are no lines from hooks, ever. Hooks only increment counters and fill two small
rings (attempt lines and loose-item lines), which the worker formats and writes.

### 5.3 Debug lines (only while `debug_logging` is true in `loot_settings.json`)

**Timing.** Every 15 s, in the same format as the minimap's hook timing line
(`name=calls/total ms/max us`):

```
[Loot] hook timing | window_s=15.0 | wrapper=5400/1.20ms/45us | ext_calls=150/0.40ms/30us | pass=150/3.10ms/180us | hookA=820/0.25ms/4us | near=37/0.02ms/2us
```

- `wrapper` measures our own pre/post work, excluding the vanilla magnet.
- `pass` is `InteractPass`.
- The same `QueryPerformanceCounter` slot code as the minimap: atomic calls/total/max,
  reset per window.

**Counts.** Every 15 s:

```
[Loot] debug | cls drop=12 ground=40 vanilla_only=3 | taken ext=9 | accept=4 loot=4 alloc_failed=0 | chests hit=2 locked_skip=1 | results=31 lock_queries=6 | localPos d=0.4m scale_ok=1 | players=1
```

- `lock_queries` counts the `RandomLootLock` queries, also in passes without an event.

- A second line, `[Loot] debug world | ...`, adds `unknown_roles`, `lock_busy`,
  `pos_proven` and `id_proven`, then `rights=0x3F may_loot=1 blocked_passes=0`.
  `blocked_passes` counts passes in which the rights kept at least one target from
  getting an event. Calls that weren't extended because of missing rights or accessors are
  now in the totals of the loose items (5.2).
- `localPos d` is the distance between the magnet's `[record+0x28]` and the minimap's
  `localPos`. It confirms the shared fixed-point scale in game.
- `foreign_owned` counts pass results whose offer another player owns (left alone);
  `drops_yielded` counts DROP items not extended because another player is nearer or
  the position was unreadable.

---

## 6. Install layout and rollback

### 6.1 Files

`<Enshrouded>` = the game folder (the one with `enshrouded.exe`). Close the game first.

| Source (repository) | Destination |
|---|---|
| `build\x64\Release\mods\loot_mod.dll` | `<Enshrouded>\mods\loot_mod\loot_mod.dll` (new) |
| `assets\loot_mod\mod.json` | `<Enshrouded>\mods\loot_mod\mod.json` (new) |
| `build\x64\Release\mods\minimap_mod.dll` | `<Enshrouded>\mods\minimap_mod\minimap_mod.dll` (menu added) |
| `assets\mod.json` | `<Enshrouded>\mods\minimap_mod\mod.json` (new default `"loot_menu_key": "F9"`; version unchanged) |

Notes:

- `minimap_layer.dll` and the asset files are unchanged.
- `loot_settings.json` is created by the mod on first start.
- `shroudtopia.json` is **not** edited. The loader adds the `loot_mod` block itself on
  first load ("First time load ... Writing default config"). A missing
  `loot_menu_key` falls back to F9.

### 6.2 Remove AutolootCoop (required: both mods patch the same magnet code)

Move these files, do not delete them, to
a backup folder outside the game folder (for example `Enshrouded-mod-backup\autolootcoop-1.6.0-<date>\`),
keeping relative paths:

- `<Enshrouded>\powrprof.dll` (32,768 bytes, AutolootCoop's plugin loader; verify that
  its size and hash match the copy in the download folder before moving it)
- `<Enshrouded>\plugins\AutolootCoop.dll`, then the `plugins` folder if it is empty
- `<Enshrouded>\AutolootCoop.ini`, `AutolootCoop.log`, `AutolootCoop-README.txt`,
  `AutolootCoop-LootList.txt`, `PluginLoader.log`

Do not touch `<Enshrouded>\backup\`: that is the game's own log backup.

If AutolootCoop is still present, `loot_mod` refuses to arm and the menu shows
"AutolootCoop entfernen" on every row. The game keeps working, with AutolootCoop's
behaviour.

`install.ps1 -GameDir <Enshrouded> -SkipBuild` gains:

- `-InstallLoot`, which copies the `loot_mod` files and makes a backup of an existing
  `mods\loot_mod`;
- `-RemoveAutolootCoop`, which does the move above and prints every path.

Both switches are off by default.

### 6.3 Rollback

- **Loot mod only:** delete or move `<Enshrouded>\mods\loot_mod`. The menu then shows
  "Beute-Mod nicht geladen", and the minimap is unaffected.
- **Minimap:** restore `mods\minimap_mod` from the backup that `install.ps1` made.
- **Return to AutolootCoop:** remove `mods\loot_mod`, then move the backed-up
  AutolootCoop files back to their original paths.

All patches live in memory only. Nothing in the exe or the game data is ever changed.

### 6.4 First-start checklist (in game)

**Order on build 27093864** (9.11, 9.15, 9.17). Only with the game closed: back up the world and the
character, then install both DLLs from the same commit. Use replaceable items only.

| Step | Rows | Before the next step |
|---|---|---|
| 1 | Row 2 alone, then row 1 | 1 to 3, 5 and 9 below are right. Compare item counts, not only `sent`. Row 1 turns on loose items and plants together. To test the loose items first, use row 2. |
| 2 | Row 3, with row 4 off | Keep it off until step 1 is right. |
| 3 | Row 4 | Keep it off until step 2 is right. |

Stop and turn the row off if a check fails, rights are missing or unknown, a conflict
appears or an item count is wrong. Never bypass a check. The saved switches don't change
with the update: rows that were on are on at the first start. To test row 2 alone, turn
row 1 off in the menu **before loading a world**.

1. Log: `[Loot] status | build=27093864 exe=35725896 | mode=solo | ... sites=8/8 helpers=13/13`,
   `[Loot] armed` before any world is loaded, and
   `[Minimap] loot menu | input=subclass ... renderer=ok`.
   Then, for 9.9:
   - `[Minimap] named camera lookup | ... | local_player_filter=0x838`.
   - After spawning, with a row on: `[Loot] rights=0x3F may_loot=1`. That is what the exe
     gives a solo player and the host (9.11). With `BLOCKED` in a normal world, wild
     plants and rows 3 and 4 do nothing: note the line and stop. In an adventure, 0x01 and
     `BLOCKED` are expected, and E should refuse the same targets. No line
     `the world had no accessor for ...` may appear.
   - After spawning: `[Loot] mode solo ... proof=id d=<a few metres at most>` within
     about 1 s, and no `mode client` line in a local world.
   - System Menu open for more than 10 s, then closed: no `mode` line. Rows work within
     about 1 s.
   - Join a remote server: one `mode client` line after about 5-10 s of play, and no
     more `mode` lines, also after opening menus and the map. The switches can be
     changed there. Then start a local world without restarting: `mode solo`, and the
     choices made on the server apply.
   - Rows 1 and 2, tested **separately** and **away from the base**: one loose item at
     5–7 m with no other loose item within 3.5 m, with the game's auto-collect option
     on and then off. Each time, expect a `first action` and a `first result` line, or
     rising `sent` and result counts.
   - `[Loot] armed | magnet=0x2F4A90 call=0x2E159E | ... loose=ok pass=ok lock=ok prompt=ok body=ok roll=ok slots=ok placed=ok
     rights=ok rightsTest=ok`.
   - **Row 3 for 9.10:** kill a few ordinary enemies. Each body gets one `attempt` line
     with `end=loot_sent accepts=1 loots=1`, `bypass=0`, `pickup_known=1 pickup_item=0` and
     `dead=1`, about 1.5 to 2 s
     after its transformation. `sent` in the activity line never rises twice for the same
     body. Bones without `_Dungeon` in the name and fish get no accept and no event
     (`no event` lines with `inventory=0` or `pickup_item=1`). If ordinary bodies get
     `no event` lines, the flags in them say which part of the rule failed. Most bodies
     with random loot should show `random_loot_lock=yes`.
   - **Row 4 for 9.10** (back up the world first, and compare the chest's and the
     player's items before and after): one random-loot chest and one fixed one, such as a
     cupboard. `found` rises for each chest. If it stays at 0 next to a chest, the
     `Inventory` query doesn't return it (O6). The random chest must show
     `end=loot_sent` with `random_loot_lock=yes`, the fixed one `end=loot_sent` with
     `random_loot_lock=no`. If random chests show `no_random_loot_lock` although their
     loot was created, the lock query doesn't work in game. Then random chests stay
     closed to the mod.
   - Come back to both chests after more than 10 s, after a pause, after opening a menu,
     and after fast travel: `accepts` and `sent` don't rise, and there is no new `attempt`
     line.
   - Put a marker item into the looted random chest, dig away the ground below it, and let
     it fall. Go far away (fast travel) and come back: still no new `attempt` line, and the
     marker item is still there. The `id=` of the attempt line shows how the game
     numbers the chest. 2147483648 or more means that it is placed in the world and keeps
     its id (9.10).
   - Kill an ordinary enemy and run away as soon as its accept is sent (about 1 s). Come
     back after more than 10 s. If it was left in time, there is one line with
     `end=unseen_10s accepts=1 loots=0`, then one with `end=loot_sent accepts=1 loots=1`.
     `accepts` in the activity line rises by one only.
   - **Placed corpse:** with row 3 on and almost no room in the bag, go to a corpse that
     already lies in the world (not an enemy you killed). Its line starts with
     `[Loot] attempt | corpse LootContainer_Enemy_Corpse_` and has
     `end=loot_sent accepts=1 loots=1`. Only if `id=` is 2147483648 or more is it placed in
     the world. Otherwise, try another one. Something should stay in it
     (`result=some_moved` or `result=unchanged`). Then make room in the bag, fast travel
     far away and come back, at least 5 times (the load count repeats after 4). There must
     be no new `attempt` or `no event` line with its place (`pos=`), also if the number in
     `id=` changes, and the mod must not take anything from it. Note if the game fills it
     again. `handled bodies=` must stay at 1 or more.
   - **Placed corpse, left early:** go to another one and leave as soon as its accept is
     sent (about 1 s), far enough that it is unloaded. Expect one line with `accepts=1
     loots=0` and `end=entity_gone` or `end=unseen_10s`, and nothing more after you come
     back. If it was still loaded the whole time, the same attempt goes on, as for other
     bodies.
   - **Placed corpse, menu:** open the inventory within 0.5 s of the accept of another
     one, and leave it open for more than 10 s. Expect one line with
     `end=unseen_10s accepts=1 loots=0` and nothing more. If it has `end=loot_sent`, the
     menu was too late.
   - Put down or alive, with rows 1 and 2 on, away from the base, with auto-collect off
     and then on: throw a torch and a taming bait, drop a stack if the game allows it,
     and stand next to fish. None of them may come in from beyond the game's own range.
     With auto-collect off and the key not held, nothing may come in at all. Mined drops
     must still come in.
   - **Lockpicks and potions on tables (9.13):** away from every building zone, with row 1 on
     and room in the bag, stand still at 7 m, 3.5 m, 2 m and 1 m, for at least 3 s each, and
     don't press E. Do this in clear view, on a table, on a shelf and behind a wall. Write down
     if the player or the world put the item there. Wait 30 s after each place, and keep the
     `loose item` and `loose gates` lines. The table in 9.13 says what they mean. Don't call
     anything "sight blocked" without such a line for this item. Then compare with E. In that
     moment, `quick_retries` should rise by at most 5 in each band and for each item that is
     blocked. Nothing may be taken through a wall.
   - **Full bag, loose items:** fill the bag and go to a replaceable item: it stays. Expect
     `inventory_refused` and no quick retries for it. Note every `InventoryFull` message. There
     must not be more than one per second for the item once it has had its first 5 tries.
   - One plant: `sent` and `gone` rise by one.
   - Pause the game (System Menu) for a few seconds right after a kill, after a plant is
     taken and right after opening a chest. No item may arrive twice. The attempt lines
     show `loots=1` at most.
   - Repeat T3–T7 with a full inventory. The counts say nothing about item safety.
2. F9 opens the menu at the minimap's side. ↑/↓/Space/1–4 work, WASD still walks, and
   the menu closes on Esc, on F9 and when the inventory is opened.
3. **T1:** walking past stones and twigs with row 1 off and row 2 on: only vanilla
   pickup within 1.75 m, and the "Hold E" prompt is shown. Mining ore or chopping a
   tree: the drops come in from up to 8 m. When hosting: a friend's drops lying nearer
   to the friend stay for the friend.
   Check both ends of the range (2 m and 6 m), with clear and blocked sight, near the base
   and away from it.
4. **T2:** row 1 on: loose items and wild plants within 8 m are collected. First take one
   plant of each kind, and compare the items with a normal E press. For a pick plant
   (mushrooms, night flowers, pumpkins), also compare the items of both handlers (2.2.1). Crops in the
   player's own field stay untouched without E. Hold E there: the ripe ones around are harvested, each once,
   and the growing ones stay.
5. **T3:** full inventory, rows 1 and 2 on: items stay on the ground and no item is lost.
   Then room for only a part of a stack. Try that with a normal E press first, with a
   replaceable item: the game probably loses the rest (2.6).
6. **T4:** full inventory, row 3 on, kill an enemy: the corpse keeps what does not
   fit, nothing is lost, and the corpse disappears only when empty. With free space:
   special loot (trophies, runes) arrives. Leftovers stay in the body until the player
   takes them, also when there is room again. A skeleton that leaves
   `LootPickup_Material_Skeleton_*_Bones` without `_Dungeon`: the mod leaves the bones
   alone, and E works as always. A critter that leaves `Critter_Parts`: one loot event,
   and what doesn't fit stays. When hosting: a guest opens a corpse near the host; the host's
   pass leaves it alone. Tamed animals in the base are never looted.
7. **T5:** full inventory, row 4 on, at an unlocked world chest: the chest keeps the
   rest. With room again, the mod doesn't take it in this server world.
8. **T6:** at a locked chest: nothing happens and no key or lockpick is used. At the
   player's own storage chests, the tombstone, a merchant and the altar: nothing happens.
9. **T7:** full inventory, row 1 on, at a wild plant: the plant keeps its items, or
   behaves exactly as with E. The mod doesn't try that plant again as long as it stays
   loaded.
10. Toggle each row on and off while standing at loot. The effect stops or starts
    within about 0.1 s, and the log shows one `toggle` line per change.
11. Open the world map with every row on: no new stutter. With `debug_logging`, the
    timing line shows `ext_calls`/`pass` not increasing while the map is open.

---

## 8. Open questions (carried from research)

| ID | Question | Effect if wrong | Handled by |
|---|---|---|---|
| O1 | Do all world loose items lack `AreaLootOverride{0}`, and do tree/rock nodes use `dropInWorld`? | Row 2 collects too little or too much. | Debug class counts; T1. |
| O2 | Mostly answered: `offer+0x2D` is `isOffered`, set by `interaction_offer` for entities tagged `PlayerInRange` (not by the E prompt), and `+0x2E` is `isDisabled`. The range of that tag is unknown. | Row 4 range is smaller than `chest_radius_m`. | Default 4 m; documented. |
| O3 | Mostly answered in code: with their own `Inventory`, each slot moves what fits and keeps the rest. Without one (plants), all or nothing. Not tested in game. | Item loss. | One normal event per body and plant (9.10); T4/T7; row switches, `kPlantsAllowed`. |
| O4 | Answered: `frame+0xA1` is the world role (0 server, 1 prediction, 2 client), not a remote flag. Role 1 also runs in solo and host. | — | 2.5, 9.9. |
| O5 | Is the minimap `localPos` scale equal to the magnet's `[record+0x28]`? | When hosting, nobody is identified. | `d=` in the mode line; solo does not depend on it until positions have matched once. |
| O6 | Does the `Inventory` query return the chests in game? Answered in code and data: yes, all 108 (2.4). | Row 4 finds few chests or none. | `found` in the activity line. |
| O7 | Event order in a frame (Accept, random loot, Loot). The registration order is known; when the event queues deliver is not. | Looting before the roll. | Chests: the loot event needs the proven roll. Bodies: 3 confirmed passes, 500 ms and the `Dead` state (9.10). |
| O8 | Should `chest_trigger` get its own row? | — | Excluded in v1. |
| O9 | Does the UI flag cover the loot screen (HUD screen 0x15) at once, also with a controller? No server-side signal was found (9.10). | Our accept can change which container an open loot screen shows. | The UI pause, checked again before each event; not proven. |

No row is greyed out by design in v1. Every row has a safe method within the rules
above. At runtime only hard failures (conflict, failed site or fault, unsafe) grey out
and lock a row. A remote server, an unidentified player, starting and a pause only show
a hint (9.9). Reason 5 exists so that a failed
T4 or T7 can switch off a part in code with a clear German hint instead of shipping it
unsafe.

---

## 9. Implementation log

What was built, in order, from the first version (2026-11-28) to the last port. Later
subsections replace earlier ones where they say so. Test counts are those of their time;
`tests/README.md` describes the current tests. Installation: `README.md`.

### 9.1 Integration (`src/dllmain.cpp`)

- **Config.** `loot_menu_key` is read with the other `minimap_mod` keys on every
  config poll and resolved with `LootMenu::ResolveMenuKey`. Numpad * is also refused,
  because it is the minimap's legacy toggle. A refused value logs once per distinct
  text. The resolved key is shown in the `[Minimap] config` line as `loot_menu_key=`.
  `Mod::Update` hands it to `LootMenu::SetOpenKey`, which does nothing unless it
  changed, so a change applies live and is re-baked into the footer.
- **Lifecycle.** `LootMenu::Initialize` runs at the end of `Load` (loader thread: first
  label bake, window subclass). `Update` calls `LootMenu::OnUpdate` (subclass retry,
  shared-block open, label re-bake). `Deactivate` and `Unload` call
  `LootMenu::Shutdown` (window procedure restored if it is still ours, shared block
  closed). `Activate` re-initializes after a `Deactivate`, because the present path
  stops with the mod and nothing else would close the menu or consume its keys.
- **Present thread, every frame** (`TrySubmitVulkanMinimap`):
  1. one `GetCursorInfo` and one `HasFreshPlayerPosition`;
  2. `PublishLootWorldState`: `minimapHeartbeat`, `worldMapOrCursorUi` and the raw
     32.32 player position. At most 10 Hz, at once on a cursor change. It also runs
     while the world map is open: that is how `loot_mod` learns to stay idle;
  3. `PumpLootMenu`: `LootMenu::Pump`, the single consumer of key edges;
  4. `drawMap` uses the same rule as `ShouldDrawMinimapInWorld`, and
     `drawMenu = IsOpen && !cursorVisible && hasPlayer`. The frame returns early when
     both are false, so the world map path is unchanged.

  The fog request (read by a worker, `docs/minimap-performance.md`) and the marks/altars
  tick run only when `drawMap` is true.
- **Recording** (`RecordVulkanMinimapCommandLocked`, which now also takes the frame slot,
  see `docs/minimap-performance.md`):
  - Minimap uploads happen only when `drawMap` is true.
  - The menu's `RecordUploads` runs outside the pass.
  - In the same render pass: the minimap first, then `BuildMenuFrame` +
    `MenuRenderer::RecordDraw`.
  - The menu viewport gets the minimap rectangle of the style actually drawn this
    frame (`ComputeMinimapScreenRect`, clipped to the screen), and
    `placeBottom = (position == bottom-right)`.
  - `SubmitVulkanMinimapFrameLocked` keeps its old signature through default
    arguments, so `renderer_test` did not change for it.
- **Menu renderer lifetime.** It differs from 4.4 on purpose:
  - `MenuRenderer` is created **lazily**, on the first frame that draws the menu, and
    not next to the Pergament renderer. A session that never presses F9 allocates
    nothing (the label atlas plus staging is about 16 MiB).
  - It is destroyed in `DestroyVulkanMinimapRendererLocked` after the device-idle
    wait. A `map_style` change does not touch it.
  - Creation is wrapped in `try`, so an exception cannot reach
    `HandleMinimapFrameExceptionLocked` and switch off the minimap's Pergament path.
  - If the minimap was hidden with F10 since the start, the first F9 also builds the
    minimap renderer on the present thread. That is a one-off cost.
- **Fail closed for input.** A menu that cannot be seen must not swallow keys:
  - `PumpLootMenu` passes `hasPlayer = false` to `Pump`, which closes the menu and
    blocks opening it, when the menu renderer failed (until the swapchain is rebuilt),
    when the open menu has not been drawn for 1 s (submissions stopped, no device), or
    when minimap drawing is disabled for the session.
  - One log line: `[Minimap] loot menu | renderer=failed (<reason>); menu off, minimap unaffected`.
- **Timing** (`debug_logging`): the hook timing line has two new slots,
  `loot_menu` (Pump, every frame) and `loot_menu_draw` (uploads, build and record,
  only while open).
- **Status line.** `renderer=pending` in the one-time `[Minimap] loot menu | ...` line
  is normal until the menu is opened once; `[Minimap] loot menu | renderer=ok` follows.

### 9.2 Differences from sections 1 to 6

Loot mod:

- **CRT and imports.** `loot_mod.dll` uses `/MD` (shared VC++ runtime) like the
  minimap. Section 1.1's "static CRT like the minimap" was wrong: the minimap is
  `/MD`. It imports kernel32 and user32 plus the VC runtime DLLs.
- **Name exceptions.** The forbidden-name rules of 2.6 reject 53 table entries that
  are false positives. They are accepted only through
  `tools/lootdata/name_exceptions.txt` (one GUID and a reason per line):
  - 3 `Base_LootContainer_Enemy_*` corpse templates;
  - 15 `Base_Animal_Wildlife_*` creatures;
  - 1 skeleton enemy whose name contains "CraftingStation";
  - 29 wild `Scatter_Loot_*_Harvest` plants;
  - 4 chests (`noMultiplayerScaling`, `LootChest_player_start`, two `Cupboard*_Blocks`).

  The counts 95/850/249+25/108 hold.
- **Pick plants.** Wild plants with the pick flag number 39, not 41: 2 of the 41 are
  crops.
- **Patch writes.** Only the jump and the rest of the instruction it overlaps are
  written (entry 9, A 8, B 9, N 10, box disp32 4, prompt 1 byte). The rest of each
  site stays as dead code.
  - Writes that fit in one aligned qword are a single interlocked store.
  - Longer writes park arriving threads on `EB FE`, write the tail, then the head.
    This protects threads that arrive during the write, not a thread already between
    the two overlapped instructions. Since 9.8 these writes happen with every other
    thread suspended and none of them between those instructions (9.8).
  - This replaces "jmp + NOPs, tail first", which could expose a half-written
    instruction at hook N.
- **Smaller choices:**
  - Plants count an offer as active on `[offer+0x2D] != 0`. Corpses used
    `[offer+0x2E] == 0` and since 9.10 need both.
  - Hook B checks the thread id inline.
  - While the world map or a cursor UI is open, the wrapper only calls the
    trampoline.
  - A conflict found by the plan is final until restart. A loaded `AutolootCoop.dll`
    is re-checked every 5 s.
  - The debug counter `declined` was always 0 (removed in 9.10).
  - The 8 sites of section 2 are the 6 patched sites plus 2 result-list anchors.

Menu (Minimap Plus):

- **Numpad keys.** Numpad 8/2 select and Numpad 5 toggles. Numpad 1–4 are not menu
  keys, because Numpad 2 cannot be both "down" and "row 2". The fallback footer is
  "F9 Schließen   Num 8/2 Auswählen   Num 5 Ein/Aus". The digit keys 1–4 on the main
  keyboard still toggle rows directly.
- **Locked rows** show their reason in place of the subtitle, in red-brown ink.
  Number badges appear in subclass mode only.
- **Labels** are re-baked on any swapchain height change, at most once a second on the
  loader thread, not only beyond 10 %.
- **Raw input.** The subclass reads WM_INPUT while the menu is open, and while a
  swallowed raw key-down waits for its key-up.
- **Module pinning.** The subclass pins `minimap_mod.dll`.

### 9.3 Install changes

- `install.ps1`:
  - `-InstallLoot` copies `loot_mod.dll`, `assets\loot_mod\mod.json` and
    `THIRD-PARTY-NOTICES.md` to `mods\loot_mod`, backing up an existing folder
    first.
  - `-RemoveAutolootCoop` moves AutolootCoop's files to
    `Enshrouded-mod-backup\autolootcoop-1.6.0-<stamp>\`. It refuses if `powrprof.dll`
    is not AutolootCoop's 32,768-byte loader (SHA256 checked).
  - The minimap copy now skips `assets\loot_mod\`, so it is never copied into
    `mods\minimap_mod`.
  - Checked against a fake game folder: correct moves, empty `plugins\` removed,
    `backup\` untouched, and a foreign `powrprof.dll` refused with nothing moved.
- `build-release.ps1` also builds `loot_mod.vcxproj` (`-SkipLoot` turns that off).
- `assets/mod.json` has the new key `"loot_menu_key": "F9"`. The version is still
  0.4.46.

### 9.4 Offline results (Release x64, v143)

- **Builds.** `minimap_mod.dll` and `loot_mod.dll` rebuild with 0 errors and 0
  warnings (`/t:Rebuild`). The four MSBuild tests also have 0 warnings, and so do all
  `cl /W4` test and tool builds.
- **`loot_core_test`** against `<work>\exe\enshrouded.exe`: 7,699 checks, 0 failures.
  This includes the patched-image conflict test with AutolootCoop's live bytes.
- **`loot_menu_test`**: 167 of 167.
- **`map_features_test`**: 94. That includes the new `loot_menu_key` checks and the
  panel-versus-minimap placement for 3 positions × 3 `minimap_size` values × both
  styles × 4 resolutions.
- **Other existing tests:**
  - `markers_test` 58, `renderer_test` 40, `tracking_test` 17;
  - `rework_fog_test`, `rework_layers_test`: all checks passed;
  - `rework_markers_test` 49, `rework_marks_test` 107.
- **`gpu_offscreen_test --gpu <adapter> --menu`** (below-normal priority), with
  and without `--trial-memory`: PASS.
  - All 47 existing minimap PNGs are byte-identical to the baseline built from the
    minimap without the menu.
  - The 33 menu PNGs (11 states × 1080p/1440p/2160p) are byte-identical between
    runs and were inspected by eye.

### 9.5 Only verifiable in game

- **Menu input.** The window subclass on the real game window: swallowing, raw input,
  focus loss, and that WASD keeps working while the menu is open.
- **Menu drawing.** The lazy menu renderer on the game's device, and the panel
  position next to the live minimap.
- **Loot hooks.** That every site and helper resolves in process:
  `sites=8/8 helpers=13/13`, mode detection (solo, host, client), the event emission
  and the query results.
- **Open questions.** O1–O8 of section 8: the local-position scale, chest offers,
  `DestroyOnLoot` behaviour and the client flag.
- **Item safety with a full inventory**: T3, T4, T5 and T7. If one fails, set the
  matching kill switch in `src/loot/loot_interact.h` to false and rebuild:
  `kChestsAllowed` for T5, `kPlantsAllowed` for T7. If T4 fails, switch row 3 off in the
  menu.
- **Untouched objects** (T6): locked chests, own storage, the tombstone, merchants and
  altars.
- **Stutter.** No new stutter with the world map open (6.4 step 11).

### 9.6 Fixes, first pass (2026-11-28)

Superseded by 9.10: everything about the bypass, `kFlagNoBypass` and
`kCorpseBypassAllowed`. None of them exists any more.

- **Loose fault closes the loose part.** A classifier fault ends the extension
  (2.0 item 8). The "Hold E" prompt follows row 1 only (2.1.5).
- **Corpses.** No accept and no bypass while another player owns the offer. No bypass
  for `LootPickup_*` corpse templates and `DestroyOnLoot` query results. The 27
  `AnimalSaved` creatures are never admitted (2.3). `tools/gen_loot_tables.py` emits
  `kFlagNoBypass` (8 templates) and `kFlagPet` (27, from
  `tools/lootdata/pet_templates.txt`); the table counts are unchanged.
- **Local player** (2.5). There is a 10-minute window after a second player was seen,
  a coarse 20 m check once the position scale is proven, 5 m hysteresis, 1 s grace,
  and identified/not-identified lines at most once per 10 s.
- **Host drops** (2.1). A DROP item is extended only when it is nearer to the local
  player than to every other player.
- **Deactivated mod** (5.2). No heartbeat and no available rows, so the menu shows
  "Beute-Mod nicht geladen".
- **Menu key** (4.1). Numpad * is rejected inside `ResolveMenuKey`. The fallback is F8
  when `toggle_key` is F9.
- **Not changed.** The other 87 corpse containers (`(Base_)LootContainer_Enemy_*`) also carry
  `DestroyOnLoot` and keep the bypass fallback. The static research of
  `immediate_loot_action` shows partial transfers commit what fits and leave the rest,
  and destruction is queued only once the container is empty. O3 and T4 stay the
  in-game proof, with `kCorpseBypassAllowed` as the kill switch.
- **Offline results.** Release x64 v143: both DLLs and the four MSBuild tests have 0
  errors and 0 warnings. `loot_core_test` passes 7,731 checks, `loot_menu_test` 171,
  and `map_features_test` 95. `markers_test` 58, `renderer_test` 40, `tracking_test` 17,
  the rework tests and `gpu_offscreen_test --gpu <adapter> --menu` (with and without
  `--trial-memory`) all pass. All 80 PNGs are byte-identical to the previous run.

### 9.7 Fixes, second pass (2026-11-28)

The labels R2-1 to R2-5 below are used in code comments.

- **Menu ack order (F-ack-before-enabled).** `ProcessToggles` no longer writes
  `ackedRequests`. The worker keeps the acks and `PublishShared` publishes them through
  `LootSettings::PublishState` in this order: masks, reasons and mode, then the acks,
  then one `stateSeq` bump. All stores are interlocked exchanges. `MenuCore::ReadShared`
  reads the acks first and the masks after them, and retries up to 3 times while
  `stateSeq` moves. So an ack the menu sees always comes with the new enabled bit. The
  old order showed the previous state for one menu read on 2000 of 2000 presses in
  `loot_menu_test`'s two-thread stress test; the new order on 0 of 20000.
- **Hook A cap first (perf-drop-attribution-before-cap).** `LootExtRangeA` checks the
  24-candidate cap before the host drop attribution. Past the cap no item position is
  read, so the cost per magnet call stays bounded while hosting.
- **Solo rule and changed ids (R2-1).** In the solo branch of `IdentifyLocalPlayer`, a
  single player whose id differs from the identified local player is taken only with a
  3 m match of a fresh minimap position. Otherwise nobody is identified (reason 6,
  `refusedSwitch`). This covers the host on a loading screen while only a guest's magnet
  runs. With nothing identified yet, the same holds while the minimap runs, has proven
  its position scale and reports no player of ours. A world change may hand out new
  ids. So after 10 s without any magnet call (no world is simulated, so no guest is in
  one), the worker forgets the local player (`ForgetLocalPlayer`, one log line). The
  position proof and the 10-minute multiplayer window stay. Without the minimap, an id
  change inside one world pauses the rows until the world is reloaded. That is
  fail-closed and needs an in-game check.
- **No code writes in a world (R2-2).** Every jump site overlaps two instructions:
  entry 9 = 4+5 bytes, hook A 8 = 4+4, hook B 9 = 3+6, hook N 10 = 4+6. A thread
  preempted between them would resume in rewritten bytes. The `EB FE` park only helps
  threads that arrive during the write. So the worker writes code only through
  `LootSettings::ArmGateFor`:
  - Minimap heartbeat fresh: arm only while it reports no player position (main menu).
    A player in a world defers arming, with one log line.
  - No fresh minimap heartbeat: arm only in the first 45 s of process age, the
    loader's startup. Later, wait for the minimap. Process age, not worker age, so an
    Unload/Load in a world gets no new window.
  - `TryArm` checks the gate and the stop event again right before the first write.
    Deferred attempts do not count towards the 120 s image timeout.

  Activate/Deactivate and Unload/Load only change flags: `g_state` (armed) survives
  in the pinned module, and nothing is re-written. The only code write in a world is
  the 1-byte prompt opcode (74 <-> EB, same instruction length). The `WriteCode`
  comment now says this.
- **Sticky pass fault (R2-3).** `InteractPass` sets `g_passLatchedOff` on a fault. The
  latch is never cleared. `UpdateRows` and the arming code never set `g_passEnabled`
  to 1 while it is set, and the wrapper checks it before the pass. So a fault between
  `CheckFaults` and `UpdateRows` can no longer be undone by the next store.
- **Player ring (R2-4).** `PlayerRing::kSlots` is 16. `Record` counts evictions. If
  the evicted player was seen less than `kRingFreshEvictMs` (10 s) ago, it latches
  `freshEvictTick`. While that is less than 10 min old, `IdentifyLocalPlayer`
  identifies nobody (mode host, reason 6, `ringOverflow`, one log line), so neither
  extensions nor the pass can act on a guest's offer or drop.
- **Worker lifetime (R2-5).**
  - `Load` pins `loot_mod.dll` before the worker starts. If the pin fails, no worker
    starts and all rows stay off.
  - The worker gets its stop event as its thread parameter.
  - `StopWorker` waits 5 s. On a timeout it frees nothing: the thread and event
    handles, the shared view and `g_state` stay, and the worker is marked leaked.
  - A later `Load` or `Activate` releases a leaked worker once it has exited, and
    only then starts a new one.
  - `TryArm` checks the stop event before the first code write.
- **Tests.**
  - `loot_core_test` (+29 checks): the 16-player ring, fresh versus stale eviction,
    the overflow window, the solo switch refusals and the 3 m match, the session
    forget, `PublishState`, `ArmGateFor`, the pass latch.
  - Also in `loot_core_test`: a wrapper run with a fake magnet. It offers 30 drops
    while hosting: 24 are extended with 24 position reads (30 before the fix), and the
    latched pass does not run.
  - `loot_menu_test` (+1): the two-thread publish stress test. It now links
    `src/loot/loot_settings.cpp`.
- **Offline results.** Release x64 v143: both DLLs and the four MSBuild tests have 0
  errors and 0 warnings, and so do all `cl /W4` builds. `loot_core_test` passes 7,760
  checks and `loot_menu_test` 172. `map_features_test` 95, `markers_test` 58,
  `renderer_test` 40, `tracking_test` 17, `rework_markers_test` 49,
  `rework_marks_test` 107, and `rework_fog_test` and `rework_layers_test` pass.
  `gpu_offscreen_test --gpu <adapter> --menu` (below-normal priority, with and without
  `--trial-memory`) passes. All 160 PNGs are byte-identical to the previous run.
- **Only in game.**
  - Arming from the main menu: the `armed` line before the first world, and the
    deferral line when the mod is loaded or reloaded in a world.
  - The 10 s session forget around world changes.
  - That the minimap reports no fresh player position in the main menu.

### 9.8 Fixes, third pass (2026-11-28)

Superseded by 9.9: the identity rules (process-wide identity, 3 m match as a proof,
unchecked first solo player) and the layout number (2, now 4). The code-write rules
below still apply.

Two problems of the second pass (9.7) were found and fixed.

- **Code writes during a loading screen (R2-2).** The gate of 9.7 treated "minimap
  heartbeat fresh, no fresh player position" as the main menu. An in-world loading
  screen (fast travel, respawn) looks the same: the present thread keeps publishing the
  heartbeat while the position goes stale, and the host's server keeps running the
  guests' magnet calls. So a deferred arming ran at the first loading screen, and with
  no position on a client layout the gate never closed. There are two changes:
  - **The write.** `LootPatch::ThreadFreeze` suspends every other thread of the game
    before the jump sites are written.
    - The thread list comes from `NtQuerySystemInformation(SystemProcessInformation)`
      into a `VirtualAlloc` buffer. It is read again after each round of suspensions
      until a round finds no new thread.
    - `GetThreadContext` waits until each suspension has taken effect and gives each
      thread's `Rip`.
    - If any `Rip` lies strictly inside a written range (entry +1..+8, A +1..+7,
      B +1..+8, N +1..+9, box +1..+3), every thread is resumed and the attempt is
      deferred, with one log line per 10 s. A thread at the first byte of a site runs
      the new jump. None of the overlapped instructions is a call, so no return
      address points into a site.
    - `WriteSitesFrozen` then writes the loose sites and the entry jump last, and the
      threads are resumed.
    - Between freeze and resume, only syscalls run: no heap, no CRT formatting, no
      logging, no loader lock. The pin and the code page (`PrepareInstall`) come
      before the freeze, and the error messages after it (`DescribeSiteFailure`). The
      worker runs at `THREAD_PRIORITY_TIME_CRITICAL` during the freeze.
    - After 120 attempts that are busy or fail (a thread cannot be opened, suspended
      or read, more than 2048 threads, or the list grows while frozen), all rows are
      disabled with one log line. A deferred attempt keeps the resolved plan, so the
      image is not scanned again and no line is logged twice.

    This makes the write safe wherever it happens: in a world, on a loading screen,
    in the 45 s startup window without a minimap, or with camera tracking that never
    yields a position. The `armed` line is followed by
    `[Loot] patch sites written with <n> other threads suspended`.
  - **The gate** (`LootSettings::ArmGateFor(minimapFresh, worldSeen, processAge)`).
    Arming now happens only before the first world of the process. The minimap
    latches `minimapWorldSeen = 1` (new shared field, written before the heartbeat)
    once it has published a player position. `loot_mod` also latches its own
    `worldSeen` from that field, a non-zero `localPosTick` and any fresh position.
    After that it never arms. The log says `arming deferred: a world was loaded in
    this game session ... restart the game`; leaving to the main menu is no longer
    enough. Without a fresh heartbeat the 45 s startup window still applies.
    `kLayout` is now 2, so a minimap and a loot mod built before this change do not
    use each other's block (fail closed: no menu, and arming only in the startup
    window).
- **Forgotten local player (R2-1).** The forget of 9.7 after 10 s without any magnet
  call also fired for the host alone on a loading or respawn screen of 10 s or more. A
  guest who joined then was taken as local, without a minimap, before the scale was
  proven, or 3–20 m from a fresh host position. The forget is removed
  (`ForgetLocalPlayer`, `kSessionGapMs`). The identified player is kept for the whole
  game session, so any other id in solo needs a 3 m match of a fresh minimap position.
  Without the minimap, or before its scale is proven, a host whose id changes between
  worlds keeps the rows paused (reason 6) until the game restarts. That is fail-closed.
  Whether ids change between worlds is an in-game question.
- **Not changed.** A guest within 3 m of a fresh host position, while the host's own
  magnet does not run, is still a positive match (rule of 9.7). The first solo
  identification of a process is still not blocked while the minimap's scale is
  unproven (O5).
- **Tests.**
  - `loot_core_test` has 7,784 checks (+24). A real `ThreadFreeze` runs on two
    machine-code threads:
    - one parked between two instructions of a 9-byte range is reported busy (its
      thread id and `Rip`), and everything is resumed;
    - one at a range's first byte is not busy;
    - a counting thread makes no progress while frozen and counts again after `Thaw`;
    - a thread started after the first list is suspended too, and exited threads are
      skipped;
    - `WriteCode` without a message works while frozen.

    Also new: `SiteRanges` (A 8, B 9, N 10, box 4, entry 9), `WriteSitesFrozen` on the
    stub rig (all five sites; a differing hook B leaves loose off and writes the entry;
    a differing entry arms nothing), the new `ArmGateFor` cases (world seen, loading
    screen) and the R2-1 cases (a new id alone after 60 s without magnet calls is
    refused without a minimap, with a minimap but no position, 10 m from a fresh
    position, and with an unproven scale; a 3 m match takes it).
  - `loot_menu_test` is unchanged at 172.
- **Offline results.** Release x64 v143: both DLLs and the four MSBuild tests have 0
  errors and 0 warnings (`/t:Rebuild`), and so do all `cl /W4` builds.
  - `loot_core_test` passes 7,784 checks, 7 runs without a failure.
  - `loot_menu_test` 172, `map_features_test` 95, `markers_test` 58, `renderer_test`
    40, `tracking_test` 17, `rework_markers_test` 49 and `rework_marks_test` 107.
    `rework_fog_test` and `rework_layers_test` pass.
  - `gpu_offscreen_test --gpu <adapter> --menu` (below-normal priority, with and without
    `--trial-memory`) passes. All 160 PNGs are byte-identical to the previous run.
- **Only in game.**
  - The freeze line after `armed` at startup and how long the freeze takes (a few
    milliseconds is expected).
  - That `minimapWorldSeen` stays 0 in the main menu before the first world. If the
    main menu reported a player position, arming would never happen. That is
    fail-closed and shows in the deferral line.
  - Whether the host's player id changes between worlds (see R2-1 above).

### 9.9 Mode, identity and editable switches (2026-11-29)

Since 9.10: the old counts `done` and `open` are replaced by separate results (5.2), and
bodies, plants and chests get at most one loot event.

**What happened.** An earlier version was used on a remote dedicated server and then in
a local world. Both showed "client", so no switch could be changed. The
log flapped between `client`, `solo` and `unknown`. No row has been confirmed to loot
in game.

**Causes.** RVAs are for build 26430625, read from the exe copy. The calls, the pause
and the log lines are from measured sessions.

1. **Mode.** `frame+0xA1` is the world role, not a remote flag (O4).
   - Rule 1 ("a client-world call in the last 3 s means client") was wrong in every
     local world, because the client's prediction runs there too. In a 90 s sample of a
     local world, both kinds of calls kept coming. All printed ages with no UI open
     were at most 31 ms.
   - Rule 2 ("no call for 10 s means client") was wrong in the offline pause, which
     stops both worlds. After a menu closed, the same sample had ages up to 3578 ms, so
     no timeout on missing calls is safe.
   - The wrapper also returned for an open UI before it read the role. An open menu
     therefore looked like a missing server, which probably caused most of the flapping
     on the remote server. 11 of its 122 `mode client` lines did not fit this, so real
     gaps are not ruled out.
2. **Locked switches.** The menu locked every unavailable row, and the worker dropped
   presses on them, even though only the saved choice would have changed.
3. **Local player.** `minimap_mod` read the list of entity ids at frame+0x7E0, the
   offset of client 1076226. On this build that is inside an unrelated pointer array
   (what its slot holds was not measured); the list is at 0x830. Its local-player filter could not be relied on, and the fallback is the first
   networked player. With guests, that can be a guest, whose position then passed the
   3 m match. The first analysis had not found this. `LocalPlayerData` is a world resource
   shared by every record, not a component of our own player.
4. **Position time.** The minimap published its cached position, up to 15 s old, with
   the time of publishing. An old position of the host could identify a guest.
5. **Rows 1 and 2.** The collect gate after hook B was closed for extended items beyond
   3.5 m (2.1.3).
6. **Row 4: not a cause.** The first version of this section suspected that the
   `Inventory` query misses the 88 chest templates that do not list an `Inventory`. It
   finds them: all 108 have 8 slots, so the game adds an `Inventory` to the chest itself
   (2.4).
7. **Clock.** A hook tick a few ms newer than the worker's clock counted as 49 days old,
   so a current player was skipped for one step. The same error let the 16-player
   overflow latch fail open for one step. `TickAge` fixes both.

**Changes.**

- **Mode and identity:** `loot_mode.h/.cpp` (`ModeMachine`, the thresholds in 2.5) and
  `IdentifyLocalPlayer`. The rules are in 2.5.
  - Server-world and client-world calls have separate counters and separate log ticks,
    also while a UI is open.
  - The worker steps a copy of the machine. If the world changes during the step, it
    drops the result and clears the identity.
- **Worlds:** `WorldTracker`, the (world, player id) pair in `g_localIdentity`, and
  `ResetWorldTables`. The role, tick and simulation offsets come from the bodies of
  helpers the magnet calls (0x9D13C0, 0x9C4DC0, 0x9B25F0). If the role check does not
  match, nothing is armed. If the tick or simulation offset does not match, worlds are
  not tracked, and an identity without a fresh sample is kept for 10 s at most.
- **Our own player:** `src/rework/local_player_layout.h` decodes the camera system's
  filter. The minimap publishes only verified samples, with their own time.
  `LootShared` gets `localPlayerId` in the old `reserved2`, and reason 7; `kLayout`
  became 3 (4 since the second pass below). If decoding fails, the minimap still draws its fallback position, but publishes no
  sample, and nobody is identified.
- **Collect gate:** hook B sends an extended item in range to 0x2F2026. Also new: the
  back-off (2.1.3).
- **Row 4:** an `InventorySetup` query. The second pass removed it.
- **Menu:** `ReasonAllowsEdit` is the only rule for locking a row, in both DLLs. Hints,
  the mode line and reason 7 are in 4.2.
- **Log:** mode, first-action, first-result and activity lines (5.2). They come from
  the worker; the hooks only count.

**Where the fix differs from the first analysis.**

- **No proof from the client's prediction (P1, P1b).** Nothing shows that the game
  predicts only our own player. With a predicted guest, P1 could pick the guest.
  `LocalPlayerData` names our own player directly.
- **No proof from a position alone (P2).** The old rule left a guest within 3 m of the
  host as a remaining risk. Both player ids are built by the same function, so this
  proof is not needed. The cost: if the ids ever differ, the mod identifies nobody. It
  fails closed, and the mode line shows both ids.
- **No identity without the minimap.** The earlier "first solo player" exception is
  gone.
- **After a server world,** client needs 10 s of client-only play and a quiet gap (or
  60 s without one), not 5 s. Until then, the menu may still say "Solo" for a few
  seconds on a remote server. Nothing can loot then, because there are no server-world
  calls.
- **Call time, not worker steps.** Each call adds the time since the previous call, up
  to 1 s. Otherwise isolated calls would take minutes to be recognised.
- **Result check:** it uses a time limit and drops everything after a gap, but does not
  check the distance.

**Remaining risks.**

- A new world that reuses the old one's address and whose first tick is at or above the
  old world's last one is not noticed. An old identity could then be kept in solo while
  there is no fresh sample. It only applies to a player with the same id, a fresh
  sample ends it, and all hosted worlds in the logs gave the host player 0 (id 1). The
  loose and pass caches expire by themselves (60 s and 10 s unseen).
- A server stall of 60 s with the client still predicting and no quiet gap shows
  `client`. With a quiet gap just before it, 10 s is enough. The next server-world call
  corrects it within about 50 ms.
- Bait is recognised by the template GUIDs of this build. A bait that a game update adds
  would count as a mined drop until `bait_templates.txt` is updated.
- The offset of the GUID pointer (`kEntityGuidOffset`, entity+28h) is compiled in. The plan
  (step 11c) compares it with the game's own getter (0x9BFE20, 32 bytes, unique in `.text`).
  If the getter is missing, not unique or reads another field, the loose-item feature and
  the pass are off and `hookBAfterGate` is 0. `TestLayoutDrift` changes each of the 32 bytes.

**Second pass (2026-11-29).** A second check of the code found five low-severity problems.
All are real and fixed. The examples in problem 4 probably do not occur in this build,
but the problem does: with bait.

1. **Back-off out of reach.** Hook A asked for every item in the box before its distance
   check. An item between the radius and the edge of the box used up its 5 tries without
   ever being in reach, and then waited up to 1 s. It also counted as `found` and used
   candidate slots. Hook A now passes its distance, and `ExtRangeA` returns 0 beyond the
   radius before any of that (2.1.2).
2. **Wrong hint when only a restart helps.** If the mod is not armed and a world has
   already been loaded, it can never arm in this game session. New reason 8 and hint (4.2). The
   rows can still be switched, and hard failures still come first. `kLayout` is 4.
3. **Row 4's `InventorySetup` query.** It rested on a wrong claim and weakened item
   safety. Removed, together with its latch, counter and log text. Chests come only from
   the `Inventory` query again (2.4).
4. **Items the player put down.** Never extended: items with their own `Inventory`,
   thrown taming bait and everything with an `Actor`. The last two
   are new findings. The `Inventory` rule does not cover bait or fish. From the code and
   the template data, row 2 alone would have collected thrown bait (not seen in game).
   The suggested examples, torches and generic stacks, probably do not occur (2.1), but
   the rule costs no real drops.
5. **Where the gate's argument comes from.** Checked by the plan (2.1.3). Every changed
   byte of the helper or of the call before the magnet now turns the loose items off.

`loot_core_test` covers:

- **Reach (problem 1):**
  - The real hook A stub passes its distance to a C++ function.
  - In a real-time run, an item waits at 8.5 m for more than 1 s with `found` still 0.
    At 7 m, the next extended call takes it, and `found` is 1.
  - Out of reach, 300 calls use no candidate slot and set no back-off. When hosting,
    30 items out of reach cause no position read.
  - It also covers NaN and a radius below the vanilla range.
- **Put down or alive (problem 4):** own `Inventory`, living things and bait are not
  taken at 6 m (auto-collect off and on) or at 1 m (off). All 12 bait GUIDs are checked.
  The same item without these marks is taken.
- **Chests (problem 3):** in 500 passes, a chest without an `Inventory` never gets an
  accept or a loot event, even if another query returns it. A chest that loses its
  `Inventory` after the accept gets no loot event. `InventorySetup` is never queried.
- **Gate argument (problem 5):** 108 single-byte changes and one call redirected to
  another function. After each one, the loose items are off and the rest stays on (the
  redirected call checks only the loose items).
- **Restart hint (problem 2):** it never hides a hard failure, and the rows can still be
  switched. `loot_menu_test` covers its label and width.

**Mutation check of both passes.** In a scratch copy, one rule was broken at a time: 23 rules from
this pass and the 27 rules from the first pass that still exist. The test caught all 50.
This does not cover `loot_mod.cpp` (the worker, which sets `needsRestart`), the menu or
`dllmain.cpp`. The rules in `loot_plan.cpp` and `local_player_layout.h` ran with the exe
copy, the others without it.

**Tests of the first pass.**

- `loot_core_test` had 8,138 checks (+354) and `loot_menu_test` 199 (+27).
  `tracking_test` has 23 (+6: stale, decoded and unknown entity lists).
- Mutation check in a scratch copy: 33 rules were broken one at a time, and the test
  caught 32. The exception was removing only the exit for client-world calls. The
  strict role check behind it still stopped them, so the hooks never ran. A new check
  now catches that change too, and one that removes both layers.
- Wrapper cost with an empty magnet: 12–51 ns per call, depending on the load on the
  test PC. The calls come at about 60 per second and world.
- Timing test of the gate (real time, at least 60 calls per second, 10 extensions per
  second): an item at 6 m is taken with the game option on and off. With the old return
  address it is never taken. This models the magnet; it is not an in-game run.

**Offline results.** Release x64 v143: both DLLs and the four MSBuild tests have 0
errors and 0 warnings (`/t:Rebuild`, from a long folder path), and so do all `cl /W4`
builds.

- `loot_core_test` (with the exe copy) passes 11,742 checks, `loot_menu_test` 202,
  `map_features_test` 95, `markers_test` 58, `renderer_test` 40, `tracking_test` 23,
  `rework_markers_test` 49 and `rework_marks_test` 107. `rework_fog_test` and
  `rework_layers_test` pass.
- The three rework tests that open the installed `enshrouded.exe` were run as scratch
  copies that read the exe copy instead.
- `gpu_offscreen_test --gpu <adapter> --menu` (below-normal priority, with and without
  `--trial-memory`) passes, and both runs give identical images. All 98 images were
  compared with the first 9.9 pass: 95 are byte-identical (47 minimap, 48 menu). The only
  new ones are the 3 `menu_restart_*` images.

**After the merge with `minimap-perf`:** `loot_core_test` 11,744 checks (two more cases for
the template GUID getter: not a function start, and found twice), `map_features_test` 106,
`renderer_test` 47 and `tracking_test` 26. `gpu_offscreen_test --menu` also writes the 2
`fog_rows` cases, so 100 images. The minimap no longer takes a player sample that is newer
than its clock for 49 days old (`TickAgeMs`). Before, that could hide the minimap for a
frame and close an open menu.

**Only in game** (checklist in 6.4).

- `local_player_filter=0x830`, and `proof=id` with a small `d`, in a local world and
  when hosting with a guest. The ids were proven equal in the exe code, not measured.
  If the ids differ, or the filter is `unknown`, nobody is identified.
- That the mode holds in the real game: pause, menus, map, long loading screens, the
  remote server, and switching in both directions. Nobody has measured client-world
  call timing on a remote server; the thresholds come from replays.
- That each row really loots: `first result`, and rising result counts (5.2). Rows 1 and 2
  beyond 3.5 m need the gate change.
- Put-down items and fish (6.4): that they really stay, and that mined drops still come in.
- Item safety (T3–T7). Nothing here is new proof of it. In T5 and T6, also find out
  whether an accepted offer opens a loot screen. That would pause the mod.
- That a world change is noticed (`world=` goes up by one) and never causes a conflict.
- Until 9.11, `ChestLockOk` didn't look at two fields of a chest's lock:
  `requiredPermission` (+0x14) and `enableWaterLock` (+0x19).
- Looting on a remote or dedicated server does not work in this build. It would need
  code on the server.

### 9.10 At most one loot event per target (2026-11-29)

**What happened.** This is from an earlier version in a local solo world. Plants, mined drops,
loose items and most corpses looked right. But 7 of the 87 loot events for corpses and 5
of the 6 for chests stayed "open", and the counts show that one tracked chest got two
accepts and two loot events. In game the chests were emptied, and nothing was seen twice.
The log names no targets, so it can't show what those events did. Two independent
analyses of the code found paths that could duplicate or lose items.
Rows 3 and 4 have been off since then. No duplicate or loss was seen in game.

**What the exe shows.** This was found in build 26430625. 9.11 compared the functions again.
They still do the same, and the RVAs below are already those of build 27054636.

1. **Own `Inventory`** (branch B of `immediate_loot_action`, 0x40974B): each stack is
   moved out of its live slot. Repeating the event only takes what is left. This applies
   to 92 of the 95 corpse containers, to bodies after their setup, and to all 108 chests.
2. **No `Inventory`** (branch A, 0x40940F): every event gives out the whole
   `DefaultInventory`, until the entity has been removed. This applies to two bones
   pickups, to bodies that aren't set up yet, and to **247 of the 249 wild plants**.
3. **The random roll** runs after an accept (0x40F3F0). It fills in the default items
   again for most containers, then adds the random loot. Looting before that, followed by
   a successful roll, gives the default items twice. If a body is removed first, its
   random loot is lost.
4. **`+0x2E` is `isDisabled`.** It can't show that a target was emptied (2.3, 2.4). Both
   the 7 "open" corpses and the 5 "open" chests fit emptied containers.
5. **Actor state 7 is `Dead`.** This was left open before. The names come from the exe's
   own enum table (0: `Grounded`, 7: `Dead`, 47: `Invisible`). The only code found that
   sets it directly is in the `death` system (0x279EBB). Of the 105 `TransformToLoot` events in the
   game data, 89 are in death sequences of listed creatures. The other 16 are in sequences
   named `*_Death`. (104 and 88 in build 26430625. Only the total of 105 was checked
   again.) So the check should not exclude an ordinary body. That still has to be
   confirmed in game (`dead=` in the log).
6. **Timing.** Our old waits used real time only, but the solo world stands still in a
   pause. After a pause, a wait of seconds could be over without a single game tick.
7. **Chests can move.** 86 of the 87 random chests have `AttachToSurface` with
   `detachAction` = 2 (`AddGravity`). When their support is gone, `attach_to_surface`
   calls 0x32A490. That function removes `StaticTransformDynamic` and adds `Gravity`,
   `Velocity`, `MovementCollider` and `LastTransform` (0x32A5BD, 0x32A65D). It is
   undone only after the chest has landed (0x333BF2-0x333CFF). With
   `checkMovementColliderState`, its speed along the surface must first be low enough
   (0x333B3A-0x333BEC). So a chest can fall and also slide. The 21 fixed chests and the
   other random one have no `AttachToSurface`, but `StaticTransform`.
8. **Ids of entities placed in the world.** They have bit 31 set. The code that creates
   them (0x9D915C) puts the id together from the part of the world (11 bits), **how often
   that part was loaded** (mod 4, bits 18 and 19) and an index (18 bits). The load count
   goes up each time the part starts to load (0x964A79), also if it is needed again while
   it is still being unloaded (0xA32412). So the "new" id after loading again differs only
   in these two bits, and is the same again after exactly 4 loads. A part is a square of
   256 m. It is loaded when one of its corners is less than 242 m from a player (or
   another point that the game loads around), and unloaded when all four are more than
   258 m away from all of them (0xA31DB0-0xA31F0A).
   The game itself uses `id & 0xFFF3FFFF` as the key of such an entity's
   saved state (0x9D91FB) and elsewhere (0x48A460, 0x4881D3, 0x28934E). 0xA33F50 ignores
   the same two bits when it asks if an entity is gone. Other ids have no such rule.
   Entities that are spawned without an id get the next number of a counter (0x98F113),
   and the game itself tells the two kinds apart by bit 31 (0x98F034, 0xA33F6C). An enemy
   that becomes loot itself (`transform_to_loot`) stays a creature. The code
   doesn't show which chests are placed in the world and which ones are spawned.
   - **The lookup says nothing about placed entities that aren't loaded.** It compares the
     whole id (0x9B8D10, 0x9BB4E0). 0xA33F50 only uses its table for other ids. For placed
     ones, it reads one bit from an array of their part (`+0x38`), by index. The code that
     creates them skips an index with this bit (0x9D87E5-0x9D87FE). The spawn function can
     set the bit itself (0x98F082-0x98F0B7). The check that decides this (0x9F4B50) wasn't
     decoded.
   - **Some corpse containers are placed.** That code gets their template from a GUID array
     (0x9D89AC-0x9D89D6, used at 0x9D91A1). A later check found all 17
     `LootContainer_Enemy_Corpse_*` templates that aren't marked as deprecated in such
     arrays, some of them next to random chests. The resource type of these arrays wasn't
     decoded.
9. **What an accept leaves behind.** Each accept stores its player and id (`+0x18`,
   `+0x24`) and raises `+0x28`. Offering the target again raises `+0x28` as well, but
   leaves `+0x18` and `+0x24` as they are (0x2A9270). The next accept, also the player's
   own with E, must have the new id. So if the game took our accept and `+0x18` and
   `+0x24` are still ours, nobody has accepted since. If it declined our accept, `+0x28`
   is still the id that we sent (0x2AA89E). Then the player's E can have that id, and it
   looks like our accept.

**Plants (S6): a second event could give the same items again.** 247 wild plants use
branch A. Their `DestroyOnLoot` is active with `despawnTime` 0, and the only other check
(`shouldDestroy`, +0x41) is in `loot_pickup_item`, not in branch A. So the items are
given for each event until the plant has been removed, a few ticks later. Normally that
was safe: one event per visit, and a visit only ended after 10 s unseen. But real time
counted. Take a pause of more than 10 s right after the event, then an accept in the
first pass after it, then another pause or lag spike of 500 ms: a second event could
still reach the plant. The other two plants (coffee tree and hazelnut) have their own
`Inventory`. The magnet isn't another source of events. It leaves out the 39 plants with
a pickup component because of `exclude` = 1, and so does the mod. It must stay that way (2.2.1).
The smallest fix:

- The plant goes into the record just before its loot event. It stays there until the
  game says that it is gone.
- The waits use the pass clock.

Everything else about plants is unchanged, and a declined accept is tried again on the
next visit as before. The only cost: a plant that did not fit into the bag isn't tried
again while it stays loaded. Loose items and mined drops don't use any of this.

**Changes.**

- **No bypass.** `kCorpseBypassAllowed`, `kFlagNoBypass`, the bypass phase and the
  `EmitLoot` parameter are gone. `+0x78` is cleared after the game has filled in its
  knowledge list, which ends right before this byte.
- **One loot event per body, plant and chest** (2.2.2, 2.3, 2.4). `Step` ends with it, and
  the record allows it only once. Both are independent of each other. An event that
  can't be sent ends the entity, too.
- **The record** (`HandledRecord`) is written before the first event. `Step` can't send
  anything the record doesn't allow. It is shared by all queries, and it outlives the
  10 s of the tracked table.
  - Bodies and looted plants: entity id and template. An entry is removed only when the
    game's lookup no longer finds the entity or finds another template there. An unclear
    answer keeps it. Then the tracked state of that entity goes too, but not the state of
    another template that already has its id. (With only the id, the new body lost its
    attempt between the accept and the loot event.)
  - **Corpse containers placed in the world** are the exception. This is new: the version before
    dropped their entries when they were unloaded and compared the whole id. After
    each reload, the same corpse could get another accept and loot event.
    - They are known by `id & 0xFFF3FFFF` and the template. So neither the load count nor
      another template under the key makes a difference. Each template has its own entry.
    - Their entries never go within a server world. If the lookup fails or finds another
      template, only the tracked state goes, as for other bodies.
    - If one was unloaded, its attempt is over. The record sees this when the load count
      differs, or when the lookup doesn't find it. Because the load count repeats after 4
      loads, every unfinished one is looked up in **every** pass. So a single pass while
      it isn't loaded is enough.
    - After 10 s of real time without a pass (a menu, a pause, rows 1, 3 and 4 off, or the
      mod deactivated), nobody has looked. So the next pass ends every unfinished one
      before it sends anything, even if it was never unloaded. The player can still open
      it. On foot and in the air, 4 loads without a pass take longer: the player must get
      out of range (about 200 m or more, even from the edge of the part), cross the 16 m
      between the two limits 6 times and come back. That is about 500 m. Other bodies go
      on after such a gap as before.
    - Entries of corpses that aren't loaded are skipped by the lookups until they are seen
      again (at most 64 entries per pass). So they hardly delay the other bodies: by one
      pass for each 64 of them, at most 64 passes with a full list.
    - Everything else keeps its rules: creatures, spawned corpses, plants and chests.
  - A body's entry also has the number of accepts (at most 3 over all visits), the last
    accepted id, and whether the attempt has ended. Only a body that was left before
    that goes on with the same attempt (2.3). In an intermediate version, such a body
    was never looted, although the first version would have tried again.
  - Chests are known by template and one of two things:
    - **Id.** An entity placed in the world is known by `id & 0xFFF3FFFF`, wherever it is
      and also while it isn't loaded. Other ids only count while the chest is loaded, then
      they are cleared, because another chest could get them.
    - **Place.** The same within 0.5 m per axis. For random (or unknown) chests with
      other ids, the height doesn't count: such a chest may have fallen with nobody
      looking. The fixed ones can't fall.
  - **Every place where a handled chest is seen** gets an entry, if it is more than 0.25 m
    from all known ones. The first one is where it was accepted. Places are never
    overwritten, changed or forgotten, so an id that another chest got can't replace them
    either. Where it was first in reach is kept as well, in case it moved before the
    accept. An unreadable place changes nothing. Each pass compares up to 4 chests in its
    box with the record, in turn. This includes finished ones, those outside the radius,
    and all of them when row 4 is off. The lookups of the record also read the places of
    chests that are loaded farther away. All this can only add a place or an id to a known
    chest. It never allows an event.
  - If a chest comes back under another id before the lookup shows that the old one is
    gone, both ids are kept: one more entry with the same place, which is used again
    later. Chests are never removed within a server world.
  - 4096 of each, 176 KB together. The body list only holds entities that still
    exist, and the placed corpses that were handled in this server world. In the test of a
    long session without placed corpses, there were never more than 2. The chest list
    has room for hours: 4096 entries. A chest needs one, plus one for each second id and
    each new place (about 4 for each metre that it slides). If it only falls, it needs
    none, unless it is placed in the world.
    When a list is full, new entities of that kind get no event. The log says so once.
    Nothing is evicted.
  - Only another server world (9.9) clears the records. Menus, row switches, pauses,
    deactivating and reloading the mod don't. They aren't saved: after a game restart
    or a world change, a chest can be accepted once more. If it has a lock by then, that
    doesn't roll it again.
- **The body rule and the roll check** (2.3, 2.4).
- **Pass clock** and game ticks (2.2.2): `kMaxPassStepMs` = 200 ms, `kMinPasses` = 3. A
  pass counts only if the game tick has changed since the last one (if the plan knows
  the tick, 9.9).
- **`RandomLootLock` query.** It uses the same box query (0x9E5000) and list handling
  as the other three, and only collects ids. The query tests the same component bits as
  `getComponent` (0x9E53C7 and 0x9C5C94). With more than 64 results, or a fault, nothing is
  known, and chests get no event in that pass. A fault also ends the events of that pass
  and turns off row 4 until the game restarts. It doesn't turn off rows 1 and 3. If the type
  were unknown, the query would fail at 0x9E50A4, right after it looked up the hash and
  before it touches anything else. The plan makes this very unlikely.
- **Menu pause.** The UI flag is checked again just before each event. It comes from the
  minimap: a cursor or the map. The exe only showed which loot screen is open in the
  client's UI state (ui+0x1CD8), not in anything the server record offers. So the mod
  doesn't depend on such a signal, and the gap stays (O9). After our accept, the mod leaves a
  target alone if the player's own E changes its offer.
- **Results and log** (5.2). A result compares the 8 slots just before the event with
  those in a later game tick. The worker formats the attempt lines; the game thread
  only fills a ring of 64. A result never reaches `Step` or the record.

**Checked by the plan** (9.11 has the new checks). These checks only turn off the row that
needs them. Rows 1 and 2 only need the pickup components (9.11), and rows 3 and 4 don't
depend on hooks A, B and N.

| Needed by | What is checked |
|---|---|
| Row 3 (`kFeatureBody`) | Offsets of both pickup components, `Actor`, `Inventory` and `InventorySetup` by slot name. Except for `Actor`, also against the magnet's own code (0x2F513B, 0x2F4B4B). For the pickup components, also everything in 9.11. |
| Row 3 | `InventorySetup`: name, hash, size 0x54, `isInitialized` at 0x53. |
| Row 3 | The roll's code at 0x40F651: first the lock check, then the state test with 7. Its call target becomes our `Dead` test. |
| Row 4 (`kFeatureRoll`) | The roll's code at 0x40FBD2: it adds the component with hash 0x53F8DF2D and then stores the new version. The type is in the roll system's access list, and its name, hash, size and field match. |
| Row 4, and only the placed corpse containers of row 3 (`Plan::sceneIds`) | How ids of entities placed in the world are made (0x9D915C), and the mask of their key, 0xFFF3FFFF (0x9D91FB). This doesn't depend on the other checks. |
| Rows 3 and 4 | `InteractionOfferRuntime`: size 0x38, `lastAcceptData` 0x18, `offerId` 0x28, `isOffered` 0x2D, `isDisabled` 0x2E. |
| Results only | `Inventory` (8 slots), `ItemStack` (12 bytes: id, count, instance) and `ItemData`. Otherwise the results stay `unknown`. |

The names, hashes, sizes and fields come from the exe's own type data: hash at +0x50,
size at +0x40, fields at +0x58. Two types with the same name and hash fail the check.
The shared block didn't change, so `kLayout` is still 4. There are no new menu texts: rows
3 and 4 use reason 2 if a check fails.

**Where this differs from the proposed fixes, and why it is at least as safe.**

- **Waiting instead of giving up before the first accept.** A body with no offer, or with
  a disabled one, isn't done at once. It waits for up to 30 s of passes. Nothing is
  sent, and no attempt is used. A fresh body without random loot can be disabled for a
  moment: `remove_interaction_on_empty_inventory` can run between the setup and
  `default_inventory`, and then offers the body again (0x2A9270). Giving up at once could
  skip an ordinary body. Chests that aren't ready are also left unused.
- **Pass clock for every wait**, the 30 s limit and the 10 s "unseen" included. The
  proposals only asked for a minimum number of passes. Without it, a pause could still end
  an ordinary body's wait. Like the proposed rule, it needs real time and passes. In
  addition, a pass counts only in a new game tick.
- **The `Dead` state** is an extra rule for bodies. It closes the gap that the corpse
  analysis left open ("actor state bit 7"): without it, the accept rolls no random loot.
- **The roll lock is not required for bodies,** only logged. Nobody has tested the query
  in game yet. In some bodies, `transform_to_loot` adds `RandomLootContainer` at runtime,
  so the template data doesn't show which bodies need a lock. A body whose version
  lookup fails never gets one. A requirement could switch off ordinary enemies, which
  already worked. The own `Inventory`, the finished setup, the `Dead` state,
  the confirmed accept, 3 more ticks and 500 ms cover the known ways to loot before the
  roll. What is left is an error inside the roll itself, which an E press in
  the unmodded game could also hit. The log shows for each body whether it had a lock,
  so a later build can decide with facts.
- **The lock query runs only when needed,** not in every pass before the `Inventory`
  query. It is the same pass and game tick, so the answer is the same. Most passes don't
  need it.
- **Its own latch.** The chest proposal wanted a fault in the lock query to stop the whole
  pass. But a new check should only turn off its own row. After a fault, this pass sends
  nothing more and starts no other query, the list is still released, and the lock query
  is never called again. If the
  shared query code is really broken, the next pass sees it in its own queries, and the
  existing latch turns everything off.
- **Place within 0.5 m instead of the exact position, and every place it is seen at.**
  86 chest templates have `AttachToSurface`, so a chest can come back slightly moved, or
  fall and slide. Two chests of the same kind that close would count as one; the second
  is left to the player. That also applies to spawned random chests of the same kind
  directly above each other (within 0.5 m), however far apart.
- **The same attempt can go on after 10 s unseen.** The corpse proposal wanted no second
  event for a body that was seen again. It still gets only one loot event. A body that was
  left in between gets that one event later, and no second accept if the first one is
  still ours. Otherwise a kill in passing would never be looted.
- **Placed corpse containers are never dropped within a world.** The corpse proposal wanted
  an entry to go when the lookup fails. For a placed one, that doesn't show that it is
  gone. So it gets no second attempt, even if the game fills it again after a reload.
  The player can still open it with E.
- **Plants and bodies share one record.** The corpse analysis didn't cover the plants.
- **An unknown screen state** doesn't block events, although the corpse proposal wanted that. If the
  minimap's data is too old, the worker still uses the cursor, as before (2.0). Its flag
  also pauses rows 1 and 2, which must not change here.
- **Results don't compare the position or the chest's link to itself.** World, id and
  template must match. Branch B uses the `Inventory` of the entity itself (0x400990), so
  the link doesn't matter.
- **"All empty" even if it was empty before.** That is literally true, and the attempt
  line shows the counts from before. `first result` ignores it.
- **`no event` lines** are extra. Without them, the log couldn't show why an ordinary body
  wasn't looted.

**What this doesn't cover** (9.11 adds E's other checks).

- The player's own E on the same plant within the same few ticks as our event. Two
  players in the unmodded game could do the same. For crops, see 2.2.3.
- Whether the box query really finds `RandomLootLock` in the running game. If it doesn't,
  random chests stay closed to the mod, and bodies show `random_loot_lock=no`.
- A failed random roll of a body (see above), and errors inside the game's own roll.
- The fixed chests come from the template data. If the game added a
  `RandomLootContainer` to one of them at runtime, the mod wouldn't notice.
- How the game saves and reloads chests, and everything after another server world or a
  game restart.
- A new server world that 9.9 doesn't detect. The records then still apply. So
  some targets may be skipped, but none gets an additional event.
- If the game gives an id of a chest that was just unloaded to another chest of the same
  kind, before our lookup sees that it is gone (about 64 passes with a full record),
  the new one counts as handled and is left to the player. Its place is kept as well.
- **A spawned chest (an id without bit 31) that slides more than 0.5 m to the side while
  nobody can see its new place, and then comes back there under another id.** It counts
  as another chest. That needs one of these:
  - It slides and is unloaded before a pass or a lookup reads its place. Near the player
    this takes a few passes (4 chests per pass), elsewhere up to about 64 passes if the
    list is full.
  - It slides while no pass runs: rows 1, 3 and 4 are all off, a menu is open or the mod
    is deactivated. If it is still loaded afterwards under the same id, its new place is
    kept.
  - It comes back under another id and slides before the mod has seen it at a known
    place.
  - It was first in reach after it had slid, and comes back at its old place.

  If the list is full, its new place doesn't fit either. But then no new chest gets an
  event, so this one doesn't either.
  A random chest still needs a lock before its loot event, and while it has one, it isn't
  rolled again. But if the game kept the items, the mod would take what the player left or
  put there. If it didn't keep them, the default items would come again. Chests placed
  in the world and chests that only fall don't have this gap. Neither does a chest that
  slides where the mod can see it. If it comes back within 0.25 m of any place where the
  mod saw it, or within 0.5 m of where it was accepted, it is recognised.
- **A placed corpse container that is unloaded and loaded exactly 4 (or 8, 12, ...) times
  between its accept and its loot event, in less than 10 s and without a single pass.**
  The distances above (**What the exe shows**, point 8) rule that out on foot and in the
  air. How long 4 round trips by fast travel or respawn take wasn't measured. Even then, it
  gets at most one loot event in the server world, and at most 3 accepts.
- **A placed corpse container with 10 s or more without a pass between its accept and its
  loot event** is left to the player, even if it was never unloaded. Normally, only
  about half a second lies between the two.
- If the body list is full, and nearly all of it is placed corpse containers that were
  accepted in this server world, no new body or plant gets an event until the world
  changes or the game is restarted. That needs about 4096 of them. The log says so once
  (5.2).
- If the plan can't confirm how the ids are made, the mod still uses bit 31 to tell which
  corpse containers to leave alone. If an update also changed this bit, it
  wouldn't notice, and such corpses would keep the rules for ordinary bodies.
- If the game puts a corpse container with another template under the same key, it counts
  as another body, and gets its own attempt.
- The rule for placed corpse containers doesn't apply to other bodies: placed creatures
  are enemies that the game may spawn again. One that is loaded again counts as a new
  one, as before. The same goes for plants.
- How the game really saves and reloads a partly looted placed corpse (items, lock, offer
  and id) hasn't been seen in game. The mod needs none of this to block a second loot
  event, only the id and the template.
- All of this relies on the game code. How the game really saves and reloads a fallen
  chest (new id, place, items and lock) hasn't been seen in game.
- The loot screen (O9).

**Cost on the game thread.**

- Finished entities are skipped once their distance is known. Before, every pass also
  read their offer (and a chest's locks).
- A waiting body costs 4 more component reads and one small call per pass. A waiting
  chest costs one more read.
- The `RandomLootLock` query runs at most once per pass, only around an event or
  while a ready chest is waiting. In the fake game, that is 8 passes for an ordinary
  chest, and 1 for a body.
- Up to 4 entity lookups and 64 entries of each list per pass keep the records up to
  date. 2 of the lookups also read a chest's place. 8 tracked slots are checked for expiry.
- Each pass also goes through the body list for unfinished placed corpses, and looks up
  each one. Normally, that is at most the few that were just accepted. The list normally
  has a few entries. After 10 s without a pass, the next one goes through it once more,
  without lookups. With 4096 placed corpses that aren't loaded, all record checks
  of a pass together took 2-3 µs in the logged runs.
- The record is searched for newly tracked entities, before an event, and for up to 4
  chests per pass plus the 2 that the lookups find. The search ends as soon as it has
  found both the id and the place. With a full list of 4096, a complete search took
  2-9 µs for a body and 10-32 µs for a chest in the logged runs (at below-normal priority,
  some with other programs running). Normally, both lists are far from full.
- The worst case is 30 unhandled chests nearby, and 4096 entries of the same kind in the
  list. A whole test pass took 40-92 µs, so with 10 passes per second less than 1 ms
  per second. With 200 entries it took 3-10 µs. Without a handled chest, no place is
  read for this.
- A whole test pass with 30 handled bodies, including the fake game functions, took
  2-8 µs in the same runs. With 10 passes per second, that is less than 0.1 ms per
  second. These are test numbers, without the game's own queries. In game, `pass=` in the
  timing line (5.3) shows the real cost.
- The records (176 KB), the tracked table (about 26 KB), the results and the ring are
  static memory. Nothing here uses the heap or writes the log on the game thread.
- When arming, the plan reads one more system, the type data and the code that makes the
  ids. This runs on the worker thread, not on the game thread.

**How long it takes** (fake game, 60 ticks per second, `corpse_delay_s` 1.0): an
ordinary body is accepted about 1.0-1.1 s after the mod first sees it, and its loot event
is handled after about 1.5-1.6 s. A chest takes about 0.2-0.3 s and 0.7-0.8 s. A slow
setup adds its own time, and a low frame rate, a pause or a menu also makes it longer.

**Tests.** `tests/README.md` lists what `loot_core_test` covers. It includes the tests
that the analyses asked for. Two points:

- The UI tests cover a menu that is open, and one that opens after the wrapper's check,
  before the accept and before the loot event. They can't show that the UI flag covers
  the loot screen (O9). There is no test for an unknown screen state (see above).
- The tests also model the situations behind the logged counts. One body without an
  offer, two that are removed and two that are emptied and stay now give
  `found=5 accepts=4 sent=4`, with 4 results. Three chests with a lost check give
  `found=3 accepts=3 sent=3`, with one attempt each. The long session (3,000 bodies,
  1,500 chests, reused ids, pauses and menus) gives exactly one loot event per target and
  every item exactly once.

**Mutation check.** In scratch copies, 271 rules of this change were broken one at a
time: 235 without the exe copy, and the 36 in `loot_plan.cpp` with it. The test catches all
of them. One fault, an endless loop in the lookups, is caught only by the time limit of
the run. Faults that were missed at first got their own checks. Not covered:

- `TestCollectGate`. It was left out on purpose, so a chance failure can't look like a
  caught fault.
- The worker (`loot_mod.cpp`), which has no tests.
- The generator. It was checked separately: six changed lists (a fixed chest as random, a
  random one as fixed, a missing or repeated row, the old five columns, and a wrong name)
  all stop it without an output, and an unchanged list gives the same file.

**Tests that can fail by chance.** `TestCollectGate` (9.9) and `TestThreadFreeze` (9.8)
use real time. If Windows doesn't let the test run for a while, `TestCollectGate` makes
too few calls. Or two extended calls follow each other directly, and then the model with
the old return address can take an item. In 77 runs at below-normal priority without the
exe copy, 3 failed in one of these two tests and nowhere else. The full runs with the exe
copy passed. If only these two tests fail, run the test again.

**Random runs** (scratch code, not in the repo). A program gives the fake game random
events: pauses, menus, row switches, the player's own E, another player, events that
can't be sent, full bags, unloading and loading, ids that are used again, and chests that
fall or slide at any time, seen or not. In 3,600 such games with 39,093 accepts and 33,076
loot events, no rule was broken. If spawned chests can also slide under an id the record
doesn't know, 200 games have 5 such cases. They are the gap listed above.

For placed corpse containers, they are also unloaded and loaded again at any time: with
each load count, kept or reset, after 10 s or more without a pass, with another template
under their key, and with placed enemies that come back. In 1,000 such games with 9,959
accepts and 8,397 loot events, no rule was broken. Without the 10 s rule, the same seeds
broke a rule 5 times.

**Offline results.** Release x64 v143, rebuilt from a long folder path: both DLLs and the four
MSBuild tests have 0 errors and 0 warnings. The `cl /W4` builds have no warnings either.

- `loot_core_test` passes 49,444 checks with the exe copy and 48,626 without it, both
  with `TestCollectGate`. `loot_menu_test` 202, `map_features_test` 106, `markers_test`
  58, `renderer_test` 47, `tracking_test` 26, `rework_markers_test` 49 and
  `rework_marks_test` 107. `rework_fog_test` and `rework_layers_test` pass. The three
  rework tests that read the installed exe ran as scratch copies that read the exe copy.
- Generating `loot_tables.h` again gives exactly the same bytes as the file in the repo.
- `gpu_offscreen_test` was not run, because no menu, drawing or shader code changed.

**Only in game** (checklist in 6.4).

- Ordinary enemies: one `attempt` line for each body, with `end=loot_sent`, `loots=1` and
  `dead=1`. If `no event` lines appear for ordinary enemies instead, their flags show
  which check failed.
- `random_loot_lock=yes` for a random chest and for most bodies with random loot: the
  lock query works in game. For fixed chests, it should be `no`.
- `all_empty` with the right counts: the slots are read correctly. Compare them with the
  items in game.
- Pauses, coming back after more than 10 s, menus, fast travel and a full inventory.
- A chest that falls after it was looted, and a body that is left right after its accept
  (6.4). The `id=` values show which chests are placed in the world.
- The real cost of the pass (5.3).

### 9.11 Port to build 27054636 (2026-12-01)

**One build only.** This version supports Steam build 27054636 (`enshrouded.exe` 35,723,336
bytes, SHA256 `9dc2f50d...`). On 26430625 (35,476,040 bytes, SHA256 `5d9ef2f1...`), the
entry pattern matches nothing. Nothing is resolved or written, and every row is off. Both
exes are part of the tests. There is no second set of anchors, no pattern
that fits both builds, and no fallback to the old name `PickupItem`.

Steam has already replaced the old build. The shared block (`kLayout` 4), the settings
and their defaults, the 13 helpers, the 8 sites and the tables (1,327 rows,
`loot_tables.h` unchanged) are the same as in 9.10. Saved switches load as before.

All of this comes from the two exes and the game data. **Nothing has been run in game on
the new build.**

**What moved.** Everything is found by pattern, name or type. These are only for reading
logs and checking a later update:

| | 26430625 | 27054636 |
|---|---|---|
| Magnet / its call / system function | 2F1830 / 2DE4CE / 2DCCA0 | 2F4960 / 2E146E / 2DFC40 |
| Sites: entry, box, A, B, N | 2F1830, 2F1888, 2F1D7B, 2F2010, 2F205E | 2F4960, 2F49C3, 2F4F1B, 2F52B8, 2F52E2 |
| Sites: prompt, list, release | 2BB92B, 2F1A33, 2F253D | 2BE71B, 2F4B4B, 2F57C1 |
| Skip / behind the gate / take / pull | 2F2436 / 2F2026 / 2F2068 / 2F210F | 2F56BA / 2F52CE / 2F52EC / 2F5393 |
| `hasComponent` / rights function / pickup resolver | 9C7A20 / 3B8410 / (none) | 9CE180 / 3BD4E0 / 3BB9B0 |
| Record: grid, list in the frame | +3F8, rbp+240 | +408, rbp+2A0 |
| Record: pickup components | `PickupItem` +4B8 | `RuntimePickupItem` +468, `DynamicRuntimePickupItem` +4D0 |
| Record: `Inventory`, `InventorySetup`, `Actor` | +4F8, +508, +4D0 | +510, +520, +4E8 |
| Record: accept queue, loot queue | +538, +550 | +550, +568 |
| Minimap filter (`local_player_filter`) | 830 | 838 |

The record still starts its resources at +3B8, and `BasicPlayerInfos` is still at +3C8.

**New anchors, and what they protect.**

- **The zero register.** In the magnet, xmm10 and xmm11 have swapped roles. Now xmm11 is 0
  and xmm10 is 2^-32. The old stub A would have started each distance at 2^-32 instead
  of 0, which is too small for normal tests to notice. The plan checks `xorps xmm11`,
  and stub A copies the first 12 checked bytes of the site instead of its own instructions. The
  tests put a large value in xmm10.
- **The record register.** Between the start of the magnet and its list code, rbx holds
  `BasicPlayerInfos`. The list pattern starts with the instruction that loads the record
  again, and the plan compares its stack slot with the one in the prologue. Otherwise
  all offsets after it could belong to another object. The same pattern now has
  `Inventory` and `InventorySetup`, so their own one is gone.
- **`hasComponent` by its whole body.** Before, it came only from the code after hook A. So
  if that code had changed, plants and rows 3 and 4 would have gone off too. Now only
  rows 1 and 2 lose their loose items. Section 9.10 wasn't quite right there.
- **canTake** must be exactly where the gate ends. The pattern also matches elsewhere in
  the exe. So the plan doesn't search for it, and hook B can't skip anything but the 13
  bytes of the gate. Whenever the loose items are off, the address behind the gate
  (`hookBAfterGate`) is 0.
- **New anchors must be unique in the magnet's search window, and belong to the magnet
  function** (.pdata root). This covers the pickup data, the rights call, `BasicPlayerInfos`,
  the rights test and the code for `Inventory`.
- **The lock layout.** The fields that `ChestLockOk` reads are now checked against the exe's
  types: `InteractionLock` (0x100: `requiredItem` 10, `requiredPermission` 14,
  `enableWaterLock` 19, `enableToggleLock` 3C, `enableBuffLock` 64, `enableDaytimeLock`
  A0) and `DynamicInteractionLock` (2: `itemUsed` 1). The check and the runtime share
  the constants. Before, these offsets were simply written into the code.

**Pickup data.** `PickupItem` still exists as a type, but no template or system uses it any
more. Two components replace it. Both are 8 bytes with `PickupItemData` (item id, level,
rarity, amount):

- `RuntimePickupItem` is static: it comes from the template.
- `DynamicRuntimePickupItem` belongs to the entity. If it is missing, the magnet skips
  the item. If its id is 0, the magnet uses the static one. Not everything that creates
  it was traced, and the rules don't depend on that.

The plan follows the magnet's code (0x2F513B) to the resolver (0x3BB9B0). Its whole body must
match, and it must call `getComponent` for one accessor and `staticComponent`
for the other. That shows which offset is which. Both must also match the slot names, and the
three types must have the known layout.

- **Rows 1 and 2:** the check must lie between hooks A and B, so it runs for extended
  items, too.
- **Row 3:** a body with **either** component gets no event (2.3). Only `hasComponent` is
  used. It tests the same bit for both kinds, so the two can't be mixed up.
  - `staticComponent` can also return null if the component is there, and `getComponent` if
    the world doesn't know the type. With those two, a fish could pass.
  - The item id doesn't matter.

**Order of the magnet's checks** (new build): `exclude` (0x2F4D61), near a build zone
(0x2F4DAE), distance and **hook A** (0x2F4F1B), `AreaLoot` (0x2F4F42; with it, the game
skips the sight test), sight (0x2F511D), pickup data (0x2F513B), EditWorld (0x2F51A2),
EditBase or not in a base (0x2F51AA-0x2F523D), **hook B** (0x2F52B8), gate (0x2F52C1),
canTake (0x2F52D5), **hook N** (0x2F52E2). The two rights checks are new in this
build. No hook skips any of them: the mod only skips the 13 bytes of the gate. The mod
also adds no way around sight for loose items. Plants and corpses still need no sight.

**Missing accessors.** The record holds one accessor for each component type (a pointer to
its index). If it is null, the game's functions return null, as if only this entity had no
such component. So "no `Actor`" or "no lock" could be wrong. From now on, a missing accessor
blocks exactly the action that needs it, and the log names it once (5.2):

| Accessor | Without it |
|---|---|
| `Inventory`, `Actor`, `AreaLootOverride`, `Velocity`, `AreaLoot`, `CurrentTransform` | No loose items are extended in this call. The classifier checks this as well. |
| Both pickup components, `Actor` | No body is ready. A body without an `Actor` is only allowed if the world knows the type. |
| `InteractionLock`, `DynamicInteractionLock` | No chest is ready. |

Where the game sets these accessors, and whether they can be null in a running world, wasn't
traced.

**Rights: a gap that 9.10 and earlier versions also had.** `keen::PlayerPermissions` (the
same in both builds): AccessInventories = 2, EditBase = 4, EditWorld = 8. E follows rules that
the mod's own events skip. They are in both builds:

1. **What E can target** (0x2A81F0). Outside build zones, a player without EditWorld can't
   target anything with `DestroyOnLoot`, or with a lock that requires 8 (0x2A857D-0x2A85D6).
   In a build zone, the same goes for EditBase and 4 (0x2A8630-0x2A868E). One template
   is an exception there. Without AccessInventories, it depends on the lock and the interaction
   (0x2A84EB-0x2A856C). The game's test for the zone wasn't traced.
2. **What E does** (0x2C8120). The player must have all rights that the lock requires
   (0x2C83A5-0x2C83E1), otherwise the game uses the lock's failed-attempt sequence. If
   it has none, it stays with the normal one. So this check alone may not stop the looting.

| Rows in our tables | What E's rules apply to |
|---|---|
| 95 corpse containers | all 95 have `DestroyOnLoot` |
| 274 plants (249 wild, 25 crops) | 272 have `DestroyOnLoot`. The other two have neither it nor a lock. |
| 857 or 850 creatures | 11 fish have `DestroyOnLoot`. Bodies can also get it when they turn into loot. |
| 108 chests | 87 have a lock that requires 0x0C (EditBase and EditWorld), 21 have none |

`interaction_attempt` (0x2AA6F0) and `immediate_loot_action` (0x4090E0) don't check these
rights. Without the new rule, a player without them could get items that their own E refuses.

**The mod's rule.** Wild plants, bodies and chests get events only if the rights of the
local player are known and include **all three** (0x0E). Which one E needs depends on the
build zone, and the magnet's system can't read that. So this can leave something to the
player, but as far as these rights go, it never allows more than E does.

- **Reading.** `ReadRights` calls the game's own function (0x3BD4E0) with the player id of
  this call and the record's `BasicPlayerInfos`. Nothing is kept from one pass to the next. The
  plan checks the magnet's call (0x2F4B1C) and what it passes, plus the whole function. It
  must be unique and a function start. If that fails, the pass is off.
- **Unknown is never "all".** That covers a missing function or offset, player 0, a null
  pointer, and a fault. A fault has its own latch: no more reading until the game is
  restarted, so no plant, body or chest gets an event. Loose items go on.
- **Where it is checked.** Once per pass, before the first query. `ProcessEntity` tests it
  after the record and the place are up to date, and before the entity is looked at. So an
  entity without rights uses no attempt. Queries, `Sweep`, the places of chests, `EndPlaced`
  and the pass clock go on.
- **Waiting.** The passes in a row start again. Before the first accept, the waits start
  again as well: a body doesn't lose its 30 s while the rights are missing. After an
  accept, the time limits go on. If the rights are missing when the loot event is due,
  there is none. The record stays, so it never allows a second one.
- **Rows 1 and 2, loose items.** The game checks both rights for every item. If EditWorld is
  known to be missing, the mod doesn't extend the call. The game would refuse every item, so
  this only saves sight tests. Unknown rights or a missing EditBase change nothing.
- **The magnet's own rights test** (0x2F5184) is also checked. It is reported
  (`rightsTest`), and since 9.13 quick retries and exact reasons in the log need it. No hook skips it. Turning off rows 1 and 2 because it moved wouldn't
  make them safer.
- **Chests** also need known rights that include the lock's `requiredPermission`,
  whatever it is.

**Where the rights come from.** This was traced in the exe, not measured in game. It is the
answer to the question whether the rule blocks a normal solo player or host by accident.

1. `BasicPlayerInfos` is registered in exactly two places: for the server world (0x4A3B87,
   created by 0xE72EB0) and for the game client's world (0x3AC28E, created by 0x8530B0).
2. The server's rights byte (+9D) is written in 0x4A8090. Its only caller is the server
   update 0xE7F480. Each time, it runs right before the simulation advances (0xE7FAD5, then
   0xE7FB07). It first sets the byte to 0 (0x4A8495). Then it looks up the session's
   group in a table and writes that group's mask (0x4A84C8). Invalid sessions keep 0
   (0x4A83DC). So the byte is complete before every simulation step.
3. The table comes from the start parameters. When the client starts a solo world or
   hosts one, 0x85A670 always puts {group 0x302AF18F, mask 0x3F} first (0x85AD93, 0x85AD9A)
   and the same group into the session settings (0x85AD9E). The server only adds 0x20 to
   each mask (0xE6EC40).
4. The local player gets this group in a local session (0xA7BB38). In a platform
   lobby, only the lobby's owner gets it (0xA84D35-0xA84DA2). It is then
   published with the session (0xA8711F) and read in step 2 (0x4A84A5).

**So a solo player and the host have 0x3F in normal worlds, and the rule shouldn't block
them.** There is one exception: **adventures** ("[play] Load Adventure"; start flag at
0x85B441, then server+18AA). There, the server keeps only `mask & 0xC1` (0xE6EC4E). Everybody
then has 0x01. The mod sends nothing to plants, bodies and chests and doesn't
extend loose items. The log shows this (`rights=0x01 ... BLOCKED`). E's own checks ask for
these rights as well.

**Not proven:**

- whether every way to host uses one of these two kinds of session
- whether something else changes the host's group while the game runs. 0xA71960 changes
  groups on request. The rule then follows the new value, as E does.
- that the role byte in the job frame (+A1) is copied from the world's type
- anything in the running game

**What else E checks.** The mod doesn't copy these checks. That isn't new, except for the
third one:

- **The line to the target, and knowledge locks** (question 10).
- **Daytime and water locks in their current state.** The mod leaves such chests
  alone, whatever the state.
- **`IsReadyForGameplay` (50) and no `Teleport`,** new in this build (question 9). The
  static analysis showed that the magnet is only called in state 50. That wasn't checked
  a second time. Nothing
  proves that `Teleport` is absent.

No risk for items was proven with today's behaviour, so this port adds no rule for any of
them.

**What stays off if it can't be proven.**

| Not proven | Off |
|---|---|
| Entry or role | All rows |
| Box constant, ranges, hook N, query or its hash: another mod or an unknown change (conflict) | All rows, nothing is written |
| Other loose-item anchors, gate, pickup data | Loose items in rows 1 and 2 |
| List, GUID getter, events, rights function | Wild plants, rows 3 and 4. For the GUID getter, also the loose items. |
| List pattern itself (no offset can be found by name) | Loose items, wild plants, rows 3 and 4 |
| `hasComponent` | Loose items, wild plants, rows 3 and 4 |
| Pickup data, `InventorySetup`, `Actor`, offer or the test for `Dead` | Row 3 |
| Lock layout, offer, `RandomLootLock` or placed ids | Row 4. Without placed ids, row 3 also leaves placed corpses alone. |
| Accessor missing in the running world | Only what needs it (above) |
| The player's rights unknown or incomplete | Events for plants, bodies and chests. The records stay up to date. |
| The magnet's own rights test | No row. `rightsTest=unknown`; since 9.13 no quick retries and no exact reasons in the log. |

**What is the same.** The functions behind the rules of 9.10 were compared between the two
builds: immediate loot, inventory transfer, accept, offers, the random roll, inventory
setup, transform to loot, removal after looting, ids of placed entities, and falling and
sliding chests. None of the differences affect the rules. The comparison covered
instructions, constants and the order of calls, but not every function below them,
virtual calls or data tables. So the rules, their limits and the gaps in 9.10 still hold.

**Partial stacks (question 7).** Section 2.6 used to say that the rest of a loose stack stays
on the ground. That was wrong. canTake accepts an item if any part of it fits. Then
`loot_pickup_item` (0x400FD0) refuses it only if **nothing** fits (0x4012B3). Otherwise, it
puts in what fits (0x4012C3) and marks the whole item for removal (0x4012DC). Nothing
there keeps the rest. So a nearly full inventory can lose part of a stack, as in
the unmodded game. Rows 1 and 2 reach further and can do this more often. The port doesn't
change it.

**Game data.** All 1,327 rows and 12 baits still exist under the same names. The unchanged
generator gives the same `loot_tables.h` (SHA256 with LF line endings `86b2eb2b...`).

- There are 532 pickup templates. The 41 pick plants (39 wild plants, 2 crops) have
  `RuntimePickupItem` and `exclude` = 1.
  - 29 of them have both a pickup item and a real `DefaultInventory`. Two handlers can
    react to one loot event, as with E. So the `exclude` check and the limit of one event per
    plant must stay. The tables don't say which 29 these are. So the fake game gives all
    39 wild ones both handlers.
- 88 chests have `InventorySetupOverwrite`. Section 2.4 used to say 93.
- 13 farm and production outputs with `exclude` = 0 are still extended (question 6). The port
  left out the seven new enemies (question 5; they are in 9.12). The four heavies and
  everything else new stay with the player.

**Open questions.**

1. **Rights of the solo player and host:** answered from the exe (above), still to be seen in
   game.
2. **The rule for placed corpses** (9.10) hasn't had a full separate check. The id code that it
   relies on is the same, and the check for this port found no bug in it.
3. **Which entities get `DynamicRuntimePickupItem`?** Ordinary bodies should have neither
   component. Only the game can show that (`pickup_item=` in the attempt line).
4. **The world's own data** (placed corpses, chests and changed values) wasn't read.
5. **The seven new enemies** came in a separate commit (9.12).
6. **The 13 farm and production outputs** stay as they are.
7. **Partial stacks** stay as they are (above).
8. **A data-only update** (the same exe with new game data) isn't noticed by the plan. So
   the data must be checked again before each release.
9. **`IsReadyForGameplay` and `Teleport`,** 10. **line to the target and knowledge locks:**
   see "What else E checks".

**Tests.** `loot_core_test` needs both exes for a release, and checks their SHA256
(`tests/README.md`). It used to leave out every foreign edit if AutolootCoop's dumps
were missing. Those dumps only fit the old exe. They are now only used there, and
nothing else depends on them.

- **Plan on the new exe:** all 7 features, 8 sites, 13 helpers, slots, placed ids, the
  rights function and the rights test. No conflict. **On the old exe:** nothing, also with
  AutolootCoop's live bytes. The new patches aren't written over the old exe's bytes either.
- **The old tests and code on the new exe:** 611 failures, and the plan resolves nothing.

**Offline results.** Release x64 v143: both DLLs and the four MSBuild tests have 0 errors
and 0 warnings (`/t:Rebuild`, from a long folder path), and so does the `cl /W4` build of
`loot_core_test`.

- `loot_core_test` passes 55,230 checks with both exes: 1,003 drift images and 19 with
  another mod's patches. Without the exes it passes 50,089. It fails if the new exe is
  missing, if the two are swapped, or if both are missing.
- `loot_menu_test` passes 202 checks, `map_features_test` 106, `markers_test` 58,
  `renderer_test` 47, `tracking_test` 26, and `rework_layers_test` passes.
- `rework_fog_test`, `rework_markers_test` (49 checks) and `rework_marks_test` (107) ran as
  scratch copies that read an exe copy. They pass with the old exe. With the new one, each
  has 2 failures, all in its checks of the exe file, because the minimap isn't ported on
  this branch. `gpu_offscreen_test` wasn't run: nothing that draws has changed.
- **Planted faults: all 397 are caught,** 84 of them in `loot_plan.cpp`. 271 are from 9.10
  (16 with updated code, and some of those now test the new pickup check instead), and 126 are
  new. One is only caught by the time limit, as before (an endless loop). At first, 10 of
  the new ones weren't noticed. Six showed gaps in the tests (passes in a row without
  rights, and code moved to another place in the magnet or behind its end), so tests were
  added. The other four had no effect alone, because a second check says the same. They
  now have 2 or 3 edits. `TestCollectGate` was left out of the fault runs, as before.
  Without the golden bytes, the register tests also notice a stub A that uses xmm10 or
  `movss`.
- **Random games,** now with changing rights, accessors, locks and pickup components: 2,000
  games, 18,293 accepts, 14,965 loot events, **0 broken rules**. The rights were missing in
  27% of the ticks. Another 1,000 games also let chests slide unseen. Their 12 second
  accepts or loot events all come from the gap described in 9.10. Three planted faults
  (rights, pickup component, lock rights) were noticed.

**Cost** (median of 3 runs each at idle priority while a game was running, with fake game
functions):

| | 9.10 | 9.11 |
|---|---|---|
| Wrapper per call: server / menu open / client | 24 / 18 / 10 ns | 23 / 23 / 10 ns |
| Extended call (10 per second) without items / with 24 new items | 2.3 / 8.4 µs | 2.7 / 9.0 µs |
| Pass with 30 handled bodies | 1.8 µs | 1.9 µs |
| Pass with 30 chests, 4096 / 200 in the record | 44.7 / 3.3 µs | 43.7 / 3.7 µs |
| Record checks in a pass, full of placed corpses | 1.8 µs | 1.8 µs |

Each pass and each extended call reads the rights once. Nothing else is called for the whole
pass. A body needs at most two more `hasComponent` calls, and a chest one.

**Only in game** (6.4 has the order).

- The `armed` line before the first world, with `rights=ok rightsTest=ok`, and
  `local_player_filter=0x838`. The filter line needs the ported minimap.
- The rights line: 0x3F in solo and when hosting, 0x01 in an adventure, and no line
  about a missing accessor.
- That each row loots as expected, with `pickup_known=1 pickup_item=0` for ordinary
  bodies, and that fish, bait and put-down items stay. For pick plants, compare the items
  from both handlers with E. Also check a full bag, partial stacks with items that can be
  replaced, and the host's rights with guests.
- Everything that 9.9 and 9.10 list as "only in game". Those points haven't been checked
  on this build either.

### 9.12 Seven new enemies (2026-12-01)

Build 27054636 (game data 1313305) added 16 creatures that match the name rule of the
850 listed ones. Seven of them are ordinary enemies and are now in the tables. They
have their own list, `tools/lootdata/extra_creatures.tsv`, because they aren't from AutolootCoop:

| GUID (memory order) | Template |
|---|---|
| cd704634dcc4014ca649f72ad30fd3f9 | `Enemy_Scavenger_ColdHeights_Melee_Bully` |
| 98fec0be43bbfe429a019098a2cb2d7c | `Enemy_Scavenger_ColdHeights_Melee_Bully_Night_Patrol_Guard` |
| 005d56abb86dee468f94fc7713492722 | `Enemy_Scavenger_Coldheights_Melee_Weakling_Shielded` |
| c1bf24b5655c314e8402fb99f22880e7 | `Enemy_Scavenger_Coldheights_Melee_Weakling_Shielded_Night_Patrol_Guard` |
| 628fe0bf2e79b04aba08f761fb6cb7b4 | `Enemy_Scavenger_Melee_Bully_Night_Patrol_Guard` |
| ac9651ff77de0c498ccd46d8eda22031 | `Enemy_Scavenger_Melee_Weakling_NIght_Patrol_Guard` (the game writes `NIght`) |
| 0b2c8e6f42efdb4491160c32eef85d61 | `Enemy_Scavenger_Melee_Weakling_Shielded_Night_Patrol_Guard` |

- **Why these seven.** Each has the same `RandomLoot` bytes as 42 listed creatures. Compared
  with the closest listed one, it has the same components, except that two of them don't have
  `ToolDamageMod`. None has `InteractionLock`, `AnimalSaved`, a pickup component,
  `InteractionPause`, `Inventory` or `DestroyOnLoot`. Each death sequence turns the enemy
  into loot, and a listed creature already uses it. **No body has been seen in game.** Every
  rule for bodies (2.3) still applies.
- **The tables** now have 1,334 rows (857 creatures). SHA256 of `loot_tables.h` with LF line
  endings: `e34b0876e946a1280b843871e6fec604e04729c3f9f45bb5d6da086c4da174f6`. Only these 7 rows,
  two counts and a comment are different from the port.
- **Left to the player,** and listed by GUID in `rebuild_lootdata.py` (`REVIEWED_OUT`): the four
  heavies, the harpoon, the scarecrow turret, the base turret, the drone and the piglet. The
  piglet's placement helper and feeder, the DLC container and
  `Lootpickup_Scatter_VFX_Bait` (`exclude` = 1) also stay out.
- **Name patterns never add anything.** They only show which creatures still need a decision:
  any other new one is a problem, and a person must add it to one of the two lists.

**Data check** (`tools/rebuild_lootdata.py`). It is a developer tool and not part of the build.
Run it after every game update, before the generator (`tests/README.md`). It notices
updates that only change data (question 8 in 9.11) if somebody runs it. It
rebuilds four of the lists from the game data and compares them. It also checks every row of
`alc_tables.tsv` and `extra_creatures.tsv`. Three checks go beyond the original
proposal:

- A row with the wrong number of columns is listed as a problem. Before, it stopped
  the tool with a Python error.
- The lock of a listed chest must not require anything outside 0x0E, the rights that the pass
  needs. Its size must be 0x100.
- No listed plant or body (except pets) may have an `InteractionLock`. The pass only
  looks at the locks of chests. If no template has this component any more, that is also a
  problem. So if it gets another name, these two checks don't silently stop working.

Result: version `1313305|^/game38/branches/release_1.0|2026-12-01T08:26:27.186760Z`, 12,454
templates, 2,170 sequences, 4 identical lists and 0 problems. Of the 108 chests, 87 have a lock
that requires 0x0C, and 21 have none. The only other locks in the tables are those of 11 pets
(0x02).

**Wrong input:** all 44 cases end with exit code 1 and the expected message, 13 in the
generator and 31 in the data check. Of 32 faults planted in the two tools, 31 are caught by these
cases. The other one uses a wrong offset for the rights. It fails on the unchanged data.
`read_kfc_chunks.js` was only tested with a small made-up pack. The check used chunks that had
been extracted earlier.

**Tests.** With the old table, the new table test fails 8 times. With the new one,
`loot_core_test` passes 55,289 checks with both exes, and 50,148 without them. The fake game
also loots the seven new enemies like all others: one accept and one loot event for each.

### 9.13 Loose items that stay: the log, and quick retries (2026-12-01)

**Why.** Lockpicks and potions on tables weren't collected with row 1 on. The old log only had
totals, so it couldn't show why. It wasn't the `exclude` rule: the lockpick and potion
templates that were checked have `exclude` = 0. **The real cause isn't proven.** This
version logs how far each extended item gets (step A). After a confirmed sight refusal, it
also tries an item again sooner when the player comes closer (step B).

Neither step changes a check of the game, the set of items that can be collected, or the one
event through hook N. **There is no part C:** no way around the sight test, no new code
site, setting, menu row or list of items. `kLayout`, the settings, the 8 sites, the 13 helpers
and the tables are unchanged.

**How far an item gets.** `StubData` (still 0x20 bytes) has a new field `stage` at +0x14:

| Stage | Set by | Meaning |
|---|---|---|
| 0 | hook A, when it extends the item | Hook B wasn't reached. |
| 1 | stub B, after its thread check and its id check | Hook B was reached. |
| 2 | `LootNearDecision`, after its thread, id and range checks, also if the 1500 ms filter then skips the item | Hook N was reached. |

- **Stub B** has one more instruction: `mov dword [rip+stage], 1`, 10 bytes. It is now 0x72 of
  its 0x80 bytes. The `mov` changes no register and no flag. The `comiss` that decides the
  jump comes after it. So the stage is also set if that compare then skips the item.
  Stubs A (0xC5) and N (0xB6), the sites and the jump targets are the same.
- **What stage 0 can mean.** In the new exe, an extended item can only stop for these
  reasons between hook A and hook B, in this order: sight (0x2F512B, 0x2F5135; not with
  `AreaLoot`), pickup data (0x2F516B), EditWorld (0x2F51A4), EditBase in a base (0x2F523D).
  Its distance can't stop it at hook B, because hook A has already compared it with the
  same range.
- **What stage 1 can mean.** Only `canTake` (0x2C5040) can refuse it, because hook B skips the
  gate. **But that doesn't prove that nothing fits.** `canTake` also refuses:
  - an item id of 0 (0x2C504F), or an amount of 0 (0x2C5128: "what is left" is
    never less than 0)
  - any error from adding the item (0x2C511A). For example, the game doesn't know the item
    (0x417659), or our inventory is missing or not set up (0x417688, 0x417692). The other
    errors (such as 0x4176F8) weren't followed.

  If at least one fits, `canTake` accepts the item. So hook N doesn't mean that the whole
  stack fits.

**One result per try.** `LooseTry` holds a try: an item that was extended in one magnet
call. It only has values, no pointers: id, slot in the cache, class, distance, our position,
rights, GUID, item data, and whether the item has `AreaLoot`.

- **Start.** `LootExtRangeA` reads them when it extends the item. Then it sets `stage` = 0, the
  scratch id and, last, the scratch range.
- **End.** The next `LootExtRangeA` call in the same extended call ends the try first,
  whatever happens to its own item. The wrapper ends the last one after the magnet. Then
  the scratch slot and the stage are cleared, and only after that the active flag and
  the thread. So an item that isn't extended never finds the slot of the item before it.
- **Cache entry.** It is found again by slot **and** id. If it was evicted, the result still counts,
  but no entry changes.
- **Only the owner thread** does this, only in an extended call. A call that isn't extended,
  another thread or a hook with another id can't end or change a try.
- **Dropped without a result** in a new world, in `ResetHookState`, and if the magnet itself
  faults and something further up handles it (`RunExtendedCall`). In that last case, the hooks
  are vanilla again. The owner flag stays taken, so the mod leaves everything to the
  game until a restart.

**Which data the game uses.** `ReadItem` follows the game's resolver (0x3BB9B0):

| Case | `data=` |
|---|---|
| One of the accessors (`RuntimePickupItem`, `DynamicRuntimePickupItem`, `AreaLoot`) is missing, or the template has no data | `unreadable` |
| The item has no live component (`getComponent`) | `missing`; the game skips it |
| The live item id isn't 0: all 8 bytes come from there | `live` |
| It is 0: all 8 bytes come from `staticComponent` | `template` |

The static accessor never goes to `getComponent`, and the live one never to `staticComponent`.
All of it is in its own `__try`. A fault turns off only these reads (`g_itemReadOff`) until
the game is restarted. Then no result says more than "unknown", and there are no quick
retries. Items are still extended and collected. The other fault latches aren't touched.

**Results** (`OutcomeOf`). They never say more than what is proven:

| Stage | What is known | Result | In the item line |
|---|---|---|---|
| 0 | `data=missing` | No pickup data. The sight test comes first in the game, so it may have been blocked, too. | `no_pickup_data` |
| 0 | `rightsTest` proven, data read, rights include 8 and 4, no `AreaLoot` | Sight blocked | `sight_blocked` |
| 0 | `rightsTest` proven, data read, rights include 8 but not 4 | Sight, or base rights | `sight_or_base_rights` |
| 0 | anything else: unproven test, unknown rights or data, `AreaLoot` (the game skips the sight test then) | Unknown | `stopped_before_hook_b_unknown` |
| 1 | data read, id and amount aren't 0 | The inventory code refused it. Usually nothing fits, but see above. | `inventory_refused` |
| 1 | data read, id 0 | No item id | `no_item_id` |
| 1 | data unreadable or missing, or amount 0 | `canTake` refused it, reason unknown | `can_take_refused_unknown` |
| 2 | | Hook N reached. Takes (an event was let through) and repeats (skipped by the 1500 ms filter) are counted apart. | `hook_n_reached` |
| other | can't happen | Unknown | `stopped_before_hook_b_unknown` |

`sight_blocked` assumes that the code between the hooks is still the code that the plan checked
when it armed. If another mod changes hook B's site later, stage 0 would no longer be
reliable. The mod only watches for `AutolootCoop.dll`.

**Log.** Hooks never write lines. They add to counters and a ring with 16 places. Like the
attempt ring, it has one writer and one reader, and each line is published by one atomic
store. Only the worker writes to the log (5.2):

- **Totals:** one line at most every 30 s, only if a count has changed, and one when the mod
  stops.
- **Item lines:** just before that line, at most 16 each time and 200 per game session. Each
  item gets at most one line per world and result. An item only gets one if it was:
  - refused **within 3.5 m, with the same result twice in a row**. Otherwise, everything
    that is briefly out of sight while walking past would fill the log, or
  - given a second loot event. The first one was at least 1500 ms before that, and the
    item is still there.

  Lines over the limits are counted as `skipped`, `repeated` or `lost`.

**How to read it for lockpicks and potions on a table.** Away from every building zone, with
row 1 on and room in the inventory, stand within 2 m for at least 3 s. Wait 30 s for the
totals. Then look for the item line. `player=` is where you stood, `guid=` is the template,
and `item=` is the item.

| What the log shows | What it means |
|---|---|
| `loose item sight_blocked` | The game's sight test refused it, at least twice in a row and within 3.5 m. Its ray ends near the item, and the edge of a table or a shelf may be in the way. The mod doesn't change that. |
| `sight_or_base_rights` | The same, but the player has no EditBase. It may also be refused near the base. |
| `no_pickup_data` | The item has no live pickup component yet. The game skips it. |
| `inventory_refused` | Sight, data and rights were fine. Make room and wait. If the line also comes with lots of room, it isn't just a full inventory. Compare with E. |
| `no_item_id` or `can_take_refused_unknown` | The item has no usable id or amount, or the mod couldn't read them. |
| `stopped_before_hook_b_unknown` | Not clear. `rights=`, `data=`, `area_loot=` and `rightsTest=` (in the armed line) show what is missing. |
| `hook_n_reached`, `events=2` or more | All checks passed, and the mod let a loot event through at least twice, but the item is still there. So something after hook N refuses it. |
| No item line, but `hook_n_reached` and `takes` rise in the totals, and the item disappears | It works. |
| No item line, and the totals don't change | **No try was counted**, and the totals can't say why. The game itself skips an item before hook A if it has `exclude` != 0, is near a build zone and has no override, or isn't in the query. The mod doesn't extend it if its row is off, it was put down by a player, has `Actor` or is bait, is beyond the radius, over the limit of 24 or, when hosting, nearer to another player. With `debug_logging`, `cls` and `capped` (5.3) give a hint. Also check the rights line and the mode. |
| `calls not extended: rights=..` rises | No EditWorld, for example in an adventure. The game would refuse every item, so there are no tries. |

Only the totals cover items farther than 3.5 m away. A line doesn't prove the cause for every
item, and **none of this has been seen in game**.

**Quick retries (step B).** As before, an item that was tried 5 times without reaching hook N
is tried only once per second (2.1.3). Now, it gets quick retries when the player comes closer:

- **Two bands:** one starts at 3.5 m, the other at 2.0 m. Each is entered once per approach.
  Only a distance above 4.0 m starts a new approach. Values exactly on the limits belong to
  the band (4.0 m doesn't start a new approach). NaN neither enters nor resets a band.
  The band is updated for every item in the cache that hook A sees, before
  `MayExtend`, also if the item isn't extended.
- **At most 5 fast tries per band.** The tries left from the first 5 count, too. If 2 of those
  were used, there are 2 quick retries in the new band. A try that has waited 1 s
  doesn't use one up. Entering the second band replaces what is left from the first. Going
  beyond 4.0 m ends them.
- **Only after a confirmed sight block** (`ConfirmedSightBlock`): `sight_blocked`, and the item
  id and amount aren't 0. It must be the item's last result and at most 1500 ms old, both when
  the band is entered and before each quick retry. **Any other result ends the quick retries
  of that band for good.** So there are none after `canTake` refused the item, which could
  send `InventoryFull` more often. The state is part of the cache entry, so an expired or
  evicted entry, a reused id or a new world starts from zero.
- **The old limits stay:** 10 extended calls per second, 24 items per call, the radius, the rule
  for drops when hosting, and the 1500 ms filter. Every quick retry goes through sight,
  pickup data, rights, `canTake` and hook N. `quick_retries` in the totals counts exactly
  these additional tries.

**More sight tests.** Only a blocked item gets more, at most 10 per approach. In the model,
an item that stays blocked has 14 sight tests in the first 10 s. After one approach, it has 21.
Jumping between 4.1, 3.5 and 2.0 m uses as many retries as possible: 91. That is faster than
anybody can move. With 24 items, this means 336 -> 504 in 10 s after one approach, and at most
336 -> 2,184. **The highest possible number of extensions stays 240 per second** (24 items, 10
calls). That limit was there before. The nearest items come first, so 24 or more of these
can keep farther ones waiting for a moment.

**Choices made in the implementation.**

1. **`inventory_refused` doesn't say that nothing fits,** because that isn't proven (above).
   With an amount of 0, the result is "unknown" instead, and there are no quick retries.
2. **Own counter instead of setting `missed` to 0.** Otherwise, the other tries would go on at
   10 Hz after a result like `inventory_refused`. The old back-off stays as it was.
3. **A flag instead of the number of refusals (`sightBlocks`).** Only part C would have
   needed the number.
4. **When an item gets a line** wasn't defined. These rules are meant to show items near
   the player that stay behind.
5. **`RunExtendedCall`** cleans up after a fault in the magnet. Before, the extended state
   could have stayed if something had handled the fault.
6. **Calls not extended** because of rights or accessors moved from the debug line to the
   totals. They now cover the whole game session.

**Offline results** (build 27054636). `loot_mod.vcxproj` (Release x64 v143, `/t:Rebuild`) and
the `cl /W4` build of `loot_core_test` have 0 errors and 0 warnings. Nothing of the minimap
changed.

- `loot_core_test` passes 57,955 checks with both exes (+2,666) and 52,814 without them. It
  still fails if the exes are swapped or missing.
- The model above prints the sight tests of one blocked item in 10 s: one approach 14 -> 21,
  most possible 14 -> 91.
- **Random games:** the same 1,000 seeds as in 9.11 give exactly the same result (18,293
  accepts, 14,965 loot events, 0 broken rules). Steps A and B don't change the passes.
- **Planted faults:** all 134 new ones are caught, one at a time in scratch copies with a time
  limit. At first, 2 weren't (a GUID kept after a fault, and a slot past the end of the cache),
  so tests were added. The 34 older faults in the code that this step changed (the wrapper,
  the rights, the accessor and rights checks of loose items, stubs A and B) are still caught.
- The wrapper costs 23 ns per server call, 21 with a menu open and 12 on a client (one run at
  idle priority, with fake game functions).

**Only in game:** everything in this section. In particular, whether the lockpicks and potions
on tables are `sight_blocked` at all, and whether the quick retries collect them.

### 9.14 Merge with the minimap port (2026-12-02)

`minimap-port` (the minimap for build 27054636, `docs/minimap-build-27054636.md`)
is merged into `loot-menu`. Git merged it without a conflict, and no code was changed for
the merge. The two sides share only `tests/README.md`. The camera values in `loot_core_test`
(`player_camera_transform` 0x2BA6C0, entity list 0x838) are the same as in
`tools/common/exe_builds.h`. Both DLLs must still come from the same commit (1.4).

Offline results of the merged tree (Release x64 v143, from a long folder path):

- `minimap_mod.vcxproj`, `loot_mod.vcxproj` and the four MSBuild tests: 0 errors, 0 warnings.
- `loot_core_test` 57,955 checks with both exes, 52,814 without them.
- With both exe copies (27054636 and 26430625): `rework_fog_test` and `rework_layers_test`
  pass, `rework_markers_test` 175 checks, `rework_marks_test` 147. The exe failures of 9.11
  ("the minimap isn't ported on this branch") are gone.
- `loot_menu_test` 202, `map_features_test` 109, `markers_test` 58, `renderer_test` 76,
  `tracking_test` 26, `layer_test` 5 of 5, `verify_mapdata.js` 14.
- The GPU tests weren't run for the merge. The layer only gained a `static_assert`.

**Build 27063612** (the hotfix of 2026-12-02) isn't covered by this commit. Nothing here was
tested on it. 9.15 covers it.

### 9.15 Hotfix 27063612 (2026-12-02)

Steam build 27063612 (`enshrouded.exe` 35,728,456 bytes, SHA256 `20f1d447...`, game data
1314962) replaced 27054636 on 2026-12-02. **No product code changed for it.** Both DLLs
resolve the same plan on it as on 27054636, and they are still built from one commit (1.4).

**What the hotfix moved.** Code changed only from 0x816700 to 0xE66FC0 (start-up, menus,
saves, platform options). The code after that moved by +0xAE0, `.rdata` starts 0x1000 later
and `.data` moved by 0x2000. Everything below 0x816700 is where it was: the magnet, the HUD,
E, the roll, the pickup resolver, the rights function, and the code for chests and corpses.
Only their calls into the moved helpers have other rel32 bytes. The helpers moved by -0x90,
and the plan finds them by pattern as before:

| Value | 27054636 | 27063612 |
|---|---:|---:|
| query, lookup, getComponent | 0x9E5000, 0x9B8D10, 0x9C5C80 | 0x9E4F70, 0x9B8C80, 0x9C5BF0 |
| player id, time | 0x9C6120, 0x9CB500 | 0x9C6090, 0x9CB470 |
| queue handle, queue storage, event alloc | 0x9C9EA0, 0x9CBAB0, 0x967BB0 | 0x9C9E10, 0x9CBA20, 0x967B20 |
| isRemote, static, hasComponent | 0x9D7B30, 0x9C63E0, 0x9CE180 | 0x9D7AA0, 0x9C6350, 0x9CE0F0 |
| template GUID getter, placed ids | 0x9C6560, 0x9D915C | 0x9C64D0, 0x9D90CC |
| descriptor, box constant (7.0), query hash | 0x1E584B0, 0x1405BCC, 0x155A838 | 0x1E59C00, 0x1406BCC, 0x155B838 |

The box disp32 is now `05 22 11 01` (was `05 12 11 01`). The plan reads its target from the
code, so nothing depends on the bytes. Every site, branch target, gate, frame offset and record
offset is the same (2F4960, 2E146E, 2F49C3, 2F4F1B, 2F52B8, 2F52E2, 2BE71B, ...), and so are
the type data of the eleven types the plan reads: sizes, hashes, field names and offsets. The
stubs A, B and N assembled from the plans of both builds are byte for byte the golden ones.

**Decision 1, per build** (all offline, `loot_core_test`):

- 27063612: `ok=0x7F`, 8 of 8 sites, 13 of 13 helpers, no conflict, slots, placed ids and the
  rights test ok. The 19 conflict images and the 1,003 drift images each turn off exactly
  what they should.
- 27054636: the same plan and the same tests, with its own addresses. Nothing is turned off.
- 26430625: nothing resolves, nothing is assembled or written, also with AutolootCoop's live
  bytes. The patches of 27063612 are not written over it either.

**Decision 2 on 27063612.** The rights function (0x3BD4E0) and the magnet's rights call are
unchanged. The code that gives the rights moved, with the same bytes, but not by the -0x90 of
the helpers: the function 0x85A670 is now at 0x85A630 (-0x40), and the first group of every
hosted game `{302AF18F, 3F}` is at 0x85AD53 (was 0x85AD93). The `|= 20h` is at 0xE6F720 (was
0xE6EC40) and the adventure mask `&= C1h` at 0xE6F72E (was 0xE6EC4E), +0xAE0 like all code
above 0xE66FC0. The other addresses of 9.11 from 0x816700 up were not looked up again on
27063612. So a solo player or
host still gets 0x3F in a normal world and 0x01 in an adventure, as in 9.11. Unknown or
missing rights still never count as full rights. Nothing in the hotfix blocks rows 3 and 4
by accident. This is only proven in the files, not in game.

**Game data.** Only one resource changed (a `LocaTagCollectionResource`, localisation).
`tools/rebuild_lootdata.py` now expects the game data version 1314962; with the chunks of
27063612 it ends with `problems: 0` and the same counts. `gen_loot_tables.py` gives a
byte-identical `loot_tables.h` (1,334 entries). The map data is unchanged too
(`docs/minimap-build-27054636.md` 9).

**Test changes.** `loot_core_test` keeps both supported builds as data (`kBuilds`): the
release exe 27063612, and 27054636 with `--prev`. Each gets the plan, conflict and drift
tests. The type-data section now fails instead of crashing when an address is wrong.

**Expected lines on 27063612:**

```
[Loot] status | build=27063612 exe=35728456 | mode=solo | ... | sites=8/8 helpers=13/13 | ...
[Loot] armed | magnet=0x2F4960 call=0x2E146E | stubs=0x... data=0x... | loose=ok pass=ok lock=ok prompt=ok body=ok roll=ok slots=ok placed=ok rights=ok rightsTest=ok
[Loot] world evidence | role=frame+0xA1 | world changes=detected (tick +0x6C, sim +0x30)
[Minimap] named camera lookup | function=0x2ba6c0 | prologue=ok | iter_init=0x9ce250 | iter_next=0x9c8e30 | local_player_filter=0x838 | tracking=enabled
```

**Offline results** (2026-12-02, idle priority, one at a time):

- `loot_core_test` with all three exes, from the repository root: 63,102 checks, 0 failures
  (732 s). Without exes 52,814. Without `--prev`: 1 failure, as it should. With the two
  supported exes swapped: 2 failures, as it should. (9.16 makes a run without exes fail
  unless `--no-exe` is given.)
- `minimap_mod.vcxproj`, `loot_mod.vcxproj` and the four MSBuild tests: 0 warnings, 0 errors.
- The minimap tests and the GPU tests: `docs/minimap-build-27054636.md` 9.
- Planted faults in `loot_plan.cpp`, against the plan tests on 27063612: all 24 tried were
  caught (the types, the ids of placed entities, the query hash, `hasComponent`, the
  resolver and the rights function). Fault 211 ("the first place that makes ids is
  enough") had the RVA of 27054636 written into it and so missed on the other build; with
  "take the first match" instead it is caught. The other 60 plan faults weren't run again:
  no product code changed.

Everything in 6.4 is still open, now on 27063612.

### 9.16 Release tests that can't pass by skipping (2026-12-02)

A check of 9.15 found test runs that passed although parts of them never ran, and docs that
didn't match the code. **No product code changed** (only a comment in `loot_plan.h`).

**Tests.** Each of these is now a failure instead of a skip:

- `loot_core_test` without any exe path. Only `--no-exe` (and no path) runs it without
  them, as before, and it still says that this is not enough for a release.
- `tools\lootdata\chest_components.tsv` not found. The test looks in the current folder
  and then two folders above the test exe (`build\tests\..\..`), so a run from
  another folder no longer drops the chest checks (one run had 52,703 checks
  instead of 52,814, and an earlier release run 62,991 instead of 63,102).
- With the old exe: fewer than the ten `rva_*.bin` of AutolootCoop in the `--alc` folder.
  The docs said that the run reports this; it didn't.
- `rework_fog_test`, `rework_markers_test` and `rework_marks_test` without a copy of every
  build in `tools\common\exe_builds.h` (also without any copy). Only `--no-exe` alone runs
  them without copies, and it prints that this is not enough for a release.
- Their runtime checks without a `.pdata` entry for the fake iterator, and in
  `rework_marks_test` a waypoint or altar gate site that isn't found (the changed-gate
  checks were skipped then).
- `rework_layers_test` without the shipped shroud and height files.

**Docs.** `docs/loot-install.md` said that on any build but 27063612 and 27054636 the mod
changes nothing. That is only true for 26430625: the mod goes by patterns and type checks,
not by the build number, so after a game update the `[Loot] armed` and `[Loot] status`
lines must be checked. The RVA note at the top and 9.15 now say that from 0x816700 up the
addresses of 9.11 are for 27054636 only (the rights code moved by -0x40 and +0xAE0, not by
the -0x90 of the helpers; checked byte for byte in both exe copies). `README.md` and
`README-INSTALL.txt` name the builds and point to `docs/loot-install.md`.
`docs/pergament-install.md` no longer lists `minimap_layer.dll` as a file that must be
copied: it is unchanged since an earlier release, like `docs/loot-install.md` says.

**Results** (idle priority, one at a time; no hangs, nothing failed now and then):

- `loot_core_test` with all three exes: 63,105 checks, 0 failures (705 s; 3 more than
  in 9.15, the new checks). `--no-exe` 52,816, also from another folder. Without any path: 3
  failures. From a folder where the `.tsv` can't be found: 1 failure.
- With all three exe copies: `rework_markers_test` 234, `rework_marks_test` 177,
  `rework_fog_test` passes. Without the copy of 27063612, or without any copy: 1 failure
  each. `--no-exe`: 59 and 101 checks, the fog test passes.
- `rework_layers_test`, `loot_menu_test` 202, `map_features_test` 109, `markers_test` 58,
  `renderer_test` 76, `tracking_test` 26, `layer_test` 5 and `verify_mapdata.js` 14 pass.
  `minimap_mod.vcxproj`, `loot_mod.vcxproj` and the four test projects: 0 warnings.
- Planted faults in scratch copies of the tests: a missing `.pdata` entry (three places), a
  waypoint gate site that isn't found, and missing map files are each caught.
  With the old exe and an empty `--alc` folder, the plan test fails, and so does
  `--no-exe` from a folder where the `.tsv` can't be found.
- The 13 chest and lock faults of the loot core (129, 130, 142, 143, 151, 174, 177, 178,
  197, 198, 377, 378, 379) were run again with the changed test (the fault runner now
  passes `--no-exe`): all 13 caught. The other faults weren't run again: no product code
  changed, and the test changes only add failures.

### 9.17 Update 27093864 (2026-12-03)

Steam build 27093864 (`enshrouded.exe` 35,725,896 bytes, SHA256 `12360f80...`, PE time
0x6B10442D, game data 1317040) replaced 27063612 on 2026-12-03. **No product code changed
for it.** Both DLLs resolve the full plan on it, and they are still built from one commit
(1.4). The comment at the top of `src/loot/loot_plan.h` still names 27063612 as the target;
it was left alone, because this port changes no product file.

**What the update moved.** 72,608 of 72,639 functions were matched with those of 27063612:
31,410 are byte for byte the same, 39,708 differ only in rel32 and rip-relative bytes, and
1,490 have other changes (none of them is a function the plan reads; the ones near it, such
as the system function and the HUD, differ only in jump tables and `.rdata` constants). The
code from 0x1EA730 to 0x84C1B0 moved by +0x130, so every site, branch target, gate, the
pickup resolver and the rights function are 0x130 higher. The helpers above it moved by
other amounts (+0x100 to +0x340), and `.rdata` and `.data` start 0x1000 lower. The plan
finds all of it by pattern as before:

| Value | 27063612 | 27093864 |
|---|---:|---:|
| system, magnet, magnet call | 0x2DFC40, 0x2F4960, 0x2E146E | 0x2DFD70, 0x2F4A90, 0x2E159E |
| HUD, prompt site | 0x2BB1F0, 0x2BE71B | 0x2BB320, 0x2BE84B |
| hooks A, B, N | 0x2F4F1B, 0x2F52B8, 0x2F52E2 | 0x2F504B, 0x2F53E8, 0x2F5412 |
| skip, A continue, B continue, after the gate | 0x2F56BA, 0x2F4F31, 0x2F52C1, 0x2F52CE | 0x2F57EA, 0x2F5061, 0x2F53F1, 0x2F53FE |
| take, pull, gate helper | 0x2F52EC, 0x2F5393, 0x2C2540 | 0x2F541C, 0x2F54C3, 0x2C2670 |
| pickup resolver, rights function | 0x3BB9B0, 0x3BD4E0 | 0x3BBAE0, 0x3BD610 |
| query, lookup, getComponent | 0x9E4F70, 0x9B8C80, 0x9C5BF0 | 0x9E52B0, 0x9B8FC0, 0x9C5F30 |
| player id, time | 0x9C6090, 0x9CB470 | 0x9C63D0, 0x9CB7B0 |
| queue handle, queue storage, event alloc | 0x9C9E10, 0x9CBA20, 0x967B20 | 0x9CA150, 0x9CBD60, 0x967C20 |
| isRemote, static, hasComponent | 0x9D7AA0, 0x9C6350, 0x9CE0F0 | 0x9D7DE0, 0x9C6690, 0x9CE430 |
| template GUID getter, placed ids | 0x9C64D0, 0x9D90CC | 0x9C6810, 0x9D940C |
| descriptor, box constant (7.0), query hash | 0x1E59C00, 0x1406BCC, 0x155B838 | 0x1E58C00, 0x1405BCC, 0x155A838 |

The box disp32 is now `D5 10 11 01`. Every record offset, frame offset (role 0xA1, tick
0x6C, sim 0x30), gate slot (0x5C8) and list layout is the same, and so are the type data of
all 12,719 reflected types (the twelve the tests read included), only 0x1000 lower. The
stubs A, B and N assembled from the plan of 27093864, with the exe placed 0x130 lower, are
byte for byte the golden ones (sizes 0xC5, 0x72, 0xB6).

**Decision 1, per build** (all offline, `loot_core_test`):

- 27093864: `ok=0x7F`, 8 of 8 sites, 13 of 13 helpers, no conflict, slots, placed ids and the
  rights test ok. The conflict and drift images each turn off exactly what they should.
- 27063612 and 27054636: the same plan and the same tests as in 9.15. Nothing is turned off.
- 26430625: nothing resolves, nothing is assembled or written, also with AutolootCoop's live
  bytes. The patches of 27093864 are not written over it either.

**Decision 2 on 27093864.** The rights function (0x3BD610) and the magnet's rights call are
the same code, 0x130 higher. The code that gives the rights has the same bytes: the function
at 0x85A630 is now at 0x85A730 and the first group of every hosted game `{302AF18F, 3F}` at
0x85AE53 (both +0x100). The `|= 20h` is at 0xE6FDB0 and the adventure mask `&= C1h` at
0xE6FDBE (both +0x690). So a solo player or host still gets 0x3F in a normal world and 0x01
in an adventure. Unknown or missing rights still never count as full rights. This is only
proven in the files, not in game.

**Game data.** Only one resource changed (a `keen::GpcResource`, 80,072 bytes, 3,788 of them
different), and one `.dat` file (`enshrouded_054.dat`, one content entry replaced at the
same place). `tools/rebuild_lootdata.py` now expects the game data version 1317040; with
the chunks of 27093864 it ends with `problems: 0`, and all four tables are the same.
`gen_loot_tables.py` gives a byte-identical `loot_tables.h`. The map data is unchanged too
(`docs/minimap-build-27054636.md` 10).

**Test changes.** `kBuilds` of `loot_core_test` has three supported builds: the release exe
27093864, then 27063612 and 27054636 with `--prev` (taken in that order). Each gets the plan,
conflict and drift tests. The code addresses in the exe tests stay those of 27063612;
`Build::At` adds the shift of the build (+0x130 on 27093864, 0 on the others). A run fails
without any of the four exe copies, as before.

**Expected lines on 27093864:**

```
[Loot] status | build=27093864 exe=35725896 | mode=solo | ... | sites=8/8 helpers=13/13 | ...
[Loot] armed | magnet=0x2F4A90 call=0x2E159E | stubs=0x... data=0x... | loose=ok pass=ok lock=ok prompt=ok body=ok roll=ok slots=ok placed=ok rights=ok rightsTest=ok
[Loot] world evidence | role=frame+0xA1 | world changes=detected (tick +0x6C, sim +0x30)
[Minimap] named camera lookup | function=0x2ba7f0 | prologue=ok | iter_init=0x9ce590 | iter_next=0x9c9170 | local_player_filter=0x838 | tracking=enabled
```

**Offline results** (2026-12-05, idle priority, one at a time):

- `loot_core_test` with all four exes: 68,253 checks, 0 failures (1,330 s). `--no-exe`
  52,817 (one more check: too many `--prev`).
- `minimap_mod.vcxproj`, `loot_mod.vcxproj` and the four MSBuild tests: 0 warnings, 0 errors.
- The minimap tests and the GPU tests: `docs/minimap-build-27054636.md` 10.

Everything in 6.4 is still open, now on 27093864.

### 9.18 One DLL, and an engine without its own player (2.0.0)

- **Engine.** `src/loot/loot_engine.h` is the border. The engine knows no settings file, no
  menu and no own player. For each server call of the magnet it asks a policy function what
  this player may collect: `kVanilla`, `kFilterOnly` or `kCollect`. The function is asked again
  right before every event, so a change also stops what is already planned.
- **State per player.** Up to 16 entries, each with its own repeat filter, tracked sources and
  results. The session key separates accounts that get the same entity id one after the other.
  The record of handled sources is shared, and a source belongs to the player who sent the
  first event. The limit of two events per game tick is for all players together.
- **Own player.** `client_player_focus` compares each player with `LocalPlayerData`. The mod
  replaces the target of that one call (function +0x65). Its stub hands over the record, and
  the C++ function gives the game's own answer and keeps the id and the position. The site is
  only used when the declared components, both record sizes, both buffers, the slot and the
  helper bodies are as expected. This replaces the sample from the minimap (section 1.4).
- **Two calls at once** were never seen. If it happens, nothing is extended any more.
- **Interact key.** The magnet's second argument is not used for it, because the game's option sets it
  without a key. The mod asks for action 8, as the game does. While the key is held, a call is extended
  every 100 ms at most and never twice in a row (`lastCallExt`), and that call goes by the mod's rules (the
  list, whole stacks, no pull). All calls in between are the game's own work, so E takes everything within
  3.5 m, also with 10 or fewer calls per second, and the radius stays as large as without the key. If the key can't be read, it counts as held and nothing is extended. Then
  the list can't hold for the game's own pickup: the log says so, and rows 1 and 2 show an error in the
  menu.
- **Switched off** by the loader: the policy itself reads the loader's flag (`LootIdentity::g_active`), so
  no round of the worker can delay or undo it.
- **Settings.** The file keeps the keys of 1.0.0, so 1.0.0 can still read it (it reads at most
  8 KB). A save changes only our keys. A damaged file is kept once as `.bad`.

Played with ESL Loader for several hours alone; the Shroudtopia package of 2.0.0 is only checked offline.

### 9.19 Corpses, loose items and the exclusion list (2.0.0)

**Corpses.** Measured in the logs of 1.0.0: more than a second of each wait was ours, not the game's.

- Every pass with the three area queries still runs every 100 ms. In between, the bodies of the last
  pass are looked at again by id, in every game tick (`RunPasses`, `LookAgain`). Without the game tick
  counter there are only area passes.
- `Step` accepts a body that was ready in 3 different game ticks. `extra_corpse_delay_s` counts only for
  a body that was seen before it was ready, from its first ready look on. Leaving and coming back
  restarts the 3 looks, never the wait. The same goes for rights that are missing for a moment.
- The loot event follows 500 ms after the accept. With `fast_second_phase` it follows as soon as the
  `RandomLootLock` proves the roll. The setting stays off until the time between the accept and the roll
  is known from the game: `roll=` in the attempt line.
- All targets of a pass are looked at first. Those that can act are sorted by distance, then by how long
  they have been ready, and only they use up events. The last event of a pass is kept for a loot event
  that is due.
- 3 accepts at least 3 s apart and 30 s in total, then `gave_up`. Another attempt needs the player to
  leave the radius for more than 300 ms. `HandledRecord` stays the only gate against a second take.
- The clock is `QueryPerformanceCounter` (`g_clockUs`); a pass still adds at most 200 ms.

Simulation (`loot_core_test`, ms in reach, median / 95 % / maximum):

| Trace | Accept, 1.0.0 | Accept, 2.0.0 | Loot event, 1.0.0 | Loot event, 2.0.0 |
|---|---|---|---|---|
| old corpse | 1050 / 1100 / 1100 | 83 / 133 / 133 | 1566 / 1616 / 1616 | 600 / 650 / 650 |
| 10 at once | 1250 / 1484 / 1500 | 117 / 184 / 200 | 1766 / 2200 / 2216 | 634 / 700 / 716 |
| 30 at once | 2250 / 3634 / 3700 | 200 / 333 / 366 | 2766 / 4150 / 4216 | 717 / 850 / 883 |

**Exclusion list.** `LootFilter::Check` is the only decision.

- Loose items: hook A asks before the candidate slot is used. Hook N asks for every item in every call
  of our player while the key is not held (and in the extended calls while it is), so the game's own
  pickup obeys the list as well (`filter_game_pickup`), also with a menu open and with all rows off.
- Corpses and chests: before the accept, and again right before the loot event over all 8 slots. With a
  list, a body also needs the proof of the roll. What is left because of the list stays left for the
  session, also if the list changes. If the list gets its first item during a pass, a loot event without
  the proof waits.
- Plants have no slots. `kPlantItems` says what each of 247 wild plants and the 25 crops can give: the items of its
  `DefaultInventory` resource (type 0x3EB1BC48) and of its `RuntimePickupItem`. The two bones pickups have
  another source and are not in it.

**Partial stacks.** The game's `canTake` accepts a stack when a part of it fits, takes the part and removes
the item. A stub behind the check (at 0x2C5341) refuses that for players with rules
(`protect_partial_stacks`). One item is taken per call and player, the next one after it has arrived,
because the bag does not count items that are still flying. The rule holds in every call of our player while
the key is not held, like the list: also with a menu or the map open and with every row off (`kFilterOnly`).
With the key held (between two extended calls), before our player is recognised and with the mod switched
off, the game takes a part. The same goes for items that the game itself throws to the player (0x2D642A).

How long the next one waits (`TakeWait`, one record per player):

- Until the entity of the last one is gone (`lookup`): then it is in the bag. In the normal case only this
  counts. In the simulation five stacks need 20 game ticks at 0.3 m and 28 at 3 m, as before.
- An item that never goes ends the wait after 1000 ms (`kTakeWaitMs`). Each game tick in which the magnet
  ran for this player counts with its real time, but with 50 ms at most. So a hitch, a pause or a slow
  server can't end the wait: at least 20 ticks must really have run. The first design took 250 ms of real
  time, and a hitch between the event and the arrival could cost the rest of a stack.
- As long as another item waits, the last one gets no second event. If it never goes, it is left, and all
  items that were not tried yet go first. It is tried again when none of them has asked for 500 ms
  (`kTakeTurnMs`) and its pause is over: 5 s, twice as long after each further try, up to 80 s. These times
  count like the 1000 ms. So each item that never goes holds up the others once, for about a second (16 ms
  per tick; 6 s at 300 ms per tick), however many there are, and an item that drops later waits for one of
  them at most. This works for up to 64 such items per player (`kTakeLeft`), and for up to 23 that only the
  larger radius reaches, because one call looks at 24 candidates. With more, the others may never get a turn.
- While the key is held, the mod remembers what the game takes last, and its own next take waits for that.
  The game's takes under 0.5 m wait only while an item that the mod took is on its way (`WaitsForMod`), 1000 ms
  at most, counted as above. So the mod's stack arrives whole. The next call is then the game's (`GameTurn`),
  or many far items one after the other would keep it waiting. It takes what fits, as always with E. If the game takes the same item again and again and it never goes, it holds up each item from
  farther away for about a second. Two or more such items under 0.5 m hold them up until the key is released.
- The records are for 16 players. If none is free, nothing is taken in this call, so nothing can be lost.

What can still happen, always only with a nearly full bag:

- The game needs more than 20 ticks and 1000 ms of running time for a take. Then the next one may be taken
  too early and lose its rest.
- The game took an item by itself just before the mod recognised the player or was switched on. The mod
  doesn't know about it, so the first item of the mod doesn't wait for it.
- While E is held, what the mod takes from farther away also fills the bag. A stack that the game takes within
  3.5 m after that may then fit only partly and lose its rest.
- If the plan doesn't know `lookup`, only the time decides, so the game's own pickup gets one item per second.

**Rays.** The game's sight ray runs level: it adds 0.25 m at both ends (`addss` at 0x2F51B4 and 0x2F51E4).
`shelf_rays` tries 0.05/0.05 and 0.6/0.1 m for an item that is only blocked by sight, at most 6 tries
within 3 m. The two offsets are in our stub
page and are the game's own values outside of a call of a player with rules, also after a fault.

**Helper functions.** Most of them are found by the calls in the magnet, which says nothing about what
they do. So the plan also compares their code with `kHelperCode`: whole functions, or the first 0x3C to
0x4D bytes of the box query (behind its jump: 0x31), `knowledge`, the list release and `canTake`, with
wildcards for addresses. The bytes are the same in the clients 27054636, 27063612 and 27410447 and in the
server 27410843. Other code, also another program's jump at the start, turns off only what needs the
function, and the log names it, for example `lookup at 0x9B93F0 is not the known function`:

| Function | Off with other code |
|---|---|
| `playerId`, the role check | everything |
| `lookup`, `getComponent`, `staticComponent`, `hasComponent` | rows 1 to 4 |
| `canTake`, `keyHeld` | loose items (rows 1 and 2) |
| `actorState` | corpses (row 3) |
| the others: query, time, queues, events, `knowledge`, list | rows 3, 4 and the plants of row 1 |

A change behind the compared bytes of the long functions is not noticed on the client. The server part
compares them in full.

**Log.** `attempt ...` per corpse and chest, `item ...` per loose item and reason. Then ` | ` and the
old details. The engine knows no item names (`name=-`). What the game drops before our hook (near a base)
can't be seen and has no line.

Played with ESL Loader for several hours alone. Not measured there: the time until the roll, the shelf rays, and whether the rest of a
stack is really lost without the guard.
