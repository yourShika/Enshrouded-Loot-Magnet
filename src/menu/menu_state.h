#pragma once
// menu_state.h - everything the menu side (src/menu, src/overlay, src/config) and the loot side
// (src/loot) of loot_mod.dll know about each other. Replaces include/embervale_loot_shared.h.
// CONTRACT FILE (analysis/CONTRACTS.md section 7): change it only through the coordinator.
// One process, one DLL: no file mapping, no heartbeat, no magic value. Client build only.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>

#include "loot/item_filter.h"
#include "loot/loot_engine.h"

namespace EmbervaleLoot   // name kept, so that the moved code and its tests stay readable
{
    constexpr int kRowCount = 4;
    constexpr LONG kRowMask = 0xF;
    enum Row : int { kRowGround = 0, kRowMinedDrops = 1, kRowEnemyCorpses = 2, kRowWorldChests = 3 };

    // Numbers unchanged from layout 4.
    enum Reason : LONG
    {
        kReasonOk = 0,
        kReasonClient = 1,          // connected to a server: only the server may collect
        kReasonSiteFailed = 2,
        kReasonConflict = 3,
        kReasonStarting = 4,
        kReasonUnsafe = 5,
        kReasonNoLocalPlayer = 6,
        kReasonWaiting = 7,
        kReasonRestart = 8,
        kReasonListPaused = 9,      // new: the exclusion list is damaged, automatic collecting is paused
    };
    constexpr LONG kReasonLast = kReasonListPaused;
    // Hard failures lock a row; every other reason keeps the choice editable.
    inline bool ReasonAllowsEdit(Reason reason)
    {
        return reason != kReasonSiteFailed && reason != kReasonConflict && reason != kReasonUnsafe;
    }
    inline Reason RowReason(LONG reasons, int row) { return static_cast<Reason>((reasons >> (4 * row)) & 0xF); }
    enum Mode : LONG { kModeUnknown = 0, kModeSolo = 1, kModeHost = 2, kModeClient = 3 };

    // Every field has one writer. Interlocked* or std::atomic-like single stores; stateSeq last.
    struct MenuState
    {
        // written by src/loot
        volatile LONG enabledMask;                // the user's choice per row (saved)
        volatile LONG availableMask;              // the row can run now
        volatile LONG effectiveMask;              // what the hooks do now
        volatile LONG reasons;                    // 4 bits per row (Reason)
        volatile LONG ackedRequests[kRowCount];
        volatile LONG mode;
        volatile LONG playerKnown;                // 1 = a verified sample of the own player, not older than 15 s
        volatile LONG skippedSources;             // corpses and chests left alone because of the list, this session
        volatile LONG stateSeq;                   // ++ after any change above
        // written by src/menu and src/overlay
        volatile LONG toggleRequests[kRowCount];  // InterlockedIncrement per key press
        volatile LONG menuOpen;
        volatile LONG gameUiOpen;                 // world map or another window with a pointer; keeps the last
                                                  // value while the game is not in front
    };
    MenuState& State();                            // defined in src/loot/loot_mod.cpp, zero at start
}

namespace LootUi    // implemented in src/menu/loot_ui.cpp, called by src/loot/loot_mod.cpp
{
    struct StartParams
    {
        void (*log)(const char* line) = nullptr;       // full line without a line break, any thread
        const wchar_t* configDir = nullptr;            // loot_menu.json, loot_exclusions.json
        const wchar_t* dataDir = nullptr;              // item_catalog.json (Shroudtopia: the same folder)
        const wchar_t* gameDir = nullptr;              // folder of enshrouded.exe, read only
        const wchar_t* legacyConfigFile = nullptr;     // shroudtopia.json or nullptr, read only
    };
    // Worker thread, all three. Start never blocks on the GPU or on game files.
    bool Start(const StartParams& params);
    void Tick(std::uint32_t nowMs);                    // every 50 ms: reload of files, saves, labels, catalogue
    void Stop();                                       // the menu closes and gives the keys back
    // Any thread, holds at once. A switched-off mod has no menu: an open one closes, no key is kept from
    // the game, no frame is drawn. The worker calls Stop soon after, and Start when the mod is back.
    void SetActive(bool active);

    // Any thread, no lock. Never nullptr after Start returned; before that nullptr (= kListPaused).
    const LootFilter::ItemFilter* CurrentFilter();
    // Hook thread, lock-free ring, drops when full ("Zuletzt gesehen").
    void NoteSeen(const LootEngine::SeenItem& item);
}
