#include "corpse_rules_v1.h"

namespace CorpseRulesV1
{
    namespace
    {
        constexpr std::uint32_t kMaxPassStepMs = 200;
        constexpr std::uint8_t kMinPasses = 3;
        constexpr std::uint32_t kPhase2DelayMs = 500;
        constexpr std::uint32_t kCorpseAcceptGapMs = 3000;
        constexpr std::uint32_t kCorpseMaxAccepts = 3;
        constexpr std::uint32_t kCorpseTotalMs = 30000;
        constexpr std::uint32_t kUnseenExpireMs = 10000;
        constexpr std::uint32_t kEventsPerPass = 2;
        constexpr std::uint32_t kCorpseDelayMs = 1000; // corpse_delay_s, default

        bool BodyReady(const Observation& o)
        {
            return o.offerPresent && o.active2D != 0 && o.state2E == 0 && !o.foreignOwner && o.inventory && o.pickupKnown &&
                !o.pickupItem && o.setupDone && o.dead;
        }

        ActionType Step(Tracked& t, const Observation& o, std::uint32_t now, std::uint32_t playerId)
        {
            const auto finish = [&t]() {
                t.phase = kPhaseDone;
                return kActNone;
            };
            const auto accept = [&]() {
                ++t.accepts;
                t.sentId = o.currentId;
                t.lastActionMs = now;
                t.passes = 0;
                t.phase = kPhaseAccepted;
                return kActAccept;
            };
            if (t.phase == kPhaseDone)
                return kActNone;
            const bool accepted = t.accepts > 0 && o.offerPresent && o.owner == playerId && o.acceptedId == t.sentId;
            if (now - t.firstSeenMs >= kCorpseTotalMs)
                return finish();
            if (o.foreignOwner)
                return finish();
            const bool ready = BodyReady(o);
            const bool firstConfirmed = accepted && t.confirmed == 0;
            if (firstConfirmed)
                t.confirmed = 1;
            t.passes = static_cast<std::uint8_t>(!ready ? 0 : firstConfirmed ? 1 : t.passes < 0xFF ? t.passes + 1 : 0xFF);

            if (t.phase == kPhaseOffer)
            {
                if (now - t.firstSeenMs < kCorpseDelayMs || t.passes < kMinPasses)
                    return kActNone;
                return accept();
            }
            if (!o.offerPresent)
                return finish();
            if (!accepted)
            {
                if (t.confirmed != 0 || o.currentId != t.sentId)
                    return finish();
                if (now - t.lastActionMs < kCorpseAcceptGapMs)
                    return kActNone;
                if (t.accepts >= kCorpseMaxAccepts)
                    return finish();
                return t.passes >= kMinPasses ? accept() : kActNone;
            }
            if (t.passes >= kMinPasses && now - t.lastActionMs >= kPhase2DelayMs)
            {
                finish();
                return kActLoot;
            }
            return kActNone;
        }
    }

    std::vector<Event> Player::Pass(std::uint32_t nowMs, const std::vector<Body>& inReach)
    {
        const std::uint32_t sinceLast = m_first ? 0 : nowMs - m_lastPassMs;
        m_clock += sinceLast < kMaxPassStepMs ? sinceLast : kMaxPassStepMs;
        m_lastPassMs = nowMs;
        m_first = false;

        std::vector<Event> events;
        for (const Body& body : inReach)
        {
            auto it = m_tracked.find(body.id);
            if (it == m_tracked.end() || m_clock - it->second.lastSeenMs > kUnseenExpireMs)
            {
                Tracked fresh{};
                fresh.firstSeenMs = m_clock;
                const auto handled = m_handled.find(body.id);
                if (handled != m_handled.end() && !handled->second.done)
                {
                    fresh.phase = kPhaseAccepted;
                    fresh.accepts = handled->second.accepts;
                    fresh.sentId = handled->second.sentId;
                    fresh.lastActionMs = m_clock;
                }
                else if (handled != m_handled.end())
                    fresh.phase = kPhaseDone;
                it = m_tracked.insert_or_assign(body.id, fresh).first;
            }
            Tracked& t = it->second;
            t.lastSeenMs = m_clock;
            if (t.phase == kPhaseDone || events.size() == kEventsPerPass)
                continue;
            const ActionType action = Step(t, body.seen, m_clock, m_id);
            if (action != kActNone)
                events.push_back(Event{ action, body.id, t.sentId });
            if (action == kActAccept)
                m_handled[body.id] = Handled{ t.accepts, t.sentId, false };
            if (t.phase == kPhaseDone)
            {
                const auto handled = m_handled.find(body.id);
                if (handled != m_handled.end())
                    handled->second.done = true;
            }
        }
        return events;
    }
}
