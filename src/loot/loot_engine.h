#pragma once
// loot_engine.h - the part of the loot mod that both builds share: resolve, arm, hooks, passes.
// CONTRACT FILE (analysis/CONTRACTS.md section 8): change it only through the coordinator.
// No Vulkan, window, keyboard, camera or menu code behind this header.

#include <cstdint>

#include "loot/player_policy.h"

namespace LootEngine
{
    enum Side : std::uint8_t { kClient = 1, kServer = 2 };

    struct SeenItem
    {
        std::uint32_t itemId = 0;
        std::uint32_t tickMs = 0;
        std::uint16_t amount = 0;
        std::uint8_t row = 0;        // 0..3
        std::uint8_t verdict = 0;    // LootFilter::Verdict
    };

    struct Config
    {
        Side side = kClient;
        LootCore::PolicyFn policy = nullptr;             // required
        void (*log)(const char* line) = nullptr;         // worker thread only; line has no prefix
        void (*seen)(std::uint32_t playerId, const SeenItem& item) = nullptr; // hook thread, lock-free, may be null
        bool (*mayWriteCode)() = nullptr;                // asked right before the patches are written
        int maxPlayers = 1;                              // 1 (client) or 16 (server)
        std::uint8_t eventsPerTick = 2;                  // all players together, per game tick
    };

    // Settings that are not a question of the player. SetOptions: worker thread, at any time, live.
    // The defaults are the safe ones (gates G3 and G4 open).
    struct Options
    {
        bool filterGamePickup = true;       // the list also stops the game's own automatic pickup
        bool protectPartialStacks = true;   // CONTRACTS.md 10.3
        bool shelfRays = false;             // CONTRACTS.md 10.2
        bool fastSecondPhase = false;       // CONTRACTS.md 10.1
        bool hideHoldEPrompt = false;       // client; the caller already looked at row 1 and the list
    };

    enum ArmResult : std::uint8_t
    {
        kArmed = 0,
        kRetryLater = 1,   // mayWriteCode said no, or a thread is inside a site: call again in 250 ms
        kConflict = 2,     // another mod patched these places: final until the game restarts
        kFailed = 3,       // the build does not fit: final
    };

    struct Status
    {
        bool armed = false;
        bool loose = false, pass = false, body = false, roll = false, lock = false, rights = false;
        bool overlapSeen = false;     // two magnet calls at the same time on two threads
        int sitesFound = 0, sitesNeeded = 0, helpersFound = 0, helpersNeeded = 0; // server: without the prompt
        std::uint32_t entryFaults = 0, looseFaults = 0, passFaults = 0;
        std::uint32_t serverCalls = 0, predictionCalls = 0, unknownRoleCalls = 0;
        std::uint32_t skippedSources = 0;   // corpses and chests left alone because of a list
        char message[160] = {};       // why something is off
    };

    // All functions: one worker thread.
    // Resolve only reads. The server's observe mode stops after it and never calls Arm.
    bool Resolve(const Config& config, Status& status);
    ArmResult Arm(const Config& config, Status& status);
    void SetOptions(const Options& options);
    void SetPassThrough(bool passThrough);   // true: every hook does only the game's own work. Any thread.
    void Pump(std::uint32_t nowMs);          // every 50 ms: faults, results, log lines
    void GetStatus(Status& status);
}
