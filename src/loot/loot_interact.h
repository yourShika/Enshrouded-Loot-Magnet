#pragma once

// Post-magnet pass for plants (row 1; planted crops only while E is held), enemy corpses (row 3) and world chests (row 4):
// docs/loot-menu.md 2.2.2, 2.3, 2.4. Only the game's own events are emitted
// (AcceptOfferedInteractionEvent, LootInteractionEvent); no item or inventory memory is written.
// The state machine (Step), the lock rule and the tables are pure and tested offline.

#include "loot/loot_magnet.h"
#include "loot/loot_tables.h"

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace LootInteract
{
    // Kill switches (docs/loot-menu.md 2.6 item 8). Set to false if the in-game full-inventory
    // tests T7 (plants) or T5 (chests) show item loss; the row (part) then shows reason 5
    // "Nicht sicher - deaktiviert". There is none for corpses: row 3 only ever sends the same event
    // as the game's E press, at most once per body.
    constexpr bool kPlantsAllowed = true;
    constexpr bool kChestsAllowed = true;

    // Which query returned the entity. Chests are admitted from the Inventory query only. Its
    // filter tests the entity's current component bits, so it also finds chests whose Inventory
    // the game adds when they spawn (88 of 108 templates, docs/loot-menu.md 2.4). A chest without
    // an Inventory must never get an event: immediate_loot_action would give out its
    // DefaultInventory and empty nothing.
    enum QuerySource : std::uint8_t { kFromInventory = 1, kFromDestroyOnLoot = 2, kFromDeadMarker = 3 };

    enum Kind : std::uint8_t { kKindNone = 0, kKindCorpse = 1, kKindCreature = 2, kKindPlant = 3, kKindChest = 4 };

    // Template lookup by raw GUID bytes (binary search over LootTables::kTemplates).
    // Every item that a plant can give (3, 0 = none), or nullptr: nobody knows.
    const std::uint32_t* PlantItems(std::uint16_t tmpl);
    const LootTables::TemplateEntry* FindTemplate(const std::uint8_t* guid16);
    // Bait a player threw to tame an animal (LootTables::kThrownBaits): a loose item that rows 1
    // and 2 leave alone.
    bool IsThrownBait(const std::uint8_t* guid16);

    // Allow-list decision for one query result. rows = effective row bits; plantsAllowed and
    // chestsAllowed are the kill switches. Tameable/pet animals are always refused, and ripe crops
    // unless harvest is set (the player holds E); cropRefused = it is such a crop.
    Kind Admit(const LootTables::TemplateEntry* entry, QuerySource source, std::uint32_t rows, bool plantsAllowed,
        bool chestsAllowed, bool& cropRefused, bool harvest = false);
    bool IsCrop(const LootTables::TemplateEntry* entry);

    // What the pass needs before any event (docs/loot-menu.md 9.11). Which of these rights E needs
    // depends on the build zone and the target, and the pass can't tell. So it needs all three.
    constexpr std::uint8_t kPassRights = LootPlan::kRightAccessInventories | LootPlan::kRightEditBase | LootPlan::kRightEditWorld;
    bool MayLoot(const LootRuntime::Rights& rights);

    // docs/loot-menu.md 2.4 runtime check 3. Whatever isn't known counts as locked.
    // - known: the world knows both lock types. present: the chest has an InteractionLock.
    // - lock: its data. dynamic: its DynamicInteractionLock, nullptr = it has none.
    bool ChestLockOk(bool known, bool present, const std::uint8_t* lock, const std::uint8_t* dynamic, const LootRuntime::Rights& rights);

    // ---- what is known about one entity in this pass ----

    enum LockState : std::uint8_t
    {
        kLockUnknown = 0, // not asked, or the answer cannot be trusted
        kLockNo = 1,
        kLockYes = 2,     // the entity has a RandomLootLock: its random loot was rolled
    };

    struct Observation
    {
        bool offerPresent = false;
        std::uint8_t active2D = 0;     // isOffered
        std::uint8_t state2E = 0;      // isDisabled (not "empty": docs/loot-menu.md 9.10)
        std::uint32_t currentId = 0;   // [offer+0x28]
        std::uint32_t owner = 0;       // [offer+0x18]
        std::uint32_t acceptedId = 0;  // [offer+0x24]
        bool lockOk = true;            // chests only: ChestLockOk
        bool foreignOwner = false;     // [offer+0x18] is another player seen by the magnet (a guest has it open)
        // Bodies and chests.
        bool inventory = false;        // own Inventory now
        bool pickupKnown = false;      // the world knows both pickup components
        bool pickupItem = false;       // one of them now (the game's magnet takes such a body itself)
        bool setupDone = false;        // InventorySetup.isInitialized
        bool dead = true;              // surely no Actor, or its state is Dead: otherwise no random loot is rolled
        LockState lock = kLockUnknown;
    };

    // The rule for every event to a body. Never false for an ordinary body for longer than its
    // setup takes (a few server ticks).
    bool BodyReady(const Observation& o);
    // The same for a chest's offer, without the roll.
    bool ChestReady(const Observation& o);
    // A chest's loot event needs proof of the roll in the same pass. fixedLoot = kFlagFixedLoot;
    // everything else, unknown templates included, counts as random.
    bool ChestRolled(bool fixedLoot, LockState lock);
    bool IsFixedLoot(const LootTables::TemplateEntry* entry);

    enum Phase : std::uint8_t
    {
        kPhaseOffer = 0,     // first seen: wait until it may be accepted
        kPhaseAccepted = 1,  // accept sent; wait for ownership, then one loot event
        kPhaseDone = 2,      // until 10 s unseen; a handled entity stays done (HandledRecord)
    };

    // Why an entity became kPhaseDone. Log only.
    enum EndReason : std::uint8_t
    {
        kEndNone = 0,
        kEndLootSent,      // the one loot event was sent
        kEndSendFailed,    // the game gave no event to fill; never retried
        kEndNotAccepted,   // the accept was not confirmed
        kEndOfferChanged,  // somebody else's accept (the player's own E too), or a new offer
        kEndOtherPlayer,
        kEndTimeout,       // never ready in time (bodies: 30 s of passes)
        kEndNotRolled,     // no RandomLootLock: random chest, or a body and the player has a list
        kEndDisabled,      // chest disabled or locked after the accept
        kEndOfferGone,
        kEndHandled,       // the record says an event was already tried
        kEndRecordFull,
        kEndUnseen,        // 10 s of passes without it; placed corpses also: 10 s without a pass
        kEndGone,          // the entity no longer exists
        kEndWorldChange,
        kEndExcluded,      // left because of the player's exclusion list
        kEndCount
    };

    enum AttemptSeen : std::uint8_t
    {
        kSeenOffer = 1, kSeenInventory = 2, kSeenPickupItem = 4, kSeenSetupDone = 8, kSeenDead = 16, kSeenLockOk = 32,
        kSeenPickupKnown = 64
    };

    // When something happened to a target, in ms after it came into reach.
    enum AttemptTime : int { kAtReady = 0, kAtAccept, kAtConfirm, kAtRoll, kAtLoot, kAttemptTimes };

    // What the log says about one entity (plain data, part of Tracked).
    struct AttemptInfo
    {
        std::uint32_t world;       // server world generation
        std::uint32_t acceptTick;  // game tick of the last accept, 0 = none or unknown
        std::uint32_t lootTick;
        std::uint32_t acceptedId;
        std::uint32_t offerId;     // currentId at the last look
        float pos[3];
        std::uint8_t source;       // QuerySource
        std::uint8_t active2D, state2E;
        std::uint8_t seen;         // AttemptSeen bits at the last look
        std::uint8_t lock;         // LockState
        std::uint8_t end;          // EndReason
        std::uint8_t bypassByte;   // [event+0x78] as sent: always 0
        std::uint8_t player;       // number of the player's entry, from 1
        std::uint8_t firstReady;   // it was ready at the first look
        std::uint32_t at[kAttemptTimes]; // ms + 1, 0 = not yet
        std::uint32_t queueMs;     // waited for other targets of this player
        std::uint32_t budgetMs;    // waited because the events of the game ticks were used up
    };

    struct Tracked
    {
        std::uint32_t id;
        std::uint32_t firstSeenMs;     // info.at counts from here: changes only together with it
        std::uint32_t limitMs;         // bodies, plants: start of the 30 s
        std::uint32_t lastLookMs;      // bodies: when it was last in reach
        std::uint32_t lastSeenMs;
        std::uint32_t lastActionMs;
        std::uint32_t confirmedMs;     // first pass that saw our accept confirmed
        std::uint32_t sentId;
        std::uint32_t passSeq;
        std::uint16_t tmpl;            // index into LootTables::kTemplates
        std::uint8_t kind;
        std::uint8_t phase;
        std::uint8_t accepts;
        std::uint8_t loots;
        std::uint8_t passes;           // passes in a row that met the rule (saturates); starts again at each phase
        std::uint8_t confirmed;        // confirmedMs is set
        std::uint8_t wait;             // could act at the last look, but no event was left (WaitFor)
        std::uint8_t ownSeen;          // crops: ownId and ownMs are set
        std::uint32_t ownId;           // crops: accept of this player that is not the mod's, and
        std::uint32_t ownMs;           // when it was first seen
        std::int64_t place[3];         // where it was first in reach
        AttemptInfo info;
    };

    enum ActionType : std::uint8_t { kActNone = 0, kActAccept = 1, kActLoot = 2 };

    struct Action
    {
        ActionType type = kActNone;
        std::uint32_t id = 0; // accept: offer id to send; loot: accepted id
    };

    enum WaitFor : std::uint8_t { kWaitNone = 0, kWaitQueue = 1, kWaitBudget = 2 };

    struct StepConfig
    {
        std::uint32_t extraDelayMs = 0; // bodies that were seen before they were ready
        bool fastSecondPhase = false;  // bodies: loot event as soon as the roll is proven
        bool needRoll = false;         // bodies: no loot event without the proof (the player has a list)
        bool fixedLoot = false;        // chests: kFlagFixedLoot
    };

    // Timing (docs/loot-menu.md 2.2.2-2.4, 9.10). All of it runs on the pass clock: each pass adds
    // the real time since the last one (g_clockUs), but at most kMaxPassStepMs. So a wait needs real
    // time and server passes, and a pause or an open menu cannot use it up.
    // An ordinary body that is ready at the first look is accepted in the third game tick.
    constexpr std::uint32_t kMaxPassStepMs = 200;
    constexpr std::uint8_t kMinPasses = 3;             // in a row, before the accept and again before the loot event
    constexpr std::uint32_t kPhase2DelayMs = 500;      // loot >= 500 ms after accept
    constexpr std::uint32_t kAcceptTimeoutMs = 2000;   // plants, chests: accept not confirmed -> done
    constexpr std::uint32_t kRollWaitMs = 2000;        // proof of the roll at most this long after the confirmation
    constexpr std::uint32_t kCorpseAcceptGapMs = 3000; // corpse accept retries >= 3 s apart
    constexpr std::uint32_t kCorpseMaxAccepts = 3;
    constexpr std::uint32_t kCorpseTotalMs = 30000;
    constexpr std::uint32_t kUnseenExpireMs = 10000;
    // Ripe crops (docs/loot-menu.md 2.2.3). A short press of E is for whatever the player looks at.
    constexpr std::uint32_t kHarvestHoldMs = 400;      // the key must be held this long
    constexpr std::uint32_t kMaxKeyStepMs = 100;       // one call counts for this much of it at most
    constexpr std::uint32_t kKeyGapMs = 500;           // without a call for this long, it starts again
    constexpr std::uint32_t kOwnPressMs = 1000;        // a crop that the player's own E has just accepted is his
    constexpr std::uint32_t kCropsAtOnce = 32;         // in progress per player
    constexpr std::uint8_t kCropMaxAccepts = 3;        // the player's own E may have taken the first one back
    constexpr std::uint32_t kCropsYieldMs = 500;       // so long crops leave an event per game tick to other targets that wait
    constexpr std::uint32_t kAwayMs = 300;             // bodies: this long out of reach = the player left

    // One decision for one tracked entity, at most one action. A loot event is returned at most
    // once per Tracked and always ends it. now = pass clock.
    Action Step(Tracked& t, const Observation& o, std::uint32_t now, std::uint32_t playerId, const StepConfig& config);
    // Before Step, for a crop without an accept of ours: did the player's own E accept it just now?
    // An accept of ours would take that one back.
    bool OwnPress(Tracked& t, const Observation& o, std::uint32_t now, std::uint32_t playerId);
    // Before Step, for a body in reach. missed = it was not looked at in the pass before this one:
    // the ready passes start again, but no wait does. After kAwayMs, the 30 s start again too, and
    // an attempt that was given up gets another one. True: so it did.
    bool Return(Tracked& t, std::uint32_t now, bool missed);
    // Given up without a loot event (kEndTimeout, kEndNotAccepted): not handled, only left for now.
    bool GaveUp(const Tracked& t);

    // 256-slot tracked-entity table (linear probing, 10 s unseen expiry on the pass clock).
    class TrackedTable
    {
    public:
        static constexpr std::uint32_t kSize = 256;
        static constexpr std::uint32_t kProbes = 32;
        // Called before an entry is dropped or replaced (the log line of an unfinished attempt).
        using DropFn = void (*)(Tracked& t, EndReason reason);
        void Clear(DropFn onDrop = nullptr);
        // Finds or inserts (kind/firstSeen set on insert, passSeq 0). nullptr when the table is full.
        // Another template under a known id is another entity.
        Tracked* Touch(std::uint32_t id, Kind kind, std::uint16_t tmpl, std::uint32_t now, DropFn onDrop = nullptr);
        // The game confirmed that this entity is gone (or reason). Another template under its id stays.
        void Forget(std::uint32_t id, std::uint16_t tmpl, DropFn onDrop = nullptr, EndReason reason = kEndGone);
        const Tracked* Find(std::uint32_t id, std::uint16_t tmpl, std::uint32_t now) const; // nullptr = not in the table
        Tracked& At(std::uint32_t slot) { return m_slots[slot]; }
        // Drops expired entries of a few slots per call.
        void Sweep(std::uint32_t now, DropFn onDrop);
        std::uint32_t LiveCount(std::uint32_t now) const;

    private:
        static std::uint32_t Hash(std::uint32_t id) { return (id * 2654435761u) >> 24; }
        static bool Expired(const Tracked& t, std::uint32_t now) { return t.id != 0 && now - t.lastSeenMs > kUnseenExpireMs; }
        Tracked m_slots[kSize] = {};
        std::uint32_t m_sweep = 0;
    };

    // ---- what was already handled in this server world (docs/loot-menu.md 9.10) ----

    enum Claim : int
    {
        kClaimOk,      // recorded; the event may be sent now
        kClaimHandled, // an event was already tried
        kClaimFull,    // no room: no event
    };

    // Shared by all players: one owner per source. The player who sent the first event keeps it
    // (session); nobody else gets an event for it, also when his list left it.
    // Bodies and looted plants by entity id and template, chests by template and by id or place. An
    // entry is made before the first event and is the last word on a second one, whatever the state
    // machine says. Nothing is ever evicted: when a list is full, new entities of that kind get no
    // event.
    // - Bodies and plants leave the list only when the game's lookup says that the entity is gone,
    //   or that another template has its id. So it holds the ones that still exist.
    // - Except corpse containers placed in the world (LootPlan::kSceneIdBit): for them, that only
    //   means "not loaded". They never leave the list within a world, and the load count in their
    //   id doesn't count. If they were unloaded, or no pass ran for 10 s, they get no more events.
    // - Chests never leave it within a world, and no place is ever forgotten. Chests can fall and
    //   slide: every place where the record sees a handled chest gets an entry, too. An entry can
    //   only block events, so a wrong match leaves a chest to the player.
    // Plain scans of compact arrays, for a newly tracked entity, before an event and for a few
    // chests per pass.
    class HandledRecord
    {
    public:
        static constexpr int kBodies = 4096;
        static constexpr int kChests = 4096;

        struct Body
        {
            std::uint64_t session; // PlayerPolicy::sessionKey of its owner
            std::uint32_t id;
            std::uint32_t sentId;  // of the last accept
            std::uint16_t tmpl;
            std::uint8_t accepts;
            std::uint8_t done : 1;   // no more events. 0 = accepted, and left before it ended (accepts > 0) or given up
            std::uint8_t loaded : 1; // 0 = a placed corpse that was not there when we last looked
        };
        struct Chest
        {
            std::int64_t pos[3];
            std::uint32_t id;      // 0 = none
            std::uint16_t tmpl;
            std::uint8_t looted;   // the loot event was tried, or this is only another id or place
            std::uint8_t loaded;   // the id was there when we last looked
        };

        void Clear();
        // Of an entity that is loaded. A placed corpse with another load count is done, and keeps
        // the new id.
        Body* FindBody(std::uint32_t id, std::uint16_t tmpl);
        // By id or place. A match also keeps the id and the place. nullptr = not handled, nothing
        // is kept then.
        // - Entities placed in the world (LootPlan::kSceneIdBit) keep their id, except for the load
        //   count. So it is used wherever they are, and also while they are not loaded.
        // - For others, the id is only used while they are loaded. If such a chest has random loot
        //   (or is unknown), its height doesn't count: it may have fallen with nobody looking.
        Chest* FindChest(std::uint32_t id, std::uint16_t tmpl, const std::int64_t* pos);

        // Before an accept or the loot event. Bodies: up to kCorpseMaxAccepts accepts until the loot
        // event, which is allowed once (plants too). Chests: one accept, then one loot event.
        Claim ClaimBody(std::uint32_t id, std::uint16_t tmpl, bool loot, std::uint32_t sentId, std::uint64_t session);
        void EndBody(std::uint32_t id, std::uint16_t tmpl, std::uint64_t session); // it gets no more events, if it is his
        // His accepts led to nothing: they don't count any more. It stays his.
        void ReleaseBody(std::uint32_t id, std::uint16_t tmpl, std::uint64_t session);
        Claim ClaimChest(std::uint32_t id, std::uint16_t tmpl, const std::int64_t* pos, bool loot);

        // What lives under an id now, for Sweep. kGone = nothing, or another template. If it is
        // placed in the world, that only means "not loaded". place (chests only, else nullptr):
        // where, or nullptr if it can't be read.
        enum Alive : int { kSame, kGone, kUnknown };
        using AliveFn = Alive (*)(void* context, std::uint32_t id, std::uint16_t tmpl, const std::int64_t** place);
        using GoneFn = void (*)(void* context, std::uint32_t id, std::uint16_t tmpl);
        // Checks a few entries of each list per call, and all unfinished placed corpses.
        void Sweep(AliveFn alive, GoneFn gone, void* context);
        // After 10 s without a pass: the unfinished placed corpses get no more events. With 4 loads
        // in that time, they have the same id again.
        void EndPlaced(GoneFn gone, void* context);

        int BodyCount() const { return m_bodyCount; }
        int ChestCount() const { return m_chestCount; }
        bool BodiesFull() const { return m_bodiesFull; } // an entity was refused in this world
        bool ChestsFull() const { return m_chestsFull; }

    private:
        static bool UnfinishedPlaced(const Body& body);
        void AddChest(const std::int64_t* pos, std::uint32_t id, std::uint16_t tmpl);
        Body m_bodies[kBodies] = {};
        Chest m_chests[kChests] = {};
        int m_bodyCount = 0, m_chestCount = 0;
        int m_bodySweep = 0, m_chestSweep = 0;
        bool m_bodiesFull = false, m_chestsFull = false;
    };
    constexpr int kRecordSweep = 2;                        // lookups for each list per pass
    constexpr int kRecordSweepSkip = 64;                   // entries of each list looked at per pass
    constexpr std::int64_t kChestSamePlace = 1ll << 31;    // 0.5 m (32.32 fixed point), per axis
    constexpr std::int64_t kChestNewPlace = 1ll << 30;     // 0.25 m: farther from every known place is a new one
    constexpr std::uint32_t kChestPlaces = 4;              // chests in the box per pass whose place is kept up to date

    constexpr std::uint32_t kResultsPerQuery = 64;
    constexpr std::uint32_t kResultsInField = 4096;    // DestroyOnLoot, while crops are harvested
    constexpr std::uint32_t kEventsPerPass = 2;
    constexpr std::uint32_t kPassIntervalMs = 100;

    // ---- what happened after a loot event (log only: never repeats or blocks anything) ----

    struct Slot
    {
        std::uint32_t id, count, instance;
        bool Empty() const { return id == 0 || count == 0; }
    };
    static_assert(sizeof(Slot) == LootPlan::kSlotSize, "inventory slot");

    enum Result : std::uint8_t
    {
        kResNone = 0,  // still waiting
        kResGone,      // the entity no longer exists; says nothing about the items
        kResEmpty,     // all slots are empty (the line has the counts from just before)
        kResSome,      // not empty, but the slots changed
        kResSame,      // the slots did not change
        kResThere,     // loose items and plants: still there after 2 s
        kResUnknown,   // the slots could not be compared
        kResDropped,   // not checked: no calls for 1 s, another world, or no room
        kResCount
    };
    static_assert(kResCount == LootRuntime::kResults, "RowTotals::results");

    Result CompareSlots(const Slot* before, const Slot* after);

    // One line for the worker's log.
    struct AttemptLine
    {
        std::uint32_t id;
        std::uint32_t sentId;
        std::uint16_t tmpl;
        std::uint8_t kind;
        std::uint8_t accepts;
        std::uint8_t loots;
        std::uint8_t result;       // Result, kResNone = no loot event
        std::uint8_t haveBefore, haveAfter;
        std::uint32_t resultTick;
        std::uint32_t resultMs;    // real time from the loot event to the result
        std::uint32_t before[LootPlan::kSlotCount], after[LootPlan::kSlotCount]; // counts
        AttemptInfo info;
    };
    // "attempt kind=corpse tmpl=.. ..." without a prefix; returns out.
    const char* FormatAttempt(const AttemptLine& line, char* out, std::size_t size);

    // Written by the pass owner, read by the worker. Full: the line is counted as lost.
    class AttemptRing
    {
    public:
        static constexpr std::uint32_t kSize = 64;
        void Push(const AttemptLine& line);
        bool Pop(AttemptLine& line);
        std::uint32_t Lost() const { return m_lost.load(std::memory_order_relaxed); }

    private:
        AttemptLine m_lines[kSize] = {};
        std::atomic<std::uint32_t> m_head{ 0 }, m_tail{ 0 }, m_lost{ 0 };
    };
    extern AttemptRing g_attempts;
    // How many lines the worker writes per game session: attempts, and bodies and chests that got
    // no event (each with its own limit, and each entity only once per reason).
    constexpr std::uint32_t kAttemptLogMax = 400;
    constexpr std::uint32_t kNoEventLogMax = 60;
    struct AttemptLimit
    {
        struct Written
        {
            std::uint32_t world, id;
            std::uint16_t tmpl;
            std::uint8_t end;
        };
        std::uint32_t attempts = 0;
        std::uint32_t noEvent[2] = {}; // bodies, chests
        std::uint32_t skipped = 0;     // over a limit
        std::uint32_t repeated = 0;    // the same "no event" line again
        Written written[2][kNoEventLogMax] = {};
        static bool IsAttempt(const AttemptLine& line) { return line.accepts != 0 || line.loots != 0; }
        bool Allow(const AttemptLine& line); // counts it
    };

    struct Probe
    {
        bool gone = false;
        bool slotsRead = false;
        Slot slots[LootPlan::kSlotCount] = {};
    };
    using ProbeFn = void (*)(void* context, std::uint32_t id, std::uint16_t tmpl, bool slots, Probe& out);

    // Entities a loot event was sent for, checked at 10 Hz in the calls of that player. Every Add
    // counts exactly one result into g_rowTotals.
    // - Loose items and plants: gone, or still there after 2 s.
    // - Bodies and chests: gone, or all slots empty in a later game tick, else compared after 2 s.
    //   Neither +0x2E nor a missing entity counts as looted.
    // After a gap in the calls (pause, menu, other world) the pending checks are dropped: an entity
    // missing then proves nothing.
    class ResultTable
    {
    public:
        static constexpr int kSize = 32;
        void Clear(); // pending checks are dropped
        // line = nullptr for a loose item or plant; otherwise it is logged with the result.
        void Add(std::uint32_t id, std::uint8_t row, std::uint16_t tmpl, const AttemptLine* line, const Slot* before,
            std::uint32_t now, std::uint32_t tick);
        void Check(std::uint32_t now, std::uint32_t tick, ProbeFn probe, void* context);
        int Pending() const { return m_count; }

    private:
        struct Item
        {
            std::uint32_t id;
            std::uint32_t sentMs;
            std::uint32_t sentTick;
            std::uint16_t tmpl;
            std::uint8_t row;
            bool slots;               // a body or chest: line and before are valid
            Slot before[LootPlan::kSlotCount];
            AttemptLine line;
        };
        static void Finish(const Item& item, Result result, std::uint32_t now, std::uint32_t tick);
        Item m_items[kSize] = {};
        int m_count = 0;
        std::uint32_t m_lastCheck = 0;
    };
    constexpr std::uint32_t kResultMs = 2000;
    constexpr std::uint32_t kResultGapMs = 1000;
    constexpr std::uint32_t kResultCheckMs = 100;
    int RowOf(Kind kind); // plants 0, corpses/creatures 2, chests 3

    // Box half-extent of the pass: largest effective pass-row radius + 2 m.
    float PassHalfExtent(std::uint32_t rows, bool plantsAllowed, bool chestsAllowed, float groundR, float corpseR, float chestR);

    // ---- everything that is remembered about one player ----

    constexpr int kMaxPlayers = 16;
    struct PlayerState
    {
        std::uint32_t playerId = 0;   // entity id, 0 = free
        std::uint64_t sessionKey = 0; // PlayerPolicy::sessionKey
        std::uint32_t lastUseMs = 0;
        std::uint32_t lastExtTick = 0;     // the last extended call: real time and game tick
        std::uint32_t lastExtGameTick = 0;
        bool itemsWait = false;            // it held items back (LootRuntime::TakeWait)
        bool lastCallExt = false;          // with the key held, never two extended calls in a row
        std::uint32_t lastPassTick = 0; // of the last pass with area queries
        std::uint32_t passSeq = 0;      // passes in this world, 0 = none yet
        std::uint64_t passClockUs = 0;
        std::uint64_t lastPassUs = 0;   // g_clockUs and game tick of the last one
        std::uint32_t lastGameTick = 0;
        std::uint32_t bodies = 0;       // in reach at the last look, and not finished
        std::uint32_t cropsOpen = 0;    // ripe crops in progress at the last look
        std::uint32_t keyHeldMs = 0;    // how long the player has held E, 0 = not held (HoldsKey)
        std::uint32_t lastKeyMs = 0;
        std::uint32_t PassClock() const { return static_cast<std::uint32_t>(passClockUs / 1000); }
        std::uint32_t chestTurn = 0;    // the first chest in the box whose place is kept in the next pass
        LootRuntime::LooseCache loose;
        TrackedTable tracked;
        TrackedTable crops;             // apart, so that a field never takes the place of other targets
        ResultTable results;
    };
    extern PlayerState g_players[kMaxPlayers]; // owner thread only (LootRuntime::g_passOwner)

    // The entry of a player, a new one if needed. Another sessionKey empties it first: what was
    // seen and planned belongs to somebody else. nullptr = no entry free: vanilla.
    PlayerState* FindPlayer(std::uint32_t playerId, std::uint64_t sessionKey, std::uint32_t now);
    constexpr std::uint32_t kPlayerUnusedMs = 1000; // then another player may get the entry

    // Accept and loot events that all players together may still send in this game tick.
    std::uint32_t EventsLeft(std::uint32_t tick);

    // The pass itself (wrapper thread, owner flag held, only with LootCore::kCollect). Uses the
    // position and game tick of the call (0 when world changes are not detected; otherwise a second
    // pass in the same tick does nothing). The policy is asked again right before each event.
    // Never throws. A fault switches the pass off; one in the RandomLootLock query only row 4.
    // Without kPassRights it sends nothing, but still keeps the records up to date.
    // area = with the queries around the player. Without them, only the bodies of the last look are
    // looked at again, by id. Every target is looked at, also when no event is left. Then those that
    // can act get the events: the nearest first, on a tie the one that was ready first, ripe crops
    // after everything else. The last
    // event of a pass is kept for a loot event that is due.
    // harvest = ripe crops too. Without it, only those are finished that already have an accept.
    void InteractPass(const LootCore::MagnetCall& call, const LootCore::PlayerPolicy& policy, PlayerState& player, bool area = true,
        bool harvest = false);
    // In every call: true once the player has held E for kHarvestHoldMs. known = the key can be read.
    bool HoldsKey(PlayerState& player, bool held, bool known, std::uint32_t now);
    // Which pass this call gets: with queries every kPassIntervalMs, in between only if a body waits.
    void RunPasses(const LootCore::MagnetCall& call, const LootCore::PlayerPolicy& policy, PlayerState& player);
    using ClockFn = std::uint64_t (*)();
    extern ClockFn g_clockUs; // QueryPerformanceCounter in microseconds; the tests have their own
    // After the pass. Guarded; a fault only stops these checks.
    void CheckResults(const LootCore::MagnetCall& call, PlayerState& player);

    // Tells g_seen about an item, for "last seen" lists.
    void NoteSeen(std::uint32_t playerId, std::uint32_t itemId, std::uint32_t amount, int row, LootFilter::Verdict verdict,
        std::uint32_t now);

    void ResetPlayers(); // another server world, or arming: players and the record
    extern HandledRecord g_handled;  // owner thread only
    extern std::atomic<std::uint32_t> g_handledBodies; // entries of the record after the last pass
    extern std::atomic<std::uint32_t> g_handledChests;
    extern std::atomic<std::uint32_t> g_recordsFull;   // bit 0 = bodies and plants, bit 1 = chests
}
