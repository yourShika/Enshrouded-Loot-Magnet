#include "loot/loot_magnet.h"
#include "loot/loot_engine.h"
#include "loot/loot_interact.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace LootRuntime
{
    GameFns g_fns;
    LootPlan::RecordOffsets g_offsets;
    LootPlan::ListLayout g_list;
    PassChecks g_passChecks;
    std::uint32_t g_playerPosOffset = 0;
    FrameLayout g_frame;
    LootPatch::StubData* g_data = nullptr;
    MagnetFn g_trampoline = nullptr;

    LootCore::PolicyFn g_policy = nullptr;
    int g_maxPlayers = 1;
    std::uint32_t g_eventsPerTick = 2;
    void (*g_seen)(std::uint32_t playerId, const LootEngine::SeenItem& item) = nullptr;

    std::atomic<std::uint32_t> g_passThrough{ 0 };
    std::atomic<std::uint32_t> g_looseInstalled{ 0 };
    std::atomic<std::uint32_t> g_passEnabled{ 0 };
    std::atomic<std::uint32_t> g_plantsAllowed{ 0 };
    std::atomic<std::uint32_t> g_debug{ 0 };

    std::atomic<std::uint32_t> g_serverCalls{ 0 }, g_clientCalls{ 0 };
    std::atomic<std::uint32_t> g_lastServerTick{ 0 }, g_lastClientTick{ 0 };
    std::atomic<std::uint32_t> g_unknownRoles{ 0 };
    std::atomic<std::uint32_t> g_worldLockBusy{ 0 };
    std::atomic<std::uint32_t> g_worldGeneration{ 0 };
    std::atomic<std::uint32_t> g_worldConflictTick{ 0 };
    std::atomic<std::uint32_t> g_entryFaults{ 0 };
    std::atomic<std::uint32_t> g_looseFaults{ 0 };
    std::atomic<std::uint32_t> g_passFaults{ 0 };
    std::atomic<std::uint32_t> g_passLatchedOff{ 0 };
    std::atomic<std::uint32_t> g_lockQueryOff{ 0 };
    std::atomic<std::uint32_t> g_rightsOff{ 0 };
    std::atomic<std::uint32_t> g_rightsSeen{ 0 };
    std::atomic<std::uint32_t> g_missingAccessors{ 0 };
    std::atomic<std::uint32_t> g_inputOff{ 0 };
    std::atomic<std::uint32_t> g_overlapSeen{ 0 };
    std::atomic<std::uint32_t> g_skippedSources{ 0 };
    std::atomic<std::uint32_t> g_itemReadOff{ 0 };
    std::atomic<std::uint32_t> g_filterGamePickup{ 1 }, g_protectStacks{ 1 }, g_shelfRays{ 0 }, g_fastSecondPhase{ 0 };
    std::atomic<std::uint32_t> g_raysInstalled{ 0 }, g_partialInstalled{ 0 };
    std::atomic<std::uint32_t> g_watchFull{ 0 };
    volatile LONG g_passOwner = 0;

    Counters g_counters;
    RowTotals g_rowTotals[4];
    std::atomic<std::uint32_t> g_resultsOff{ 0 };
    std::atomic<std::uint32_t> g_looseTotals[kLooseTotals];
    LooseRing g_looseRing;
    TimingSlot g_timing[kTimingSlots];
    PlayerRing g_ring;

    namespace
    {
        std::atomic<std::uint32_t> g_tablesWorld{ 0 }; // world generation of the players' tables; written by the owner
        volatile LONG g_callsInside = 0;               // server-world calls of the magnet that run right now

        // World state of the server calls, behind a try-lock held for a few stores. The game was
        // only seen running the system on one thread, so it is free in practice; a call that cannot take it runs
        // vanilla and leaves no evidence.
        volatile LONG g_worldLock = 0;
        WorldTracker g_tracker;

        // The extended call that runs right now, there is only one. Its thread is StubData::extThread
        // and has the owner flag.
        struct ExtendedCall
        {
            LootCore::MagnetCall call;
            LootCore::PlayerPolicy policy;
            LooseCache* cache;                          // of its player
            LootInteract::ResultTable* results;
            std::int64_t others[PlayerRing::kSlots][3]; // positions of the other players
            int otherCount;
            std::uint32_t candidates;
            Rights rights;                             // what MayExtendCall read
            LooseTry attempt;                          // the item in the scratch slot
        };
        ExtendedCall g_ext;

        // The rules of one running call, by thread and not by the owner flag: they also hold while
        // two calls overlap. Slot i belongs to StubData::wholeOnly[i].
        struct PlayerTakes;
        struct Watch
        {
            volatile LONG thread; // 0 = free
            LootCore::MagnetCall call;
            std::uint64_t sessionKey;
            PlayerTakes* takes;   // nullptr = no entry: with the whole-stack rule nothing is taken in this call
            bool noteOnly;        // the key is held and the call isn't extended: the game decides, but its takes are remembered and wait for the mod's
            bool held;            // an item had to wait in this call
        };
        Watch g_watches[LootPatch::kWatchSlots];

        Watch* FindWatch(DWORD thread)
        {
            for (Watch& watch : g_watches)
                if (watch.thread == static_cast<LONG>(thread))
                    return &watch;
            return nullptr;
        }

        // The last take of each player, his for as long as he plays. A running call owns the entry through
        // `busy`; the interlocked changes of it hand everything over to the next call, on whatever thread
        // the game runs it. Entries are found and given away only under g_takesLock.
        struct PlayerTakes
        {
            volatile LONG busy = 0;
            std::uint32_t player = 0, world = 0, usedMs = 0; // 0 = free
            std::uint64_t sessionKey = 0;
            TakeWait wait;
        };
        PlayerTakes g_takes[LootInteract::kMaxPlayers];
        volatile LONG g_takesLock = 0; // held for a few loads and stores

        void VanillaRays(LootPatch::StubData* data)
        {
            data->rayPlayer = LootPatch::kRayVanilla;
            data->rayItem = LootPatch::kRayVanilla;
        }

        // Nothing of the last try stays, and it isn't counted.
        void DropTry(LootPatch::StubData* data)
        {
            g_ext.attempt.id = 0;
            if (data == nullptr)
                return;
            VanillaRays(data);
            data->scratchRange = 0.0f;
            data->scratchId = 0;
            data->stage = 0;
        }
    }

    std::uint64_t QpcNow()
    {
        LARGE_INTEGER counter{};
        QueryPerformanceCounter(&counter);
        return static_cast<std::uint64_t>(counter.QuadPart);
    }

    void AddTiming(int slot, std::uint64_t ticks)
    {
        if (slot < 0 || slot >= kTimingSlots)
            return;
        TimingSlot& s = g_timing[slot];
        s.calls.fetch_add(1, std::memory_order_relaxed);
        s.total.fetch_add(ticks, std::memory_order_relaxed);
        std::uint64_t previous = s.max.load(std::memory_order_relaxed);
        while (ticks > previous && !s.max.compare_exchange_weak(previous, ticks, std::memory_order_relaxed))
        {
        }
    }

    std::uint64_t KnownAccessor(const void* record, std::uint32_t offset, AccessorBit bit)
    {
        std::uint64_t accessor = 0;
        if (offset != 0)
            std::memcpy(&accessor, static_cast<const std::uint8_t*>(record) + offset, sizeof(accessor));
        if (accessor == 0)
            g_missingAccessors.fetch_or(bit, std::memory_order_relaxed);
        return accessor;
    }

    Rights ReadRights(const void* record, std::uint32_t playerId)
    {
        Rights rights;
        if (g_fns.rights != nullptr && record != nullptr && playerId != 0 && g_offsets.basicPlayerInfos != 0 &&
            g_rightsOff.load(std::memory_order_relaxed) == 0)
        {
            __try
            {
                alignas(16) std::uint8_t out[64] = {};
                const void* infos = *reinterpret_cast<const void* const*>(static_cast<const std::uint8_t*>(record) + g_offsets.basicPlayerInfos);
                const std::uint8_t* value = infos != nullptr ? g_fns.rights(out, playerId, infos) : nullptr;
                if (value != nullptr)
                {
                    rights.value = *value;
                    rights.known = true;
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                g_rightsOff.store(1, std::memory_order_relaxed);
            }
        }
        g_rightsSeen.store(rights.known ? kRightsKnown | rights.value : kRightsUnknown, std::memory_order_relaxed);
        return rights;
    }

    bool InputKnown()
    {
        return g_fns.keyHeld != nullptr && g_offsets.playerOptions != 0 && g_offsets.keyInput != 0 &&
            g_inputOff.load(std::memory_order_relaxed) == 0;
    }

    void ReadInput(const void* record, LootCore::MagnetCall& call)
    {
        call.interactHeld = true;
        call.autoCollect = false;
        if (!InputKnown())
            return;
        __try
        {
            const auto* rec = static_cast<const std::uint8_t*>(record);
            const auto* options = *reinterpret_cast<const std::uint8_t* const*>(rec + g_offsets.playerOptions);
            std::uint16_t flags = 0;
            std::memcpy(&flags, options + g_offsets.autoCollect, sizeof(flags));
            call.interactHeld = g_fns.keyHeld(*reinterpret_cast<const void* const*>(rec + g_offsets.keyInput), LootPlan::kInteractKey);
            call.autoCollect = (flags & LootPlan::kAutoCollectBit) != 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g_inputOff.store(1, std::memory_order_relaxed);
        }
    }

    LootFilter::Verdict CheckItem(const LootFilter::ItemFilter* filter, const LooseTry& t)
    {
        return LootFilter::Check(filter, t.source == kItemLive || t.source == kItemTemplate, t.item.itemId);
    }

    LooseClass Classify(bool hasAreaLootOverride, std::uint8_t exclude, bool hasVelocity, float speed, bool hasAreaLoot)
    {
        if (hasAreaLootOverride)
            return exclude != 0 ? kClassVanillaOnly : kClassDrop;
        if (hasVelocity && speed > 0.1f && !hasAreaLoot)
            return kClassDrop;
        return kClassGround;
    }

    float LooseRadius(LooseClass cls, std::uint32_t effective, float groundRadius, float dropsRadius)
    {
        const bool ground = (effective & kRowGroundBit) != 0;
        const bool drops = (effective & kRowDropsBit) != 0;
        switch (cls)
        {
        case kClassDrop:
        {
            float r = 0.0f;
            if (drops)
                r = dropsRadius;
            if (ground && groundRadius > r)
                r = groundRadius;
            return r;
        }
        case kClassGround:
            return ground ? groundRadius : 0.0f;
        default:
            return 0.0f;
        }
    }

    int LooseRow(LooseClass cls, std::uint32_t effective)
    {
        return cls == kClassDrop && (effective & kRowDropsBit) != 0 ? 1 : 0;
    }

    float BoxSizeFor(std::uint32_t effective, float groundRadius, float dropsRadius)
    {
        float r = 0.0f;
        if ((effective & kRowDropsBit) != 0)
            r = dropsRadius;
        if ((effective & kRowGroundBit) != 0 && groundRadius > r)
            r = groundRadius;
        const float box = r + 1.0f;
        return box > 7.0f ? box : 7.0f;
    }

    // ---- LooseCache ----

    void LooseCache::Clear()
    {
        std::memset(m_entries, 0, sizeof(m_entries));
        evictions = 0;
    }

    LooseCache::Entry* LooseCache::Find(std::uint32_t id, std::uint32_t now)
    {
        if (id == 0)
            return nullptr;
        const std::uint32_t start = Hash(id);
        for (std::uint32_t i = 0; i < kProbes; ++i)
        {
            Entry& e = m_entries[(start + i) & (kSize - 1)];
            if (e.id == id && !Expired(e, now))
                return &e;
        }
        return nullptr;
    }

    LooseCache::Entry* LooseCache::Touch(std::uint32_t id, std::uint32_t now, bool& inserted)
    {
        inserted = false;
        if (id == 0)
            return nullptr;
        const std::uint32_t start = Hash(id);
        Entry* freeSlot = nullptr;
        Entry* oldest = nullptr;
        for (std::uint32_t i = 0; i < kProbes; ++i)
        {
            Entry& e = m_entries[(start + i) & (kSize - 1)];
            if (e.id == id)
            {
                if (Expired(e, now))
                {
                    std::memset(&e, 0, sizeof(e));
                    freeSlot = &e;
                    break;
                }
                e.lastSeenMs = now;
                return &e;
            }
            if (freeSlot == nullptr && (e.id == 0 || Expired(e, now)))
                freeSlot = &e;
            if (e.id != 0 && (oldest == nullptr || now - e.lastSeenMs > now - oldest->lastSeenMs))
                oldest = &e;
        }
        Entry* slot = freeSlot;
        if (slot == nullptr)
        {
            slot = oldest;
            ++evictions;
        }
        std::memset(slot, 0, sizeof(*slot));
        slot->id = id;
        slot->firstSeenMs = now;
        slot->lastSeenMs = now;
        inserted = true;
        return slot;
    }

    bool LooseCache::AllowTake(Entry& entry, std::uint32_t now)
    {
        if (entry.taken != 0 && now - entry.lastTakeMs < kRepeatMs)
            return false;
        if (entry.taken < 0xFF)
            ++entry.taken;
        entry.lastTakeMs = now;
        return true;
    }

    namespace
    {
        bool RecentSightBlock(const LooseCache::Entry& entry, std::uint32_t now)
        {
            return entry.sightBlocked != 0 && now - entry.lastSightMs <= kSightRecentMs;
        }

        // The back-off without the quick retries.
        bool MayExtendSlow(const LooseCache::Entry& entry, std::uint32_t now)
        {
            return entry.missed < kMissedExtensions || now - entry.lastExtendMs >= kMissedRetryMs;
        }
    }

    void LooseCache::Approach(Entry& entry, float distance, std::uint32_t now)
    {
        if (distance > kBandResetM)
        {
            entry.band = 0;
            entry.quick = 0;
            entry.rays = 0;
            entry.rayPair = 0;
            return;
        }
        const std::uint8_t band = distance <= kBandM[1] ? 2 : distance <= kBandM[0] ? 1 : 0; // NaN: 0
        if (band <= entry.band)
            return;
        entry.band = band;
        // The tries that are left from the first kMissedExtensions count, too.
        const std::uint8_t used = entry.missed < kMissedExtensions ? entry.missed : static_cast<std::uint8_t>(kMissedExtensions);
        entry.quick = RecentSightBlock(entry, now) ? used : 0;
    }

    bool LooseCache::MayExtend(const Entry& entry, std::uint32_t now)
    {
        // The last condition: not twice in one call. Two extended calls are kExtIntervalMs apart, but
        // this time is taken later in the call and may jitter.
        return MayExtendSlow(entry, now) ||
            (entry.quick != 0 && RecentSightBlock(entry, now) && now - entry.lastExtendMs >= kExtIntervalMs / 2);
    }

    bool LooseCache::NoteExtended(Entry& entry, std::uint32_t now)
    {
        const bool quick = !MayExtendSlow(entry, now) && entry.quick != 0;
        if (quick)
            --entry.quick;
        if (entry.missed < 0xFF)
            ++entry.missed;
        entry.extended = 1;
        entry.lastExtendMs = now;
        return quick;
    }

    LooseCache::Noted LooseCache::NoteOutcome(Entry& entry, const LooseTry& t)
    {
        const std::uint16_t bit = static_cast<std::uint16_t>(1u << t.outcome);
        Noted noted{ (entry.outcomes & bit) == 0, false };
        const bool again = !noted.newItem && entry.outcome == t.outcome;
        const bool worth = t.outcome == kHookNReached ? entry.taken >= 2 : again && t.distance <= kBandM[0];
        noted.log = worth && (entry.logged & bit) == 0;
        if (noted.log)
            entry.logged |= bit;
        entry.outcomes |= bit;
        entry.outcome = t.outcome;
        entry.sightBlocked = ConfirmedSightBlock(t) ? 1 : 0;
        if (entry.sightBlocked != 0)
            entry.lastSightMs = t.tick;
        else
            entry.quick = 0;
        return noted;
    }

    int LooseCache::NextRay(Entry& entry, float distance, std::uint32_t now)
    {
        if (!(distance <= kRayMaxM))
            entry.rayPair = 0;
        else if (RecentSightBlock(entry, now))
        {
            entry.rayPair = entry.rays < kRayTries ? static_cast<std::uint8_t>(1 + entry.rays % 2) : 0;
            entry.rays += entry.rayPair != 0 ? 1 : 0;
        }
        // Else no answer yet, or these heights reached it and it had to wait.
        return entry.rayPair;
    }

    // ---- how far each extended item came ----

    // After hook A, the game stops an extended item in this order: sight (not with AreaLoot),
    // pickup data, EditWorld, EditBase (in a base). Its distance can't stop it at hook B any more,
    // and hook B skips the gate, so only canTake is left then.
    LooseOutcome OutcomeOf(const LooseTry& t, bool rightsTest)
    {
        const bool haveItem = t.source == kItemLive || t.source == kItemTemplate;
        if (t.stage == 2)
            return kHookNReached;
        if (t.stage == 1)
            return !haveItem ? kCanTakeUnknown : t.item.itemId == 0 ? kNoItemId : t.item.amount == 0 ? kCanTakeUnknown
                : t.partial ? kPartialRefused : kInventoryRefused;
        if (t.stage != 0)
            return kStoppedUnknown;
        if (t.source == kItemMissing)
            return kNoPickupData;
        if (!rightsTest || !haveItem || !t.rights.known || (t.rights.value & LootPlan::kRightEditWorld) == 0)
            return kStoppedUnknown;
        if ((t.rights.value & LootPlan::kRightEditBase) == 0)
            return kSightOrBaseRights;
        return t.areaLoot ? kStoppedUnknown : kSightBlocked;
    }

    LooseReason ReasonOf(const LooseTry& t)
    {
        switch (t.outcome)
        {
        case kSightBlocked: return kReasonSightBlocked;
        case kInventoryRefused: return kReasonInventoryFull;
        case kPartialRefused: return kReasonPartialStack;
        case kNoPickupData:
        case kNoItemId:
        case kCanTakeUnknown: return kReasonUnreadable;
        case kHookNReached: return kReasonRepeatFilter;
        default:
            return t.rights.known && (t.rights.value & LootPlan::kRightEditWorld) == 0 ? kReasonNoEditWorld : kReasonUnknown;
        }
    }

    void LooseRing::Push(const LooseTry& line)
    {
        const std::uint32_t head = m_head.load(std::memory_order_relaxed);
        if (head - m_tail.load(std::memory_order_acquire) >= kSize)
        {
            m_lost.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        m_lines[head % kSize] = line;
        m_head.store(head + 1, std::memory_order_release);
    }

    bool LooseRing::Pop(LooseTry& line)
    {
        const std::uint32_t tail = m_tail.load(std::memory_order_relaxed);
        if (tail == m_head.load(std::memory_order_acquire))
            return false;
        line = m_lines[tail % kSize];
        m_tail.store(tail + 1, std::memory_order_release);
        return true;
    }

    bool LooseLimit::Allow(const LooseTry& line)
    {
        for (std::uint32_t i = 0; i < count; ++i)
            if (written[i].world == line.world && written[i].id == line.id && written[i].outcome == line.outcome &&
                written[i].reason == line.reason && written[i].laterTaken == line.laterTaken)
            {
                ++repeated;
                return false;
            }
        if (count >= kMax)
        {
            ++skipped;
            return false;
        }
        written[count++] = Written{ line.world, line.id, line.outcome, line.reason, line.laterTaken };
        return true;
    }

    const char* FormatLooseTotals(const std::uint32_t (&totals)[kLooseTotals], char* out, std::size_t size)
    {
        const std::uint32_t* tries = totals + kTotalTries;
        const std::uint32_t* items = totals + kTotalItems;
        std::snprintf(out, size,
            "loose gates (tries/items) | before_hook_b=%u: no_pickup_data=%u/%u sight_blocked=%u/%u sight_or_base_rights=%u/%u "
            "unknown=%u/%u | refused by can_take=%u: inventory=%u/%u partial=%u/%u no_item_id=%u/%u unknown=%u/%u | hook_n_reached=%u/%u takes=%u "
            "repeats=%u | quick_retries=%u | calls not extended: rights=%u accessor=%u",
            tries[kNoPickupData] + tries[kSightBlocked] + tries[kSightOrBaseRights] + tries[kStoppedUnknown], tries[kNoPickupData],
            items[kNoPickupData], tries[kSightBlocked], items[kSightBlocked], tries[kSightOrBaseRights], items[kSightOrBaseRights],
            tries[kStoppedUnknown], items[kStoppedUnknown],
            tries[kInventoryRefused] + tries[kPartialRefused] + tries[kNoItemId] + tries[kCanTakeUnknown], tries[kInventoryRefused],
            items[kInventoryRefused], tries[kPartialRefused], items[kPartialRefused], tries[kNoItemId], items[kNoItemId], tries[kCanTakeUnknown],
            items[kCanTakeUnknown], tries[kHookNReached], items[kHookNReached], totals[kTotalTakes], totals[kTotalRepeats],
            totals[kTotalQuickRetries], totals[kTotalNoRights], totals[kTotalNoAccessor]);
        return out;
    }

    const char* FormatLooseTry(const LooseTry& line, char* out, std::size_t size)
    {
        static const char* const outcomes[kLooseOutcomes] = { "no_pickup_data", "sight_blocked", "sight_or_base_rights",
            "stopped_before_hook_b_unknown", "inventory_refused", "no_item_id", "can_take_refused_unknown", "hook_n_reached",
            "partial_refused" };
        static const char* const reasons[kLooseReasons] = { "unknown", "out_of_radius", "class_vanilla_only", "row_off", "no_edit_world",
            "sight_blocked", "inventory_full", "partial_stack", "excluded", "list_paused", "item_unreadable", "candidate_cap",
            "repeat_filter", "other_player_near" };
        static const char* const classes[] = { "?", "vanilla_only", "drop", "ground" };
        static const char* const sources[] = { "unreadable", "missing", "live", "template" };
        const bool haveItem = line.source == kItemLive || line.source == kItemTemplate;
        char guid[33] = "unreadable", rights[16] = "unknown", item[16] = "-", amount[16] = "-";
        for (int i = 0; i < 16 && line.haveGuid; ++i)
            std::snprintf(guid + 2 * i, sizeof(guid) - 2 * i, "%02x", line.guid[i]);
        if (line.rights.known)
            std::snprintf(rights, sizeof(rights), "0x%02X", line.rights.value);
        if (haveItem)
        {
            std::snprintf(item, sizeof(item), "0x%08X", line.item.itemId);
            std::snprintf(amount, sizeof(amount), "%u", line.item.amount);
        }
        std::snprintf(out, size,
            "item name=- id=%s amount=%s class=%s dist=%.1f dh=%.1f reason=%s rays=%u later_taken=%d | %s entity=%u guid=%s world=%u "
            "player=%.1f/%.1f/%.1f | stage=%u events=%u | rights=%s | data=%s area_loot=%s",
            item, amount, line.cls <= kClassGround ? classes[line.cls] : "?", line.distance, line.height,
            line.reason < kLooseReasons ? reasons[line.reason] : "?", line.rays, line.laterTaken ? 1 : 0,
            line.outcome < kLooseOutcomes ? outcomes[line.outcome] : "?", line.id, guid, line.world, line.player[0], line.player[1],
            line.player[2], line.stage, line.events, rights, line.source <= kItemTemplate ? sources[line.source] : "?",
            line.source == kItemUnreadable ? "unknown" : line.areaLoot ? "1" : "0");
        return out;
    }

    std::uint32_t LooseCache::LiveCount(std::uint32_t now) const
    {
        std::uint32_t count = 0;
        for (const Entry& e : m_entries)
            if (e.id != 0 && !Expired(e, now))
                ++count;
        return count;
    }

    // ---- players ----

    PlayerRing::PlayerRing()
    {
        Clear();
    }

    void PlayerRing::Clear()
    {
        StartWorld();
        freshEvictTick.store(0, std::memory_order_relaxed);
        evictions.store(0, std::memory_order_relaxed);
    }

    void PlayerRing::StartWorld()
    {
        for (int i = 0; i < kSlots; ++i)
        {
            tick[i].store(0, std::memory_order_release); // first: a reader skips the slot at once
            id[i].store(0, std::memory_order_relaxed);
            for (int k = 0; k < 3; ++k)
                pos[i][k].store(0, std::memory_order_relaxed);
        }
    }

    bool PlayerRing::Overflowed(std::uint32_t now) const
    {
        const std::uint32_t t = freshEvictTick.load(std::memory_order_acquire);
        return t != 0 && TickAge(now, t) < kMultiWindowMs;
    }

    void PlayerRing::Record(std::uint32_t playerId, std::uint32_t now, const std::int64_t* position)
    {
        if (playerId == 0)
            return;
        int slot = -1;
        for (int i = 0; i < kSlots && slot < 0; ++i)
            if (id[i].load(std::memory_order_relaxed) == playerId)
                slot = i;
        if (slot < 0)
        {
            // Claim an empty or the stalest slot (lock-free; a lost race only drops one sample).
            int stalest = 0;
            for (int i = 0; i < kSlots; ++i)
            {
                if (id[i].load(std::memory_order_relaxed) == 0)
                {
                    stalest = i;
                    break;
                }
                if (now - tick[i].load(std::memory_order_relaxed) > now - tick[stalest].load(std::memory_order_relaxed))
                    stalest = i;
            }
            std::uint32_t expected = id[stalest].load(std::memory_order_relaxed);
            const std::uint32_t evictedTick = tick[stalest].load(std::memory_order_relaxed);
            if (!id[stalest].compare_exchange_strong(expected, playerId, std::memory_order_relaxed))
                return;
            if (expected != 0)
            {
                // A known player loses its slot. If it was seen recently it may still own an open
                // corpse or chest offer or be mining next to us: stop telling players apart.
                evictions.fetch_add(1, std::memory_order_relaxed);
                if (evictedTick != 0 && now - evictedTick < kRingFreshEvictMs)
                    freshEvictTick.store(now == 0 ? 1 : now, std::memory_order_release);
            }
            slot = stalest;
        }
        if (position != nullptr)
            for (int k = 0; k < 3; ++k)
                pos[slot][k].store(position[k], std::memory_order_relaxed);
        tick[slot].store(now == 0 ? 1 : now, std::memory_order_release);
    }

    double FixedDistance(const std::int64_t* a, const std::int64_t* b)
    {
        double sum = 0.0;
        for (int k = 0; k < 3; ++k)
        {
            const double d = static_cast<double>(a[k] - b[k]) * (1.0 / 4294967296.0);
            sum += d * d;
        }
        return std::sqrt(sum);
    }

    // ---- one take at a time ----

    void TakeWait::Tick(std::uint32_t gameTick, bool counted, std::uint32_t now)
    {
        m_tookNow = false;
        if (counted && gameTick == m_gameTick) // without the tick, each call is one
            return;
        const std::uint32_t age = TickAge(now, m_tickMs);
        const std::uint32_t ms = age < kTakeTickMs ? age : kTakeTickMs;
        m_clockMs += ms;
        if (m_waitedMs < kTakeWaitMs)
            m_waitedMs += ms;
        m_gameTick = gameTick;
        m_tickMs = now;
    }

    TakeWait::Left* TakeWait::FindLeft(std::uint32_t id)
    {
        for (Left& left : m_left)
            if (left.id == id && id != 0)
                return &left;
        return nullptr;
    }

    void TakeWait::Leave()
    {
        Left* left = FindLeft(m_id);
        if (left == nullptr)
        {
            left = &m_left[m_nextLeft++ % kTakeLeft];
            *left = Left{ m_id, 0, kTakeRetryMs };
        }
        else if (left->pauseMs < kTakeRetryMaxMs)
            left->pauseMs *= 2;
        left->ms = m_clockMs;
        m_id = 0;
    }

    bool TakeWait::MayTake(std::uint32_t id, ExistsFn exists, const void* world, bool& waits)
    {
        waits = false;
        const bool same = m_id == id;
        if (same && !m_wanted)
            return true;
        if (!same)
        {
            const Left* left = FindLeft(id);
            if (left == nullptr)
                m_askedMs = m_clockMs;
            else if (m_clockMs - left->ms < left->pauseMs || m_clockMs - m_askedMs < kTakeTurnMs)
                return false;
        }
        if (m_id == 0)
            return true;
        if (!m_tookNow) // else canTake has not seen what is on its way, gone or not
        {
            if (!same && !exists(world, m_id))
            {
                m_id = 0;
                return true;
            }
            if (m_waitedMs >= kTakeWaitMs)
            {
                Leave();
                return !same;
            }
        }
        m_wanted = true;
        waits = !same;
        return false;
    }

    bool TakeWait::WaitsForMod(std::uint32_t id, ExistsFn exists, const void* world)
    {
        if (m_id == 0 || m_id == id || !m_byMod)
            return false;
        if (!exists(world, m_id))
        {
            m_id = 0;
            return false;
        }
        if (m_waitedMs >= kTakeWaitMs)
        {
            Leave();
            return false;
        }
        m_wanted = m_gameWaits = true;
        return true;
    }

    bool TakeWait::GameTurn(ExistsFn exists, const void* world)
    {
        if (!m_gameWaits || (m_id != 0 && m_waitedMs < kTakeWaitMs && exists(world, m_id)))
            return false;
        m_gameWaits = false;
        return true;
    }

    void TakeWait::Took(std::uint32_t id, bool byMod)
    {
        const bool same = m_id == id;
        if (!same || !m_wanted)
        {
            m_waitedMs = 0;
            m_wanted = false;
        }
        m_byMod = byMod || (same && m_byMod);
        m_id = id;
        m_tookNow = true;
    }

    bool WorldTracker::Update(std::uint64_t callSim, std::uint32_t callTick, std::uint32_t now)
    {
        const bool first = generation == 0;
        const bool changed = !first && IsNewServerWorld(sim, tick, callSim, callTick);
        sim = callSim;
        tick = callTick;
        if (!first && !changed)
            return false;
        if (++generation == 0)
            ++generation;
        if (changed)
        {
            for (int i = kWorldFlapChanges - 1; i > 0; --i)
                changes[i] = changes[i - 1];
            changes[0] = now;
            if (changeCount < kWorldFlapChanges)
                ++changeCount;
            if (changeCount == kWorldFlapChanges && now - changes[kWorldFlapChanges - 1] < kWorldFlapWindowMs)
                conflictTick = now == 0 ? 1 : now;
        }
        return true;
    }

    bool OtherPlayerNear(const std::int64_t* item, const std::int64_t (*others)[3], int otherCount)
    {
        for (int i = 0; i < otherCount; ++i)
            if (FixedDistance(item, others[i]) <= kOtherPlayerM)
                return true;
        return false;
    }

    void ResetHookState()
    {
        DropTry(g_data);
        for (PlayerTakes& takes : g_takes)
            takes = PlayerTakes{};
        g_ring.Clear();
        g_tablesWorld.store(0);
        g_tracker = WorldTracker{};
        g_worldGeneration.store(0);
        g_worldConflictTick.store(0);
        LootInteract::ResetPlayers();
    }
}

using namespace LootRuntime;

namespace
{
    bool ReadPlayer(void* record, void* world, std::uint32_t& playerId, std::int64_t* position)
    {
        playerId = 0;
        __try
        {
            alignas(16) std::uint8_t out[64] = {};
            std::uint32_t* id = g_fns.playerId(world, out);
            if (id != nullptr)
                playerId = *id;
            const auto* posPtr = *reinterpret_cast<std::int64_t* const*>(static_cast<std::uint8_t*>(record) + g_playerPosOffset);
            if (posPtr == nullptr)
                return false;
            position[0] = posPtr[0];
            position[1] = posPtr[1];
            position[2] = posPtr[2];
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g_entryFaults.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
    }

    struct FrameInfo
    {
        std::uint8_t role = 0xFF;
        std::uint32_t tick = 0;
        std::uint64_t sim = 0;
    };

    // Role, tick and simulation of the world this call runs in, read during the call only.
    bool ReadFrame(void* ctx, FrameInfo& info)
    {
        __try
        {
            const auto* frame = *static_cast<const std::uint8_t* const*>(ctx);
            info.role = frame[g_frame.role];
            if (info.role == kRoleServer && g_frame.worldTracking)
            {
                std::memcpy(&info.tick, frame + g_frame.tick, sizeof(info.tick));
                std::memcpy(&info.sim, frame + g_frame.sim, sizeof(info.sim));
            }
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g_entryFaults.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
    }

    bool TryWorldLock()
    {
        for (int i = 0; i < 64; ++i)
        {
            if (InterlockedCompareExchange(&g_worldLock, 1, 0) == 0)
                return true;
            YieldProcessor();
        }
        return false;
    }

    // Evidence of one server-world call: world generation first, then the ring entry, then the
    // call counter. A new world takes every old right away before its first player is recorded.
    // Returns the generation, 0 if nothing could be recorded.
    std::uint32_t RecordServerCall(const FrameInfo& info, std::uint32_t playerId, const std::int64_t* position, std::uint32_t now)
    {
        if (!TryWorldLock())
        {
            g_worldLockBusy.fetch_add(1, std::memory_order_relaxed);
            return 0;
        }
        // Without frame offsets every call has sim 0 and tick 0: one world for the process.
        if (g_tracker.Update(info.sim, info.tick, now))
        {
            // Ring empty before the generation changes, filled only after it: the worker never sees
            // players of one world under the generation of another (it re-reads the generation
            // after the ring).
            g_worldConflictTick.store(g_tracker.conflictTick, std::memory_order_relaxed);
            g_rightsSeen.store(0, std::memory_order_relaxed);
            g_ring.StartWorld();
            g_worldGeneration.store(g_tracker.generation, std::memory_order_seq_cst);
        }
        const std::uint32_t generation = g_tracker.generation;
        if (playerId != 0)
            g_ring.Record(playerId, now, position);
        g_lastServerTick.store(now == 0 ? 1 : now, std::memory_order_relaxed);
        g_serverCalls.fetch_add(1, std::memory_order_release);
        InterlockedExchange(&g_worldLock, 0);
        return generation;
    }

    // Owner flag held: the players' tables hold entity ids of one world.
    void ResetWorldTables(std::uint32_t generation)
    {
        DropTry(g_data);
        LootInteract::ResetPlayers();
        g_tablesWorld.store(generation, std::memory_order_relaxed);
    }

    // CurrentTransform of a loose item (the magnet reads the same component at 0x2F4DC5).
    bool ItemPosition(void* record, void* entity, std::int64_t* position)
    {
        __try
        {
            auto* rec = static_cast<std::uint8_t*>(record);
            alignas(16) std::uint8_t out[64] = {};
            void** result = g_fns.getComponent(out, entity, *reinterpret_cast<std::uint64_t*>(rec + g_offsets.currentTransform));
            const std::int64_t* p = result != nullptr ? static_cast<const std::int64_t*>(*result) : nullptr;
            if (p == nullptr)
                return false;
            position[0] = p[0];
            position[1] = p[1];
            position[2] = p[2];
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g_looseFaults.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
    }

    // Inside the caller's guarded block. getComponent tests the entity's own component bits.
    bool HasData(std::uint8_t* record, void* entity, std::uint32_t offset)
    {
        alignas(16) std::uint8_t out[64] = {};
        void** result = g_fns.getComponent(out, entity, *reinterpret_cast<std::uint64_t*>(record + offset));
        return result != nullptr && *result != nullptr;
    }

    // What the classifier and ItemPosition read. With a type that this world doesn't know, a
    // put-down item or a fish would look like a plain drop.
    bool HasLooseAccessors(const void* record)
    {
        const struct { std::uint32_t offset; AccessorBit bit; } needed[] = { { g_offsets.inventory, kAccInventory },
            { g_offsets.actor, kAccActor }, { g_offsets.areaLootOverride, kAccAreaLootOverride }, { g_offsets.velocity, kAccVelocity },
            { g_offsets.areaLoot, kAccAreaLoot }, { g_offsets.currentTransform, kAccTransform } };
        bool all = true;
        for (const auto& n : needed)
            all = KnownAccessor(record, n.offset, n.bit) != 0 && all;
        return all;
    }

    // May this call be extended at all? The magnet checks the rights of every item itself: without
    // EditWorld it refuses each one, so extending would only cost ray tests. Unknown rights don't
    // matter here. Keeps the rights for the tries of this call.
    bool MayExtendCall(const void* record, std::uint32_t playerId)
    {
        __try
        {
            if (!HasLooseAccessors(record))
            {
                g_looseTotals[kTotalNoAccessor].fetch_add(1, std::memory_order_relaxed);
                return false;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g_looseFaults.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        g_ext.rights = ReadRights(record, playerId);
        if (!g_ext.rights.known || (g_ext.rights.value & LootPlan::kRightEditWorld) != 0)
            return true;
        g_looseTotals[kTotalNoRights].fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    // What the magnet will pick the item up as, as its resolver (0x3BB9B0) does it: all 8 bytes from
    // the live component or, if the live item id is 0, all from the template. For the exclusion
    // list, the log and the quick retries. A fault turns off only this.
    void ReadItem(const void* record, void* entity, LooseTry& t)
    {
        if (g_itemReadOff.load(std::memory_order_relaxed) != 0)
            return;
        __try
        {
            const auto* guid = *reinterpret_cast<const std::uint8_t* const*>(static_cast<const std::uint8_t*>(entity) + kEntityGuidOffset);
            if (guid != nullptr)
            {
                std::memcpy(t.guid, guid, sizeof(t.guid));
                t.haveGuid = true;
            }
            const std::uint64_t fixed = KnownAccessor(record, g_offsets.pickupItemStatic, kAccPickupStatic);
            const std::uint64_t live = KnownAccessor(record, g_offsets.pickupItemDynamic, kAccPickupDynamic);
            const std::uint64_t areaLoot = KnownAccessor(record, g_offsets.areaLoot, kAccAreaLoot);
            if (fixed == 0 || live == 0 || areaLoot == 0)
                return;
            alignas(16) std::uint8_t out[64] = {};
            void** result = g_fns.getComponent(out, entity, live);
            if (result == nullptr)
                return;
            ItemSource source = kItemMissing;
            PickupItemData item = {};
            if (*result != nullptr)
            {
                source = kItemLive;
                std::memcpy(&item, *result, sizeof(item));
                if (item.itemId == 0)
                {
                    const void* data = g_fns.staticComponent(entity, fixed);
                    if (data == nullptr)
                        return;
                    source = kItemTemplate;
                    std::memcpy(&item, data, sizeof(item));
                }
            }
            t.areaLoot = g_fns.hasComponent(entity, areaLoot);
            t.item = item;
            t.source = source;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            t.haveGuid = false;
            t.source = kItemUnreadable;
            g_itemReadOff.store(1, std::memory_order_relaxed);
        }
    }

    void PushLine(LooseCache::Entry& entry, LooseTry& t, LooseReason reason)
    {
        entry.reasons |= static_cast<std::uint16_t>(1u << reason);
        entry.reason = reason;
        t.rays = entry.rays;
        t.reason = reason;
        g_looseRing.Push(t);
    }

    // Extended call, its thread only: the item in the scratch slot gets its one result. Then the
    // slot is empty.
    void FinishTry(LootPatch::StubData* data)
    {
        if (g_ext.attempt.id != 0)
        {
            g_ext.attempt.stage = data->stage;
            g_ext.attempt.partial = data->partial == GetCurrentThreadId();
            g_ext.attempt.outcome = OutcomeOf(g_ext.attempt, g_passChecks.rightsTest);
            g_looseTotals[kTotalTries + g_ext.attempt.outcome].fetch_add(1, std::memory_order_relaxed);
            LooseCache::Entry* entry = g_ext.cache->At(g_ext.attempt.slot, g_ext.attempt.id);
            if (entry != nullptr)
            {
                g_ext.attempt.events = entry->taken;
                const LooseCache::Noted noted = LooseCache::NoteOutcome(*entry, g_ext.attempt);
                if (noted.newItem)
                    g_looseTotals[kTotalItems + g_ext.attempt.outcome].fetch_add(1, std::memory_order_relaxed);
                if (noted.log)
                    PushLine(*entry, g_ext.attempt, ReasonOf(g_ext.attempt));
            }
        }
        DropTry(data);
    }

    // An item that is not even tried: one line per item and reason.
    void NoteLeft(LooseCache::Entry& entry, LooseTry& t, LooseReason reason)
    {
        if ((entry.reasons & (1u << reason)) == 0)
            PushLine(entry, t, reason);
    }

    // After the extended call. Clears everything the hooks use for it.
    void EndExtendedCall(LootPatch::StubData* data, bool completed)
    {
        if (completed)
            FinishTry(data);
        else
            DropTry(data);
        data->extActive = 0;
        data->extThread = 0;
        data->boxSize = 7.0f;
    }

    // The entry of this player for one call, until ReleaseTakes. There are as many as players with
    // rules, so a full table holds somebody who left: the one unused for longest, never one just seen.
    // nullptr: none free, or another call of the same player is running.
    PlayerTakes* AcquireTakes(const LootCore::MagnetCall& call, std::uint64_t sessionKey)
    {
        for (int i = 0; InterlockedCompareExchange(&g_takesLock, 1, 0) != 0; ++i)
        {
            if (i == 64)
                return nullptr;
            YieldProcessor();
        }
        PlayerTakes* found = nullptr;
        std::uint32_t unused = 0;
        for (PlayerTakes& takes : g_takes)
        {
            if (takes.player == call.playerId)
            {
                found = &takes;
                break;
            }
            const std::uint32_t age = takes.player == 0 ? 0xFFFFFFFFu : TickAge(call.nowMs, takes.usedMs);
            if (age >= LootInteract::kPlayerUnusedMs && age > unused && takes.busy == 0)
            {
                found = &takes;
                unused = age;
            }
        }
        if (found != nullptr && InterlockedCompareExchange(&found->busy, 1, 0) != 0)
            found = nullptr;
        if (found != nullptr)
        {
            // Entity ids belong to one world, and a bag to one session.
            if (found->player != call.playerId || found->world != call.world || found->sessionKey != sessionKey)
                found->wait = TakeWait{};
            found->player = call.playerId;
            found->world = call.world;
            found->sessionKey = sessionKey;
            found->usedMs = call.nowMs;
            found->wait.Tick(call.gameTick, g_frame.worldTracking, call.nowMs);
        }
        InterlockedExchange(&g_takesLock, 0);
        return found;
    }

    void ReleaseTakes(PlayerTakes* takes)
    {
        if (takes != nullptr)
            InterlockedExchange(&takes->busy, 0);
    }

    // The list and the whole-stack rule for the call that starts now, also with a menu open or every
    // row off (kFilterOnly). nullptr: the game's own work. The player's key decides alone, whatever
    // his list says; then the game's takes are only remembered, and wait for one of the mod's (extended calls: RulesFor).
    Watch* BeginWatch(const LootCore::MagnetCall& call, const LootCore::PlayerPolicy& policy, LootCore::Decision decision,
        LootPatch::StubData* data)
    {
        if (decision == LootCore::kVanilla || g_looseInstalled.load(std::memory_order_relaxed) == 0)
            return nullptr;
        for (int i = 0; i < LootPatch::kWatchSlots; ++i)
        {
            const DWORD thread = GetCurrentThreadId();
            Watch& watch = g_watches[i];
            if (InterlockedCompareExchange(&watch.thread, static_cast<LONG>(thread), 0) != 0)
                continue;
            watch.call = call;
            watch.sessionKey = policy.sessionKey;
            watch.takes = AcquireTakes(call, policy.sessionKey);
            watch.noteOnly = call.interactHeld;
            watch.held = false;
            if (!watch.noteOnly && g_protectStacks.load(std::memory_order_relaxed) != 0)
                InterlockedExchange(&data->wholeOnly[i], static_cast<LONG>(thread));
            InterlockedIncrement(&data->watched);
            return &watch;
        }
        g_watchFull.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }

    // An extended call always goes by the mod's rules, also with the key held: the game would pull what
    // only the mod reaches, and take a part of a stack. The next call is the game's again.
    void RulesFor(Watch& watch, LootPatch::StubData* data)
    {
        if (!watch.noteOnly)
            return;
        watch.noteOnly = false;
        if (g_protectStacks.load(std::memory_order_relaxed) != 0)
            InterlockedExchange(&data->wholeOnly[&watch - g_watches], static_cast<LONG>(GetCurrentThreadId()));
    }

    void EndWatch(Watch* watch, LootPatch::StubData* data)
    {
        if (watch == nullptr)
            return;
        InterlockedDecrement(&data->watched);
        InterlockedExchange(&data->wholeOnly[watch - g_watches], 0);
        ReleaseTakes(watch->takes);
        InterlockedExchange(&watch->thread, 0);
    }

    // If the magnet itself faults and something further up handles it, nothing of this call may
    // stay. In an extended call g_passOwner stays taken then, so nothing is extended until a restart.
    void RunCall(MagnetFn trampoline, void* record, std::uintptr_t gate, LootPatch::StubData* data, bool extended, Watch* watch,
        bool& held)
    {
        __try
        {
            trampoline(record, gate);
        }
        __finally
        {
            if (AbnormalTermination() && extended)
                EndExtendedCall(data, false);
            held = watch != nullptr && watch->held;
            EndWatch(watch, data);
        }
    }

    bool StillThere(const void* world, std::uint32_t id)
    {
        __try
        {
            return g_fns.lookup == nullptr || g_fns.lookup(const_cast<void*>(world), id) != nullptr;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return true; // then the time decides
        }
    }

    // One take at a time (TakeWait). False: this item waits, without any back-off.
    bool MayTakeNow(Watch& watch, std::uint32_t id)
    {
        if (g_protectStacks.load(std::memory_order_relaxed) == 0)
            return true;
        bool waits = true;
        if (watch.takes != nullptr && watch.takes->wait.MayTake(id, &StillThere, watch.call.context, waits))
            return true;
        if (waits)
        {
            watch.held = true;
            g_counters.heldBack.fetch_add(1, std::memory_order_relaxed);
        }
        return false;
    }

    void NoteTake(Watch& watch, std::uint32_t id, bool byMod)
    {
        if (watch.takes != nullptr)
            watch.takes->wait.Took(id, byMod);
    }

    // Classification reads on first sight (hook A, inside the magnet).
    LooseClass ClassifyEntity(void* record, void* entity)
    {
        __try
        {
            if (!HasLooseAccessors(record))
                return kClassVanillaOnly; // as in MayExtendCall
            auto* rec = static_cast<std::uint8_t*>(record);
            // Put down by a player or alive: never extended, the game alone decides, whatever the
            // rows say (docs/loot-menu.md 2.1). Hook B takes extended items even with the game's
            // auto-collect option off. No GUID = no template, so no bait.
            const auto* guid = *reinterpret_cast<const std::uint8_t* const*>(static_cast<std::uint8_t*>(entity) + kEntityGuidOffset);
            if (LootInteract::IsThrownBait(guid) || HasData(rec, entity, g_offsets.inventory) ||
                HasData(rec, entity, g_offsets.actor))
                return kClassVanillaOnly;
            alignas(16) std::uint8_t out[64] = {};
            void** alo = g_fns.getComponent(out, entity, *reinterpret_cast<std::uint64_t*>(rec + g_offsets.areaLootOverride));
            const std::uint8_t* aloData = alo != nullptr ? static_cast<const std::uint8_t*>(*alo) : nullptr;
            if (aloData != nullptr)
                return Classify(true, aloData[0], false, 0.0f, false);
            std::memset(out, 0, sizeof(out));
            void** vel = g_fns.getComponent(out, entity, *reinterpret_cast<std::uint64_t*>(rec + g_offsets.velocity));
            const float* v = vel != nullptr ? static_cast<const float*>(*vel) : nullptr;
            float speed = 0.0f;
            if (v != nullptr)
                speed = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            const bool pulled = v != nullptr && g_fns.hasComponent(entity, *reinterpret_cast<std::uint64_t*>(rec + g_offsets.areaLoot));
            return Classify(false, 0, v != nullptr, speed, pulled);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g_looseFaults.fetch_add(1, std::memory_order_relaxed);
            return kClassVanillaOnly;
        }
    }
}

namespace
{
    // Everything before an item in reach takes a candidate slot. False: the game's own rules decide.
    bool TryItem(void* record, void* entity, LooseCache::Entry& entry, LooseTry& t, std::uint32_t now)
    {
        const LootCore::PlayerPolicy& policy = g_ext.policy;
        const int row = LooseRow(static_cast<LooseClass>(entry.cls), policy.rows);
        std::int64_t place[3];
        const bool placed = ItemPosition(record, entity, place);
        if (placed)
            t.height = static_cast<float>(static_cast<double>(place[1] - g_ext.call.position[1]) * (1.0 / 4294967296.0));
        ReadItem(record, entity, t);
        // Somebody else may have mined it; an unreadable place leaves it to the game, too.
        if (entry.cls == kClassDrop && g_ext.otherCount > 0 && (!placed || OtherPlayerNear(place, g_ext.others, g_ext.otherCount)))
        {
            g_counters.dropsYielded.fetch_add(1, std::memory_order_relaxed);
            NoteLeft(entry, t, kReasonOtherPlayer);
            return false;
        }
        const LootFilter::Verdict verdict = CheckItem(policy.filter, t);
        if (entry.noted == 0 && t.item.itemId != 0)
        {
            entry.noted = 1;
            LootInteract::NoteSeen(g_ext.call.playerId, t.item.itemId, t.item.amount, row, verdict, now);
        }
        if (verdict != LootFilter::kAllow)
        {
            g_counters.filtered.fetch_add(1, std::memory_order_relaxed);
            NoteLeft(entry, t, verdict == LootFilter::kExcluded ? kReasonExcluded
                : verdict == LootFilter::kListPaused ? kReasonListPaused : kReasonUnreadable);
            return false;
        }
        ++g_ext.candidates;
        if (entry.extended == 0)
            g_rowTotals[row].found.fetch_add(1, std::memory_order_relaxed);
        if (LooseCache::NoteExtended(entry, now))
            g_looseTotals[kTotalQuickRetries].fetch_add(1, std::memory_order_relaxed);
        return true;
    }
}

extern "C" float LootExtRangeA(void* record, void* entity, std::uint32_t id, float distance)
{
    LootPatch::StubData* data = g_data;
    if (data == nullptr || GetCurrentThreadId() != data->extThread)
        return 0.0f;
    const bool timing = g_debug.load(std::memory_order_relaxed) != 0;
    const std::uint64_t start = timing ? QpcNow() : 0;
    const std::uint32_t now = GetTickCount();
    FinishTry(data); // of the item before this one, whatever happens to this one
    const LootCore::PlayerPolicy& policy = g_ext.policy;
    bool inserted = false;
    LooseCache::Entry* entry = g_ext.cache->Touch(id, now, inserted);
    float range = 0.0f;
    if (entry != nullptr)
    {
        if (inserted || entry->cls == kClassUnknown)
        {
            entry->cls = static_cast<std::uint8_t>(ClassifyEntity(record, entity));
            if (entry->cls == kClassDrop)
                g_counters.clsDrop.fetch_add(1, std::memory_order_relaxed);
            else if (entry->cls == kClassGround)
                g_counters.clsGround.fetch_add(1, std::memory_order_relaxed);
            else
                g_counters.clsVanillaOnly.fetch_add(1, std::memory_order_relaxed);
        }
        LooseCache::Approach(*entry, distance, now);
        const auto cls = static_cast<LooseClass>(entry->cls);
        const float radius = LooseRadius(cls, policy.rows, policy.radius[0], policy.radius[1]);
        range = radius;
        // The box reaches farther than the radius. An item outside the radius was not tried: it
        // takes no candidate slot, is not `found` and gets no back-off, so it is extended on the
        // first extended call after it comes into reach. NaN counts as outside.
        if (!(distance <= range))
            range = 0.0f;
        // Then the cap: past 24 candidates nothing more is read for this call, so the per-item
        // cost stays bounded.
        const bool capped = range > 0.0f && g_ext.candidates >= kCandidateCap;
        if (capped)
        {
            range = 0.0f;
            g_counters.capped.fetch_add(1, std::memory_order_relaxed);
        }
        if (range > 0.0f && !LooseCache::MayExtend(*entry, now))
            range = 0.0f;
        else if (range > 0.0f || timing)
        {
            LooseTry t;
            t.world = g_ext.call.world;
            t.tick = now;
            t.id = id;
            t.slot = g_ext.cache->SlotOf(*entry);
            t.distance = distance;
            for (int k = 0; k < 3; ++k)
                t.player[k] = static_cast<float>(static_cast<double>(g_ext.call.position[k]) * (1.0 / 4294967296.0));
            t.rights = g_ext.rights;
            t.cls = entry->cls;
            if (!(range > 0.0f))
                NoteLeft(*entry, t, cls == kClassVanillaOnly ? kReasonVanillaOnly : !(radius > 0.0f) ? kReasonRowOff
                    : capped ? kReasonCandidateCap : kReasonOutOfRadius);
            else if (!TryItem(record, entity, *entry, t, now))
                range = 0.0f;
            else
            {
                if (data->partial == GetCurrentThreadId())
                    data->partial = 0;
                if (g_shelfRays.load(std::memory_order_relaxed) != 0 && g_raysInstalled.load(std::memory_order_relaxed) != 0)
                {
                    const float* heights = kRayPairs[LooseCache::NextRay(*entry, distance, now)];
                    data->rayPlayer = heights[0];
                    data->rayItem = heights[1];
                    // A call that came in meanwhile has set the flag before it wrote the game's values.
                    if (g_overlapSeen.load(std::memory_order_seq_cst) != 0)
                        VanillaRays(data);
                }
                g_ext.attempt = t;
                data->stage = 0;
                data->scratchId = id;
                data->scratchRange = range;
            }
        }
    }
    if (timing)
        AddTiming(kTimeHookA, QpcNow() - start);
    return range;
}

namespace
{
    // The player's rules may have changed since the call began, also by his own key press.
    bool LooseStillAllowed(const LooseCache::Entry& entry)
    {
        LootCore::PlayerPolicy now;
        return g_passThrough.load(std::memory_order_relaxed) == 0 && g_policy(g_ext.call, now) == LootCore::kCollect &&
            now.sessionKey == g_ext.policy.sessionKey &&
            LooseRadius(static_cast<LooseClass>(entry.cls), now.rows, now.radius[0], now.radius[1]) >= g_ext.attempt.distance &&
            CheckItem(now.filter, g_ext.attempt) == LootFilter::kAllow;
    }
}

extern "C" int LootNearDecision(std::uint32_t id)
{
    LootPatch::StubData* data = g_data;
    if (data == nullptr || GetCurrentThreadId() != data->extThread || data->scratchId != id || !(data->scratchRange > 0.0f))
        return 2; // vanilla
    data->stage = 2; // also if it was just taken (below)
    const bool timing = g_debug.load(std::memory_order_relaxed) != 0;
    const std::uint64_t start = timing ? QpcNow() : 0;
    const std::uint32_t now = GetTickCount();
    LooseCache::Entry* entry = g_ext.cache->Find(id, now);
    Watch* const watch = FindWatch(GetCurrentThreadId());
    int decision = 2;
    if (entry != nullptr)
    {
        entry->missed = 0; // in sight and it fits: no back-off
        if (!LooseStillAllowed(*entry))
            decision = 0; // the event is dropped; from the next call on, the game decides alone
        else if (watch != nullptr && !MayTakeNow(*watch, id))
            decision = 0;
        else if (LooseCache::AllowTake(*entry, now))
        {
            decision = 1;
            if (watch != nullptr)
                NoteTake(*watch, id, true);
            if (entry->reasons != 0)
            {
                // It was left for this reason before: what helped is worth a line.
                LooseTry t = g_ext.attempt;
                t.outcome = kHookNReached;
                t.stage = 2;
                t.laterTaken = true;
                t.rays = entry->rays;
                t.reason = static_cast<LooseReason>(entry->reason);
                g_looseRing.Push(t);
                entry->reasons = 0;
            }
            g_counters.takenExt.fetch_add(1, std::memory_order_relaxed);
            g_looseTotals[kTotalTakes].fetch_add(1, std::memory_order_relaxed);
            const int row = LooseRow(static_cast<LooseClass>(entry->cls), g_ext.policy.rows);
            g_rowTotals[row].sent.fetch_add(1, std::memory_order_relaxed);
            g_ext.results->Add(id, static_cast<std::uint8_t>(row), 0, nullptr, nullptr, now, 0);
        }
        else
        {
            decision = 0;
            g_counters.repeatSkipped.fetch_add(1, std::memory_order_relaxed);
            g_looseTotals[kTotalRepeats].fetch_add(1, std::memory_order_relaxed);
        }
    }
    if (timing)
        AddTiming(kTimeNear, QpcNow() - start);
    return decision;
}

extern "C" int LootHookN(void* record, void* entity, std::uint32_t id, float distance)
{
    Watch* const watch = g_data != nullptr ? FindWatch(GetCurrentThreadId()) : nullptr;
    if (watch == nullptr)
        return 2;
    if (watch->noteOnly)
    {
        if (distance < kNearTakeM)
        {
            // canTake doesn't see what the mod has just taken, and that would lose its rest.
            if (g_protectStacks.load(std::memory_order_relaxed) != 0 && watch->takes != nullptr &&
                watch->takes->wait.WaitsForMod(id, &StillThere, watch->call.context))
            {
                g_counters.heldBack.fetch_add(1, std::memory_order_relaxed);
                return 0;
            }
            // The game takes several at once and works them off in their order, so the last one counts.
            NoteTake(*watch, id, false);
        }
        return 2;
    }
    const int extended = LootNearDecision(id);
    if (extended != 2)
        return extended;
    // The game's own pickup.
    if (g_passThrough.load(std::memory_order_relaxed) != 0)
        return 2;
    LootCore::PlayerPolicy now;
    if (g_policy(watch->call, now) == LootCore::kVanilla || now.sessionKey != watch->sessionKey)
        return 2;
    if (g_filterGamePickup.load(std::memory_order_relaxed) != 0 && LootFilter::Check(now.filter, false, 0) != LootFilter::kAllow)
    {
        LooseTry t;
        ReadItem(record, entity, t);
        if (CheckItem(now.filter, t) != LootFilter::kAllow)
        {
            g_counters.filteredGame.fetch_add(1, std::memory_order_relaxed);
            return 0;
        }
    }
    if (distance < kNearTakeM)
    {
        if (!MayTakeNow(*watch, id))
            return 0;
        NoteTake(*watch, id, false);
    }
    return 2;
}

namespace
{
    bool TryOwn(DWORD thread) { return InterlockedCompareExchange(&g_passOwner, static_cast<LONG>(thread), 0) == 0; }
    void Disown() { InterlockedExchange(&g_passOwner, 0); }

    // Owner flag held. Prepares everything the stubs and hooks A and N use for one extended call.
    // False: not now, and nothing is changed.
    bool BeginExtendedCall(const LootCore::MagnetCall& call, const LootCore::PlayerPolicy& policy, LootInteract::PlayerState& player,
        LootPatch::StubData* data, bool gameTurn)
    {
        // With the key held, the calls in between are the game's own work, so never more often than
        // kExtIntervalMs and never two in a row, however slow the calls come, nor when the game has its turn.
        const bool again = call.interactHeld && (player.lastCallExt || gameTurn);
        player.lastCallExt = false;
        const bool due = call.nowMs - player.lastExtTick >= kExtIntervalMs ||
            (!call.interactHeld && player.itemsWait && g_frame.worldTracking && call.gameTick - player.lastExtGameTick >= kHeldExtTicks);
        if (again || !InputKnown() || (policy.rows & (kRowGroundBit | kRowDropsBit)) == 0 || !due)
            return false;
        player.lastExtTick = call.nowMs;
        player.lastExtGameTick = call.gameTick;
        if (!MayExtendCall(call.record, call.playerId))
            return false;
        g_ext.call = call;
        g_ext.policy = policy;
        g_ext.cache = &player.loose;
        g_ext.results = &player.results;
        g_ext.candidates = 0;
        g_ext.otherCount = 0;
        for (int i = 0; i < PlayerRing::kSlots; ++i)
        {
            const std::uint32_t id = g_ring.id[i].load(std::memory_order_relaxed);
            const std::uint32_t tick = g_ring.tick[i].load(std::memory_order_acquire);
            if (id == 0 || id == call.playerId || tick == 0 || TickAge(call.nowMs, tick) >= 2000)
                continue;
            for (int k = 0; k < 3; ++k)
                g_ext.others[g_ext.otherCount][k] = g_ring.pos[i][k].load(std::memory_order_relaxed);
            ++g_ext.otherCount;
        }
        DropTry(data);
        data->boxSize = BoxSizeFor(policy.rows, policy.radius[0], policy.radius[1]);
        data->extThread = GetCurrentThreadId();
        MemoryBarrier();
        data->extActive = 1;
        // A call that came in meanwhile has set the flag before it reads the box.
        if (g_overlapSeen.load(std::memory_order_seq_cst) != 0)
        {
            EndExtendedCall(data, false);
            return false;
        }
        player.lastCallExt = true;
        return true;
    }

    // One call in a server world: ask who it is for, extend it if he may, then his pass.
    void ServerCall(const LootCore::MagnetCall& call, std::uintptr_t gate, MagnetFn trampoline, LootPatch::StubData* data, bool timing)
    {
        void* const record = const_cast<void*>(call.record);
        const std::uint64_t start = timing ? QpcNow() : 0;
        LootCore::PlayerPolicy policy;
        LootCore::Decision decision = LootCore::kVanilla;
        if (call.world != 0 && call.playerId != 0 && g_passThrough.load(std::memory_order_relaxed) == 0 && g_policy != nullptr)
            decision = g_policy(call, policy);
        if (policy.sessionKey == 0)
            decision = LootCore::kVanilla;
        (decision == LootCore::kVanilla ? g_counters.callsUnidentified : decision == LootCore::kFilterOnly ? g_counters.callsMenuOpen
            : call.interactHeld ? g_counters.callsKeyHeld : g_counters.callsWithRules).fetch_add(1, std::memory_order_relaxed);
        if (decision != LootCore::kVanilla)
        {
            for (int k = 0; k < 3; ++k)
                g_counters.lastPos[k].store(call.position[k], std::memory_order_relaxed);
            g_counters.lastPosTick.store(call.nowMs, std::memory_order_relaxed);
            g_counters.lastPlayer.store(call.playerId, std::memory_order_relaxed);
        }

        const DWORD thread = GetCurrentThreadId();
        Watch* const watch = BeginWatch(call, policy, decision, data);
        bool extended = false, held = false;
        // The tables of an old world go with its successor's first call, whoever it is for.
        const bool newWorld = call.world != 0 && call.world != g_tablesWorld.load(std::memory_order_relaxed);
        if ((newWorld || decision == LootCore::kCollect) && TryOwn(thread))
        {
            if (newWorld)
                ResetWorldTables(call.world);
            LootInteract::PlayerState* player =
                decision == LootCore::kCollect ? LootInteract::FindPlayer(call.playerId, policy.sessionKey, call.nowMs) : nullptr;
            const bool gameTurn = call.interactHeld && watch != nullptr && watch->takes != nullptr &&
                watch->takes->wait.GameTurn(&StillThere, call.context);
            extended = player != nullptr && watch != nullptr && g_overlapSeen.load(std::memory_order_relaxed) == 0 &&
                g_looseFaults.load(std::memory_order_relaxed) == 0 && BeginExtendedCall(call, policy, *player, data, gameTurn);
            if (extended)
                RulesFor(*watch, data);
            else
                Disown();
        }
        const std::uint64_t magnetStart = timing ? QpcNow() : 0;
        RunCall(trampoline, record, gate, data, extended, watch, held);
        const std::uint64_t magnetEnd = timing ? QpcNow() : 0;
        if (extended)
            EndExtendedCall(data, true);

        if (decision == LootCore::kCollect && (extended || TryOwn(thread)))
        {
            LootInteract::PlayerState* player = LootInteract::FindPlayer(call.playerId, policy.sessionKey, call.nowMs);
            if (player != nullptr)
            {
                if (extended)
                    player->itemsWait = held;
                if (g_passEnabled.load(std::memory_order_relaxed) != 0 && g_passLatchedOff.load(std::memory_order_relaxed) == 0 &&
                    (policy.rows & (kRowGroundBit | kRowCorpsesBit | kRowChestsBit)) != 0)
                {
                    const std::uint64_t passStart = timing ? QpcNow() : 0;
                    LootInteract::RunPasses(call, policy, *player);
                    if (timing)
                        AddTiming(kTimePass, QpcNow() - passStart);
                }
                LootInteract::CheckResults(call, *player); // a few loads while nothing is pending
            }
            Disown();
        }
        if (timing)
        {
            if (extended)
                AddTiming(kTimeExtCalls, magnetEnd - magnetStart);
            AddTiming(kTimeWrapper, (magnetStart - start) + (QpcNow() - magnetEnd));
        }
    }
}

extern "C" void LootMagnetWrapper(void* record, std::uintptr_t gate)
{
    const MagnetFn trampoline = g_trampoline;
    LootPatch::StubData* data = g_data;
    if (record == nullptr || data == nullptr)
    {
        trampoline(record, gate);
        return;
    }
    const std::uint32_t now = GetTickCount();
    // ctx = the job's {frame*, index} pair on its stack. The helpers take it as "world", but its
    // address says nothing about which world this is.
    void* ctx = nullptr;
    FrameInfo frame;
    if (!MinimapImage::SafeReadValue(reinterpret_cast<std::uintptr_t>(record), ctx) || ctx == nullptr || !ReadFrame(ctx, frame))
    {
        trampoline(record, gate);
        return;
    }
    if (frame.role == kRolePrediction)
    {
        // The client's prediction: evidence only. The vanilla magnet returns at once here too.
        g_lastClientTick.store(now == 0 ? 1 : now, std::memory_order_relaxed);
        g_clientCalls.fetch_add(1, std::memory_order_release);
        trampoline(record, gate);
        return;
    }
    if (frame.role != kRoleServer)
    {
        g_unknownRoles.fetch_add(1, std::memory_order_relaxed);
        trampoline(record, gate);
        return;
    }
    // Two calls at once would share the box and the item slot of the stubs. Never seen, but if it
    // happens once, nothing is extended any more.
    if (InterlockedIncrement(&g_callsInside) > 1)
    {
        g_overlapSeen.store(1, std::memory_order_seq_cst);
        data->boxSize = 7.0f;
        VanillaRays(data);
    }
    // Server world. The evidence is recorded for everybody and also with a menu open: otherwise an
    // open menu looks like a stopped server.
    LootCore::MagnetCall call;
    call.record = record;
    call.context = ctx;
    call.nowMs = now;
    call.gameTick = frame.tick;
    if (!ReadPlayer(record, ctx, call.playerId, call.position))
        call.playerId = 0;
    call.world = RecordServerCall(frame, call.playerId, call.position, now); // 0 = not recorded: vanilla
    if (g_offsets.basicPlayerInfos != 0)
        MinimapImage::SafeReadValue(reinterpret_cast<std::uintptr_t>(record) + g_offsets.basicPlayerInfos, call.basicPlayerInfos);
    ReadInput(record, call);
    __try
    {
        ServerCall(call, gate, trampoline, data, g_debug.load(std::memory_order_relaxed) != 0);
    }
    __finally
    {
        InterlockedDecrement(&g_callsInside); // also when the magnet itself faults and somebody handles it
    }
}
