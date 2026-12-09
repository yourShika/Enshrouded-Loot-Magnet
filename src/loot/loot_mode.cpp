#include "loot/loot_mode.h"

namespace LootRuntime
{
    void ModeMachine::Restart()
    {
        LocalHistory kept;
        kept.posProven = m_history.posProven;
        kept.idProven = m_history.idProven;
        *this = ModeMachine{};
        m_history = kept;
    }

    Authority ModeMachine::Advance(const ModeInputs& in)
    {
        if (!m_primed)
        {
            m_primed = true;
            m_serverCalls = in.serverCalls;
            m_clientCalls = in.clientCalls;
            m_lastActivity = in.now;
            m_lastServer = in.now;
            return m_authority;
        }
        // Inequality, not "greater": the counters wrap.
        const bool server = in.serverCalls != m_serverCalls;
        const bool client = in.clientCalls != m_clientCalls;
        m_serverCalls = in.serverCalls;
        m_clientCalls = in.clientCalls;
        if (server)
        {
            // Wins when both changed, whatever was counted before.
            m_authority = kAuthorityServer;
            m_clientOnlyMs = 0;
            m_quietGap = false;
            m_lastServer = in.now;
            m_lastActivity = in.now;
        }
        else if (client)
        {
            const std::uint32_t since = in.now - m_lastActivity;
            if (since >= kQuietGapMs)
                m_quietGap = true;
            m_clientOnlyMs += since < kClientCountedGapMs ? since : kClientCountedGapMs;
            if (m_clientOnlyMs > kClientPlayNoGapMs)
                m_clientOnlyMs = kClientPlayNoGapMs;
            m_lastActivity = in.now;
            const std::uint32_t needed = m_authority != kAuthorityServer ? kClientPlayMs
                : (m_quietGap ? kClientPlayAfterServerMs : kClientPlayNoGapMs);
            if (m_clientOnlyMs >= needed)
                m_authority = kAuthorityClient;
        }
        return m_authority;
    }

    ModeDecision ModeMachine::Step(const ModeInputs& in, const PlayerRing& ring)
    {
        ModeDecision out;
        out.authority = Advance(in);
        if (out.authority != kAuthorityServer)
        {
            // No server world: no identity. A later world needs its own proof.
            m_history.ClearIdentity();
            m_soloHost = EmbervaleLoot::kModeUnknown;
            out.mode = out.authority == kAuthorityClient ? EmbervaleLoot::kModeClient : EmbervaleLoot::kModeUnknown;
            out.waiting = out.authority == kAuthorityUnknown;
            return out;
        }
        if (in.local.world != m_world)
        {
            m_world = in.local.world;
            m_soloHost = EmbervaleLoot::kModeUnknown;
        }
        out.waiting = in.now - m_lastServer >= kWaitingMs;
        out.who = IdentifyLocalPlayer(ring, in.now, in.local, m_history);
        if (out.who.mode == kLocalSolo)
            m_soloHost = EmbervaleLoot::kModeSolo;
        else if (out.who.mode == kLocalHost)
            m_soloHost = EmbervaleLoot::kModeHost;
        out.mode = m_soloHost; // kept while no player is fresh (pause, loading)
        out.localId = out.who.localId;
        out.unidentified = out.who.notIdentified;
        return out;
    }
}
