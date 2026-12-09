#pragma once

// Magnet entry wrapper, the C side of hooks A and N, the loose-item classifier and repeat
// filter, the player ring and the local-player rule (docs/loot-menu.md 2.0.1, 2.1, 2.5).
// The pure parts (LooseCache, Classify, LooseRadius, IdentifyLocalPlayer) take the clock as an
// argument so tests/loot_core_test.cpp can drive them; the hook functions use GetTickCount().

#include "loot/loot_patch.h"
#include "loot/loot_plan.h"

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace LootRuntime
{
    // Row bits (same order as EmbervaleLoot::Row).
    constexpr std::uint32_t kRowGroundBit = 1u << 0;
    constexpr std::uint32_t kRowDropsBit = 1u << 1;
    constexpr std::uint32_t kRowCorpsesBit = 1u << 2;
    constexpr std::uint32_t kRowChestsBit = 1u << 3;

    // ---- typed game helpers (MSVC x64 ABI, resolved by LootPlan) ----
    using PlayerIdFn = std::uint32_t* (*)(void* world, void* out);
    using TimeFn = std::uint64_t* (*)(void* world, void* out);
    using LookupFn = void* (*)(void* world, std::uint32_t id);
    using GetComponentFn = void** (*)(void* out, void* entity, std::uint64_t accessor);
    using StaticComponentFn = void* (*)(void* entity, std::uint64_t accessor);
    using HasComponentFn = bool (*)(void* entity, std::uint64_t accessor);
    using QueryFn = void (*)(void* world, void* list, std::uint64_t grid, const float* aabb, std::uint32_t typeHash, std::uint8_t flag);
    using ListCleanupFn = void (*)(void* list, std::uint64_t capacity, std::uint8_t flag);
    using AcceptAllocFn = void* (*)(std::uint64_t queue);
    using QueueHandleFn = std::uint16_t (*)(std::uint64_t queue);
    using QueueStorageFn = void* (*)(std::uint64_t queue);
    using EventAllocFn = void* (*)(void* storage, std::uint32_t hash, std::uint32_t size, std::uint32_t handle);
    using ActorStateFn = bool (*)(const void* actor, std::uint8_t state);
    using RightsFn = std::uint8_t* (*)(std::uint8_t* out, std::uint32_t playerId, const void* infos);
    using KnowledgeFn = void (*)(void* list, void* world, std::uint64_t accessor, std::uint32_t entity);
    using MagnetFn = void (*)(void* record, std::uintptr_t holdE);

    struct GameFns
    {
        PlayerIdFn playerId = nullptr;
        TimeFn time = nullptr;
        LookupFn lookup = nullptr;
        GetComponentFn getComponent = nullptr;
        StaticComponentFn staticComponent = nullptr;
        HasComponentFn hasComponent = nullptr;
        QueryFn query = nullptr;
        ListCleanupFn listCleanup = nullptr;
        std::uint64_t listAllocFn = 0; // stored into the result list, never called by us
        AcceptAllocFn acceptAlloc = nullptr;
        QueueHandleFn queueHandle = nullptr;
        QueueStorageFn queueStorage = nullptr;
        EventAllocFn eventAlloc = nullptr;
        KnowledgeFn knowledge = nullptr;
        ActorStateFn actorState = nullptr;
        RightsFn rights = nullptr; // only if the plan proved it
    };

    // What the plan confirmed for the pass. Filled with g_fns.
    struct PassChecks
    {
        bool bodies = false;     // kFeatureBody: without it no body gets an event
        bool lockQuery = false;  // kFeatureRoll: without it no chest gets an event
        bool slots = false;      // Plan::slotLayout: without it the results are "unknown"
        bool sceneIds = false;   // Plan::sceneIds: without it no corpse placed in the world gets an event
        bool rightsTest = false; // Plan::rightsTest: without it no loose item counts as blocked from sight
    };

    // Offsets in the job frame of the magnet's system (LootPlan::Plan::frame*).
    struct FrameLayout
    {
        std::uint32_t role = 0;
        std::uint32_t tick = 0;
        std::uint32_t sim = 0;
        bool worldTracking = false; // tick and sim are valid
    };
    enum WorldRole : std::uint8_t { kRoleServer = 0, kRolePrediction = 1 };

    // Rights of a player in the server world (LootPlan::kRight*). Unknown is never "all rights".
    struct Rights
    {
        bool known = false;
        std::uint8_t value = 0;
    };

    // Component types whose absence must be known for sure. If a world doesn't know a type, its
    // accessor in the record is null. The game's helpers then return null, as if only this entity
    // had no such component.
    enum AccessorBit : std::uint32_t
    {
        kAccInventory = 1u << 0, kAccActor = 1u << 1, kAccAreaLootOverride = 1u << 2, kAccVelocity = 1u << 3,
        kAccAreaLoot = 1u << 4, kAccTransform = 1u << 5, kAccPickupStatic = 1u << 6, kAccPickupDynamic = 1u << 7,
        kAccLock = 1u << 8, kAccDynamicLock = 1u << 9,
    };
    constexpr int kAccessorBits = 10;

    // Template GUID pointer in an entity; checked by the plan.
    constexpr std::uint32_t kEntityGuidOffset = LootPlan::kEntityGuidOffset;

    // Age of a GetTickCount() value another thread wrote. It may be a little newer than `now`
    // (taken earlier): that is age 0, not 49 days.
    constexpr std::uint32_t TickAge(std::uint32_t now, std::uint32_t tick)
    {
        const std::uint32_t age = now - tick;
        return age > 0xFFFFFFFFu - 1000u ? 0u : age;
    }

    // Filled once by the worker before the entry jump is written; read-only afterwards.
    extern GameFns g_fns;
    extern LootPlan::RecordOffsets g_offsets;
    extern LootPlan::ListLayout g_list;
    extern PassChecks g_passChecks;
    extern std::uint32_t g_playerPosOffset;
    extern FrameLayout g_frame;
    extern LootPatch::StubData* g_data;   // RW data page (nullptr until installed)
    extern MagnetFn g_trampoline;         // runs the vanilla magnet

    // Published by the worker, read by the hooks (single stores, relaxed loads).
    extern std::atomic<std::uint32_t> g_effective;      // effective row bits
    extern std::atomic<std::uint32_t> g_looseInstalled; // box + A/B/N patched
    extern std::atomic<std::uint32_t> g_passEnabled;    // interact pass may run (feature ok)
    extern std::atomic<std::uint32_t> g_plantsAllowed;  // plant part of row 1
    extern std::atomic<std::uint32_t> g_uiOpen;         // world map / cursor UI
    // (world generation << 32) | local player id, one atomic value; 0 = nobody. A magnet call has
    // local rights only if both match, so an id identified in an earlier world has none in a new
    // one even before the worker runs.
    extern std::atomic<std::uint64_t> g_localIdentity;
    constexpr std::uint64_t PackIdentity(std::uint32_t world, std::uint32_t playerId)
    {
        return world == 0 || playerId == 0 ? 0 : (static_cast<std::uint64_t>(world) << 32) | playerId;
    }
    extern std::atomic<float> g_groundRadius;
    extern std::atomic<float> g_dropsRadius;
    extern std::atomic<float> g_corpseRadius;
    extern std::atomic<float> g_chestRadius;
    extern std::atomic<std::uint32_t> g_corpseDelayMs;
    extern std::atomic<std::uint32_t> g_debug;

    // Written by the wrapper, read by the worker.
    // Server-world (role 0) and client-prediction (role 1) calls are counted apart, also while a
    // menu or the world map is open. The counters decide the mode (loot_mode.h); the ticks are for
    // the log. g_serverCalls is released after the world generation and the ring entry of the
    // same call, so a worker that sees the new count also sees those.
    extern std::atomic<std::uint32_t> g_serverCalls, g_clientCalls;
    extern std::atomic<std::uint32_t> g_lastServerTick, g_lastClientTick;
    extern std::atomic<std::uint32_t> g_unknownRoles;      // calls with another role: vanilla, no evidence
    extern std::atomic<std::uint32_t> g_worldLockBusy;     // server calls that could not be recorded: vanilla
    extern std::atomic<std::uint32_t> g_entryFaults;     // SEH faults in the wrapper's own reads (all rows off)
    extern std::atomic<std::uint32_t> g_looseFaults;     // SEH faults in hook A classification (rows 1/2 loose part off)
    extern std::atomic<std::uint32_t> g_passFaults;      // SEH faults in the interact pass (pass rows off)
    extern std::atomic<std::uint32_t> g_passLatchedOff;  // 1 after any pass fault; never cleared (R2-3)
    extern std::atomic<std::uint32_t> g_lockQueryOff;    // 1 after a fault in the RandomLootLock query (row 4 off); never cleared
    extern std::atomic<std::uint32_t> g_rightsOff;       // 1 after a fault in the rights reader (no pass events); never cleared
    extern std::atomic<std::uint32_t> g_rightsSeen;      // last read of our rights in this world: 0 = none yet, kRightsKnown | value, kRightsUnknown
    constexpr std::uint32_t kRightsKnown = 0x100, kRightsUnknown = 0x200;
    extern std::atomic<std::uint32_t> g_missingAccessors; // AccessorBit: was null when it was needed
    extern std::atomic<std::uint32_t> g_itemReadOff;     // 1 after a fault in ReadItem (log data, quick retries); never cleared
    extern volatile LONG g_passOwner;

    // The accessor, or 0 if it is missing (kept for the log). Inside the caller's guarded block.
    std::uint64_t KnownAccessor(const void* record, std::uint32_t offset, AccessorBit bit);
    // The rights of the local player of this call, right now. Guarded: a fault turns off only this
    // reader, until the game is restarted.
    Rights ReadRights(const void* record, std::uint32_t playerId);

    // ---- debug counters (relaxed) ----
    struct Counters
    {
        std::atomic<std::uint32_t> clsDrop{ 0 }, clsGround{ 0 }, clsVanillaOnly{ 0 };
        std::atomic<std::uint32_t> takenExt{ 0 }, repeatSkipped{ 0 }, capped{ 0 };
        std::atomic<std::uint32_t> accept{ 0 }, loot{ 0 }, allocFailed{ 0 };
        std::atomic<std::uint32_t> chestHit{ 0 }, lockedSkip{ 0 }, corpseHit{ 0 }, plantHit{ 0 }, cropRefused{ 0 };
        std::atomic<std::uint32_t> queryResults{ 0 }, budgetStops{ 0 };
        std::atomic<std::uint32_t> lockQueries{ 0 };   // RandomLootLock queries (only near an event)
        std::atomic<std::uint32_t> dropsYielded{ 0 };  // host: DROP items nearer to another player, not extended
        std::atomic<std::uint32_t> foreignOwned{ 0 };  // pass: offers owned by another player, left alone
        std::atomic<std::uint32_t> rightsBlocked{ 0 }; // passes in which an entity got no event for lack of rights
        std::atomic<std::int64_t> lastPos[3]{};     // the local magnet [record+0x28] position
        std::atomic<std::uint32_t> lastPosTick{ 0 };
    };
    extern Counters g_counters;

    // ---- per-row totals for the normal log (never reset, relaxed; written by the hooks) ----
    constexpr int kResults = 8;                   // LootInteract::Result
    struct RowTotals
    {
        std::atomic<std::uint32_t> found{ 0 };    // rows 1/2: loose items first extended (in reach); others: entities first tracked
        std::atomic<std::uint32_t> accepts{ 0 };  // accepts sent (plants, corpses, chests)
        std::atomic<std::uint32_t> sent{ 0 };     // loot events sent or let through for this row
        std::atomic<std::uint32_t> results[kResults]{}; // ... by result; each one has exactly one, at the latest after about 2 s
        std::atomic<std::uint32_t> firstMs{ 0 };  // how long the first gone (rows 1, 2) or changed slots (3, 4) took (+1, 0 = none)
    };
    extern RowTotals g_rowTotals[4];
    extern std::atomic<std::uint32_t> g_resultsOff;    // 1 after a fault in the result check (log only, rows stay on)

    // ---- how far each extended item came (docs/loot-menu.md 9.13; log and quick retries) ----

    // keen::ecs::PickupItemData
    struct PickupItemData
    {
        std::uint32_t itemId;
        std::uint8_t level, rarity;
        std::uint16_t amount;
    };
    static_assert(sizeof(PickupItemData) == 8, "PickupItemData");

    enum ItemSource : std::uint8_t
    {
        kItemUnreadable = 0,
        kItemMissing,  // no live component: the game skips the item
        kItemLive,
        kItemTemplate, // the live item id is 0, so the game uses the template's data
    };

    // What is known about the last try of an item. It never says more than that.
    enum LooseOutcome : std::uint8_t
    {
        // Hook B was not reached:
        kNoPickupData = 0,
        kSightBlocked,
        kSightOrBaseRights,
        kStoppedUnknown,
        // Hook B was, hook N was not. Only canTake (0x2C5040) is between them.
        kInventoryRefused,   // the item is known, and the game couldn't add any of it: usually nothing fits,
                             // but also an item it doesn't know, or an inventory that isn't set up
        kNoItemId,
        kCanTakeUnknown,     // data unreadable, missing, or amount 0 (always refused)
        kHookNReached,
        kLooseOutcomes
    };

    // One try: an item extended in one magnet call. Values only, no pointers.
    struct LooseTry
    {
        std::uint32_t id = 0;      // 0 = none
        std::uint32_t world = 0;
        std::uint32_t tick = 0;    // when it was extended
        std::uint32_t slot = 0;    // LooseCache::At
        std::uint32_t stage = 0;   // StubData::stage at the end
        float distance = 0.0f;
        float player[3] = {};      // our own position
        Rights rights;
        PickupItemData item = {};
        ItemSource source = kItemUnreadable;
        bool areaLoot = false;     // with it, the game skips the sight test. Only known if source is.
        bool haveGuid = false;
        std::uint8_t guid[16] = {};
        std::uint8_t cls = 0;
        LooseOutcome outcome = kStoppedUnknown;
        std::uint8_t events = 0;   // loot events let through for this item so far
    };
    static_assert(kLooseOutcomes <= 8, "LooseCache::Entry::outcomes");
    LooseOutcome OutcomeOf(const LooseTry& t, bool rightsTest);
    // Only such a result allows quick retries. Without an item id or amount, canTake would refuse it.
    inline bool ConfirmedSightBlock(const LooseTry& t)
    {
        return t.outcome == kSightBlocked && t.item.itemId != 0 && t.item.amount != 0;
    }

    // Totals of this game session. An item counts again after 60 s unseen.
    enum LooseTotal : int
    {
        kTotalTries = 0,                             // per outcome
        kTotalItems = kTotalTries + kLooseOutcomes,  // per outcome: items that had it at least once
        kTotalTakes = kTotalItems + kLooseOutcomes,  // hook N: loot events let through
        kTotalRepeats,                               // hook N: less than kRepeatMs after the last one
        kTotalQuickRetries,
        kTotalNoRights,                              // calls not extended, so without tries: no EditWorld
        kTotalNoAccessor,                            // ... or an accessor is missing
        kLooseTotals
    };
    extern std::atomic<std::uint32_t> g_looseTotals[kLooseTotals];

    // Written by the pass owner, read by the worker. Full: the line is counted as lost.
    class LooseRing
    {
    public:
        static constexpr std::uint32_t kSize = 16;
        void Push(const LooseTry& line);
        bool Pop(LooseTry& line);
        std::uint32_t Lost() const { return m_lost.load(std::memory_order_relaxed); }

    private:
        LooseTry m_lines[kSize] = {};
        std::atomic<std::uint32_t> m_head{ 0 }, m_tail{ 0 }, m_lost{ 0 };
    };
    extern LooseRing g_looseRing;

    // Worker: at most kMax item lines per game session, and each item only once per world and outcome.
    struct LooseLimit
    {
        static constexpr std::uint32_t kMax = 200;
        struct Written
        {
            std::uint32_t world, id;
            LooseOutcome outcome;
        };
        std::uint32_t count = 0;
        std::uint32_t skipped = 0;  // over the limit
        std::uint32_t repeated = 0; // the same line again
        Written written[kMax] = {};
        bool Allow(const LooseTry& line); // counts it
    };

    // Log texts without the "[Loot] " prefix; both return out.
    const char* FormatLooseTotals(const std::uint32_t (&totals)[kLooseTotals], char* out, std::size_t size);
    const char* FormatLooseTry(const LooseTry& line, char* out, std::size_t size);

    // Timing slots (calls/total/max in QPC ticks), same format as the minimap.
    enum TimingSlotId : int { kTimeWrapper = 0, kTimeExtCalls, kTimePass, kTimeHookA, kTimeNear, kTimingSlots };
    struct TimingSlot
    {
        std::atomic<std::uint64_t> calls{ 0 }, total{ 0 }, max{ 0 };
    };
    extern TimingSlot g_timing[kTimingSlots];
    void AddTiming(int slot, std::uint64_t ticks);
    std::uint64_t QpcNow();

    // ---- pure parts ----

    enum LooseClass : std::uint8_t { kClassUnknown = 0, kClassVanillaOnly = 1, kClassDrop = 2, kClassGround = 3 };

    // docs/loot-menu.md 2.1 classifier table (first sight).
    LooseClass Classify(bool hasAreaLootOverride, std::uint8_t exclude, bool hasVelocity, float speed, bool hasAreaLoot);

    // Extension radius per class; 0 = not extended. effective = effective row bits.
    float LooseRadius(LooseClass cls, std::uint32_t effective, float groundRadius, float dropsRadius);

    // Box half-size for the extended call: max(7, Rext + 1).
    float BoxSizeFor(std::uint32_t effective, float groundRadius, float dropsRadius);

    constexpr std::uint32_t kCandidateCap = 24;     // extended candidates per magnet call
    constexpr std::uint32_t kRepeatMs = 1500;       // same item at most once per 1500 ms
    constexpr std::uint32_t kLooseExpireMs = 60000;
    constexpr std::uint32_t kExtIntervalMs = 100;   // 10 Hz
    // An item in reach that was extended this often without reaching hook N (behind a wall, or it
    // does not fit into the inventory) is extended only once per second from then on. Each
    // extension of such an item costs a raycast and flips the game's "loose item in reach" bit
    // ("Hold E" hint).
    constexpr std::uint32_t kMissedExtensions = 5;
    constexpr std::uint32_t kMissedRetryMs = 1000;
    // Such an item gets quick retries (up to 10 per second) when we come closer: in each band, at
    // most 5 tries that don't wait for kMissedRetryMs, the ones left from before included. The last
    // result when we enter the band, and before each quick retry, must be a recent
    // ConfirmedSightBlock; any other result ends them. A band is entered once, until we were more
    // than kBandResetM away. Each retry still goes through all checks of the game.
    constexpr float kBandM[2] = { 3.5f, 2.0f };
    constexpr float kBandResetM = 4.0f;
    constexpr std::uint32_t kSightRecentMs = 1500;

    // 1024-entry open-addressing cache: one entry per item, until it is unseen for 60 s.
    class LooseCache
    {
    public:
        static constexpr std::uint32_t kSize = 1024;
        static constexpr std::uint32_t kProbes = 16;

        struct Entry
        {
            std::uint32_t id;
            std::uint32_t firstSeenMs;
            std::uint32_t lastSeenMs;
            std::uint32_t lastTakeMs;
            std::uint32_t lastExtendMs;
            std::uint32_t lastSightMs;  // the last ConfirmedSightBlock
            std::uint8_t cls;
            std::uint8_t taken;    // loot events let through (saturates)
            std::uint8_t missed;   // extensions since the item last reached hook N (saturates)
            std::uint8_t extended; // extended at least once
            std::uint8_t band;         // 0 = none, else the closest band entered
            std::uint8_t quick;        // quick retries left
            std::uint8_t sightBlocked; // the last result was a ConfirmedSightBlock
            std::uint8_t outcome;      // the last LooseOutcome
            std::uint8_t outcomes;     // bits: had this outcome
            std::uint8_t logged;       // bits: a line for this outcome went to the log
        };

        void Clear();
        // Finds or inserts id. inserted = true when the caller must classify (cls is 0 then).
        // Never fails: on overflow the oldest entry in the probe window is evicted.
        Entry* Touch(std::uint32_t id, std::uint32_t now, bool& inserted);
        Entry* Find(std::uint32_t id, std::uint32_t now);
        // A slot may have another item by now: then nullptr.
        std::uint32_t SlotOf(const Entry& entry) const { return static_cast<std::uint32_t>(&entry - m_entries); }
        Entry* At(std::uint32_t slot, std::uint32_t id) { return slot < kSize && id != 0 && m_entries[slot].id == id ? &m_entries[slot] : nullptr; }
        // Repeat filter: true = take now (and records the take), false = taken < 1500 ms ago.
        static bool AllowTake(Entry& entry, std::uint32_t now);
        // Extension back-off (kMissedExtensions): Approach updates the band, also for an item that
        // won't be extended, MayExtend asks, NoteExtended records one (true = a quick retry).
        static void Approach(Entry& entry, float distance, std::uint32_t now);
        static bool MayExtend(const Entry& entry, std::uint32_t now);
        static bool NoteExtended(Entry& entry, std::uint32_t now);
        // Records the result of a try. newItem: the first time this item had this outcome. log: it
        // gets a line, once per outcome: refused twice in a row within kBandM[0], or a second loot
        // event for an item that is still there.
        struct Noted
        {
            bool newItem, log;
        };
        static Noted NoteOutcome(Entry& entry, const LooseTry& t);
        std::uint32_t LiveCount(std::uint32_t now) const;
        std::uint32_t evictions = 0;

    private:
        static std::uint32_t Hash(std::uint32_t id) { return (id * 2654435761u) >> 22; }
        static bool Expired(const Entry& entry, std::uint32_t now) { return entry.id != 0 && now - entry.lastSeenMs > kLooseExpireMs; }
        Entry m_entries[kSize] = {};
    };

    // Ring of players seen by the magnet {id, tick, position}. A server holds up to 16 players, so
    // with 16 slots a slot is reused only for a 17th distinct id. Reusing a slot whose player was
    // seen less than kRingFreshEvictMs ago means the ring cannot tell guests apart any more
    // (IsOtherPlayer, host drop attribution): freshEvictTick latches that moment and
    // IdentifyLocalPlayer pauses every row for kMultiWindowMs afterwards (fail closed, R2-4).
    constexpr std::uint32_t kRingFreshEvictMs = 10000;
    struct PlayerRing
    {
        static constexpr int kSlots = 16;
        std::atomic<std::uint32_t> id[kSlots];
        std::atomic<std::uint32_t> tick[kSlots];
        std::atomic<std::int64_t> pos[kSlots][3];
        std::atomic<std::uint32_t> freshEvictTick; // 0 = never; else when a fresh entry was evicted
        std::atomic<std::uint32_t> evictions;      // slots reused for a new id (debug)
        PlayerRing();
        void Record(std::uint32_t playerId, std::uint32_t now, const std::int64_t* position);
        void Clear();
        // New server world: its players start from scratch. The overflow latch stays (fail closed).
        void StartWorld();
        // True while a fresh eviction lies less than kMultiWindowMs back.
        bool Overflowed(std::uint32_t now) const;
    };

    // ---- which server world a magnet call belongs to (docs/loot-menu.md 9.9) ----

    // A new server world: another simulation object, or the same address with a lower tick (the
    // tick of one world only rises; a pause freezes it). Not caught: an address reused by a world
    // whose first call has a tick at or above the old world's last one. Then the old identity and
    // caches stay, but any other player still needs its own proof.
    constexpr bool IsNewServerWorld(std::uint64_t lastSim, std::uint32_t lastTick, std::uint64_t sim, std::uint32_t tick)
    {
        return sim != lastSim || tick < lastTick;
    }

    constexpr std::uint32_t kWorldFlapWindowMs = 10000;
    constexpr int kWorldFlapChanges = 3;                // this many changes within the window ...
    constexpr std::uint32_t kWorldConflictMs = 600000;  // ... and nobody is local for 10 min (two worlds at once?)

    // Current server world. Under g_worldLock in the hooks; pure otherwise.
    struct WorldTracker
    {
        std::uint64_t sim = 0;
        std::uint32_t tick = 0;
        std::uint32_t generation = 0;                   // 0 = no server world seen yet
        std::uint32_t changes[kWorldFlapChanges] = {};  // ticks of the last world changes
        int changeCount = 0;
        std::uint32_t conflictTick = 0;                 // 0 = never; else the last flapping change
        // Returns true when this call starts a new generation (also the very first one).
        bool Update(std::uint64_t callSim, std::uint32_t callTick, std::uint32_t now);
    };
    extern std::atomic<std::uint32_t> g_worldGeneration;   // written before the ring entry of its first call
    extern std::atomic<std::uint32_t> g_worldConflictTick; // WorldTracker::conflictTick
    inline bool WorldConflict(std::uint32_t conflictTick, std::uint32_t now)
    {
        return conflictTick != 0 && TickAge(now, conflictTick) < kWorldConflictMs;
    }

    enum LocalMode : int { kLocalUnknown = 0, kLocalSolo = 1, kLocalHost = 2 };
    enum LocalProof : int
    {
        kProofNone = 0,
        kProofId = 1,       // the game's own local player id (minimap) equals the server player's id
        kProofHeld = 2,     // proven earlier in this world
    };

    // What the minimap knows about our own player. The sample comes from the client's camera
    // system, only when its record is the entity LocalPlayerData names, so it is never another
    // player's position. tick is when the game produced it, not when it was published.
    struct LocalEvidence
    {
        std::uint32_t id = 0;               // entity id from LocalPlayerData, 0 = no verified sample
        const std::int64_t* pos = nullptr;  // position of the same sample
        bool fresh = false;                 // the sample is less than kEvidenceFreshMs old
        std::uint32_t world = 0;            // g_worldGeneration
        bool worldTracked = false;          // world changes are detected (FrameLayout::worldTracking)
        bool worldConflict = false;         // WorldConflict(): nobody may be local
    };

    struct LocalResult
    {
        std::uint32_t localId = 0;
        LocalMode mode = kLocalUnknown;
        int playersSeen = 0;
        bool notIdentified = false; // no unique match (reason 6)
        bool grace = false;         // localId kept from the last identification (< kLocalGraceMs)
        bool refusedSwitch = false; // a player other than the identified one, without proof
        bool ringOverflow = false;  // the ring evicted a fresh player: nobody is identified
        bool worldConflict = false; // the server worlds keep changing: nobody is identified
        LocalProof proof = kProofNone;
        double matchDistance = -1.0; // local (or only) player to the minimap position, -1 = unknown
    };

    // State the rule keeps between calls (worker only). Zero = nothing known yet.
    struct LocalHistory
    {
        std::uint32_t world = 0;          // the generation everything below except the proofs belongs to
        std::uint32_t localId = 0;        // player proven to be ours in this world
        std::uint32_t identifiedTick = 0; // last positive proof of localId
        std::uint32_t multiTick = 0;      // last time two or more distinct players were seen
        bool posProven = false;           // a server position matched our sample within 3 m once (O5)
        bool idProven = false;            // the player with our id was within 3 m of our sample once

        void ClearIdentity()
        {
            localId = 0;
            identifiedTick = 0;
            multiTick = 0;
        }
    };

    constexpr double kLocalMatchM = 3.0;          // positions agree: scale and id numbering confirmed
    constexpr double kLocalFarM = 20.0;           // the player with our id this far from our sample is not us
    constexpr std::uint32_t kLocalGraceMs = 1000; // keep a lost identification this long
    constexpr std::uint32_t kMultiWindowMs = 600000; // host rule for 10 min after a second player was seen
    constexpr std::uint32_t kEvidenceFreshMs = 1000; // a minimap sample this old proves nothing
    constexpr std::uint32_t kUntrackedHoldMs = 10000; // solo, world changes not detected: keep an identity this long

    // docs/loot-menu.md 2.5 and 9.9. Nobody is local without a positive proof in this server
    // world, the first player of a world included (R2-1). Nothing is inferred from "only one
    // player is there", from a player standing close, or from gaps in the calls.
    // - Proof: the player whose server entity id equals the fresh sample's id. The game derives a
    //   player's entity id from the session handle, (handle & 3Fh) + 1, with the same function
    //   (0x3BB1A0) for LocalPlayerData and for the server's own player lookups. A position can
    //   only veto it: never when our sample is more than 20 m away (once positions have matched),
    //   and while hosting not before the player with our id was within 3 m once (idProven).
    // - Without a fresh sample (feed gaps), solo keeps the player proven in this world (10 s at
    //   most when world changes are not detected). While hosting, or within 10 min of a second
    //   player, only for 1 s.
    // - A fresh sample always beats a kept identity.
    // - After a fresh ring eviction (PlayerRing::Overflowed) or during a world conflict: nobody.
    LocalResult IdentifyLocalPlayer(const PlayerRing& ring, std::uint32_t now, const LocalEvidence& evidence, LocalHistory& history);

    // Host-mode drop attribution (docs/loot-menu.md 2.1): a DROP item is extended only when it is
    // nearer to the local player than to every other player seen in the last 2 s.
    bool DropNearestToLocal(const std::int64_t* item, const std::int64_t* local, const std::int64_t (*others)[3], int otherCount);

    // Distance in metres between two int64 32.32 fixed-point positions.
    double FixedDistance(const std::int64_t* a, const std::int64_t* b);

    extern PlayerRing g_ring;
    extern LooseCache g_looseCache; // touched only by the g_passOwner thread

    // Row (0..3) a loose class counts for: ground items always 0; drops 1 when row 2 is effective,
    // else 0 (row 1 covers drops too).
    int LooseRow(LooseClass cls, std::uint32_t effective);

    // Resets per-session hook state (cache, ring, counters). Worker only, while not armed.
    void ResetHookState();
}

// Hook entry points (the stubs call these through absolute pointers).
extern "C" void LootMagnetWrapper(void* record, std::uintptr_t holdE);
// distance = the magnet's own distance to the item (xmm7). Returns 0 when it is not extended.
extern "C" float LootExtRangeA(void* record, void* entity, std::uint32_t id, float distance);
extern "C" int LootNearDecision(std::uint32_t id);
