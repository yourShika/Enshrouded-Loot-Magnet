#pragma once
// Who a player is on the server, and what the mod may do for this player (CONTRACTS.md 8.2, 11).
// The settings know a player only by the account hash; the magnet knows an entity id, which is a slot
// number that the game gives to somebody else later. BasicPlayerInfos of the same call joins them.

#include "server/server_settings.h"

namespace LootServer
{
    constexpr int kSlots = 64;                       // entity ids 1 to 64
    constexpr std::uint32_t kMaxPolicyFaults = 16;   // access faults until the list of players is left alone

    // LootCore::PolicyFn. Hook threads.
    LootCore::Decision ServerPolicy(const LootCore::MagnetCall& call, LootCore::PlayerPolicy& out);

    // Worker thread. nullptr: everybody is off. The old rules must live for 10 more seconds.
    void PublishRules(const ServerRules* rules);
    std::uint32_t PolicyFaults();

    // Who was last seen in a slot, released or not.
    struct Sighting
    {
        std::uint64_t account = 0;
        std::uint32_t calls = 0;                     // changes with every call of this slot
        std::uint8_t rights = 0;
    };
    bool ReadSighting(int slot, Sighting& out);      // worker thread; slot 1 to 64; false: nobody yet
}
