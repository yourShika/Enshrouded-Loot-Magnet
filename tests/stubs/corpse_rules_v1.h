#pragma once

// The rules for enemy corpses of loot_mod.dll 1.0.0 (commit 43ce8e3), frozen: the corpse simulation
// plays the same traces with them and with the current ones. Do not change them.
// Step is a copy of its body part. The pass around it is shortened to what a body needs: the order of
// the queries, 2 events per pass, no look at a body without an event left, 10 s until it is forgotten.

#include <cstdint>
#include <map>
#include <vector>

namespace CorpseRulesV1
{
    // What a pass saw of a body in reach.
    struct Observation
    {
        bool offerPresent, foreignOwner, inventory, pickupKnown, pickupItem, setupDone, dead;
        std::uint8_t active2D, state2E;
        std::uint32_t owner, acceptedId, currentId;
    };

    struct Body
    {
        std::uint32_t id;
        Observation seen;
    };

    enum ActionType : std::uint8_t { kActNone = 0, kActAccept, kActLoot };
    struct Event
    {
        ActionType type;
        std::uint32_t body, offerId;
    };

    enum Phase : std::uint8_t { kPhaseOffer = 0, kPhaseAccepted, kPhaseDone };

    struct Tracked
    {
        std::uint32_t firstSeenMs, lastSeenMs, lastActionMs, sentId;
        std::uint8_t phase, accepts, passes, confirmed;
    };

    struct Handled
    {
        std::uint8_t accepts;
        std::uint32_t sentId;
        bool done;
    };

    class Player
    {
    public:
        explicit Player(std::uint32_t id) : m_id(id) {}
        // One pass, every 100 ms. inReach: in the order of the queries.
        std::vector<Event> Pass(std::uint32_t nowMs, const std::vector<Body>& inReach);

    private:
        std::uint32_t m_id;
        std::uint32_t m_clock = 0, m_lastPassMs = 0;
        bool m_first = true;
        std::map<std::uint32_t, Tracked> m_tracked;
        std::map<std::uint32_t, Handled> m_handled;
    };
}
