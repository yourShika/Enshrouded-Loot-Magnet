#include "server/server_policy.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <cstring>

namespace LootServer
{
    namespace
    {
        constexpr std::size_t kEntrySize = 0xA0;     // keen::BasicPlayerInfo, as the game's own rights function reads it
        constexpr std::size_t kIdOffset = 0x00, kHandleOffset = 0x04, kAccountOffset = 0x08, kRightsOffset = 0x9D;

        struct PlayerInfo
        {
            std::uint64_t account = 0;
            std::uint32_t id = 0, handle = 0;
            std::uint8_t rights = 0;
        };

        // One writer at a time (odd sequence). A hook that finds the slot busy skips it.
        struct SeenSlot
        {
            std::atomic<std::uint32_t> sequence{ 0 };
            std::atomic<std::uint64_t> account{ 0 };
            std::atomic<std::uint32_t> tick{ 0 }, rights{ 0 };
        };

        std::atomic<const ServerRules*> g_rules{ nullptr };
        std::atomic<std::uint32_t> g_faults{ 0 };
        SeenSlot g_seen[kSlots];

        bool ReadInfo(const void* infos, std::uint32_t playerId, PlayerInfo& out)
        {
            __try
            {
                const auto* entry = static_cast<const std::uint8_t*>(infos) + (playerId - 1) * kEntrySize;
                std::memcpy(&out.id, entry + kIdOffset, sizeof(out.id));
                std::memcpy(&out.handle, entry + kHandleOffset, sizeof(out.handle));
                std::memcpy(&out.account, entry + kAccountOffset, sizeof(out.account));
                out.rights = entry[kRightsOffset];
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                g_faults.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
        }

        std::uint64_t Mix(std::uint64_t x) // the last step of splitmix64: every input has its own result
        {
            x = (x ^ x >> 30) * 0xBF58476D1CE4E5B9ull;
            x = (x ^ x >> 27) * 0x94D049BB133111EBull;
            return x ^ x >> 31;
        }

        std::uint64_t SessionKey(std::uint32_t world, const PlayerInfo& info)
        {
            const std::uint64_t key = Mix(Mix(info.account) + (static_cast<std::uint64_t>(world) << 32 | info.handle));
            return key != 0 ? key : 1;
        }

        void NoteSeen(const LootCore::MagnetCall& call, const PlayerInfo& info)
        {
            SeenSlot& slot = g_seen[call.playerId - 1];
            std::uint32_t sequence = slot.sequence.load(std::memory_order_relaxed);
            if ((sequence & 1) != 0 || !slot.sequence.compare_exchange_strong(sequence, sequence + 1, std::memory_order_acquire))
                return;
            std::atomic_thread_fence(std::memory_order_release);
            slot.account.store(info.account, std::memory_order_relaxed);
            slot.tick.store(call.nowMs, std::memory_order_relaxed);
            slot.rights.store(info.rights, std::memory_order_relaxed);
            slot.sequence.store(sequence + 2, std::memory_order_release);
        }
    }

    LootCore::Decision ServerPolicy(const LootCore::MagnetCall& call, LootCore::PlayerPolicy& out)
    {
        PlayerInfo info;
        if (call.basicPlayerInfos == nullptr || call.playerId == 0 || call.playerId > kSlots ||
            g_faults.load(std::memory_order_relaxed) >= kMaxPolicyFaults || !ReadInfo(call.basicPlayerInfos, call.playerId, info))
            return LootCore::kVanilla;
        if (info.id != call.playerId || info.handle == 0 || (info.handle & 0x3F) + 1 != call.playerId || info.account == 0)
            return LootCore::kVanilla;
        NoteSeen(call, info);
        const ServerRules* rules = g_rules.load(std::memory_order_acquire);
        if (rules == nullptr || !rules->enabled)
            return LootCore::kVanilla;
        const PlayerRules* player = rules->Find(info.account);
        if (player == nullptr)
            return LootCore::kVanilla;
        out = LootCore::PlayerPolicy{};
        out.sessionKey = SessionKey(call.world, info);
        out.rows = player->rows;
        // Loose items come only to players who have the game's own auto-collect on: like this,
        // somebody without any mod can switch that part off.
        if (!call.autoCollect)
            out.rows &= ~static_cast<std::uint32_t>(LootCore::kGround | LootCore::kMinedDrops);
        std::memcpy(out.radius, player->radius, sizeof(out.radius));
        out.filter = &player->filter;
        out.eventsPerPass = rules->eventsPerPass;
        return out.rows != 0 ? LootCore::kCollect : LootCore::kFilterOnly;
    }

    void PublishRules(const ServerRules* rules) { g_rules.store(rules, std::memory_order_seq_cst); }

    std::uint32_t PolicyFaults() { return g_faults.load(std::memory_order_relaxed); }

    bool ReadSighting(int slotNumber, Sighting& out)
    {
        const SeenSlot& slot = g_seen[slotNumber - 1];
        for (int i = 0; i < 100; ++i)
        {
            const std::uint32_t before = slot.sequence.load(std::memory_order_acquire);
            if (before == 0)
                return false;
            if ((before & 1) == 0)
            {
                out.account = slot.account.load(std::memory_order_relaxed);
                out.tickMs = slot.tick.load(std::memory_order_relaxed);
                out.rights = static_cast<std::uint8_t>(slot.rights.load(std::memory_order_relaxed));
                std::atomic_thread_fence(std::memory_order_acquire);
                if (slot.sequence.load(std::memory_order_relaxed) == before)
                    return true;
            }
            YieldProcessor();
        }
        return false;
    }
}
