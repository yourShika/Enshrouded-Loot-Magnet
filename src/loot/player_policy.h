#pragma once
// player_policy.h - who may collect in this magnet call, and by which rules.
// CONTRACT FILE (analysis/CONTRACTS.md section 8): change it only through the coordinator.
// Client build: src/loot/loot_identity.cpp answers for the own player only.
// Server build: src/server/server_policy.cpp answers for every player who opted in.

#include <cstdint>

#include "loot/item_filter.h"

namespace LootCore
{
    constexpr int kRows = 4;
    enum RowBit : std::uint32_t { kGround = 1, kMinedDrops = 2, kEnemyCorpses = 4, kWorldChests = 8 };

    // Filled by the engine for a call in a server world (role 0) with a readable player.
    struct MagnetCall
    {
        const void* record = nullptr;
        const void* context = nullptr;
        const void* basicPlayerInfos = nullptr;  // *(record + plan.offsets.basicPlayerInfos), may be null
        std::int64_t position[3] = {};           // 32.32 fixed point
        std::uint32_t playerId = 0;              // entity id: a slot number that the game reuses
        std::uint32_t world = 0;                 // server world generation, never 0
        std::uint32_t nowMs = 0;                 // GetTickCount
        std::uint32_t gameTick = 0;
        // The game's own answers for THIS player, read as the magnet does it (CONTRACTS.md 8.4).
        // Neither is the magnet's second argument: that one is "auto-collect on OR key held".
        bool interactHeld = false;               // the player holds the interact key (true if unknown)
        bool autoCollect = false;                // the player's game option "auto-collect" (false if unknown)
    };

    enum Decision : std::uint8_t
    {
        kVanilla = 0,     // not ours, not proven, or no consent: exactly the game's own work
        kFilterOnly = 1,  // proven, but no row may run now: only the exclusion list and the whole-stack rule
                          // (CONTRACTS.md 10.3) apply
        kCollect = 2,     // proven and allowed
    };

    struct PlayerPolicy
    {
        // Changes whenever the slot may belong to somebody else (another session, account or world).
        // The engine then drops everything it remembers and has planned for this slot. Never 0.
        std::uint64_t sessionKey = 0;
        std::uint32_t rows = 0;                  // RowBit, already reduced by all limits
        float radius[kRows] = {};                // metres, in the order of RowBit
        std::uint32_t extraCorpseDelayMs = 0;    // only for bodies seen while they became ready
        const LootFilter::ItemFilter* filter = nullptr;  // nullptr = kListPaused
        std::uint8_t eventsPerPass = 2;          // 1..2
    };

    // Called in the hook on a game thread, for every such call: no lock, no allocation, no log, no file,
    // no exception. Reads of game memory are guarded by the provider. kVanilla when in doubt.
    using PolicyFn = Decision (*)(const MagnetCall& call, PlayerPolicy& out);
}
