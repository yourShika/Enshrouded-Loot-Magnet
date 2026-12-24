#pragma once

// Which world this process simulates, and who the local player is in it (docs/loot-menu.md 2.5
// and 9.9). Pure: the worker passes the call counters, the player ring and our own
// player's evidence; tests/loot_core_test.cpp replays recorded sessions through the same code.
//
// A server-world magnet call proves that this process runs a server world (solo or hosting).
// A client-world call (the client's prediction) proves only that a client plays here, which is
// also true in solo and while hosting. Both stop together in the offline pause, on loading
// screens and in other gaps of any length. So:
//   - new server-world calls always decide: server;
//   - only client-world calls, for long enough, mean remote client;
//   - no calls at all decide nothing: the last answer is kept.

#include "loot/loot_identity.h"

#include <cstdint>

namespace LootRuntime
{
    // The same numbers as EmbervaleLoot::Mode.
    enum PlayMode : LONG { kPlayUnknown = 0, kPlaySolo = 1, kPlayHost = 2, kPlayClient = 3 };

    enum Authority : int { kAuthorityUnknown = 0, kAuthorityServer = 1, kAuthorityClient = 2 };

    // Client-only play before the answer is "remote client". Only steps with new client-world calls
    // count, each with the time since the previous call of either world (at most
    // kClientCountedGapMs), so neither a long pause nor a worker stall adds up to it.
    constexpr std::uint32_t kClientPlayMs = 5000;         // nothing known yet
    constexpr std::uint32_t kClientPlayAfterServerMs = 10000; // after a server world and a quiet gap (every
                                                          // world change has one: lobby, connecting, loading)
    constexpr std::uint32_t kClientPlayNoGapMs = 60000;   // after a server world without any quiet gap
    constexpr std::uint32_t kClientCountedGapMs = 1000;
    constexpr std::uint32_t kQuietGapMs = 2000;
    // Without a server-world call for this long the switches have no effect right now (pause,
    // system menu, loading screen). Only the hint in the menu uses it, never the mode.
    constexpr std::uint32_t kWaitingMs = 2000;

    struct ModeInputs
    {
        std::uint32_t now = 0;
        std::uint32_t serverCalls = 0;  // g_serverCalls: counts up, may wrap
        std::uint32_t clientCalls = 0;  // g_clientCalls
        LocalEvidence local;            // our own sample and the world generation
    };

    struct ModeDecision
    {
        Authority authority = kAuthorityUnknown;
        LONG mode = kPlayUnknown;
        std::uint32_t localId = 0;      // local player in world local.world, 0 = nobody
        bool unidentified = false;      // server world, players seen, none proven to be ours (reason 6)
        bool waiting = false;           // nothing is simulated here right now (hint only, reason 7)
        LocalResult who;
    };

    class ModeMachine
    {
    public:
        // Worker start: the counters may hold calls of an earlier worker, so the first step only
        // remembers them, and the authority starts as unknown. Proofs about the sample
        // (posProven, idProven) stay; the identity does not.
        void Restart();
        ModeDecision Step(const ModeInputs& in, const PlayerRing& ring);

        std::uint32_t ClientOnlyMs() const { return m_clientOnlyMs; }
        const LocalHistory& History() const { return m_history; }

    private:
        Authority Advance(const ModeInputs& in);

        Authority m_authority = kAuthorityUnknown;
        bool m_primed = false;
        bool m_quietGap = false;           // a gap of both call types since the last server-world call
        std::uint32_t m_serverCalls = 0;
        std::uint32_t m_clientCalls = 0;
        std::uint32_t m_lastActivity = 0;  // last step with new calls of either world
        std::uint32_t m_lastServer = 0;    // last step with new server-world calls
        std::uint32_t m_clientOnlyMs = 0;
        std::uint32_t m_world = 0;
        LONG m_soloHost = kPlayUnknown; // last solo/host answer in this world
        LocalHistory m_history;
    };
}
