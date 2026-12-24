#include "loot/loot_identity.h"
#include "loot/loot_patch.h"
#include "rework/local_player_layout.h"

#include <cstdio>
#include <cstring>

namespace LootIdentity
{
    std::atomic<std::uint64_t> g_localIdentity{ 0 };
    std::atomic<bool> g_active{ false };
    std::atomic<std::uint32_t> g_effective{ 0 };
    std::atomic<std::uint32_t> g_uiOpen{ 0 };
    std::atomic<float> g_groundRadius{ 8.0f }, g_dropsRadius{ 8.0f }, g_corpseRadius{ 6.0f }, g_chestRadius{ 4.0f };
    std::atomic<std::uint32_t> g_corpseDelayMs{ 0 };
    std::atomic<FilterFn> g_filter{ nullptr };

    namespace
    {
        // Seqlock with one writer at a time: a second one skips its sample.
        std::atomic<std::uint32_t> g_sampleSeq{ 0 };
        std::atomic<std::uint32_t> g_sampleId{ 0 }, g_sampleTick{ 0 };
        std::atomic<std::int64_t> g_samplePos[3]{};

        void WriteSample(std::uint32_t id, const std::int64_t* pos)
        {
            std::uint32_t seq = g_sampleSeq.load(std::memory_order_relaxed);
            if ((seq & 1) != 0 || !g_sampleSeq.compare_exchange_strong(seq, seq + 1, std::memory_order_acquire))
                return;
            std::atomic_thread_fence(std::memory_order_release);
            g_sampleId.store(id, std::memory_order_relaxed);
            g_sampleTick.store(GetTickCount(), std::memory_order_relaxed);
            for (int k = 0; k < 3; ++k)
                g_samplePos[k].store(pos[k], std::memory_order_relaxed);
            g_sampleSeq.store(seq + 2, std::memory_order_release);
        }

        bool ReadTransform(const void* record, std::int64_t (&pos)[3])
        {
            __try
            {
                const auto* transform = static_cast<const std::int64_t* const*>(record)[kTransformSlot];
                if (transform == nullptr)
                    return false;
                std::memcpy(pos, transform, sizeof(pos));
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        bool Refuse(char* message, std::size_t size, const char* text)
        {
            std::snprintf(message, size, "%s", text);
            return false;
        }

        bool BodyAt(const MinimapImage::ImageView& image, std::uint64_t callRva, const char* pattern)
        {
            std::uint64_t target = 0;
            MinimapImage::BytePattern body;
            return MinimapImage::DecodeRel32Call(image, callRva, target) && MinimapImage::ParsePattern(pattern, body) &&
                MinimapImage::MatchPatternAt(image, target, body);
        }
    }

    bool ResolveSite(const MinimapImage::ImageView& image, Site& site, char* message, std::size_t messageSize)
    {
        site = Site{};
        const std::uint64_t function = MinimapImage::FindNamedSystemFunctionRva(image, "client_player_focus");
        const std::uint64_t descriptor = LootPlan::FindNamedSystemDescriptorRva(image, "client_player_focus");
        if (function == 0 || descriptor == 0)
            return Refuse(message, messageSize, "system client_player_focus not found");
        if (!MinimapImage::IsFunctionStartRva(image, function))
            return Refuse(message, messageSize, "client_player_focus is not a function start");
        // The same code is in other systems too, so only inside this function.
        std::uint64_t filter[2] = {}, record[2] = {}, next[2] = {};
        if (MinimapImage::FindPatternRvas(image, function, 0x100,
                "48 8B 5D ?? 48 8D 55 ?? 48 8B CE E8 ?? ?? ?? ?? 48 8B D3 8B 08 E8 ?? ?? ?? ?? 84 C0 0F 84", filter, 2) != 1)
            return Refuse(message, messageSize, "the player filter is not there exactly once");
        // Set up once, and filled again for each entity: both calls get the size and the buffer.
        if (MinimapImage::FindPatternRvas(image, function, 0x40, "41 B8 ?? ?? ?? ?? 48 8D 55 ?? 48 8B F1 E8", record, 2) != 1 ||
            MinimapImage::FindPatternRvas(image, function, 0x40, "41 B8 ?? ?? ?? ?? 48 8D 55 ?? 48 8B CE E8", next, 2) != 1)
            return Refuse(message, messageSize, "the record buffer is not there exactly once");
        if (!BodyAt(image, filter[0] + 0x0B, LocalPlayerLayout::kEntityIdBody) ||
            !BodyAt(image, filter[0] + 0x15, LocalPlayerLayout::kCompareBody))
            return Refuse(message, messageSize, "the helpers of the player filter have other bodies");
        char transform[64], local[64];
        if (!LootPlan::DescriptorName(image, descriptor, 0x38, 1, transform, sizeof(transform)) ||
            std::strcmp(transform, "RenderTransform") != 0 ||
            !LootPlan::DescriptorName(image, descriptor, 0x98, 0, local, sizeof(local)) || std::strcmp(local, "LocalPlayerData") != 0)
            return Refuse(message, messageSize, "client_player_focus declares other components");
        std::uint32_t recordSize = 0, nextSize = 0;
        std::int8_t recordDisp = 0, nextDisp = 0, localDisp = 0;
        if (!image.ReadRva(record[0] + 2, recordSize) || !image.ReadRva(record[0] + 9, recordDisp) ||
            !image.ReadRva(next[0] + 2, nextSize) || !image.ReadRva(next[0] + 9, nextDisp) ||
            !image.ReadRva(filter[0] + 3, localDisp) || recordSize != kRecordSize || nextSize != kRecordSize)
            return Refuse(message, messageSize, "the record has another size");
        if (nextDisp != recordDisp || localDisp - recordDisp != static_cast<int>(8 * kLocalPlayerSlot))
            return Refuse(message, messageSize, "LocalPlayerData is in another record slot");
        const std::uint8_t* call = image.At(filter[0] + 0x15, sizeof(site.vanilla));
        std::memcpy(site.vanilla, call, sizeof(site.vanilla));
        site.function = function;
        site.call = filter[0] + 0x15;
        site.recordDisp = recordDisp;
        return true;
    }

    void BuildStub(const Site& site, std::uint64_t target, std::uint8_t (&out)[kStubSize])
    {
        const std::uint8_t code[] = { 0x4C, 0x8D, 0x45, static_cast<std::uint8_t>(site.recordDisp), 0x49, 0x89, 0xF1, 0xFF, 0x25, 0, 0, 0, 0 };
        static_assert(sizeof(code) + sizeof(target) == kStubSize, "stub size");
        std::memcpy(out, code, sizeof(code));
        std::memcpy(out + sizeof(code), &target, sizeof(target));
    }

    InstallResult Install(const Site& site, char* message, std::size_t messageSize)
    {
        // Kept for the next try when the threads could not be stopped.
        static std::uint64_t page = 0;
        static LootPatch::ThreadFreeze freeze;
        const std::uint64_t call = MinimapImage::CurrentProcessImage().runtimeBase + site.call;
        if (page == 0)
        {
            const std::uint64_t memory = LootPatch::AllocateNear(call, LootPatch::kPageSize);
            if (memory == 0)
            {
                Refuse(message, messageSize, "no free page near the exe");
                return kInstallFailed;
            }
            std::uint8_t stub[kStubSize];
            BuildStub(site, reinterpret_cast<std::uint64_t>(&LootFocusCompare), stub);
            std::memcpy(reinterpret_cast<void*>(memory), stub, sizeof(stub));
            DWORD old = 0;
            if (!VirtualProtect(reinterpret_cast<void*>(memory), LootPatch::kPageSize, PAGE_EXECUTE_READ, &old))
            {
                Refuse(message, messageSize, "the stub page could not be made executable");
                return kInstallFailed;
            }
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(memory), sizeof(stub));
            page = memory;
        }
        const std::int64_t delta = static_cast<std::int64_t>(page - (call + 5));
        const auto rel = static_cast<std::int32_t>(delta);
        std::uint8_t operand[4];
        std::memcpy(operand, &rel, sizeof(operand));
        // The operand crosses an aligned 8 bytes, so nobody may run the call during the write. No
        // thread can stand inside it. Nothing between Freeze and Thaw may allocate, log or lock.
        const LootPatch::CodeRange range{ call, sizeof(site.vanilla) };
        if (freeze.Freeze(&range, 1) != LootPatch::kFreezeOk)
        {
            std::snprintf(message, messageSize, "the game threads could not be stopped (%s, error 0x%lX)",
                freeze.failStep != nullptr ? freeze.failStep : "busy", freeze.failError);
            return kInstallRetry;
        }
        const bool written = LootPatch::WriteCode(call + 1, operand, sizeof(operand), site.vanilla + 1, nullptr, 0);
        freeze.Thaw();
        if (!written)
            Refuse(message, messageSize, "the call has other bytes now, or they could not be written");
        return written ? kInstalled : kInstallFailed;
    }

    bool ReadSample(Sample& out)
    {
        for (int attempt = 0; attempt < 16; ++attempt)
        {
            const std::uint32_t seq = g_sampleSeq.load(std::memory_order_acquire);
            if (seq == 0)
                return false;
            Sample sample;
            sample.id = g_sampleId.load(std::memory_order_relaxed);
            sample.tickMs = g_sampleTick.load(std::memory_order_relaxed);
            for (int k = 0; k < 3; ++k)
                sample.pos[k] = g_samplePos[k].load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if ((seq & 1) == 0 && g_sampleSeq.load(std::memory_order_relaxed) == seq)
            {
                out = sample;
                return true;
            }
            YieldProcessor();
        }
        return false;
    }

    void ResetSample()
    {
        g_sampleSeq.store(0);
        g_sampleId.store(0);
    }

    LootCore::Decision ClientPolicy(const LootCore::MagnetCall& call, LootCore::PlayerPolicy& out)
    {
        const std::uint64_t identity = PackIdentity(call.world, call.playerId);
        if (!g_active.load(std::memory_order_relaxed) || identity == 0 || g_localIdentity.load(std::memory_order_relaxed) != identity)
            return LootCore::kVanilla;
        out.sessionKey = identity;
        out.rows = g_uiOpen.load(std::memory_order_relaxed) != 0 ? 0 : g_effective.load(std::memory_order_relaxed);
        out.radius[0] = g_groundRadius.load(std::memory_order_relaxed);
        out.radius[1] = g_dropsRadius.load(std::memory_order_relaxed);
        out.radius[2] = g_corpseRadius.load(std::memory_order_relaxed);
        out.radius[3] = g_chestRadius.load(std::memory_order_relaxed);
        out.extraCorpseDelayMs = g_corpseDelayMs.load(std::memory_order_relaxed);
        const FilterFn filter = g_filter.load(std::memory_order_relaxed);
        out.filter = filter != nullptr ? filter() : nullptr;
        return out.rows != 0 ? LootCore::kCollect : LootCore::kFilterOnly;
    }
}

// In place of the game's compare helper, on the client's own thread. The same read, the same answer.
extern "C" bool LootFocusCompare(std::uint32_t id, const void* localPlayerData, const void* record, const void*)
{
    std::uint32_t localId = 0;
    std::memcpy(&localId, static_cast<const std::uint8_t*>(localPlayerData) + LocalPlayerLayout::kLocalIdOffset, sizeof(localId));
    if (localId != id)
        return false;
    std::int64_t pos[3];
    if (id != 0 && LootIdentity::ReadTransform(record, pos))
        LootIdentity::WriteSample(id, pos);
    return true;
}

namespace LootRuntime
{
    LocalResult IdentifyLocalPlayer(const PlayerRing& ring, std::uint32_t now, const LocalEvidence& evidence, LocalHistory& history)
    {
        LocalResult result;
        if (history.world != evidence.world)
        {
            // Another server world: who we were says nothing about who we are. What was learned
            // about the sample itself stays.
            history.ClearIdentity();
            history.world = evidence.world;
        }
        std::uint32_t ids[PlayerRing::kSlots] = {};
        std::int64_t positions[PlayerRing::kSlots][3] = {};
        int seen = 0;
        for (int i = 0; i < PlayerRing::kSlots; ++i)
        {
            const std::uint32_t id = ring.id[i].load(std::memory_order_relaxed);
            const std::uint32_t tick = ring.tick[i].load(std::memory_order_acquire);
            if (id == 0 || tick == 0 || TickAge(now, tick) >= 2000)
                continue;
            bool duplicate = false;
            for (int k = 0; k < seen; ++k)
                duplicate = duplicate || ids[k] == id;
            if (duplicate)
                continue;
            ids[seen] = id;
            for (int k = 0; k < 3; ++k)
                positions[seen][k] = ring.pos[i][k].load(std::memory_order_relaxed);
            ++seen;
        }
        result.playersSeen = seen;
        if (seen == 0)
            return result;
        if (seen >= 2)
            history.multiTick = now == 0 ? 1 : now;

        // A sample without an id is not known to be ours: it proves nothing.
        const std::uint32_t ownId = evidence.fresh ? evidence.id : 0;
        const bool havePos = ownId != 0 && evidence.pos != nullptr;
        double distance[PlayerRing::kSlots] = {};
        int previous = -1, own = -1;
        for (int i = 0; i < seen; ++i)
        {
            distance[i] = havePos ? FixedDistance(positions[i], evidence.pos) : -1.0;
            if (havePos && distance[i] <= kLocalMatchM)
                history.posProven = true;
            if (history.localId != 0 && ids[i] == history.localId)
                previous = i;
            if (ownId != 0 && ids[i] == ownId)
                own = i;
        }
        if (own >= 0 && havePos && distance[own] <= kLocalMatchM)
            history.idProven = true;
        const bool recentMulti = history.multiTick != 0 && now - history.multiTick < kMultiWindowMs;
        const bool solo = seen == 1 && !recentMulti;
        result.mode = solo ? kLocalSolo : kLocalHost;
        result.matchDistance = solo ? distance[0] : -1.0;

        if (ring.Overflowed(now))
        {
            // More distinct players than slots within seconds: guests can no longer be told apart
            // (offer owners, drop attribution). Nobody gets extensions or the pass (R2-4).
            result.mode = kLocalHost;
            result.ringOverflow = true;
            result.notIdentified = true;
            return result;
        }
        if (evidence.worldConflict)
        {
            result.worldConflict = true;
            result.notIdentified = true;
            return result;
        }

        if (own >= 0)
        {
            result.matchDistance = distance[own];
            const bool tooFar = havePos && history.posProven && distance[own] > kLocalFarM;
            if (!tooFar && (solo || history.idProven))
            {
                result.localId = ids[own];
                result.proof = kProofId;
                history.localId = ids[own];
                history.identifiedTick = now == 0 ? 1 : now;
                return result;
            }
        }

        // No proof now. An earlier proof in this world may stand while there is no fresh sample,
        // never against one.
        if (ownId == 0 && previous >= 0 && history.identifiedTick != 0)
        {
            const std::uint32_t age = now - history.identifiedTick;
            const bool hold = solo && (evidence.worldTracked || age < kUntrackedHoldMs);
            if (hold || age < kLocalGraceMs)
            {
                result.localId = ids[previous];
                result.grace = !hold;
                result.proof = kProofHeld;
                return result;
            }
        }
        result.refusedSwitch = history.localId != 0 && previous < 0;
        result.notIdentified = true;
        return result;
    }
}
