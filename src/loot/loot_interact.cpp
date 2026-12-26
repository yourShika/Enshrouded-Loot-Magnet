#include "loot/loot_interact.h"
#include "loot/loot_engine.h"
#include "loot/loot_magnet.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace LootInteract
{
    PlayerState g_players[kMaxPlayers];
    HandledRecord g_handled;
    AttemptRing g_attempts;
    std::atomic<std::uint32_t> g_handledBodies{ 0 }, g_handledChests{ 0 }, g_recordsFull{ 0 };

    namespace
    {
        // Owner thread only, all players together.
        std::uint32_t g_lastAnyPassMs = 0;  // real time of the last pass, 0 = none in this world
        std::uint32_t g_budgetTick = 0;     // events sent in this game tick
        std::uint32_t g_budgetUsed = 0;
        bool g_targetsWait = false; // since g_targetsWaitMs (real time), a target that is no crop got no event
        std::uint32_t g_targetsWaitMs = 0;

        std::uint64_t PerformanceClockUs()
        {
            static const std::uint64_t frequency = [] {
                LARGE_INTEGER f{};
                QueryPerformanceFrequency(&f);
                return static_cast<std::uint64_t>(f.QuadPart);
            }();
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            const std::uint64_t ticks = static_cast<std::uint64_t>(now.QuadPart);
            return ticks / frequency * 1000000 + ticks % frequency * 1000000 / frequency;
        }

        int CompareGuid(const std::uint8_t* a, const std::uint8_t* b) { return std::memcmp(a, b, 16); }

        // A corpse container that is part of the world, not one that an enemy left behind.
        bool IsPlacedCorpse(std::uint32_t id, std::uint16_t tmpl)
        {
            return (id & LootPlan::kSceneIdBit) != 0 && tmpl < LootTables::kTemplateCount &&
                LootTables::kTemplates[tmpl].kind == LootTables::kKindCorpse;
        }
    }

    ClockFn g_clockUs = &PerformanceClockUs;

    const LootTables::TemplateEntry* FindTemplate(const std::uint8_t* guid16)
    {
        if (guid16 == nullptr)
            return nullptr;
        std::size_t low = 0, high = LootTables::kTemplateCount;
        while (low < high)
        {
            const std::size_t middle = low + (high - low) / 2;
            const int c = CompareGuid(LootTables::kTemplates[middle].guid, guid16);
            if (c == 0)
                return &LootTables::kTemplates[middle];
            if (c < 0)
                low = middle + 1;
            else
                high = middle;
        }
        return nullptr;
    }

    bool IsThrownBait(const std::uint8_t* guid16)
    {
        if (guid16 == nullptr)
            return false;
        for (const auto& bait : LootTables::kThrownBaits)
            if (CompareGuid(bait, guid16) == 0)
                return true;
        return false;
    }

    Kind Admit(const LootTables::TemplateEntry* entry, QuerySource source, std::uint32_t rows, bool plantsAllowed,
        bool chestsAllowed, bool& cropRefused, bool harvest)
    {
        cropRefused = false;
        if (entry == nullptr)
            return kKindNone;
        switch (entry->kind)
        {
        case LootTables::kKindCorpse:
            return (rows & LootRuntime::kRowCorpsesBit) != 0 && (source == kFromInventory || source == kFromDestroyOnLoot)
                ? kKindCorpse : kKindNone;
        case LootTables::kKindCreature:
            // Tameable, farm and pet animals (AnimalSaved) are never touched, dead or alive.
            if ((entry->flags & LootTables::kFlagPet) != 0)
                return kKindNone;
            // Only dead creatures: the game adds DisableColliderModeChanges on death.
            return (rows & LootRuntime::kRowCorpsesBit) != 0 && source == kFromDeadMarker ? kKindCreature : kKindNone;
        case LootTables::kKindPlant:
            if (IsCrop(entry) && !harvest)
            {
                cropRefused = true; // planted crops: only while the player holds E
                return kKindNone;
            }
            return (rows & LootRuntime::kRowGroundBit) != 0 && plantsAllowed &&
                (source == kFromInventory || source == kFromDestroyOnLoot) ? kKindPlant : kKindNone;
        case LootTables::kKindChest:
            return (rows & LootRuntime::kRowChestsBit) != 0 && chestsAllowed && source == kFromInventory ? kKindChest : kKindNone;
        default:
            return kKindNone;
        }
    }

    bool IsCrop(const LootTables::TemplateEntry* entry)
    {
        return entry != nullptr && entry->kind == LootTables::kKindPlant && (entry->flags & LootTables::kFlagCrop) != 0;
    }

    bool MayLoot(const LootRuntime::Rights& rights)
    {
        return rights.known && (rights.value & kPassRights) == kPassRights;
    }

    bool ChestLockOk(bool known, bool present, const std::uint8_t* lock, const std::uint8_t* dynamic, const LootRuntime::Rights& rights)
    {
        if (!known || !present)
            return known;
        if (lock == nullptr || !rights.known || (lock[LootPlan::kLockPermission] & ~rights.value) != 0)
            return false;
        std::uint32_t itemId = 0;
        std::memcpy(&itemId, lock + LootPlan::kLockItem, 4);
        const bool itemLockOpen = itemId == 0 || (dynamic != nullptr && dynamic[LootPlan::kLockItemUsed] != 0);
        return itemLockOpen && lock[LootPlan::kLockWater] == 0 && lock[LootPlan::kLockToggle] == 0 && lock[LootPlan::kLockBuff] == 0 &&
            lock[LootPlan::kLockDaytime] == 0;
    }

    const std::uint32_t* PlantItems(std::uint16_t tmpl)
    {
        const auto* end = LootTables::kPlantItems + LootTables::kPlantItemsCount;
        const auto* found = std::lower_bound(LootTables::kPlantItems, end, tmpl,
            [](const LootTables::PlantItems& p, std::uint16_t t) { return p.tmpl < t; });
        return found != end && found->tmpl == tmpl ? found->items : nullptr;
    }

    bool IsFixedLoot(const LootTables::TemplateEntry* entry)
    {
        return entry != nullptr && entry->kind == LootTables::kKindChest && (entry->flags & LootTables::kFlagFixedLoot) != 0;
    }

    bool BodyReady(const Observation& o)
    {
        return o.offerPresent && o.active2D != 0 && o.state2E == 0 && !o.foreignOwner && o.inventory && o.pickupKnown &&
            !o.pickupItem && o.setupDone && o.dead;
    }

    bool ChestReady(const Observation& o)
    {
        return o.offerPresent && o.active2D != 0 && o.state2E == 0 && !o.foreignOwner && o.inventory && o.lockOk;
    }

    bool ChestRolled(bool fixedLoot, LockState lock)
    {
        return fixedLoot || lock == kLockYes;
    }

    bool GaveUp(const Tracked& t)
    {
        return (t.kind == kKindCorpse || t.kind == kKindCreature) && t.phase == kPhaseDone && t.loots == 0 &&
            (t.info.end == kEndTimeout || t.info.end == kEndNotAccepted);
    }

    bool OwnPress(Tracked& t, const Observation& o, std::uint32_t now, std::uint32_t playerId)
    {
        if (!o.offerPresent || o.owner != playerId)
            return false;
        if (t.ownSeen == 0 || t.ownId != o.acceptedId)
        {
            t.ownSeen = 1;
            t.ownId = o.acceptedId;
            t.ownMs = now;
        }
        return now - t.ownMs < kOwnPressMs;
    }

    bool HoldsKey(PlayerState& player, bool held, bool known, std::uint32_t now)
    {
        const std::uint32_t step = now - player.lastKeyMs;
        player.lastKeyMs = now;
        if (!held || !known)
            player.keyHeldMs = 0;
        else if (player.keyHeldMs == 0 || step >= kKeyGapMs)
            player.keyHeldMs = 1;
        else if (player.keyHeldMs < kHarvestHoldMs)
            player.keyHeldMs += step < kMaxKeyStepMs ? step : kMaxKeyStepMs;
        return player.keyHeldMs >= kHarvestHoldMs;
    }

    bool Return(Tracked& t, std::uint32_t now, bool missed)
    {
        const bool away = now - t.lastLookMs > kAwayMs;
        t.lastLookMs = now;
        if (missed)
            t.passes = 0;
        if (away && t.phase == kPhaseOffer)
            t.limitMs = now;
        if (!away || !GaveUp(t))
            return false;
        t.phase = kPhaseOffer;
        t.accepts = t.confirmed = t.wait = 0;
        t.firstSeenMs = t.limitMs = now;
        t.info = AttemptInfo{};
        return true;
    }

    Action Step(Tracked& t, const Observation& o, std::uint32_t now, std::uint32_t playerId, const StepConfig& config)
    {
        const auto reached = [&t, now](AttemptTime what) {
            if (t.info.at[what] == 0)
                t.info.at[what] = now - t.firstSeenMs + 1;
        };
        const auto finish = [&t](EndReason reason) {
            t.phase = kPhaseDone;
            t.info.end = reason;
            return Action{};
        };
        const auto accept = [&]() {
            ++t.accepts;
            t.sentId = o.currentId;
            t.lastActionMs = now;
            t.passes = 0;
            t.phase = kPhaseAccepted;
            reached(kAtAccept);
            return Action{ kActAccept, o.currentId };
        };
        if (t.phase == kPhaseDone)
            return Action{};
        const bool accepted = t.accepts > 0 && o.offerPresent && o.owner == playerId && o.acceptedId == t.sentId;

        if (t.kind == kKindPlant)
        {
            if (o.foreignOwner)
                return finish(kEndOtherPlayer); // another player is harvesting it
            if (t.phase == kPhaseOffer)
            {
                if (!o.offerPresent)
                    return finish(kEndOfferGone); // plants without an offer are skipped
                if (o.active2D == 0)
                    return now - t.limitMs >= kCorpseTotalMs ? finish(kEndTimeout) : Action{};
                return accept();
            }
            if (accepted)
            {
                if (now - t.lastActionMs < kPhase2DelayMs)
                    return Action{};
                t.loots = 1;
                finish(kEndLootSent);
                return Action{ kActLoot, t.sentId };
            }
            if (!o.offerPresent || now - t.lastActionMs >= kAcceptTimeoutMs)
                return finish(kEndNotAccepted);
            return Action{};
        }

        const bool body = t.kind == kKindCorpse || t.kind == kKindCreature;
        if (!body && t.kind != kKindChest)
            return finish(kEndNone);
        if (body && now - t.limitMs >= kCorpseTotalMs)
            return finish(kEndTimeout);
        // Another player has it open: never accept over them. A chest may still be accepted later.
        if (o.foreignOwner && (body || t.accepts > 0))
            return finish(kEndOtherPlayer);
        // A chest gets no event at all in a pass that could not look for the RandomLootLock.
        const bool ready = body ? BodyReady(o) : ChestReady(o) && o.lock != kLockUnknown;
        const bool firstConfirmed = accepted && t.confirmed == 0;
        if (firstConfirmed)
        {
            t.confirmed = 1;
            t.confirmedMs = now;
            reached(kAtConfirm);
        }
        if (ready && t.info.at[kAtReady] == 0)
        {
            reached(kAtReady);
            t.info.firstReady = now == t.firstSeenMs ? 1 : 0;
        }
        if (t.accepts > 0 && o.lock == kLockYes)
            reached(kAtRoll);
        t.passes = static_cast<std::uint8_t>(!ready ? 0 : firstConfirmed ? 1 : t.passes < 0xFF ? t.passes + 1 : 0xFF);

        if (t.phase == kPhaseOffer)
        {
            const bool wait = body && t.info.firstReady == 0 &&
                now - t.firstSeenMs + 1 - t.info.at[kAtReady] < config.extraDelayMs;
            if (t.passes < kMinPasses || wait)
                return Action{};
            return accept();
        }

        if (!o.offerPresent)
            return finish(kEndOfferGone);
        if (!accepted)
        {
            // Not ours any more, or the offer id moved on without our accept: somebody else's
            // accept (the player's own E too) or a new offer. Leave it to the player.
            if (t.confirmed != 0 || o.currentId != t.sentId)
                return finish(kEndOfferChanged);
            if (!body)
                return now - t.lastActionMs >= kAcceptTimeoutMs ? finish(kEndNotAccepted) : Action{};
            if (now - t.lastActionMs < kCorpseAcceptGapMs)
                return Action{};
            if (t.accepts >= kCorpseMaxAccepts)
                return finish(kEndNotAccepted);
            return t.passes >= kMinPasses ? accept() : Action{};
        }
        if (!body && (o.state2E != 0 || !o.lockOk))
            return finish(kEndDisabled);
        const bool rolled = body ? o.lock == kLockYes || !config.needRoll : ChestRolled(config.fixedLoot, o.lock);
        const bool proven = body && config.fastSecondPhase && ready && o.lock == kLockYes;
        if (proven || (rolled && t.passes >= kMinPasses && now - t.lastActionMs >= kPhase2DelayMs))
        {
            t.loots = 1;
            reached(kAtLoot);
            finish(kEndLootSent);
            return Action{ kActLoot, t.sentId };
        }
        if (body && !rolled && now - t.confirmedMs >= kRollWaitMs)
            return finish(kEndNotRolled);
        if (!body && now - t.confirmedMs >= kRollWaitMs)
            return finish(ChestRolled(config.fixedLoot, o.lock) ? kEndTimeout : kEndNotRolled);
        return Action{};
    }

    // ---- TrackedTable ----

    void TrackedTable::Clear(DropFn onDrop)
    {
        for (Tracked& t : m_slots)
            if (t.id != 0 && onDrop != nullptr)
                onDrop(t, kEndWorldChange);
        std::memset(m_slots, 0, sizeof(m_slots));
        m_sweep = 0;
    }

    const Tracked* TrackedTable::Find(std::uint32_t id, std::uint16_t tmpl, std::uint32_t now) const
    {
        const std::uint32_t start = Hash(id);
        for (std::uint32_t i = 0; i < kProbes && id != 0; ++i)
        {
            const Tracked& t = m_slots[(start + i) & (kSize - 1)];
            if (t.id == id && t.tmpl == tmpl && !Expired(t, now))
                return &t;
        }
        return nullptr;
    }

    Tracked* TrackedTable::Touch(std::uint32_t id, Kind kind, std::uint16_t tmpl, std::uint32_t now, DropFn onDrop)
    {
        if (id == 0 || kind == kKindNone)
            return nullptr;
        const std::uint32_t start = Hash(id);
        Tracked* slot = nullptr;
        for (std::uint32_t i = 0; i < kProbes; ++i)
        {
            Tracked& t = m_slots[(start + i) & (kSize - 1)];
            if (t.id == id && t.tmpl == tmpl && !Expired(t, now))
            {
                if (t.kind != kind)
                    return nullptr; // same entity, other kind: never mix state machines
                t.lastSeenMs = now;
                return &t;
            }
            if (t.id == id)
            {
                slot = &t; // expired, or the id now belongs to another template
                break;
            }
            if (slot == nullptr && (t.id == 0 || Expired(t, now)))
                slot = &t;
        }
        if (slot == nullptr)
            return nullptr; // full: no action for this entity
        if (slot->id != 0 && onDrop != nullptr)
            onDrop(*slot, Expired(*slot, now) ? kEndUnseen : kEndGone);
        std::memset(slot, 0, sizeof(*slot));
        slot->id = id;
        slot->kind = kind;
        slot->tmpl = tmpl;
        slot->firstSeenMs = slot->limitMs = slot->lastLookMs = now;
        slot->lastSeenMs = now;
        return slot;
    }

    void TrackedTable::Forget(std::uint32_t id, std::uint16_t tmpl, DropFn onDrop, EndReason reason)
    {
        const std::uint32_t start = Hash(id);
        for (std::uint32_t i = 0; i < kProbes && id != 0; ++i)
        {
            Tracked& t = m_slots[(start + i) & (kSize - 1)];
            if (t.id != id || t.tmpl != tmpl)
                continue;
            if (onDrop != nullptr)
                onDrop(t, reason);
            std::memset(&t, 0, sizeof(t));
        }
    }

    void TrackedTable::Sweep(std::uint32_t now, DropFn onDrop)
    {
        for (int i = 0; i < 8; ++i)
        {
            Tracked& t = m_slots[m_sweep++ & (kSize - 1)];
            if (!Expired(t, now))
                continue;
            if (onDrop != nullptr)
                onDrop(t, kEndUnseen);
            std::memset(&t, 0, sizeof(t));
        }
    }

    std::uint32_t TrackedTable::LiveCount(std::uint32_t now) const
    {
        std::uint32_t count = 0;
        for (const Tracked& t : m_slots)
            if (t.id != 0 && !Expired(t, now))
                ++count;
        return count;
    }

    // ---- HandledRecord ----

    void HandledRecord::Clear()
    {
        m_bodyCount = m_chestCount = 0;
        m_bodySweep = m_chestSweep = 0;
        m_bodiesFull = m_chestsFull = false;
    }

    HandledRecord::Body* HandledRecord::FindBody(std::uint32_t id, std::uint16_t tmpl)
    {
        const std::uint32_t sameId = IsPlacedCorpse(id, tmpl) ? LootPlan::kSceneIdKey : 0xFFFFFFFFu;
        for (int i = 0; i < m_bodyCount; ++i)
        {
            Body& body = m_bodies[i];
            if (((body.id ^ id) & sameId) != 0 || body.tmpl != tmpl)
                continue;
            if (body.id != id)
                body.done = 1; // unloaded in the meantime
            body.id = id;
            body.loaded = 1;
            return &body;
        }
        return nullptr;
    }

    void HandledRecord::AddChest(const std::int64_t* pos, std::uint32_t id, std::uint16_t tmpl)
    {
        // No room: the record is full, and no new chest gets an event anyway.
        if (m_chestCount < kChests)
            m_chests[m_chestCount++] = Chest{ { pos[0], pos[1], pos[2] }, id, tmpl, 1, static_cast<std::uint8_t>(id != 0 ? 1 : 0) };
    }

    HandledRecord::Chest* HandledRecord::FindChest(std::uint32_t id, std::uint16_t tmpl, const std::int64_t* pos)
    {
        const bool scene = (id & LootPlan::kSceneIdBit) != 0;
        const std::uint32_t sameId = scene ? LootPlan::kSceneIdKey : 0xFFFFFFFFu;
        const bool anyHeight = !scene && (tmpl >= LootTables::kTemplateCount || !IsFixedLoot(&LootTables::kTemplates[tmpl]));
        Chest* byId = nullptr;
        Chest* here = nullptr;
        bool knownPlace = false;
        for (int i = 0; i < m_chestCount && (byId == nullptr || !knownPlace); ++i)
        {
            Chest& chest = m_chests[i];
            if (chest.tmpl != tmpl)
                continue;
            if (byId == nullptr && ((chest.id ^ id) & sameId) == 0)
                byId = &chest;
            std::int64_t away = 0; // on the worst axis
            for (int k = 0; k < 3 && away <= kChestSamePlace; ++k)
            {
                const std::int64_t d = pos[k] > chest.pos[k] ? pos[k] - chest.pos[k] : chest.pos[k] - pos[k];
                if (d > away && (k != 1 || !anyHeight))
                    away = d;
            }
            knownPlace = knownPlace || away <= kChestNewPlace;
            if (away <= kChestSamePlace && (here == nullptr || here->id != 0)) // better one without an id
                here = &chest;
        }
        Chest* const found = byId != nullptr ? byId : here;
        if (found == nullptr)
            return nullptr;
        // Loaded again under another id. The old one may not be gone yet, or may come back: then
        // both are kept, with the same place.
        if (byId == nullptr && here->id != 0)
            AddChest(here->pos, id, tmpl);
        else
        {
            found->id = id;
            found->loaded = 1;
        }
        if (!knownPlace)
            AddChest(pos, 0, tmpl);
        return found;
    }

    Claim HandledRecord::ClaimBody(std::uint32_t id, std::uint16_t tmpl, bool loot, std::uint32_t sentId, std::uint64_t session)
    {
        Body* body = FindBody(id, tmpl);
        if (body == nullptr)
        {
            if (m_bodyCount >= kBodies)
            {
                m_bodiesFull = true;
                return kClaimFull;
            }
            body = &m_bodies[m_bodyCount++];
            *body = Body{ session, id, 0, tmpl, 0, 0, 1 };
        }
        if (body->session != session || body->done != 0 || (!loot && body->accepts >= kCorpseMaxAccepts))
            return kClaimHandled;
        if (loot)
            body->done = 1;
        else
        {
            ++body->accepts;
            body->sentId = sentId;
        }
        return kClaimOk;
    }

    void HandledRecord::EndBody(std::uint32_t id, std::uint16_t tmpl, std::uint64_t session)
    {
        Body* body = FindBody(id, tmpl);
        if (body != nullptr && body->session == session)
            body->done = 1;
    }

    void HandledRecord::ReleaseBody(std::uint32_t id, std::uint16_t tmpl, std::uint64_t session)
    {
        Body* body = FindBody(id, tmpl);
        if (body != nullptr && body->session == session && body->done == 0)
            body->accepts = 0;
    }

    Claim HandledRecord::ClaimChest(std::uint32_t id, std::uint16_t tmpl, const std::int64_t* pos, bool loot)
    {
        Chest* chest = FindChest(id, tmpl, pos);
        if (loot)
        {
            if (chest == nullptr || chest->looted != 0)
                return kClaimHandled;
            chest->looted = 1;
            return kClaimOk;
        }
        if (chest != nullptr)
            return kClaimHandled;
        if (m_chestCount >= kChests)
        {
            m_chestsFull = true;
            return kClaimFull;
        }
        m_chests[m_chestCount++] = Chest{ { pos[0], pos[1], pos[2] }, id, tmpl, 0, 1 };
        return kClaimOk;
    }

    bool HandledRecord::UnfinishedPlaced(const Body& body)
    {
        return body.done == 0 && IsPlacedCorpse(body.id, body.tmpl);
    }

    void HandledRecord::EndPlaced(GoneFn gone, void* context)
    {
        for (int i = 0; i < m_bodyCount; ++i)
        {
            if (!UnfinishedPlaced(m_bodies[i]))
                continue;
            m_bodies[i].done = 1;
            gone(context, m_bodies[i].id, m_bodies[i].tmpl);
        }
    }

    void HandledRecord::Sweep(AliveFn alive, GoneFn gone, void* context)
    {
        // False: the entry was removed, and another one has its place now.
        const auto keepBody = [&](int i) {
            const Body body = m_bodies[i];
            if (alive(context, body.id, body.tmpl, nullptr) != kGone)
                return true;
            const bool placed = IsPlacedCorpse(body.id, body.tmpl);
            if (placed)
            {
                m_bodies[i].done = 1;
                m_bodies[i].loaded = 0;
            }
            else
                m_bodies[i] = m_bodies[--m_bodyCount];
            gone(context, body.id, body.tmpl);
            return placed;
        };
        // Every unfinished placed corpse, in every pass (normally none or a few): after 4 loads it
        // has the same id again, and then nothing shows that it was unloaded.
        for (int i = 0; i < m_bodyCount; ++i)
            if (UnfinishedPlaced(m_bodies[i]))
                keepBody(i);
        // Those that are not loaded are skipped, so they don't delay the others.
        int asked = 0;
        for (int i = 0; i < kRecordSweepSkip && m_bodyCount > 0 && asked < kRecordSweep; ++i)
        {
            if (m_bodySweep >= m_bodyCount)
                m_bodySweep = 0;
            asked += m_bodies[m_bodySweep].loaded;
            if (m_bodies[m_bodySweep].loaded == 0 || keepBody(m_bodySweep))
                ++m_bodySweep;
        }
        // Few chests are loaded: skip the others, so a move or a stale id is seen within seconds.
        asked = 0;
        for (int i = 0; i < kRecordSweepSkip && i < m_chestCount && asked < kRecordSweep; ++i)
        {
            if (m_chestSweep >= m_chestCount)
                m_chestSweep = 0;
            Chest& chest = m_chests[m_chestSweep++];
            if (chest.loaded == 0)
                continue;
            ++asked;
            const std::uint32_t id = chest.id;
            const std::int64_t* place = nullptr;
            const Alive now = alive(context, id, chest.tmpl, &place);
            if (now == kSame && place != nullptr)
                FindChest(id, chest.tmpl, place); // it may have moved, also far from the player
            if (now != kGone)
                continue;
            chest.loaded = 0;
            if ((id & LootPlan::kSceneIdBit) == 0)
                chest.id = 0; // may be another chest's next time; the places stay
            gone(context, id, chest.tmpl);
        }
    }

    float PassHalfExtent(std::uint32_t rows, bool plantsAllowed, bool chestsAllowed, float groundR, float corpseR, float chestR)
    {
        float r = 0.0f;
        if ((rows & LootRuntime::kRowGroundBit) != 0 && plantsAllowed && groundR > r)
            r = groundR;
        if ((rows & LootRuntime::kRowCorpsesBit) != 0 && corpseR > r)
            r = corpseR;
        if ((rows & LootRuntime::kRowChestsBit) != 0 && chestsAllowed && chestR > r)
            r = chestR;
        return r > 0.0f ? r + 2.0f : 0.0f;
    }

    int RowOf(Kind kind)
    {
        return kind == kKindPlant ? 0 : kind == kKindChest ? 3 : 2;
    }

    // ---- log lines ----

    void AttemptRing::Push(const AttemptLine& line)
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

    bool AttemptRing::Pop(AttemptLine& line)
    {
        const std::uint32_t tail = m_tail.load(std::memory_order_relaxed);
        if (tail == m_head.load(std::memory_order_acquire))
            return false;
        line = m_lines[tail % kSize];
        m_tail.store(tail + 1, std::memory_order_release);
        return true;
    }

    bool AttemptLimit::Allow(const AttemptLine& line)
    {
        const bool attempt = IsAttempt(line);
        const int kind = line.kind == kKindChest ? 1 : 0;
        std::uint32_t& count = attempt ? attempts : noEvent[kind];
        for (std::uint32_t i = 0; i < count && !attempt; ++i)
        {
            const Written& w = written[kind][i];
            if (w.world == line.info.world && w.id == line.id && w.tmpl == line.tmpl && w.end == line.info.end)
            {
                ++repeated;
                return false;
            }
        }
        if (count >= (attempt ? kAttemptLogMax : kNoEventLogMax))
        {
            ++skipped;
            return false;
        }
        if (!attempt)
            written[kind][count] = Written{ line.info.world, line.id, line.tmpl, line.info.end };
        ++count;
        return true;
    }

    const char* FormatAttempt(const AttemptLine& line, char* out, std::size_t size)
    {
        static const char* kEnds[kEndCount] = { "none", "loot_sent", "send_failed", "not_accepted", "offer_changed", "other_player",
            "not_ready", "no_random_loot_lock", "disabled_or_locked", "offer_gone", "already_handled", "record_full", "unseen_10s",
            "entity_gone", "world_change", "excluded" };
        // How it ended for the player. A loot event says nothing by itself: the slots do.
        const char* end = kEnds[line.info.end < kEndCount ? line.info.end : 0];
        if (line.info.end == kEndLootSent)
            end = line.result == kResGone || line.result == kResEmpty ? "looted" : line.result == kResSome ? "looted_partly"
                : line.result == kResSame ? "not_taken" : "loot_sent";
        else if (line.info.end == kEndTimeout || line.info.end == kEndNotAccepted)
            end = "gave_up";
        static const char* kResultNames[kResCount] = { "none", "gone", "all_empty", "some_moved", "unchanged", "still_there", "unknown",
            "dropped" };
        static const char* kLocks[] = { "unknown", "no", "yes" };
        static const char* kSources[] = { "?", "inventory", "destroy_on_loot", "dead_marker" };
        const AttemptInfo& i = line.info;
        const auto seen = [&i](AttemptSeen bit) { return (i.seen & bit) != 0 ? 1 : 0; };
        char slots[2][100], full[2][12], at[kAttemptTimes + 1][12];
        for (int k = 0; k < 2; ++k)
        {
            std::snprintf(slots[k], sizeof(slots[k]), "unknown");
            std::snprintf(full[k], sizeof(full[k]), "-");
            if ((k == 0 ? line.haveBefore : line.haveAfter) == 0)
                continue;
            const std::uint32_t* c = k == 0 ? line.before : line.after;
            std::snprintf(full[k], sizeof(full[k]), "%d", static_cast<int>(LootPlan::kSlotCount - std::count(c, c + LootPlan::kSlotCount, 0u)));
            std::snprintf(slots[k], sizeof(slots[k]), "%u,%u,%u,%u,%u,%u,%u,%u", c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7]);
        }
        for (int k = 0; k <= kAttemptTimes; ++k)
        {
            const std::uint32_t ms = k < kAttemptTimes ? i.at[k] : line.result != kResNone && i.at[kAtLoot] != 0 ? i.at[kAtLoot] + line.resultMs : 0;
            if (ms != 0)
                std::snprintf(at[k], sizeof(at[k]), "%u", ms - 1);
            else
                std::snprintf(at[k], sizeof(at[k]), "-");
        }
        std::snprintf(out, size,
            "attempt kind=%s tmpl=%s id=0x%08X player=%u enter=0 ready=%s accept=%s confirm=%s roll=%s loot=%s result=%s first_ready=%u "
            "queue=%u budget=%u slots=%s/%s end=%s | world=%u pos=%.1f/%.1f/%.1f via=%s | end=%s accepts=%u loots=%u | offer sent=%u accepted=%u now=%u 2D=%u 2E=%u "
            "present=%d | inventory=%d pickup_known=%d pickup_item=%d setup=%d dead=%d unlocked=%d random_loot_lock=%s | bypass=%u "
            "ticks=%u/%u/%u | result=%s ms=%u slots=%s -> %s",
            line.kind == kKindChest ? "chest" : line.kind == kKindCreature ? "creature" : "corpse",
            line.tmpl < LootTables::kTemplateCount ? LootTables::kTemplates[line.tmpl].name : "?", line.id, i.player, at[kAtReady],
            at[kAtAccept], at[kAtConfirm], at[kAtRoll], at[kAtLoot], at[kAttemptTimes], i.firstReady, i.queueMs, i.budgetMs, full[0], full[1],
            end, i.world, i.pos[0], i.pos[1], i.pos[2], kSources[i.source < 4 ? i.source : 0], kEnds[i.end < kEndCount ? i.end : 0], line.accepts, line.loots, line.sentId,
            i.acceptedId, i.offerId, i.active2D, i.state2E, seen(kSeenOffer), seen(kSeenInventory), seen(kSeenPickupKnown),
            seen(kSeenPickupItem), seen(kSeenSetupDone), seen(kSeenDead), seen(kSeenLockOk), kLocks[i.lock < 3 ? i.lock : 0],
            i.bypassByte, i.acceptTick, i.lootTick, line.resultTick, kResultNames[line.result < kResCount ? line.result : 0],
            line.resultMs, slots[0], slots[1]);
        return out;
    }

    namespace
    {
        AttemptLine LineFor(const Tracked& t)
        {
            AttemptLine line{};
            line.id = t.id;
            line.sentId = t.sentId;
            line.tmpl = t.tmpl;
            line.kind = t.kind;
            line.accepts = t.accepts;
            line.loots = t.loots;
            line.info = t.info;
            return line;
        }

        // The line of an entity that ended without a loot event. Plants have none, and what the
        // record already knew gives no second one.
        void LogEnd(const Tracked& t)
        {
            if (t.kind != kKindPlant && t.info.end != kEndLootSent && t.info.end != kEndHandled)
                g_attempts.Push(LineFor(t));
        }

        void LogDrop(Tracked& t, EndReason reason)
        {
            if (t.phase == kPhaseDone)
                return; // its line was already written
            t.info.end = reason;
            LogEnd(t);
        }
    }

    // ---- players ----

    namespace
    {
        void ClearPlayer(PlayerState& player)
        {
            player.tracked.Clear(&LogDrop);
            player.crops.Clear(nullptr);
            player.cropsOpen = player.keyHeldMs = player.lastKeyMs = 0;
            player.results.Clear();
            player.loose.Clear();
            player.playerId = 0;
            player.sessionKey = 0;
            player.lastExtTick = player.lastExtGameTick = player.lastPassTick = 0;
            player.itemsWait = player.lastCallExt = false;
            player.passSeq = player.lastGameTick = player.chestTurn = player.bodies = 0;
            player.passClockUs = player.lastPassUs = 0;
        }

        // The record says that an entity is gone: nobody waits for it any more.
        void ForgetEverywhere(std::uint32_t id, std::uint16_t tmpl, EndReason reason)
        {
            for (PlayerState& player : g_players)
                if (player.playerId != 0)
                {
                    player.tracked.Forget(id, tmpl, &LogDrop, reason);
                    player.crops.Forget(id, tmpl, nullptr, reason);
                }
        }
    }

    PlayerState* FindPlayer(std::uint32_t playerId, std::uint64_t sessionKey, std::uint32_t now)
    {
        PlayerState* found = nullptr;
        for (int i = 0; i < LootRuntime::g_maxPlayers; ++i)
        {
            PlayerState& player = g_players[i];
            if (player.playerId == playerId)
            {
                found = &player;
                break;
            }
            const bool usable = player.playerId == 0 || LootRuntime::TickAge(now, player.lastUseMs) >= kPlayerUnusedMs;
            if (usable && (found == nullptr || (found->playerId != 0 && player.playerId == 0)))
                found = &player;
        }
        if (found == nullptr)
            return nullptr;
        if (found->playerId != playerId || found->sessionKey != sessionKey)
        {
            if (found->playerId != 0)
                ClearPlayer(*found);
            found->playerId = playerId;
            found->sessionKey = sessionKey;
        }
        found->lastUseMs = now;
        return found;
    }

    void ResetPlayers()
    {
        for (PlayerState& player : g_players)
            if (player.playerId != 0)
                ClearPlayer(player);
        g_handled.Clear();
        g_lastAnyPassMs = 0;
        g_budgetTick = g_budgetUsed = 0;
        g_targetsWait = false;
        g_handledBodies.store(0, std::memory_order_relaxed);
        g_handledChests.store(0, std::memory_order_relaxed);
    }

    std::uint32_t EventsLeft(std::uint32_t tick)
    {
        // Without a game tick every pass counts for itself.
        if (!LootRuntime::g_frame.worldTracking || tick != g_budgetTick)
        {
            g_budgetTick = tick;
            g_budgetUsed = 0;
        }
        return g_budgetUsed < LootRuntime::g_eventsPerTick ? LootRuntime::g_eventsPerTick - g_budgetUsed : 0;
    }

    void NoteSeen(std::uint32_t playerId, std::uint32_t itemId, std::uint32_t amount, int row, LootFilter::Verdict verdict,
        std::uint32_t now)
    {
        if (LootRuntime::g_seen == nullptr || itemId == 0)
            return;
        LootEngine::SeenItem item;
        item.itemId = itemId;
        item.tickMs = now;
        item.amount = static_cast<std::uint16_t>(amount < 0xFFFF ? amount : 0xFFFF);
        item.row = static_cast<std::uint8_t>(row);
        item.verdict = verdict;
        LootRuntime::g_seen(playerId, item);
    }

    // ---- ResultTable ----

    Result CompareSlots(const Slot* before, const Slot* after)
    {
        bool empty = true;
        for (std::uint32_t i = 0; i < LootPlan::kSlotCount; ++i)
            empty = empty && after[i].Empty();
        if (empty)
            return kResEmpty;
        return std::memcmp(before, after, LootPlan::kSlotCount * sizeof(Slot)) != 0 ? kResSome : kResSame;
    }

    void ResultTable::Finish(const Item& item, Result result, std::uint32_t now, std::uint32_t tick)
    {
        LootRuntime::RowTotals& totals = LootRuntime::g_rowTotals[item.row];
        const std::uint32_t age = LootRuntime::TickAge(now, item.sentMs);
        bool first = !item.slots && result == kResGone;
        for (std::uint32_t i = 0; i < LootPlan::kSlotCount && item.slots; ++i) // only if there was something in it
            first = first || ((result == kResEmpty || result == kResSome) && !item.before[i].Empty());
        if (first)
        {
            // Before the count: the worker reads the time once it sees the first result.
            std::uint32_t none = 0;
            totals.firstMs.compare_exchange_strong(none, age + 1, std::memory_order_relaxed);
        }
        totals.results[result].fetch_add(1, std::memory_order_release);
        if (!item.slots)
            return;
        AttemptLine line = item.line;
        line.result = result;
        line.resultMs = age;
        line.resultTick = tick;
        g_attempts.Push(line);
    }

    void ResultTable::Clear()
    {
        for (int i = 0; i < m_count; ++i)
            Finish(m_items[i], kResDropped, m_lastCheck, 0);
        m_count = 0;
        m_lastCheck = 0;
    }

    void ResultTable::Add(std::uint32_t id, std::uint8_t row, std::uint16_t tmpl, const AttemptLine* line, const Slot* before,
        std::uint32_t now, std::uint32_t tick)
    {
        if (id == 0 || row >= 4)
            return;
        Item item{};
        item.id = id;
        item.sentMs = now;
        item.sentTick = tick;
        item.tmpl = tmpl;
        item.row = row;
        item.slots = line != nullptr;
        if (line != nullptr)
            item.line = *line;
        if (before != nullptr)
        {
            item.line.haveBefore = 1;
            for (std::uint32_t i = 0; i < LootPlan::kSlotCount; ++i)
            {
                item.before[i] = before[i];
                item.line.before[i] = before[i].Empty() ? 0 : before[i].count;
            }
        }
        bool room = m_count < kSize;
        for (int i = 0; i < m_count; ++i)
            room = room && m_items[i].id != id; // the first check keeps running
        if (!room)
        {
            Finish(item, kResDropped, now, tick);
            return;
        }
        if (m_count == 0)
            m_lastCheck = now;
        m_items[m_count++] = item;
    }

    void ResultTable::Check(std::uint32_t now, std::uint32_t tick, ProbeFn probe, void* context)
    {
        if (m_count == 0 || now - m_lastCheck < kResultCheckMs)
            return;
        const bool gap = now - m_lastCheck >= kResultGapMs;
        m_lastCheck = now;
        int kept = 0;
        for (int i = 0; i < m_count; ++i)
        {
            Item& item = m_items[i];
            Result result = gap ? kResDropped : kResNone;
            if (!gap)
            {
                Probe found;
                probe(context, item.id, item.tmpl, item.slots, found);
                const bool late = now - item.sentMs >= kResultMs;
                if (found.gone)
                    result = kResGone;
                else if (!item.slots)
                    result = late ? kResThere : kResNone;
                else
                {
                    // Slots count only in a later game tick: the event is handled between ticks.
                    const bool known = item.line.haveBefore != 0 && found.slotsRead && tick != item.sentTick;
                    const Result compared = known ? CompareSlots(item.before, found.slots) : kResUnknown;
                    if (compared == kResEmpty || late)
                        result = compared;
                    item.line.haveAfter = known ? 1 : 0;
                    for (std::uint32_t k = 0; k < LootPlan::kSlotCount; ++k)
                        item.line.after[k] = found.slots[k].Empty() ? 0 : found.slots[k].count;
                }
                if (found.gone)
                    item.line.haveAfter = 0;
            }
            if (result == kResNone)
            {
                if (kept != i)
                    m_items[kept] = item;
                ++kept;
            }
            else
                Finish(item, result, now, tick);
        }
        m_count = kept;
    }

    // ---- the pass (game calls) ----

    namespace
    {
        using namespace LootRuntime;

        struct PassContext
        {
            const LootCore::MagnetCall* call;
            LootCore::PlayerPolicy policy; // as last answered
            PlayerState* player;
            std::uint8_t* record;
            void* world;
            std::uint32_t playerId;
            const std::int64_t* playerPos;
            std::uint32_t now;       // pass clock
            std::uint32_t realNow;
            std::uint32_t tick;
            std::uint32_t generation;
            std::uint32_t rows;
            bool plants;
            bool chests;
            bool harvest;            // the player holds E: ripe crops too
            std::uint32_t cropsOpen; // crops in progress: at the last look, plus the new ones of this pass
            std::uint32_t budget;
            std::uint32_t stepMs;    // since the last pass
            std::uint32_t seq;
            StepConfig config;
            Rights rights;
            const float* aabb;
            std::uint32_t chestsSeen; // chests in the box so far
            bool fault;
            bool stop;               // no more events in this pass
            bool rightsBlocked;      // an entity got no event for lack of rights
            // Entities in the box with a RandomLootLock, asked for at most once per pass.
            bool locksAsked;
            bool locksKnown;
            std::uint32_t lockCount;
            std::uint32_t locks[kResultsPerQuery];
        };

        std::uint64_t Accessor(const PassContext& c, std::uint32_t offset)
        {
            return *reinterpret_cast<const std::uint64_t*>(c.record + offset);
        }

        // True when id is a player the magnet has seen (a guest) other than the player of the call.
        // The ring has a slot per server player (16): a guest loses its slot only to a 17th
        // distinct id. On the client every row pauses then (PlayerRing::Overflowed, R2-4).
        bool IsOtherPlayer(std::uint32_t id, std::uint32_t localId)
        {
            if (id == 0 || id == localId)
                return false;
            for (int i = 0; i < PlayerRing::kSlots; ++i)
                if (g_ring.id[i].load(std::memory_order_relaxed) == id)
                    return true;
            return false;
        }

        const std::uint8_t* GetComponentData(std::uint8_t* record, void* entity, std::uint32_t offset)
        {
            alignas(16) std::uint8_t out[64] = {};
            void** result = g_fns.getComponent(out, entity, *reinterpret_cast<const std::uint64_t*>(record + offset));
            return result != nullptr ? static_cast<const std::uint8_t*>(*result) : nullptr;
        }

        bool ReadSlots(std::uint8_t* record, void* entity, Slot* out)
        {
            const std::uint8_t* inventory = g_passChecks.slots ? GetComponentData(record, entity, g_offsets.inventory) : nullptr;
            if (inventory != nullptr)
                std::memcpy(out, inventory, LootPlan::kSlotCount * sizeof(Slot));
            return inventory != nullptr;
        }

        bool EmitAccept(PassContext& c, std::uint32_t entityId, std::uint32_t offerId)
        {
            auto* ev = static_cast<std::uint8_t*>(g_fns.acceptAlloc(Accessor(c, g_offsets.acceptEvent)));
            if (ev == nullptr)
                return false;
            std::memset(ev, 0, 0x18);
            alignas(16) std::uint8_t out[64] = {};
            const std::uint64_t* time = g_fns.time(c.world, out);
            const std::uint64_t stamp = time != nullptr ? *time : 0;
            std::memcpy(ev + 0x00, &stamp, 8);
            std::memcpy(ev + 0x08, &c.playerId, 4);
            std::memcpy(ev + 0x0C, &entityId, 4);
            std::memcpy(ev + 0x10, &offerId, 4);
            return true;
        }

        // The event of the game's E press. +0x78 (bypassInteraction) would skip the game's check that
        // we own the accepted offer: it is cleared last and never set, for any row.
        bool EmitLoot(PassContext& c, std::uint32_t entityId, std::uint32_t acceptedId, std::uint8_t& bypassByte)
        {
            const std::uint64_t queue = Accessor(c, g_offsets.lootEvent);
            const std::uint16_t handle = g_fns.queueHandle(queue);
            void* storage = g_fns.queueStorage(queue);
            auto* ev = static_cast<std::uint8_t*>(g_fns.eventAlloc(storage, LootPlan::kHashLootInteractionEvent, 0x80, handle));
            if (ev == nullptr)
                return false;
            std::memset(ev, 0, 0x80);
            std::memcpy(ev + 0x08, &c.playerId, 4);
            std::memcpy(ev + 0x0C, &entityId, 4);
            std::memcpy(ev + 0x10, &acceptedId, 4);
            ev[0x14] = 1; // lootAll: full stacks from every slot
            struct { void* buffer; std::uint64_t capacity; } knowledge = { ev + 0x18, 8 };
            g_fns.knowledge(&knowledge, c.world, Accessor(c, g_offsets.knowledgeTrigger), entityId);
            ev[0x78] = 0;
            bypassByte = ev[0x78];
            return true;
        }

        // Same construction as the magnet at 0x2F4B4B (layout verified by LootPlan).
        constexpr std::size_t kListBytes = 0x28 + 0x20 * 16;

        bool CallQuery(PassContext& c, std::uint8_t* list, std::uint32_t hash)
        {
            __try
            {
                std::memset(list, 0, kListBytes);
                std::uint8_t* inlineData = list + g_list.inlineOffset;
                const std::uint64_t capacity = g_list.inlineCapacity;
                std::memcpy(list + g_list.dataOffset, &inlineData, 8);
                std::memcpy(list + g_list.capacityOffset, &capacity, 8);
                std::memcpy(list + g_list.allocFnOffset, &g_fns.listAllocFn, 8);
                g_fns.query(c.world, list, Accessor(c, g_offsets.entityGrid), c.aabb, hash, 0);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        bool ReleaseList(std::uint8_t* list)
        {
            __try
            {
                g_fns.listCleanup(list, 0, 0);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        bool CopyLocks(PassContext& c, const std::uint8_t* list)
        {
            __try
            {
                std::uint64_t count = 0;
                const std::uint8_t* data = nullptr;
                std::memcpy(&count, list + g_list.countOffset, 8);
                std::memcpy(&data, list + g_list.dataOffset, 8);
                // More than fit: whoever is missing would look like "no lock". Nothing is known then.
                c.locksKnown = count <= kResultsPerQuery && (count == 0 || data != nullptr);
                for (std::uint64_t i = 0; i < count && c.locksKnown; ++i)
                    std::memcpy(&c.locks[c.lockCount++], data + 16 * i, 4);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                c.locksKnown = false;
                return false;
            }
        }

        // The box query with the RandomLootLock type: it tests the entity's current component bits,
        // like getComponent. Asked only when an event is near, so most passes do not run it. The plan
        // has checked the type; a fault anyway ends this pass's events and turns off only row 4.
        LockState LockOf(PassContext& c, std::uint32_t id)
        {
            if (!g_passChecks.lockQuery || g_lockQueryOff.load(std::memory_order_relaxed) != 0)
                return kLockUnknown;
            if (!c.locksAsked)
            {
                c.locksAsked = true;
                g_counters.lockQueries.fetch_add(1, std::memory_order_relaxed);
                alignas(16) std::uint8_t list[kListBytes];
                bool ok = CallQuery(c, list, LootPlan::kHashRandomLootLock) && CopyLocks(c, list);
                ok = ReleaseList(list) && ok;
                if (!ok)
                {
                    g_lockQueryOff.store(1, std::memory_order_relaxed);
                    c.locksKnown = false;
                    c.stop = true;
                }
            }
            if (!c.locksKnown)
                return kLockUnknown;
            for (std::uint32_t i = 0; i < c.lockCount; ++i)
                if (c.locks[i] == id)
                    return kLockYes;
            return kLockNo;
        }

        void Observe(PassContext& c, void* entity, Kind kind, Observation& o)
        {
            const std::uint8_t* offer = GetComponentData(c.record, entity, g_offsets.offer);
            if (offer != nullptr)
            {
                o.offerPresent = true;
                o.active2D = offer[LootPlan::kOfferIsOffered];
                o.state2E = offer[LootPlan::kOfferIsDisabled];
                std::memcpy(&o.owner, offer + LootPlan::kOfferOwner, 4);
                std::memcpy(&o.acceptedId, offer + LootPlan::kOfferAcceptedId, 4);
                std::memcpy(&o.currentId, offer + LootPlan::kOfferId, 4);
                o.foreignOwner = IsOtherPlayer(o.owner, c.playerId);
                if (o.foreignOwner)
                    g_counters.foreignOwned.fetch_add(1, std::memory_order_relaxed);
            }
            if (kind == kKindChest)
            {
                o.inventory = GetComponentData(c.record, entity, g_offsets.inventory) != nullptr;
                const std::uint64_t lockAccessor = KnownAccessor(c.record, g_offsets.interactionLock, kAccLock);
                const bool known = KnownAccessor(c.record, g_offsets.dynInteractionLock, kAccDynamicLock) != 0 && lockAccessor != 0;
                const bool present = known && g_fns.hasComponent(entity, lockAccessor);
                o.lockOk = ChestLockOk(known, present,
                    present ? static_cast<const std::uint8_t*>(g_fns.staticComponent(entity, lockAccessor)) : nullptr,
                    present ? GetComponentData(c.record, entity, g_offsets.dynInteractionLock) : nullptr, c.rights);
                if (!o.lockOk)
                    g_counters.lockedSkip.fetch_add(1, std::memory_order_relaxed);
            }
            else if (kind != kKindPlant && g_passChecks.bodies)
            {
                // The entity's components now, whatever query returned it. Without the plan's checks
                // all of this stays "not ready".
                o.inventory = GetComponentData(c.record, entity, g_offsets.inventory) != nullptr;
                // hasComponent tests the same bit for both, so they can't be mixed up.
                const std::uint64_t fixed = KnownAccessor(c.record, g_offsets.pickupItemStatic, kAccPickupStatic);
                const std::uint64_t live = KnownAccessor(c.record, g_offsets.pickupItemDynamic, kAccPickupDynamic);
                o.pickupKnown = fixed != 0 && live != 0;
                o.pickupItem = o.pickupKnown && (g_fns.hasComponent(entity, fixed) || g_fns.hasComponent(entity, live));
                const std::uint8_t* setup = GetComponentData(c.record, entity, g_offsets.inventorySetup);
                o.setupDone = setup != nullptr && setup[LootPlan::kSetupInitialized] != 0;
                const std::uint8_t* actor = GetComponentData(c.record, entity, g_offsets.actor);
                o.dead = actor != nullptr ? g_fns.actorState(actor, LootPlan::kActorStateDead)
                                          : KnownAccessor(c.record, g_offsets.actor, kAccActor) != 0;
            }
        }

        std::uint32_t RowBitOf(Kind kind) { return 1u << RowOf(kind); }

        // With an item on the list, a body gets no loot event before its content is known.
        bool NeedRoll(const LootCore::PlayerPolicy& policy) { return LootFilter::Check(policy.filter, false, 0) == LootFilter::kUnreadable; }

        // The player's rules right now, also after his own key press since the call began.
        bool StillAllowed(PassContext& c, Kind kind, double distance)
        {
            LootCore::PlayerPolicy now;
            if (g_passThrough.load(std::memory_order_relaxed) != 0 || g_policy(*c.call, now) != LootCore::kCollect ||
                now.sessionKey != c.policy.sessionKey)
            {
                c.stop = true;
                return false;
            }
            c.policy = now;
            return (now.rows & RowBitOf(kind)) != 0 && distance <= now.radius[RowOf(kind)];
        }

        // Is there anything in it that the player's list leaves? One excluded or unreadable item is
        // enough, because the game gives out only whole sources.
        LootFilter::Verdict CheckPlant(const LootFilter::ItemFilter* filter, std::uint16_t tmpl)
        {
            const LootFilter::Verdict verdict = LootFilter::Check(filter, false, 0);
            const std::uint32_t* items = PlantItems(tmpl);
            if (items == nullptr || verdict != LootFilter::kUnreadable)
                return verdict;
            for (int i = 0; i < 3; ++i)
                if (items[i] != 0 && LootFilter::Check(filter, true, items[i]) != LootFilter::kAllow)
                    return LootFilter::kExcluded;
            return LootFilter::kAllow;
        }

        LootFilter::Verdict CheckSource(PassContext& c, void* entity, const Tracked& t)
        {
            const auto kind = static_cast<Kind>(t.kind);
            const LootFilter::ItemFilter* filter = c.policy.filter;
            LootFilter::Verdict verdict = LootFilter::Check(filter, false, 0); // of an item that nobody can read
            if (verdict == LootFilter::kListPaused)
                return verdict;
            if (kind == kKindPlant)
                return CheckPlant(filter, t.tmpl);
            Slot slots[LootPlan::kSlotCount];
            if (!ReadSlots(c.record, entity, slots))
                return verdict;
            verdict = LootFilter::kAllow;
            for (const Slot& slot : slots)
            {
                if (slot.Empty())
                    continue;
                const LootFilter::Verdict v = LootFilter::Check(filter, true, slot.id);
                NoteSeen(c.playerId, slot.id, slot.count, RowOf(kind), v, c.realNow);
                if (v != LootFilter::kAllow)
                    verdict = v;
            }
            return verdict;
        }

        // What Step learned stays, what it wanted to do doesn't.
        void Undo(Tracked& t, const Tracked& before)
        {
            t.phase = before.phase;
            t.accepts = before.accepts;
            t.loots = before.loots;
            t.sentId = before.sentId;
            t.lastActionMs = before.lastActionMs;
            t.passes = before.passes;
            t.info.end = before.info.end;
            t.info.at[kAtAccept] = before.info.at[kAtAccept];
            t.info.at[kAtLoot] = before.info.at[kAtLoot];
        }

        // An entity that gets no more events, or none for now.
        void Finish(PassContext& c, const Tracked& t)
        {
            if (GaveUp(t))
                g_handled.ReleaseBody(t.id, t.tmpl, c.policy.sessionKey);
            else if (t.kind != kKindChest)
                g_handled.EndBody(t.id, t.tmpl, c.policy.sessionKey);
            LogEnd(t);
        }

        // A target that Step wants to act on in this pass.
        struct Candidate
        {
            void* entity;
            Tracked* tracked;
            Tracked after;           // with the action
            Action action;
            double distance;
            bool crop;
            std::uint32_t ready;     // on the pass clock
            std::int64_t place[3];
        };
        // Owner thread only.
        constexpr std::uint32_t kMaxCandidates = 3 * kResultsPerQuery;
        Candidate g_candidates[kMaxCandidates];
        std::uint32_t g_candidateCount = 0;

        // Sends what Step decided, if the record allows it. The record comes first, so an event that
        // could not be sent is not tried again either.
        void Act(PassContext& c, void* entity, Tracked& t, const Action& action, const std::int64_t* position)
        {
            const bool loot = action.type == kActLoot;
            const Kind kind = static_cast<Kind>(t.kind);
            Claim claim = kClaimOk;
            if (kind == kKindChest)
            {
                claim = g_handled.ClaimChest(t.id, t.tmpl, position, loot);
                if (claim == kClaimOk && !loot)
                    g_handled.FindChest(t.id, t.tmpl, t.place); // it may have moved since it was in reach
            }
            else if (kind != kKindPlant || loot)
                claim = g_handled.ClaimBody(t.id, t.tmpl, loot, action.id, c.policy.sessionKey);
            if (claim != kClaimOk)
            {
                --(loot ? t.loots : t.accepts);
                t.phase = kPhaseDone;
                t.info.end = claim == kClaimFull ? kEndRecordFull : kEndHandled;
                return;
            }
            RowTotals& totals = g_rowTotals[RowOf(kind)];
            Slot before[LootPlan::kSlotCount];
            const bool slots = loot && kind != kKindPlant && ReadSlots(c.record, entity, before);
            if (loot ? !EmitLoot(c, t.id, action.id, t.info.bypassByte) : !EmitAccept(c, t.id, action.id))
            {
                g_counters.allocFailed.fetch_add(1, std::memory_order_relaxed);
                --(loot ? t.loots : t.accepts);
                t.phase = kPhaseDone;
                t.info.end = kEndSendFailed;
                return;
            }
            --c.budget;
            ++g_budgetUsed;
            if (!loot)
            {
                g_counters.accept.fetch_add(1, std::memory_order_relaxed);
                totals.accepts.fetch_add(1, std::memory_order_relaxed);
                t.info.acceptTick = c.tick;
                if (kind == kKindPlant && t.accepts == 1 && IsCrop(&LootTables::kTemplates[t.tmpl]))
                    totals.found.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            g_counters.loot.fetch_add(1, std::memory_order_relaxed);
            totals.sent.fetch_add(1, std::memory_order_relaxed);
            t.info.lootTick = c.tick;
            if (kind == kKindPlant)
            {
                if (IsCrop(&LootTables::kTemplates[t.tmpl]))
                    g_counters.cropSent.fetch_add(1, std::memory_order_relaxed);
                c.player->results.Add(t.id, static_cast<std::uint8_t>(RowOf(kind)), t.tmpl, nullptr, nullptr, c.realNow, c.tick);
                return;
            }
            if (kind != kKindChest)
                t.info.lock = LockOf(c, t.id); // only for the log, so after the event
            const AttemptLine line = LineFor(t);
            c.player->results.Add(t.id, static_cast<std::uint8_t>(RowOf(kind)), t.tmpl, &line, slots ? before : nullptr, c.realNow, c.tick);
        }

        void ProcessEntity(PassContext& c, std::uint32_t id, QuerySource source)
        {
            if (c.stop)
                return;
            void* entity = g_fns.lookup(c.world, id);
            if (entity == nullptr)
                return;
            const std::uint8_t* guid = *reinterpret_cast<const std::uint8_t* const*>(static_cast<std::uint8_t*>(entity) + kEntityGuidOffset);
            if (guid == nullptr)
                return;
            const LootTables::TemplateEntry* entry = FindTemplate(guid);
            const bool crop = IsCrop(entry);
            const Tracked* const known = crop ? c.player->crops.Find(id, static_cast<std::uint16_t>(entry - LootTables::kTemplates), c.now) : nullptr;
            // The key may be released between our accept and the loot event.
            const bool harvest = c.harvest || (known != nullptr && known->phase == kPhaseAccepted);
            bool cropRefused = false;
            const Kind kind = Admit(entry, source, c.rows, c.plants, c.chests, cropRefused, harvest);
            if (cropRefused)
                g_counters.cropRefused.fetch_add(1, std::memory_order_relaxed);
            // Where the handled chests nearby are now: also the finished ones, those out of reach and
            // with row 4 off. A few per pass, in turn. This never allows an event.
            bool keepPlace = false;
            if (entry != nullptr && entry->kind == LootTables::kKindChest && source == kFromInventory && g_handled.ChestCount() != 0)
            {
                keepPlace = c.chestsSeen >= c.player->chestTurn && c.chestsSeen < c.player->chestTurn + kChestPlaces;
                ++c.chestsSeen;
            }
            if (kind == kKindNone && !keepPlace)
                return;
            // Placed in the world, but nobody knows which part of its id stays the same.
            if (kind == kKindCorpse && (id & LootPlan::kSceneIdBit) != 0 && !g_passChecks.sceneIds)
                return;
            const auto* transform = reinterpret_cast<const std::int64_t*>(GetComponentData(c.record, entity, g_offsets.currentTransform));
            if (transform == nullptr)
                return;
            if (keepPlace)
                g_handled.FindChest(id, static_cast<std::uint16_t>(entry - LootTables::kTemplates), transform);
            if (kind == kKindNone)
                return;
            const double distance = FixedDistance(transform, c.playerPos);
            if (!(distance <= c.policy.radius[RowOf(kind)]))
                return;
            if (kind == kKindChest)
                g_counters.chestHit.fetch_add(1, std::memory_order_relaxed);
            else if (kind == kKindPlant)
                g_counters.plantHit.fetch_add(1, std::memory_order_relaxed);
            else
                g_counters.corpseHit.fetch_add(1, std::memory_order_relaxed);

            const auto tmpl = static_cast<std::uint16_t>(entry - LootTables::kTemplates);
            // A crop that gets no event takes no place in the table: its turn comes when others are
            // done, it had its loot event, or the list does not allow it.
            if (crop && known == nullptr && (c.cropsOpen >= kCropsAtOnce || g_handled.FindBody(id, tmpl) != nullptr ||
                CheckPlant(c.policy.filter, tmpl) != LootFilter::kAllow))
                return;
            Tracked* t = crop ? c.player->crops.Touch(id, kind, tmpl, c.now, nullptr) : c.player->tracked.Touch(id, kind, tmpl, c.now, &LogDrop);
            if (t == nullptr || t->passSeq == c.seq)
                return; // table full, or already handled in this pass (no event twice per pass)
            const bool isBody = kind == kKindCorpse || kind == kKindCreature;
            if (t->passSeq == 0) // new in the table
            {
                std::memcpy(t->place, transform, sizeof(t->place));
                const HandledRecord::Body* body = kind != kKindChest ? g_handled.FindBody(id, tmpl) : nullptr;
                const bool his = body != nullptr && body->done == 0 && body->session == c.policy.sessionKey;
                if (his && body->accepts != 0)
                {
                    // Left between our accept and the loot event: the same attempt goes on. Step
                    // ends it if the accept is not ours any more (the player's own E too).
                    t->phase = kPhaseAccepted;
                    t->accepts = body->accepts;
                    t->sentId = body->sentId;
                    t->lastActionMs = c.now;
                }
                else if (kind == kKindChest ? g_handled.FindChest(id, tmpl, transform) != nullptr : body != nullptr && !his)
                {
                    t->phase = kPhaseDone;
                    t->info.end = kEndHandled;
                }
                else if (crop)
                    ++c.cropsOpen;
                else
                    g_rowTotals[RowOf(kind)].found.fetch_add(1, std::memory_order_relaxed);
            }
            else if (isBody)
            {
                // A pass counts every number but 0, so the one before 1 is not known: a miss.
                Return(*t, c.now, t->passSeq + 1 != c.seq);
            }
            t->passSeq = c.seq;
            if (t->phase == kPhaseDone)
                return;
            c.player->bodies += isBody ? 1 : 0;
            c.player->cropsOpen += crop ? 1 : 0;
            if (t->wait != kWaitNone)
                (t->wait == kWaitQueue ? t->info.queueMs : t->info.budgetMs) += c.stepMs;
            t->wait = kWaitNone;
            // The game may refuse this player's E: nothing, and no attempt is used up. Before the
            // first accept, the 30 s start when the rights are there. The other times go on, as
            // when the player leaves and comes back.
            if (!MayLoot(c.rights))
            {
                c.rightsBlocked = true;
                t->passes = 0;
                if (t->accepts == 0)
                    t->limitMs = c.now;
                return;
            }

            Observation o;
            Observe(c, entity, kind, o);
            if (kind == kKindChest && ChestReady(o))
            {
                o.lock = LockOf(c, id);
                if (c.stop)
                    return;
            }
            else if (isBody && t->phase == kPhaseAccepted)
                o.lock = t->info.at[kAtRoll] == 0 || c.config.needRoll ? LockOf(c, id) : kLockYes; // it never leaves the entity
            AttemptInfo& info = t->info;
            info.world = c.generation;
            info.player = static_cast<std::uint8_t>(c.player - g_players + 1);
            info.source = source;
            for (int k = 0; k < 3; ++k)
                info.pos[k] = static_cast<float>(static_cast<double>(transform[k]) * (1.0 / 4294967296.0));
            info.acceptedId = o.acceptedId;
            info.offerId = o.currentId;
            info.active2D = o.active2D;
            info.state2E = o.state2E;
            info.lock = o.lock;
            info.seen = static_cast<std::uint8_t>((o.offerPresent ? kSeenOffer : 0) | (o.inventory ? kSeenInventory : 0) |
                (o.pickupKnown ? kSeenPickupKnown : 0) | (o.pickupItem ? kSeenPickupItem : 0) | (o.setupDone ? kSeenSetupDone : 0) |
                (o.dead ? kSeenDead : 0) | (o.lockOk ? kSeenLockOk : 0));

            if (crop && t->phase == kPhaseOffer && OwnPress(*t, o, c.now, c.playerId))
                return;
            c.config.fixedLoot = IsFixedLoot(entry);
            const Tracked before = *t;
            const Action action = Step(*t, o, c.now, c.playerId, c.config);
            if (action.type == kActNone)
            {
                if (crop && t->phase == kPhaseDone && t->info.end == kEndNotAccepted && t->accepts < kCropMaxAccepts)
                {
                    // Probably the player's own E after our accept, and it led to nothing.
                    t->phase = kPhaseOffer;
                    t->info.end = kEndNone;
                    t->ownSeen = 0;
                    t->limitMs = c.now;
                }
                else if (t->phase == kPhaseDone)
                    Finish(c, *t);
                return;
            }
            if (g_candidateCount == kMaxCandidates)
                return Undo(*t, before);
            Candidate& candidate = g_candidates[g_candidateCount++];
            candidate.entity = entity;
            candidate.tracked = t;
            candidate.after = *t;
            candidate.action = action;
            candidate.distance = distance;
            candidate.crop = crop;
            candidate.ready = t->firstSeenMs + t->info.at[kAtReady];
            std::memcpy(candidate.place, transform, sizeof(candidate.place));
            Undo(*t, before); // until it gets its event
        }

        void SendOne(PassContext& c, Candidate& candidate)
        {
            Tracked& t = *candidate.tracked;
            const Kind kind = static_cast<Kind>(t.kind);
            const bool allowed = StillAllowed(c, kind, candidate.distance);
            // The list got its first item after Step: from the next pass on, Step asks for the roll.
            if (allowed && candidate.action.type == kActLoot && (kind == kKindCorpse || kind == kKindCreature) &&
                candidate.after.info.at[kAtRoll] == 0 && NeedRoll(c.policy))
                return;
            const LootFilter::Verdict verdict = allowed ? CheckSource(c, candidate.entity, t) : LootFilter::kListPaused;
            if (verdict == LootFilter::kListPaused)
                return; // not now, and no attempt is used up
            if (verdict == LootFilter::kAllow)
            {
                t = candidate.after;
                Act(c, candidate.entity, t, candidate.action, candidate.place);
            }
            else
            {
                // Left for good, also if the list changes later. After our accept, the record
                // keeps everybody else away from it; before it, only this player stays away.
                t.phase = kPhaseDone;
                t.info.end = kEndExcluded;
                g_skippedSources.fetch_add(1, std::memory_order_relaxed);
            }
            if (t.phase != kPhaseDone)
                return;
            Finish(c, t);
            if (candidate.crop && t.loots != 0)
                c.player->crops.Forget(t.id, t.tmpl, nullptr, kEndLootSent); // the record knows it, also while it stands
        }

        // The nearest first, on a tie the one that was ready first. Ripe crops come last: there may be
        // hundreds. For the same reason they leave the last event of a game tick to the other targets
        // while one of those waits, whoever's it is.
        void SendAll(PassContext& c)
        {
            Candidate* order[kMaxCandidates];
            std::uint32_t lootsDue[2] = {}; // others, crops
            for (std::uint32_t i = 0; i < g_candidateCount; ++i)
            {
                order[i] = &g_candidates[i];
                lootsDue[g_candidates[i].crop ? 1 : 0] += g_candidates[i].action.type == kActLoot ? 1 : 0;
            }
            std::sort(order, order + g_candidateCount, [&c](const Candidate* a, const Candidate* b) {
                if (a->crop != b->crop)
                    return b->crop;
                return a->distance != b->distance ? a->distance < b->distance : c.now - a->ready > c.now - b->ready;
            });
            const WaitFor wait = c.budget == 0 ? kWaitBudget : kWaitQueue;
            for (std::uint32_t i = 0; i < g_candidateCount && !c.stop; ++i)
            {
                const bool loot = order[i]->action.type == kActLoot;
                const bool crop = order[i]->crop;
                const bool yield = crop && g_targetsWait && c.realNow - g_targetsWaitMs < kCropsYieldMs && EventsLeft(c.tick) <= 1;
                if (c.budget == 0 || yield || (c.budget == 1 && !loot && lootsDue[crop ? 1 : 0] != 0))
                {
                    if (!crop)
                    {
                        g_targetsWait = true;
                        g_targetsWaitMs = c.realNow;
                    }
                    order[i]->tracked->wait = wait;
                    g_counters.budgetStops.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
                lootsDue[crop ? 1 : 0] -= loot ? 1 : 0;
                SendOne(c, *order[i]);
            }
        }

        // Crops without an accept that are out of reach, or the key is released: they start anew.
        void ForgetCrops(PassContext& c)
        {
            for (std::uint32_t slot = 0; slot < TrackedTable::kSize; ++slot)
            {
                Tracked& t = c.player->crops.At(slot);
                if (t.id != 0 && t.phase == kPhaseOffer && t.passSeq != c.seq)
                    t = Tracked{};
            }
        }

        // The bodies of the last pass, by id.
        void LookAgain(PassContext& c)
        {
            for (std::uint32_t slot = 0; slot < TrackedTable::kSize; ++slot)
            {
                const Tracked& t = c.player->tracked.At(slot);
                if (t.id != 0 && (t.kind == kKindCorpse || t.kind == kKindCreature) && t.phase != kPhaseDone && t.passSeq + 1 == c.seq)
                    ProcessEntity(c, t.id, static_cast<QuerySource>(t.info.source));
            }
        }

        bool Guarded(PassContext& c, void (*work)(PassContext&))
        {
            __try
            {
                work(c);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        // Results are read inside a guarded block; the list is released in its own guarded block.
        bool ProcessResults(PassContext& c, const std::uint8_t* list, QuerySource source)
        {
            __try
            {
                std::uint64_t count = 0;
                const std::uint8_t* data = nullptr;
                std::memcpy(&count, list + g_list.countOffset, 8);
                std::memcpy(&data, list + g_list.dataOffset, 8);
                g_counters.queryResults.fetch_add(static_cast<std::uint32_t>(count), std::memory_order_relaxed);
                // In a field, the seedlings and the crops that are done stay in the box.
                const std::uint64_t limit = source == kFromDestroyOnLoot && (c.harvest || c.cropsOpen != 0) ? kResultsInField : kResultsPerQuery;
                const std::uint64_t n = count < limit ? count : limit;
                for (std::uint64_t i = 0; i < n && data != nullptr; ++i)
                {
                    std::uint32_t id = 0;
                    std::memcpy(&id, data + 16 * i, 4);
                    ProcessEntity(c, id, source);
                }
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        void RunQuery(PassContext& c, std::uint32_t hash, QuerySource source)
        {
            alignas(16) std::uint8_t list[kListBytes];
            const bool ok = CallQuery(c, list, hash) && ProcessResults(c, list, source);
            if (!ReleaseList(list) || !ok)
                c.fault = true;
        }

        HandledRecord::Alive AliveNow(void* context, std::uint32_t id, std::uint16_t tmpl, const std::int64_t** place)
        {
            const auto& c = *static_cast<const PassContext*>(context);
            void* entity = g_fns.lookup(c.world, id);
            if (entity == nullptr)
                return HandledRecord::kGone;
            const auto* guid = *reinterpret_cast<const std::uint8_t* const*>(static_cast<std::uint8_t*>(entity) + kEntityGuidOffset);
            if (guid == nullptr)
                return HandledRecord::kUnknown;
            if (CompareGuid(guid, LootTables::kTemplates[tmpl].guid) != 0)
                return HandledRecord::kGone;
            if (place != nullptr)
                *place = reinterpret_cast<const std::int64_t*>(GetComponentData(c.record, entity, g_offsets.currentTransform));
            return HandledRecord::kSame;
        }

        // Lookups by id of entities that may be gone.
        void Sweep(PassContext& c)
        {
            g_handled.Sweep(&AliveNow, [](void*, std::uint32_t id, std::uint16_t tmpl) { ForgetEverywhere(id, tmpl, kEndGone); }, &c);
            c.player->tracked.Sweep(c.now, &LogDrop);
        }
    }

    void RunPasses(const LootCore::MagnetCall& call, const LootCore::PlayerPolicy& policy, PlayerState& player)
    {
        const bool harvest = HoldsKey(player, call.interactHeld, LootRuntime::InputKnown(), call.nowMs);
        const bool area = call.nowMs - player.lastPassTick >= kPassIntervalMs;
        // Without a game tick, nobody knows whether anything has moved on since the last look.
        if (!area && (player.bodies == 0 || !LootRuntime::g_frame.worldTracking))
            return;
        if (area)
            player.lastPassTick = call.nowMs;
        InteractPass(call, policy, player, area, harvest);
    }

    void InteractPass(const LootCore::MagnetCall& call, const LootCore::PlayerPolicy& policy, PlayerState& player, bool area,
        bool harvest)
    {
        using namespace LootRuntime;
        if (call.record == nullptr || call.context == nullptr || call.playerId == 0 || g_fns.query == nullptr ||
            g_list.inlineOffset != 0x28 || g_list.inlineCapacity != 0x20)
            return;
        const std::uint32_t now = call.nowMs;
        PassContext c{};
        c.call = &call;
        c.policy = policy;
        c.player = &player;
        c.record = static_cast<std::uint8_t*>(const_cast<void*>(call.record));
        c.world = const_cast<void*>(call.context);
        c.playerId = call.playerId;
        c.playerPos = call.position;
        c.realNow = now;
        c.tick = call.gameTick;
        c.generation = call.world;
        c.rows = policy.rows;
        c.plants = kPlantsAllowed && g_plantsAllowed.load(std::memory_order_relaxed) != 0;
        c.chests = kChestsAllowed;
        c.harvest = harvest;
        c.cropsOpen = player.cropsOpen;
        c.budget = EventsLeft(call.gameTick);
        for (const std::uint32_t limit : { kEventsPerPass, static_cast<std::uint32_t>(policy.eventsPerPass) })
            c.budget = c.budget < limit ? c.budget : limit;
        c.config.extraDelayMs = policy.extraCorpseDelayMs;
        c.config.fastSecondPhase = g_fastSecondPhase.load(std::memory_order_relaxed) != 0;
        c.config.needRoll = NeedRoll(policy);

        const bool plantsOn = (c.rows & kRowGroundBit) != 0 && c.plants;
        const bool corpsesOn = (c.rows & kRowCorpsesBit) != 0;
        const bool chestsOn = (c.rows & kRowChestsBit) != 0 && c.chests;
        if (!plantsOn && !corpsesOn && !chestsOn)
            return;
        // A pass only counts when the game has moved on since the last one.
        if (g_frame.worldTracking && player.passSeq != 0 && call.gameTick == player.lastGameTick)
            return;
        const std::uint64_t clock = g_clockUs();
        const std::uint32_t before = player.PassClock();
        const std::uint64_t sinceLast = player.passSeq == 0 ? 0 : clock - player.lastPassUs;
        player.passClockUs += sinceLast < kMaxPassStepMs * 1000 ? sinceLast : kMaxPassStepMs * 1000;
        c.now = player.PassClock();
        c.stepMs = c.now - before;
        if (TickAge(now, g_lastAnyPassMs) >= kUnseenExpireMs) // real time, and before any event
            g_handled.EndPlaced([](void*, std::uint32_t id, std::uint16_t tmpl) { ForgetEverywhere(id, tmpl, kEndUnseen); }, nullptr);
        g_lastAnyPassMs = now;
        player.lastPassUs = clock;
        player.lastGameTick = call.gameTick;
        c.seq = ++player.passSeq == 0 ? ++player.passSeq : player.passSeq;
        c.rights = ReadRights(call.record, call.playerId);

        const float half = PassHalfExtent(c.rows, c.plants, c.chests, policy.radius[0], policy.radius[2], policy.radius[3]);
        alignas(16) float aabb[8] = {};
        constexpr float kScale = 1.0f / 4294967296.0f;
        for (int k = 0; k < 3; ++k)
        {
            const float centre = static_cast<float>(call.position[k]) * kScale;
            aabb[k] = centre - half;
            aabb[4 + k] = centre + half;
        }
        c.aabb = aabb;

        g_candidateCount = 0;
        player.bodies = 0;
        const bool cropsBefore = player.cropsOpen != 0;
        if (area)
            player.cropsOpen = 0;
        if (!area)
            c.fault = !Guarded(c, &LookAgain);
        else
            RunQuery(c, LootPlan::kHashInventory, kFromInventory);
        if (area && !c.fault && !c.stop && (plantsOn || corpsesOn))
            RunQuery(c, LootPlan::kHashDestroyOnLoot, kFromDestroyOnLoot);
        if (area && !c.fault && !c.stop && corpsesOn)
            RunQuery(c, LootPlan::kHashDisableColliderModeChanges, kFromDeadMarker);
        if (area && !c.fault && !c.stop && (harvest || cropsBefore))
            ForgetCrops(c);
        if (!c.fault && !Guarded(c, &SendAll))
            c.fault = true;
        if (area)
            c.player->chestTurn = c.chestsSeen > c.player->chestTurn + kChestPlaces ? c.player->chestTurn + kChestPlaces : 0;
        if (area && !c.fault && !Guarded(c, &Sweep))
            c.fault = true;
        if (c.rightsBlocked)
            g_counters.rightsBlocked.fetch_add(1, std::memory_order_relaxed);
        g_handledBodies.store(static_cast<std::uint32_t>(g_handled.BodyCount()), std::memory_order_relaxed);
        g_handledChests.store(static_cast<std::uint32_t>(g_handled.ChestCount()), std::memory_order_relaxed);
        if (g_handled.BodiesFull() || g_handled.ChestsFull())
            g_recordsFull.fetch_or((g_handled.BodiesFull() ? 1u : 0u) | (g_handled.ChestsFull() ? 2u : 0u), std::memory_order_relaxed);
        if (c.fault)
        {
            // Fail closed: the worker sees the fault and turns the pass rows off (reason 2). The
            // latch is never cleared, so a worker tick that already computed "pass ok" before it
            // saw this fault cannot switch the pass back on (R2-3); the wrapper checks it too.
            g_passLatchedOff.store(1, std::memory_order_relaxed);
            g_passEnabled.store(0, std::memory_order_relaxed);
            g_passFaults.fetch_add(1, std::memory_order_relaxed);
        }
    }

    namespace
    {
        struct ProbeContext
        {
            std::uint8_t* record;
            void* world;
        };

        void ProbeEntity(void* context, std::uint32_t id, std::uint16_t tmpl, bool slots, Probe& out)
        {
            const auto& c = *static_cast<const ProbeContext*>(context);
            void* entity = LootRuntime::g_fns.lookup(c.world, id);
            out.gone = entity == nullptr;
            if (entity == nullptr || !slots)
                return;
            const auto* guid = *reinterpret_cast<const std::uint8_t* const*>(static_cast<std::uint8_t*>(entity) + kEntityGuidOffset);
            if (guid == nullptr)
                return;
            out.gone = CompareGuid(guid, LootTables::kTemplates[tmpl].guid) != 0; // another entity has the id now
            if (!out.gone)
                out.slotsRead = ReadSlots(c.record, entity, out.slots);
        }
    }

    void CheckResults(const LootCore::MagnetCall& call, PlayerState& player)
    {
        // lookup is only known to be valid when the whole pass resolved.
        if (player.results.Pending() == 0 || LootRuntime::g_resultsOff.load(std::memory_order_relaxed) != 0 ||
            LootRuntime::g_fns.query == nullptr || call.record == nullptr || call.context == nullptr)
            return;
        ProbeContext context{ static_cast<std::uint8_t*>(const_cast<void*>(call.record)), const_cast<void*>(call.context) };
        __try
        {
            player.results.Check(call.nowMs, call.gameTick, &ProbeEntity, &context);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            LootRuntime::g_resultsOff.store(1, std::memory_order_relaxed);
        }
    }
}
