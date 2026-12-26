#include "loot/loot_engine.h"
#include "loot/loot_interact.h"
#include "loot/loot_magnet.h"
#include "loot/loot_patch.h"
#include "loot/loot_plan.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

// The engine behind loot_engine.h: finds the places in the exe, writes the patches once, and
// reports what the hooks did. Everything here runs on the caller's one worker thread; the hooks
// never log. One engine per process, because the patched code is there once.

namespace LootEngine
{
    using namespace LootRuntime;

    namespace
    {
        constexpr int kRows = 4;
        constexpr int kMaxPlanTries = 4;            // the image may still be unpacking right after the start
        constexpr std::uint32_t kPlanRetryMs = 2000;
        // Arming attempts that may find a game thread inside a patch site or fail to stop the
        // threads before arming gives up (docs/loot-menu.md 9.8).
        constexpr int kMaxFreezeAttempts = 120;
        constexpr std::uint32_t kRightsLogMs = 5000;     // rights lines at most this often
        constexpr std::uint32_t kActivityLogMs = 30000;  // per-row totals and loose items at most this often

        const char* kRowNames[kRows] = { "ground_pickables", "mined_drops", "enemy_corpses", "world_chests" };

        struct Engine
        {
            LootPlan::Plan plan;
            int planTries = 0;
            std::uint32_t lastPlanTry = 0;
            bool planReady = false;
            bool conflict = false;
            bool failed = false;
            bool armed = false;
            int freezeAttempts = 0;
            std::uint32_t lastFreezeLog = 0;
            bool looseAssembleFailed = false;
            std::uint64_t exeBase = 0, codePage = 0, dataPage = 0;
            bool looseWritten = false;
            Options options;
            bool promptOk = false;
            std::uint8_t promptByte = 0x74;   // what we last wrote / found
            std::uint8_t promptVanilla = 0x74;
            char message[sizeof(Status::message)] = {};

            // faults that have a line in the log
            bool looseFaulted = false, passFaulted = false, entryFaulted = false, lockQueryFaulted = false, rightsFaulted = false;
            bool itemReadFaulted = false, inputFaulted = false, overlapLogged = false;

            bool passThroughSeen = false;    // the last lines were written when it began
            // activity lines
            std::uint32_t loggedTotals[kRows][3 + kResults] = {};
            bool firstActionLogged[kRows] = {};
            bool firstResultLogged[kRows] = {};
            std::uint32_t lastActivityTick = 0;
            LootInteract::AttemptLimit attemptLimit;
            std::uint32_t recordsFullLogged = 0;
            // loose items
            std::uint32_t loggedLoose[kLooseTotals] = {};
            std::uint32_t lastLooseTick = 0;
            LooseLimit looseLimit;
            // rights line: the state in the last one
            std::uint32_t loggedRights = 0, loggedRightsWorld = 0;
            std::uint32_t lastRightsTick = 0;
            std::uint32_t loggedAccessors = 0;
            std::uint32_t lastDebugTick = 0;
            std::uint32_t debugKeyHeld = 0, debugCrops = 0; // as in the last debug line
        };
        Engine g;
        Config g_config;

        void Log(const char* text)
        {
            if (g_config.log != nullptr)
                g_config.log(text);
        }

        void Logf(const char* format, ...)
        {
            char text[1024];
            va_list args;
            va_start(args, format);
            std::vsnprintf(text, sizeof(text), format, args);
            va_end(args);
            Log(text);
        }

        void Because(const char* text) { std::snprintf(g.message, sizeof(g.message), "%s", text); }

        // Final: logs why all rows are off.
        ArmResult Fail(const char* text)
        {
            g.failed = true;
            Because(text);
            Logf("disabled all rows: %s", text);
            return kFailed;
        }

        void TakeConfig(const Config& config)
        {
            g_config = config;
            g_policy = config.policy;
            g_seen = config.seen;
            g_maxPlayers = config.maxPlayers < 1 ? 1 : config.maxPlayers > LootInteract::kMaxPlayers ? LootInteract::kMaxPlayers : config.maxPlayers;
            g_eventsPerTick = config.eventsPerTick;
        }

        bool MayWriteCode() { return g_config.mayWriteCode == nullptr || g_config.mayWriteCode(); }

        bool LooseOk()
        {
            return g.looseWritten && g_looseInstalled.load(std::memory_order_relaxed) != 0 && g_looseFaults.load(std::memory_order_relaxed) == 0 &&
                g_inputOff.load(std::memory_order_relaxed) == 0 && g_overlapSeen.load(std::memory_order_relaxed) == 0;
        }

        void FillRuntime(const LootPlan::Plan& plan, std::uint64_t base)
        {
            GameFns f;
            f.playerId = reinterpret_cast<PlayerIdFn>(base + plan.helpers[LootPlan::kHelperPlayerId]);
            f.time = plan.helpers[LootPlan::kHelperTime] != 0 ? reinterpret_cast<TimeFn>(base + plan.helpers[LootPlan::kHelperTime]) : nullptr;
            f.lookup = reinterpret_cast<LookupFn>(base + plan.helpers[LootPlan::kHelperLookup]);
            f.getComponent = reinterpret_cast<GetComponentFn>(base + plan.helpers[LootPlan::kHelperGetComponent]);
            f.staticComponent = reinterpret_cast<StaticComponentFn>(base + plan.helpers[LootPlan::kHelperStatic]);
            f.hasComponent = reinterpret_cast<HasComponentFn>(base + plan.helpers[LootPlan::kHelperHas]);
            if (plan.Has(LootPlan::kFeaturePass))
            {
                f.query = reinterpret_cast<QueryFn>(base + plan.helpers[LootPlan::kHelperQuery]);
                f.listCleanup = reinterpret_cast<ListCleanupFn>(base + plan.helpers[LootPlan::kHelperListCleanup]);
                f.listAllocFn = base + plan.helpers[LootPlan::kHelperListAllocFn];
                f.acceptAlloc = reinterpret_cast<AcceptAllocFn>(base + plan.helpers[LootPlan::kHelperAcceptAlloc]);
                f.queueHandle = reinterpret_cast<QueueHandleFn>(base + plan.helpers[LootPlan::kHelperQueueHandle]);
                f.queueStorage = reinterpret_cast<QueueStorageFn>(base + plan.helpers[LootPlan::kHelperQueueStorage]);
                f.eventAlloc = reinterpret_cast<EventAllocFn>(base + plan.helpers[LootPlan::kHelperEventAlloc]);
                f.knowledge = reinterpret_cast<KnowledgeFn>(base + plan.helpers[LootPlan::kHelperKnowledge]);
            }
            if (plan.rightsHelper != 0)
                f.rights = reinterpret_cast<RightsFn>(base + plan.rightsHelper);
            if (plan.Has(LootPlan::kFeatureBody))
                f.actorState = reinterpret_cast<ActorStateFn>(base + plan.helpers[LootPlan::kHelperActorState]);
            g_passChecks.bodies = plan.Has(LootPlan::kFeatureBody);
            g_passChecks.lockQuery = plan.Has(LootPlan::kFeatureRoll);
            g_passChecks.slots = plan.slotLayout;
            g_passChecks.sceneIds = plan.sceneIds;
            g_passChecks.rightsTest = plan.rightsTest;
            if (plan.keyHeld != 0)
                f.keyHeld = reinterpret_cast<KeyHeldFn>(base + plan.keyHeld);
            g_fns = f;
            g_offsets = plan.offsets;
            g_list = plan.list;
            g_playerPosOffset = plan.playerPosOffset;
            g_frame.role = plan.frameRole;
            g_frame.tick = plan.frameTick;
            g_frame.sim = plan.frameSim;
            g_frame.worldTracking = plan.worldTracking;
        }

        void LogPlanFailures(const LootPlan::Plan& plan)
        {
            if (plan.failMessage[1][0] != 0)
                Logf("disabled rows ground_pickables,mined_drops (loose items): %s", plan.failMessage[1]);
            if (plan.failMessage[2][0] != 0)
                Logf("disabled rows enemy_corpses,world_chests and wild plants: %s", plan.failMessage[2]);
            if (plan.failMessage[3][0] != 0)
                Logf("disabled world_chests: %s", plan.failMessage[3]);
            if (plan.failMessage[4][0] != 0 && g_config.side == kClient)
                Logf("\"Hold E\" prompt patch off: %s", plan.failMessage[4]);
            if (plan.failMessage[5][0] != 0)
                Logf("disabled enemy_corpses: %s", plan.failMessage[5]);
            if (plan.failMessage[6][0] != 0)
                Logf("disabled world_chests: %s", plan.failMessage[6]);
            if (!plan.rightsTest)
                Log("the magnet's own rights test is not the known one: blocked loose items get no quick retries, and the log can't tell why they "
                    "were left");
            if (!plan.slotLayout)
                Log("the inventory slots have another layout: the results of rows 3 and 4 stay unknown");
            if (!plan.sceneIds)
                Log("the ids of entities placed in the world have another layout: enemy_corpses leaves the corpses among them alone");
        }


        // Scans the image a few times (~0.5 s on a below-normal thread), so at most kMaxPlanTries times.
        bool TryPlan()
        {
            if (g.planReady)
                return true;
            const MinimapImage::ImageView image = MinimapImage::CurrentProcessImage();
            ++g.planTries;
            g.lastPlanTry = GetTickCount();
            if (!image.Valid())
            {
                Because("the image of the game is not readable");
                return false;
            }
            LootPlan::ResolvePlan(image, g.plan);
            g.exeBase = image.runtimeBase;
            if (g.plan.conflict)
            {
                g.conflict = true;
                Because(g.plan.conflictMessage);
                return false;
            }
            if (!g.plan.Has(LootPlan::kFeatureEntry))
            {
                Because(g.plan.failMessage[0]);
                return false;
            }
            LogPlanFailures(g.plan);
            // The first part that is off, for the status.
            g.message[0] = 0;
            for (int i = 1; i < LootPlan::kFeatureCount && g.message[0] == 0; ++i)
                if (i != 4) // the prompt is no function of its own
                    Because(g.plan.failMessage[i]);
            g.planReady = true;
            return true;
        }

        // The pages are kept for the next attempt if this one stops before writing.
        ArmResult WriteAll()
        {
            const LootPlan::Plan& plan = g.plan;
            char message[256] = {};
            if (!LootPlan::GateSitesInProcess(plan, message, sizeof(message)))
            {
                char text[300];
                std::snprintf(text, sizeof(text), "function-start gate failed: %s", message);
                return Fail(text);
            }
            const std::uint64_t nearAddress = g.exeBase + plan.magnet;
            if (g.codePage == 0)
                g.codePage = LootPatch::AllocateNear(nearAddress, LootPatch::kPageSize);
            if (g.dataPage == 0)
                g.dataPage = LootPatch::AllocateNear(nearAddress, LootPatch::kPageSize);
            if (g.codePage == 0 || g.dataPage == 0)
                return Fail("no free page within +-1.8 GB of the exe");
            auto* data = reinterpret_cast<LootPatch::StubData*>(g.dataPage);
            std::memset(data, 0, sizeof(*data));
            data->boxSize = 7.0f;
            data->rayPlayer = data->rayItem = LootPatch::kRayVanilla;
            if (!MayWriteCode())
                return kRetryLater;
            FillRuntime(plan, g.exeBase);
            LootPatch::Addresses addresses;
            addresses.exeBase = g.exeBase;
            addresses.codePage = g.codePage;
            addresses.dataPage = g.dataPage;
            addresses.magnetWrapper = reinterpret_cast<std::uint64_t>(&LootMagnetWrapper);
            addresses.extRangeA = reinterpret_cast<std::uint64_t>(&LootExtRangeA);
            addresses.hookN = reinterpret_cast<std::uint64_t>(&LootHookN);

            static LootPatch::Assembled assembled; // 4 KB+, keep it off the worker stack
            bool withLoose = plan.Has(LootPlan::kFeatureLoose) && !g.looseAssembleFailed;
            if (!LootPatch::AssembleStubs(plan, addresses, withLoose, assembled, message, sizeof(message)))
            {
                if (withLoose)
                {
                    Logf("disabled rows ground_pickables,mined_drops (loose items): %s", message);
                    Because(message);
                    withLoose = false;
                    g.looseAssembleFailed = true;
                }
                if (!LootPatch::AssembleStubs(plan, addresses, false, assembled, message, sizeof(message)))
                    return Fail(message);
            }
            g_data = data;
            g_trampoline = reinterpret_cast<MagnetFn>(assembled.trampoline);
            ResetHookState();
            // Pin and code page first: they take the loader lock and nothing reaches the page yet.
            if (!LootPatch::PrepareInstall(assembled, reinterpret_cast<const void*>(&LootMagnetWrapper), message, sizeof(message)))
                return Fail(message);
            if (!MayWriteCode())
                return kRetryLater;
            // The jump sites overlap two instructions each: write them only with every other thread
            // suspended and none stopped between those instructions (docs/loot-menu.md 9.8). Nothing
            // between Freeze and Thaw may allocate, log or take a lock.
            LootPatch::CodeRange ranges[LootPatch::kMaxRanges];
            const int rangeCount = LootPatch::SiteRanges(assembled, g.exeBase, withLoose, ranges, LootPatch::kMaxRanges);
            static LootPatch::ThreadFreeze freeze;
            const LootPatch::FreezeStatus frozen = freeze.Freeze(ranges, rangeCount);
            if (frozen != LootPatch::kFreezeOk)
            {
                const bool busy = frozen == LootPatch::kFreezeBusy;
                if (busy)
                    std::snprintf(message, sizeof(message), "game thread %lu is inside a patch site (ip=0x%llX)", freeze.busyThread,
                        static_cast<unsigned long long>(freeze.busyIp));
                else
                    std::snprintf(message, sizeof(message), "the game threads could not be stopped (%s, error 0x%lX)",
                        freeze.failStep != nullptr ? freeze.failStep : "?", freeze.failError);
                if (++g.freezeAttempts >= kMaxFreezeAttempts)
                    return Fail(message);
                const std::uint32_t now = GetTickCount();
                if (g.lastFreezeLog == 0 || now - g.lastFreezeLog >= 10000)
                {
                    g.lastFreezeLog = now;
                    Logf("arming deferred: %s - retrying", message);
                }
                return kRetryLater;
            }
            const int suspended = freeze.Count();
            const LootPatch::SitesResult written = LootPatch::WriteSitesFrozen(assembled, g.exeBase, withLoose);
            freeze.Thaw();
            if (!written.entryWritten)
            {
                // The loose stubs that were written pass through while the ext byte is 0.
                LootPatch::DescribeSiteFailure(assembled, g.exeBase, LootPlan::kSiteEntry, message, sizeof(message));
                return Fail(message);
            }
            if (withLoose && !written.looseWritten)
            {
                // Rows 3/4 (and plants) still run through the entry hook.
                LootPatch::DescribeSiteFailure(assembled, g.exeBase, written.failedSite, message, sizeof(message));
                Logf("disabled rows ground_pickables,mined_drops (loose items): %s", message);
                Because(message);
                withLoose = false;
            }
            Logf("patch sites written with %d other threads suspended", suspended);
            const auto on = [&plan](std::uint32_t feature) { return plan.Has(feature) ? "ok" : "off"; };
            g.looseWritten = withLoose;
            g.promptOk = g_config.side == kClient && plan.Has(LootPlan::kFeaturePrompt) && plan.sites[LootPlan::kSitePrompt].rva != 0 && withLoose;
            g.promptByte = plan.sites[LootPlan::kSitePrompt].vanilla[0];
            g_raysInstalled.store(written.rayWritten ? 1u : 0u);
            g_partialInstalled.store(written.partialWritten ? 1u : 0u);
            g_looseInstalled.store(withLoose ? 1u : 0u);
            if (!withLoose)
                Log("the exclusion list does NOT hold for what the game itself picks up");
            else if (!written.partialWritten)
                Log("stacks that fit only in part are not held back: the place in the inventory check was not found or differs");
            g_passEnabled.store(plan.Has(LootPlan::kFeaturePass) ? 1u : 0u);
            g_plantsAllowed.store(plan.Has(LootPlan::kFeaturePass) && LootInteract::kPlantsAllowed ? 1u : 0u);
            g.armed = true;
            Logf("armed | magnet=0x%llX call=0x%llX | stubs=0x%llX data=0x%llX | loose=%s pass=%s lock=%s prompt=%s body=%s roll=%s slots=%s "
                 "placed=%s rights=%s rightsTest=%s partial=%s rays=%s",
                static_cast<unsigned long long>(plan.magnet), static_cast<unsigned long long>(plan.magnetCallSite),
                static_cast<unsigned long long>(g.codePage), static_cast<unsigned long long>(g.dataPage), withLoose ? "ok" : "off",
                on(LootPlan::kFeaturePass), on(LootPlan::kFeatureLock), g_config.side == kServer ? "not applicable" : g.promptOk ? "ok" : "off",
                on(LootPlan::kFeatureBody), on(LootPlan::kFeatureRoll), plan.slotLayout ? "ok" : "unknown", plan.sceneIds ? "ok" : "off",
                plan.rightsHelper != 0 ? "ok" : "off", plan.rightsTest ? "ok" : "unknown",
                written.partialWritten ? "ok" : "off", written.rayWritten ? "ok" : "off");
            Logf("world evidence | role=frame+0x%X | world changes=%s (tick +0x%X, sim +0x%X)", plan.frameRole,
                plan.worldTracking ? "detected" : "not detected", plan.frameTick, plan.frameSim);
            return kArmed;
        }

        void UpdatePrompt()
        {
            if (!g.promptOk)
                return;
            const bool hide = g.options.hideHoldEPrompt && LooseOk() && g_passThrough.load(std::memory_order_relaxed) == 0;
            const std::uint8_t want = hide ? 0xEB : g.promptVanilla;
            if (want == g.promptByte)
                return;
            char message[200] = {};
            if (LootPatch::WritePromptByte(g.exeBase + g.plan.sites[LootPlan::kSitePrompt].rva, want, message, sizeof(message)))
                g.promptByte = want;
            else
            {
                g.promptOk = false;
                Logf("\"Hold E\" prompt patch off: %s", message);
            }
        }

        void CheckFaults()
        {
            const std::uint32_t entry = g_entryFaults.load(std::memory_order_relaxed);
            const std::uint32_t loose = g_looseFaults.load(std::memory_order_relaxed);
            const std::uint32_t pass = g_passFaults.load(std::memory_order_relaxed);
            if (entry != 0 && !g.entryFaulted)
            {
                g.entryFaulted = true;
                Log("disabled all rows: access fault while reading the player in the magnet wrapper");
            }
            if (loose != 0 && !g.looseFaulted)
            {
                // The wrapper extends nothing after the first fault, and UpdatePrompt restores the
                // prompt. Row 1 keeps only its plant part. The hooks stay for the game's own pickup.
                g.looseFaulted = true;
                Log("disabled rows ground_pickables,mined_drops (loose items; wild plants stay): access fault while classifying a loose item. "
                    "The exclusion list still holds");
            }
            if (pass != 0 && !g.passFaulted)
            {
                g.passFaulted = true;
                Log("disabled rows enemy_corpses,world_chests and wild plants: access fault in the interact pass");
            }
            if (g_lockQueryOff.load(std::memory_order_relaxed) != 0 && !g.lockQueryFaulted)
            {
                g.lockQueryFaulted = true;
                Log("disabled world_chests: access fault in the RandomLootLock query");
            }
            if (g_rightsOff.load(std::memory_order_relaxed) != 0 && !g.rightsFaulted)
            {
                g.rightsFaulted = true;
                Log("access fault while reading the player's rights: wild plants, enemy_corpses and world_chests send nothing until "
                    "the game is restarted");
            }
            if (g_itemReadOff.load(std::memory_order_relaxed) != 0 && !g.itemReadFaulted)
            {
                g.itemReadFaulted = true;
                Log("access fault while reading a loose item's data: until the game is restarted, the log can't tell why one was left, "
                    "and there are no quick retries. Items are still collected as before");
            }
            if (g_inputOff.load(std::memory_order_relaxed) != 0 && !g.inputFaulted)
            {
                g.inputFaulted = true;
                Log("disabled rows ground_pickables,mined_drops: access fault while reading the interact key. Until the game is restarted, "
                    "the exclusion list does NOT hold for what the game itself picks up");
            }
            if (g_overlapSeen.load(std::memory_order_relaxed) != 0 && !g.overlapLogged)
            {
                g.overlapLogged = true;
                Log("two magnet calls ran at the same time: loose items are no longer collected from farther away until the "
                    "game is restarted. The exclusion list still holds");
            }
        }

        // Our rights, when they are first read in a world and when they change, at most one line per
        // kRightsLogMs. Rows can be on and blocked by them. Also each missing accessor, once.
        void RightsLines(std::uint32_t now)
        {
            const std::uint32_t world = g_worldGeneration.load(std::memory_order_relaxed);
            const std::uint32_t seen = g_rightsSeen.load(std::memory_order_relaxed);
            if (g_config.maxPlayers == 1 && seen != 0 && (seen != g.loggedRights || world != g.loggedRightsWorld) &&
                (g.lastRightsTick == 0 || now - g.lastRightsTick >= kRightsLogMs))
            {
                g.loggedRights = seen;
                g.loggedRightsWorld = world;
                g.lastRightsTick = now;
                const Rights rights{ (seen & kRightsKnown) != 0, static_cast<std::uint8_t>(seen) };
                char value[16] = "unknown";
                if (rights.known)
                    std::snprintf(value, sizeof(value), "0x%02X", rights.value);
                Logf("rights=%s may_loot=%d | world=%u player=%u | wild plants, enemy_corpses and world_chests %s | loose items %s", value,
                    LootInteract::MayLoot(rights) ? 1 : 0, world,
                    g_counters.lastPlayer.load(std::memory_order_relaxed),
                    LootInteract::MayLoot(rights) ? "allowed" : "BLOCKED: they need 0x0E (AccessInventories, EditBase, EditWorld)",
                    !rights.known || (rights.value & LootPlan::kRightEditWorld) != 0 ? "left to the game's own check"
                                                                                     : "not extended (no EditWorld, 0x08)");
            }
            static const char* names[kAccessorBits] = { "Inventory", "Actor", "AreaLootOverride", "Velocity", "AreaLoot", "CurrentTransform",
                "RuntimePickupItem", "DynamicRuntimePickupItem", "InteractionLock", "DynamicInteractionLock" };
            const std::uint32_t missing = g_missingAccessors.load(std::memory_order_relaxed) & ~g.loggedAccessors;
            g.loggedAccessors |= missing;
            for (int i = 0; i < kAccessorBits; ++i)
                if ((missing & (1u << i)) != 0)
                    Logf("the world had no accessor for %s when it was needed: %s", names[i],
                        i < 2 ? "no loose items extended and no bodies looted"
                        : i < 6 ? "no loose items extended"
                        : i < 8 ? "no bodies looted, and the data of loose items can't be read" : "no chests looted");
        }

        // One line per attempt at a body or chest, with its result. Also one when such an entity got no
        // event at all. Attempts, bodies and chests without an event each have their own limit per game
        // session; the activity line counts what was left out.
        void AttemptLines()
        {
            LootInteract::AttemptLine line;
            for (std::uint32_t i = 0; i < LootInteract::AttemptRing::kSize && LootInteract::g_attempts.Pop(line); ++i)
            {
                if (!g.attemptLimit.Allow(line))
                    continue;
                char text[1000];
                Log(LootInteract::FormatAttempt(line, text, sizeof(text)));
            }
            const std::uint32_t full = LootInteract::g_recordsFull.load(std::memory_order_relaxed) & ~g.recordsFullLogged;
            g.recordsFullLogged |= full;
            if ((full & 1u) != 0)
                Logf("the record of handled bodies and plants is full (%d): new ones are left to the player until others are gone",
                    LootInteract::HandledRecord::kBodies);
            if ((full & 2u) != 0)
                Logf("the record of handled chests is full (%d): new ones are left to the player until another world is loaded",
                    LootInteract::HandledRecord::kChests);
        }

        // Per row: the first loot event and the first result that something changed, one line each, and
        // the totals of this game session at most every 30 s while they change. No result proves who
        // got the items. For every row, the results and the pending checks add up to "sent".
        void ActivityLines(std::uint32_t now, bool force)
        {
            static const char* names[kRows] = { "ground", "drops", "corpses", "chests" };
            std::uint32_t totals[kRows][3 + kResults];
            bool changed = false;
            for (int r = 0; r < kRows; ++r)
            {
                const RowTotals& t = g_rowTotals[r];
                totals[r][0] = t.found.load(std::memory_order_relaxed);
                totals[r][1] = t.accepts.load(std::memory_order_relaxed);
                totals[r][2] = t.sent.load(std::memory_order_relaxed);
                for (int k = 0; k < kResults; ++k)
                    totals[r][3 + k] = t.results[k].load(std::memory_order_acquire);
                changed = changed || std::memcmp(totals[r], g.loggedTotals[r], sizeof(totals[r])) != 0;
                if (totals[r][2] != 0 && !g.firstActionLogged[r])
                {
                    g.firstActionLogged[r] = true;
                    Logf("first action | row=%s | loot event sent | world=%u player=%u", kRowNames[r],
                        g_worldGeneration.load(std::memory_order_relaxed), g_counters.lastPlayer.load(std::memory_order_relaxed));
                }
                const std::uint32_t first = t.firstMs.load(std::memory_order_relaxed);
                if (first != 0 && !g.firstResultLogged[r])
                {
                    g.firstResultLogged[r] = true;
                    Logf("first result | row=%s | %s %u ms after the loot event", kRowNames[r], r >= 2 ? "slots changed" : "gone",
                        first - 1);
                }
            }
            if (!changed || (!force && g.lastActivityTick != 0 && now - g.lastActivityTick < kActivityLogMs))
                return;
            g.lastActivityTick = now;
            std::memcpy(g.loggedTotals, totals, sizeof(totals));
            char text[1200];
            int n = std::snprintf(text, sizeof(text), "activity");
            for (int r = 0; r < kRows && n > 0 && static_cast<std::size_t>(n) < sizeof(text); ++r)
            {
                const std::uint32_t* result = totals[r] + 3;
                n += std::snprintf(text + n, sizeof(text) - static_cast<std::size_t>(n), " | %s found=%u accepts=%u sent=%u gone=%u", names[r],
                    totals[r][0], totals[r][1], totals[r][2], result[LootInteract::kResGone]);
                if (n <= 0 || static_cast<std::size_t>(n) >= sizeof(text))
                    break;
                if (r < 2)
                    n += std::snprintf(text + n, sizeof(text) - static_cast<std::size_t>(n), " still_there=%u dropped=%u",
                        result[LootInteract::kResThere], result[LootInteract::kResDropped]);
                else
                    n += std::snprintf(text + n, sizeof(text) - static_cast<std::size_t>(n),
                        " all_empty=%u some_moved=%u unchanged=%u unknown=%u dropped=%u", result[LootInteract::kResEmpty],
                        result[LootInteract::kResSome], result[LootInteract::kResSame], result[LootInteract::kResUnknown],
                        result[LootInteract::kResDropped]);
            }
            if (n > 0 && static_cast<std::size_t>(n) < sizeof(text))
                std::snprintf(text + n, sizeof(text) - static_cast<std::size_t>(n),
                    " | handled bodies=%u chests=%u | lines skipped=%u repeated=%u lost=%u | faults e/l/p=%u/%u/%u%s | key_held=%u crops_refused=%u crops_sent=%u",
                    LootInteract::g_handledBodies.load(), LootInteract::g_handledChests.load(), g.attemptLimit.skipped,
                    g.attemptLimit.repeated, LootInteract::g_attempts.Lost(), g_entryFaults.load(), g_looseFaults.load(), g_passFaults.load(),
                    g_resultsOff.load() != 0 ? " | result check off (fault)" : "",
                    g_counters.callsKeyHeld.load(std::memory_order_relaxed), g_counters.cropRefused.load(std::memory_order_relaxed),
                    g_counters.cropSent.load(std::memory_order_relaxed));
            Log(text);
        }

        // One line per loose item and reason why it was left.
        void ItemLines()
        {
            char text[700];
            LooseTry line;
            for (std::uint32_t i = 0; i < LooseRing::kSize && g_looseRing.Pop(line); ++i)
                if (g.looseLimit.Allow(line))
                    Log(FormatLooseTry(line, text, sizeof(text)));
        }

        // How far the extended loose items came: at most every 30 s, while the totals of this game
        // session change (docs/loot-menu.md 5.2).
        void LooseLines(std::uint32_t now, bool force)
        {
            std::uint32_t totals[kLooseTotals];
            for (int i = 0; i < kLooseTotals; ++i)
                totals[i] = g_looseTotals[i].load(std::memory_order_relaxed);
            if (std::memcmp(totals, g.loggedLoose, sizeof(totals)) == 0 ||
                (!force && g.lastLooseTick != 0 && now - g.lastLooseTick < kActivityLogMs))
                return;
            g.lastLooseTick = now;
            std::memcpy(g.loggedLoose, totals, sizeof(totals));
            char text[700];
            Logf("%s | item lines skipped=%u repeated=%u lost=%u%s", FormatLooseTotals(totals, text, sizeof(text)),
                g.looseLimit.skipped, g.looseLimit.repeated, g_looseRing.Lost(), g_itemReadOff.load() != 0 ? " | item data off (fault)" : "");
        }

        void DebugLines(std::uint32_t now)
        {
            if (g_debug.load(std::memory_order_relaxed) == 0)
            {
                g.lastDebugTick = 0;
                return;
            }
            if (g.lastDebugTick == 0)
            {
                g.lastDebugTick = now;
                for (TimingSlot& slot : g_timing)
                {
                    slot.calls.store(0);
                    slot.total.store(0);
                    slot.max.store(0);
                }
                return;
            }
            const std::uint32_t window = now - g.lastDebugTick;
            if (window < 15000)
                return;
            g.lastDebugTick = now;
            LARGE_INTEGER frequency{};
            QueryPerformanceFrequency(&frequency);
            const double ticksPerMs = frequency.QuadPart > 0 ? static_cast<double>(frequency.QuadPart) / 1000.0 : 1.0;
            static const char* names[kTimingSlots] = { "wrapper", "ext_calls", "pass", "hookA", "near" };
            char text[700];
            int n = std::snprintf(text, sizeof(text), "hook timing | window_s=%.1f", window / 1000.0);
            for (int i = 0; i < kTimingSlots && n > 0 && static_cast<std::size_t>(n) < sizeof(text); ++i)
            {
                const std::uint64_t calls = g_timing[i].calls.exchange(0);
                const std::uint64_t total = g_timing[i].total.exchange(0);
                const std::uint64_t max = g_timing[i].max.exchange(0);
                n += std::snprintf(text + n, sizeof(text) - static_cast<std::size_t>(n), " | %s=%llu/%.2fms/%.0fus", names[i],
                    static_cast<unsigned long long>(calls), total / ticksPerMs, max * 1000.0 / ticksPerMs);
            }
            Log(text);

            Counters& c = g_counters;
            // These two also stand in the activity line, for the whole session.
            const std::uint32_t keyHeld = c.callsKeyHeld.load(std::memory_order_relaxed), crops = c.cropRefused.load(std::memory_order_relaxed);
            Logf("debug | cls drop=%u ground=%u vanilla_only=%u | taken ext=%u repeat_skip=%u capped=%u filtered=%u filtered_game=%u held_back=%u | calls with_rules=%u menu_open=%u "
                 "player_unidentified=%u key_held=%u no_slot=%u | accept=%u loot=%u "
                 "alloc_failed=%u | chests hit=%u locked_skip=%u corpses hit=%u plants hit=%u crops_refused=%u | results=%u lock_queries=%u "
                 "budget_stops=%u foreign_owned=%u rights_blocked=%u | drops_yielded=%u | unknown_roles=%u lock_busy=%u",
                c.clsDrop.exchange(0), c.clsGround.exchange(0), c.clsVanillaOnly.exchange(0), c.takenExt.exchange(0),
                c.repeatSkipped.exchange(0), c.capped.exchange(0), c.filtered.exchange(0), c.filteredGame.exchange(0), c.heldBack.exchange(0),
                c.callsWithRules.exchange(0), c.callsMenuOpen.exchange(0), c.callsUnidentified.exchange(0), keyHeld - g.debugKeyHeld,
                g_watchFull.load(), c.accept.exchange(0), c.loot.exchange(0),
                c.allocFailed.exchange(0), c.chestHit.exchange(0), c.lockedSkip.exchange(0), c.corpseHit.exchange(0),
                c.plantHit.exchange(0), crops - g.debugCrops, c.queryResults.exchange(0), c.lockQueries.exchange(0), c.budgetStops.exchange(0),
                c.foreignOwned.exchange(0), c.rightsBlocked.exchange(0), c.dropsYielded.exchange(0), g_unknownRoles.load(), g_worldLockBusy.load());
            g.debugKeyHeld = keyHeld;
            g.debugCrops = crops;
        }
    }

    bool Resolve(const Config& config, Status& status)
    {
        TakeConfig(config);
        const bool ok = TryPlan();
        GetStatus(status);
        return ok;
    }

    ArmResult Arm(const Config& config, Status& status)
    {
        TakeConfig(config);
        ArmResult result = kRetryLater;
        if (g.armed)
            result = kArmed;
        else if (g.conflict)
            result = kConflict;
        else if (g.failed)
            result = kFailed;
        else if (g_policy == nullptr)
            result = Fail("no policy");
        else if (!g.planReady && g.planTries != 0 && GetTickCount() - g.lastPlanTry < kPlanRetryMs)
            result = kRetryLater;
        else if (TryPlan())
            result = WriteAll();
        else if (g.conflict)
        {
            Logf("conflict: %s - another mod patches the magnet; all rows off. Remove AutolootCoop (docs/loot-menu.md 6.2).", g.message);
            result = kConflict;
        }
        else if (g.planTries >= kMaxPlanTries)
        {
            char text[sizeof(g.message)];
            std::memcpy(text, g.message, sizeof(text));
            result = Fail(text);
        }
        GetStatus(status);
        return result;
    }

    void SetOptions(const Options& options)
    {
        g.options = options;
        g_filterGamePickup.store(options.filterGamePickup ? 1u : 0u, std::memory_order_relaxed);
        g_protectStacks.store(options.protectPartialStacks ? 1u : 0u, std::memory_order_relaxed);
        g_shelfRays.store(options.shelfRays ? 1u : 0u, std::memory_order_relaxed);
        g_fastSecondPhase.store(options.fastSecondPhase ? 1u : 0u, std::memory_order_relaxed);
    }

    void SetPassThrough(bool passThrough) { g_passThrough.store(passThrough ? 1u : 0u, std::memory_order_seq_cst); }

    void Pump(std::uint32_t nowMs)
    {
        CheckFaults();
        if (!g.armed)
            return;
        RightsLines(nowMs);
        UpdatePrompt();
        // What is not written yet gets its line when the mod is switched off.
        const bool passThrough = g_passThrough.load(std::memory_order_relaxed) != 0;
        const bool force = passThrough && !g.passThroughSeen;
        g.passThroughSeen = passThrough;
        AttemptLines();
        ActivityLines(nowMs, force);
        ItemLines();
        LooseLines(nowMs, force);
        DebugLines(nowMs);
    }

    void GetStatus(Status& status)
    {
        const LootPlan::Plan& plan = g.plan;
        // The "Hold E" hint is drawn by the client only.
        const int prompt = g_config.side == kServer ? 1 : 0;
        status = Status{};
        status.armed = g.armed;
        status.loose = LooseOk();
        status.pass = g.armed && plan.Has(LootPlan::kFeaturePass) && g_passLatchedOff.load(std::memory_order_relaxed) == 0;
        status.body = status.pass && plan.Has(LootPlan::kFeatureBody);
        status.lock = status.pass && plan.Has(LootPlan::kFeatureLock);
        status.roll = status.pass && plan.Has(LootPlan::kFeatureRoll) && g_lockQueryOff.load(std::memory_order_relaxed) == 0;
        status.rights = g.armed && plan.rightsHelper != 0 && g_rightsOff.load(std::memory_order_relaxed) == 0;
        status.overlapSeen = g_overlapSeen.load(std::memory_order_relaxed) != 0;
        status.sitesFound = plan.sitesResolved - (prompt != 0 && plan.sites[LootPlan::kSitePrompt].rva != 0 ? 1 : 0);
        status.sitesNeeded = static_cast<int>(LootPlan::kSiteCount) - prompt;
        status.helpersFound = plan.helpersResolved;
        status.helpersNeeded = static_cast<int>(LootPlan::kHelperCount);
        status.entryFaults = g_entryFaults.load(std::memory_order_relaxed);
        status.looseFaults = g_looseFaults.load(std::memory_order_relaxed);
        status.passFaults = g_passFaults.load(std::memory_order_relaxed);
        status.serverCalls = g_serverCalls.load(std::memory_order_relaxed);
        status.predictionCalls = g_clientCalls.load(std::memory_order_relaxed);
        status.unknownRoleCalls = g_unknownRoles.load(std::memory_order_relaxed);
        status.skippedSources = g_skippedSources.load(std::memory_order_relaxed);
        std::memcpy(status.message, g.message, sizeof(status.message));
    }
}
