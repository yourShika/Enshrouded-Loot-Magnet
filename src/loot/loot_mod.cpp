// Enshrouded Loot Magnet (loot_mod.dll, internal name "Embervale Loot"): the Shroudtopia mod that owns every loot patch.
// docs/loot-menu.md sections 1-3 and 5. The worker thread (50 ms) arms the patches once, then
// publishes toggles, radii, mode and reasons to the hooks (atomics) and to the minimap's menu
// (the Local\EmbervaleLootState-<pid> block). Hooks never log; only this thread does.

#include "shroudtopia.h"
#include "embervale_loot_shared.h"

#include "loot/loot_interact.h"
#include "loot/loot_magnet.h"
#include "loot/loot_mode.h"
#include "loot/loot_patch.h"
#include "loot/loot_plan.h"
#include "loot/loot_settings.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <intrin.h>

namespace
{
    using namespace LootRuntime;
    using LootSettings::kRows;

    ModMetaData g_metaData = {
        "loot_mod",
        "Enshrouded Loot Magnet: auto-loot toggles (ground, mined drops, corpses, chests) with an in-game menu.",
        "1.0.0",
        "yourShika",
        "0.0.3",
        true,
        false
    };

    ModContext* g_context = nullptr;
    SRWLOCK g_logLock = SRWLOCK_INIT;
    HANDLE g_worker = nullptr;
    HANDLE g_stopEvent = nullptr;
    bool g_workerLeaked = false;   // StopWorker timed out: the worker may still run (R2-5)
    bool g_pinned = false;
    std::atomic<bool> g_activeFlag{ false };
    bool g_isServer = false;

    void Log(const char* text)
    {
        if (g_context == nullptr || text == nullptr)
            return;
        AcquireSRWLockExclusive(&g_logLock);
        try
        {
            g_context->Log(text);
        }
        catch (...)
        {
        }
        ReleaseSRWLockExclusive(&g_logLock);
    }

    void Logf(const char* format, ...)
    {
        char text[768];
        va_list args;
        va_start(args, format);
        std::vsnprintf(text, sizeof(text), format, args);
        va_end(args);
        Log(text);
    }

    // Arming attempts (250 ms apart) that may find a game thread inside a patch site or fail to stop
    // the threads before arming gives up (docs/loot-menu.md 9.8).
    constexpr int kMaxFreezeAttempts = 120;
    constexpr std::uint32_t kModeLogMs = 5000;       // mode/identity lines at most this often
    constexpr std::uint32_t kActivityLogMs = 30000;  // per-row totals and loose items at most this often

    const char* kRowNames[kRows] = { "ground_pickables", "mined_drops", "enemy_corpses", "world_chests" };

    const char* ReasonTag(LONG reason)
    {
        switch (reason)
        {
        case EmbervaleLoot::kReasonOk: return "ok";
        case EmbervaleLoot::kReasonClient: return "client";
        case EmbervaleLoot::kReasonSiteFailed: return "site";
        case EmbervaleLoot::kReasonConflict: return "conflict";
        case EmbervaleLoot::kReasonStarting: return "starting";
        case EmbervaleLoot::kReasonUnsafe: return "unsafe";
        case EmbervaleLoot::kReasonNoLocalPlayer: return "no_local_player";
        case EmbervaleLoot::kReasonWaiting: return "waiting";
        case EmbervaleLoot::kReasonRestart: return "restart";
        default: return "?";
        }
    }

    const char* ModeName(LONG mode)
    {
        switch (mode)
        {
        case EmbervaleLoot::kModeSolo: return "solo";
        case EmbervaleLoot::kModeHost: return "host";
        case EmbervaleLoot::kModeClient: return "client";
        default: return "unknown";
        }
    }

    // ---- worker state (worker thread only) ----
    struct Worker
    {
        // arming
        bool armed = false;
        bool armFailed = false;
        bool conflict = false;
        std::uint32_t startTick = 0;
        std::uint32_t lastArmTry = 0;
        std::uint32_t lastConflictCheck = 0;
        int planTries = 0;
        bool planConflict = false;     // foreign patches found by the plan: final until restart
        std::uint32_t retryInterval = 250;
        std::uint32_t firstArmTick = 0;  // first arming attempt that was not deferred
        int armDeferLogged = 0;          // LootSettings::ArmGate last logged (0 = none)
        bool armDeferred = false;        // TryArm stopped before writing (world / stop / thread inside a site)
        bool worldSeen = false;          // the minimap reported a player position in this process (latched)
        int freezeAttempts = 0;          // arming attempts that could not stop the threads outside the sites
        bool planReady = false;          // plan resolved and logged by an earlier, deferred attempt
        bool looseAssembleFailed = false;
        std::uint32_t lastFreezeLog = 0;
        HANDLE stopEvent = nullptr;      // this worker's stop event
        LootPlan::Plan plan;
        std::uint64_t exeBase = 0;
        std::uint64_t codePage = 0;
        std::uint64_t dataPage = 0;
        bool looseInstalled = false;
        bool passOk = false;
        bool lockOk = false;
        bool bodyOk = false;
        bool rollOk = false;
        bool promptOk = false;
        std::uint8_t promptByte = 0x74;   // what we last wrote / found
        std::uint8_t promptVanilla = 0x74;
        bool promptFailedLogged = false;

        // faults seen so far
        std::uint32_t entryFaults = 0, looseFaults = 0, passFaults = 0;
        bool looseFaulted = false, passFaulted = false, entryFaulted = false, lockQueryFaulted = false, rightsFaulted = false;
        bool itemReadFaulted = false;

        // settings
        LootSettings::SettingsFile file;
        LootSettings::Values values;
        bool settingsMalformed = false;
        bool saveDirty = false;
        std::uint32_t dirtyTick = 0;
        std::uint32_t lastMtimeCheck = 0;

        // shared block
        HANDLE mapping = nullptr;
        EmbervaleLoot::LootShared* shared = nullptr;
        std::uint32_t lastSharedTry = 0;
        std::uint32_t lastHeartbeat = 0;
        LONG acks[kRows] = {};           // acked request counters to publish after the masks
        bool acksPending = false;
        bool layoutMismatchLogged = false;

        // mode
        ModeMachine machine;
        LONG mode = EmbervaleLoot::kModeUnknown;
        bool client = false;
        bool localUnidentified = false;
        bool waiting = true;
        std::uint32_t localId = 0;
        std::uint32_t world = 0;
        int playersSeen = 0;
        std::uint32_t lastCursorCheck = 0;
        bool cursorUi = false;
        bool ringOverflowLogged = false;
        bool worldConflictLogged = false;

        // mode lines: the state behind the last one, at most one line per kModeLogMs
        struct ModeKey
        {
            LONG mode = EmbervaleLoot::kModeUnknown;
            std::uint32_t world = 0;
            std::uint32_t localId = 0;
            bool unidentified = false;
            bool operator==(const ModeKey& o) const
            {
                return mode == o.mode && world == o.world && localId == o.localId && unidentified == o.unidentified;
            }
        };
        ModeKey modeKey;                 // current state
        LONG loggedMode = EmbervaleLoot::kModeUnknown;
        bool modeLogPending = false;
        char modeLogText[500] = {};
        std::uint32_t lastModeLogTick = 0;
        std::uint32_t modeLogSuppressed = 0;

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

        // published
        std::uint32_t available = 0;
        std::uint32_t effective = 0;
        LONG reasons = 0;
        bool garbageLogged = false;

        // status logging
        char lastStatus[600] = {};
        bool statusPending = false;
        std::uint32_t lastStatusTick = 0;
        std::uint32_t lastDebugTick = 0;
        char buildId[32] = "unknown";
        unsigned long long exeSize = 0;
    };

    Worker* g_state = nullptr;

    std::uint32_t Now()
    {
        const DWORD t = GetTickCount();
        return t == 0 ? 1 : t;
    }

    // ---- environment ----

    bool ModuleDirectory(wchar_t* out, std::size_t outSize)
    {
        HMODULE self = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(&ModuleDirectory), &self))
            return false;
        if (GetModuleFileNameW(self, out, static_cast<DWORD>(outSize)) == 0)
            return false;
        wchar_t* slash = wcsrchr(out, L'\\');
        if (slash == nullptr)
            return false;
        *slash = 0;
        return true;
    }

    void ReadBuildInfo(Worker& w)
    {
        wchar_t exePath[MAX_PATH] = {};
        if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0)
            return;
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (GetFileAttributesExW(exePath, GetFileExInfoStandard, &data))
            w.exeSize = (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
        // <steamapps>\common\Enshrouded\enshrouded.exe -> <steamapps>\appmanifest_1203620.acf (read only)
        wchar_t manifest[MAX_PATH] = {};
        wcsncpy_s(manifest, exePath, _TRUNCATE);
        for (int i = 0; i < 3; ++i)
        {
            wchar_t* slash = wcsrchr(manifest, L'\\');
            if (slash == nullptr)
                return;
            *slash = 0;
        }
        if (wcscat_s(manifest, L"\\appmanifest_1203620.acf") != 0)
            return;
        HANDLE file = CreateFileW(manifest, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return;
        char text[4096] = {};
        DWORD read = 0;
        ReadFile(file, text, sizeof(text) - 1, &read, nullptr);
        CloseHandle(file);
        const char* key = std::strstr(text, "\"buildid\"");
        if (key == nullptr)
            return;
        const char* quote = std::strchr(key + 9, '"');
        if (quote == nullptr)
            return;
        std::size_t n = 0;
        for (const char* p = quote + 1; *p >= '0' && *p <= '9' && n + 1 < sizeof(w.buildId); ++p)
            w.buildId[n++] = *p;
        if (n != 0)
            w.buildId[n] = 0;
    }

    // ---- shared block ----

    // Plain aligned loads of fields the other DLL writes (x86 loads are atomic and ordered);
    // we never issue a locked operation on a field we do not own.
    LONG LoadShared(const volatile LONG* field)
    {
        const LONG value = *field;
        _ReadWriteBarrier();
        return value;
    }

    LONG64 LoadShared64(const volatile LONG64* field)
    {
        const LONG64 value = *field;
        _ReadWriteBarrier();
        return value;
    }

    void EnsureShared(Worker& w, std::uint32_t now)
    {
        if (w.shared != nullptr || now - w.lastSharedTry < 1000)
            return;
        w.lastSharedTry = now;
        w.shared = EmbervaleLoot::OpenShared(w.mapping);
    }

    // minimap_mod.dll and loot_mod.dll must come from the same build; otherwise neither uses the
    // other's block and the menu shows "Beute-Mod nicht geladen".
    void CheckSharedLayout(Worker& w)
    {
        const EmbervaleLoot::LootShared* s = w.shared;
        if (s == nullptr || w.layoutMismatchLogged || LoadShared(&s->magic) != EmbervaleLoot::kMagic || EmbervaleLoot::IsReady(s))
            return;
        w.layoutMismatchLogged = true;
        Logf("[Loot] shared block layout mismatch (block %ld/%ld bytes, this build %ld/%d) - install minimap_mod.dll and loot_mod.dll "
             "from the same build",
            LoadShared(&s->layout), LoadShared(&s->size), EmbervaleLoot::kLayout, static_cast<int>(sizeof(EmbervaleLoot::LootShared)));
    }

    struct MinimapView
    {
        bool fresh = false;           // heartbeat < 3 s
        bool worldSeen = false;       // the minimap has had a player position in this process
        bool ui = false;
        // Our own player's last verified sample.
        bool haveSample = false;
        bool sampleFresh = false;     // < kEvidenceFreshMs old
        std::uint32_t sampleAgeMs = 0;
        std::uint32_t playerId = 0;
        std::int64_t pos[3] = {};
    };

    MinimapView ReadMinimap(Worker& w, std::uint32_t now)
    {
        MinimapView view;
        EmbervaleLoot::LootShared* s = w.shared;
        if (s == nullptr || !EmbervaleLoot::IsReady(s))
            return view;
        const std::uint32_t heartbeat = static_cast<std::uint32_t>(LoadShared(&s->minimapHeartbeat));
        view.fresh = heartbeat != 0 && TickAge(now, heartbeat) < 3000;
        view.ui = view.fresh && LoadShared(&s->worldMapOrCursorUi) == 1;
        view.worldSeen = LoadShared(&s->minimapWorldSeen) != 0 || LoadShared(&s->localPosTick) != 0;
        for (int attempt = 0; attempt < 3; ++attempt)
        {
            const LONG seq1 = LoadShared(&s->localPosSeq);
            if ((seq1 & 1) != 0)
                continue;
            std::int64_t pos[3];
            for (int k = 0; k < 3; ++k)
                pos[k] = LoadShared64(&s->localPos[k]);
            const std::uint32_t playerId = static_cast<std::uint32_t>(LoadShared(&s->localPlayerId));
            const std::uint32_t tick = static_cast<std::uint32_t>(LoadShared(&s->localPosTick));
            const LONG seq2 = LoadShared(&s->localPosSeq);
            if (seq1 != seq2)
                continue;
            if (tick != 0 && playerId != 0)
            {
                std::memcpy(view.pos, pos, sizeof(pos));
                view.haveSample = true;
                view.playerId = playerId;
                view.sampleAgeMs = TickAge(now, tick);
                view.sampleFresh = view.sampleAgeMs < kEvidenceFreshMs;
            }
            break;
        }
        return view;
    }

    void PublishShared(Worker& w, std::uint32_t now, bool force)
    {
        EmbervaleLoot::LootShared* s = w.shared;
        if (s == nullptr || !EmbervaleLoot::IsReady(s))
            return;
        // Masks first, acks after them, then one stateSeq bump (LootSettings::PublishState): the
        // menu reads the acks before the masks, so it never clears "pending" against an enabled
        // mask from before the toggle (F-ack-before-enabled).
        LootSettings::PublishedState state;
        state.enabled = static_cast<LONG>(w.values.EnabledMask());
        state.available = static_cast<LONG>(w.available);
        state.effective = static_cast<LONG>(w.effective);
        state.reasons = w.reasons;
        state.mode = w.mode;
        const bool changed = LootSettings::PublishState(s, state, w.acksPending ? w.acks : nullptr);
        w.acksPending = false;
        if (force && !changed)
            InterlockedIncrement(&s->stateSeq);
        // No heartbeat while the loader has the mod deactivated: the menu then shows the rows
        // locked ("Beute-Mod nicht geladen") instead of switches that do nothing.
        if (g_activeFlag.load(std::memory_order_relaxed) && (force || now - w.lastHeartbeat >= 250))
        {
            w.lastHeartbeat = now;
            InterlockedExchange(&s->lootHeartbeat, static_cast<LONG>(now));
        }
    }

    // ---- arming ----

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
            Logf("[Loot] disabled rows ground_pickables,mined_drops (loose items): %s", plan.failMessage[1]);
        if (plan.failMessage[2][0] != 0)
            Logf("[Loot] disabled rows enemy_corpses,world_chests and wild plants: %s", plan.failMessage[2]);
        if (plan.failMessage[3][0] != 0)
            Logf("[Loot] disabled world_chests: %s", plan.failMessage[3]);
        if (plan.failMessage[4][0] != 0)
            Logf("[Loot] \"Hold E\" prompt patch off: %s", plan.failMessage[4]);
        if (plan.failMessage[5][0] != 0)
            Logf("[Loot] disabled enemy_corpses: %s", plan.failMessage[5]);
        if (plan.failMessage[6][0] != 0)
            Logf("[Loot] disabled world_chests: %s", plan.failMessage[6]);
        if (!plan.rightsTest)
            Log("[Loot] the magnet's own rights test is not the known one: blocked loose items get no quick retries, and the log can't tell why they "
                "were left");
        if (!plan.slotLayout)
            Log("[Loot] the inventory slots have another layout: the results of rows 3 and 4 stay unknown");
        if (!plan.sceneIds)
            Log("[Loot] the ids of entities placed in the world have another layout: enemy_corpses leaves the corpses among them alone");
    }

    bool AlcLoaded()
    {
        return GetModuleHandleW(L"AutolootCoop.dll") != nullptr;
    }

    bool StopRequested(const Worker& w)
    {
        return w.stopEvent != nullptr && WaitForSingleObject(w.stopEvent, 0) == WAIT_OBJECT_0;
    }

    // Milliseconds since the game process started (not since this worker started: a worker
    // restarted after Unload/Load in a world must not get a new startup window). Fails closed.
    std::uint32_t ProcessAgeMs()
    {
        FILETIME creation{}, exitTime{}, kernel{}, user{};
        if (!GetProcessTimes(GetCurrentProcess(), &creation, &exitTime, &kernel, &user))
            return 0xFFFFFFFFu;
        FILETIME nowTime{};
        GetSystemTimeAsFileTime(&nowTime);
        const unsigned long long c = (static_cast<unsigned long long>(creation.dwHighDateTime) << 32) | creation.dwLowDateTime;
        const unsigned long long n = (static_cast<unsigned long long>(nowTime.dwHighDateTime) << 32) | nowTime.dwLowDateTime;
        if (n <= c)
            return 0;
        const unsigned long long ms = (n - c) / 10000ull;
        return ms > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<std::uint32_t>(ms);
    }

    LootSettings::ArmGate CurrentArmGate(Worker& w, std::uint32_t now)
    {
        const MinimapView view = ReadMinimap(w, now);
        if (view.worldSeen)
            w.worldSeen = true;
        return LootSettings::ArmGateFor(view.fresh, w.worldSeen, ProcessAgeMs());
    }

    void LogArmGate(Worker& w, LootSettings::ArmGate gate)
    {
        if (gate == LootSettings::kArmNow || w.armDeferLogged == static_cast<int>(gate))
            return;
        w.armDeferLogged = static_cast<int>(gate);
        if (gate == LootSettings::kArmWaitWorld)
            Log("[Loot] arming deferred: a world was loaded in this game session - the patches are written only before the first world; restart the game to use the loot rows");
        else
            Log("[Loot] arming deferred: no minimap heartbeat and the game started more than 45 s ago - the patches are written once the minimap reports the main menu");
    }

    // Right before the first code write: the stop event (Unload) and the world gate again (R2-2,
    // R2-5). False = do not write now.
    bool MayWriteCode(Worker& w)
    {
        if (StopRequested(w))
            return false;
        const LootSettings::ArmGate gate = CurrentArmGate(w, Now());
        if (gate != LootSettings::kArmNow)
        {
            LogArmGate(w, gate);
            return false;
        }
        return true;
    }

    // One arming attempt. Returns true when done (armed or failed for good). Sets w.armDeferred
    // (and returns false) when it stopped before writing because of the stop event, the gate, or a
    // game thread stopped inside a patch site (ThreadFreeze).
    bool TryArm(Worker& w)
    {
        w.armDeferred = false;
        if (AlcLoaded())
        {
            if (!w.conflict)
                Log("[Loot] conflict: AutolootCoop.dll is loaded - all rows off. Remove AutolootCoop (docs/loot-menu.md 6.2).");
            w.conflict = true;
            return false; // re-checked every 5 s
        }
        const MinimapImage::ImageView image = MinimapImage::CurrentProcessImage();
        if (!image.Valid())
            return false;

        // The plan scans the image a few times (~0.5 s on this below-normal thread): at most 4 times.
        // An attempt deferred after this point (stop event, gate, a thread inside a site) keeps the
        // plan; WriteCode still compares every site's bytes right before writing it.
        const LootPlan::Plan& plan = w.plan;
        if (!w.planReady)
        {
            LootPlan::ResolvePlan(image, w.plan);
            if (plan.conflict)
            {
                Logf("[Loot] conflict: %s - another mod patches the magnet; all rows off. Remove AutolootCoop (docs/loot-menu.md 6.2).",
                    plan.conflictMessage);
                w.conflict = true;
                w.planConflict = true;
                return true;
            }
            w.conflict = false;
            if (!plan.Has(LootPlan::kFeatureEntry))
            {
                // The image may still be unpacking right after start: retry a few times, 2 s apart.
                w.retryInterval = 2000;
                if (++w.planTries < 4)
                    return false;
                Logf("[Loot] disabled all rows: %s", plan.failMessage[0]);
                w.armFailed = true;
                return true;
            }
            LogPlanFailures(plan);
            w.planReady = true;
            w.retryInterval = 250;
        }
        char message[256] = {};
        if (!LootPlan::GateSitesInProcess(plan, message, sizeof(message)))
        {
            Logf("[Loot] disabled all rows: function-start gate failed: %s", message);
            w.armFailed = true;
            return true;
        }
        w.exeBase = image.runtimeBase;
        const std::uint64_t nearAddress = w.exeBase + plan.magnet;
        if (w.codePage == 0)
            w.codePage = LootPatch::AllocateNear(nearAddress, LootPatch::kPageSize);
        if (w.dataPage == 0)
            w.dataPage = LootPatch::AllocateNear(nearAddress, LootPatch::kPageSize);
        if (w.codePage == 0 || w.dataPage == 0)
        {
            Log("[Loot] disabled all rows: no free page within +-1.8 GB of the exe");
            w.armFailed = true;
            return true;
        }
        auto* data = reinterpret_cast<LootPatch::StubData*>(w.dataPage);
        std::memset(data, 0, sizeof(*data));
        data->boxSize = 7.0f;

        if (!MayWriteCode(w))
        {
            w.armDeferred = true;
            return false;
        }
        FillRuntime(plan, w.exeBase);
        LootPatch::Addresses addresses;
        addresses.exeBase = w.exeBase;
        addresses.codePage = w.codePage;
        addresses.dataPage = w.dataPage;
        addresses.magnetWrapper = reinterpret_cast<std::uint64_t>(&LootMagnetWrapper);
        addresses.extRangeA = reinterpret_cast<std::uint64_t>(&LootExtRangeA);
        addresses.nearDecision = reinterpret_cast<std::uint64_t>(&LootNearDecision);

        static LootPatch::Assembled assembled; // 4 KB+, keep it off the worker stack
        bool withLoose = plan.Has(LootPlan::kFeatureLoose) && !w.looseAssembleFailed;
        if (!LootPatch::AssembleStubs(plan, addresses, withLoose, assembled, message, sizeof(message)))
        {
            if (withLoose)
            {
                Logf("[Loot] disabled rows ground_pickables,mined_drops (loose items): %s", message);
                withLoose = false;
                w.looseAssembleFailed = true;
            }
            if (!LootPatch::AssembleStubs(plan, addresses, false, assembled, message, sizeof(message)))
            {
                Logf("[Loot] disabled all rows: %s", message);
                w.armFailed = true;
                return true;
            }
        }
        g_data = data;
        g_trampoline = reinterpret_cast<MagnetFn>(assembled.trampoline);
        ResetHookState();
        // Pin and code page first: they take the loader lock and nothing reaches the page yet.
        if (!LootPatch::PrepareInstall(assembled, reinterpret_cast<const void*>(&LootMagnetWrapper), message, sizeof(message)))
        {
            Logf("[Loot] disabled all rows: %s", message);
            w.armFailed = true;
            return true;
        }
        if (!MayWriteCode(w))
        {
            w.armDeferred = true;
            return false;
        }
        // The jump sites overlap two instructions each: write them only with every other thread
        // suspended and none stopped between those instructions (docs/loot-menu.md 9.8). Nothing
        // between Freeze and Thaw may allocate, log or take a lock.
        LootPatch::CodeRange ranges[LootPlan::kSitePatchedCount];
        const int rangeCount = LootPatch::SiteRanges(assembled, w.exeBase, withLoose, ranges, LootPlan::kSitePatchedCount);
        static LootPatch::ThreadFreeze freeze;
        const LootPatch::FreezeStatus frozen = freeze.Freeze(ranges, rangeCount);
        if (frozen != LootPatch::kFreezeOk)
        {
            ++w.freezeAttempts;
            const std::uint32_t now = Now();
            if (w.freezeAttempts >= kMaxFreezeAttempts)
            {
                if (frozen == LootPatch::kFreezeBusy)
                    Logf("[Loot] disabled all rows: a game thread stayed inside a patch site for %d attempts", w.freezeAttempts);
                else
                    Logf("[Loot] disabled all rows: the game threads could not be stopped for the patch write (%s, error 0x%lX)",
                        freeze.failStep != nullptr ? freeze.failStep : "?", freeze.failError);
                w.armFailed = true;
                return true;
            }
            if (w.lastFreezeLog == 0 || now - w.lastFreezeLog >= 10000)
            {
                w.lastFreezeLog = now;
                if (frozen == LootPatch::kFreezeBusy)
                    Logf("[Loot] arming deferred: game thread %lu is inside a patch site (ip=0x%llX) - retrying", freeze.busyThread,
                        static_cast<unsigned long long>(freeze.busyIp));
                else
                    Logf("[Loot] arming deferred: the game threads could not be stopped (%s, error 0x%lX) - retrying",
                        freeze.failStep != nullptr ? freeze.failStep : "?", freeze.failError);
            }
            w.armDeferred = true;
            return false;
        }
        const int suspended = freeze.Count();
        const LootPatch::SitesResult written = LootPatch::WriteSitesFrozen(assembled, w.exeBase, withLoose);
        freeze.Thaw();
        if (!written.entryWritten)
        {
            // The loose stubs that were written pass through while the ext byte is 0.
            LootPatch::DescribeSiteFailure(assembled, w.exeBase, LootPlan::kSiteEntry, message, sizeof(message));
            Logf("[Loot] disabled all rows: %s", message);
            w.armFailed = true;
            return true;
        }
        if (withLoose && !written.looseWritten)
        {
            // Rows 3/4 (and plants) still run through the entry hook.
            LootPatch::DescribeSiteFailure(assembled, w.exeBase, written.failedSite, message, sizeof(message));
            Logf("[Loot] disabled rows ground_pickables,mined_drops (loose items): %s", message);
            withLoose = false;
        }
        Logf("[Loot] patch sites written with %d other threads suspended", suspended);
        w.looseInstalled = withLoose;
        w.passOk = plan.Has(LootPlan::kFeaturePass);
        w.lockOk = plan.Has(LootPlan::kFeatureLock);
        w.bodyOk = plan.Has(LootPlan::kFeatureBody);
        w.rollOk = plan.Has(LootPlan::kFeatureRoll);
        w.promptOk = plan.Has(LootPlan::kFeaturePrompt) && w.looseInstalled;
        w.promptVanilla = 0x74;
        w.promptByte = plan.sites[LootPlan::kSitePrompt].vanilla[0];
        g_looseInstalled.store(withLoose ? 1u : 0u);
        const bool passUsable = w.passOk && g_passLatchedOff.load() == 0;
        g_passEnabled.store(passUsable ? 1u : 0u);
        g_plantsAllowed.store(passUsable && LootInteract::kPlantsAllowed ? 1u : 0u);
        w.armed = true;
        Logf("[Loot] armed | magnet=0x%llX call=0x%llX | stubs=0x%llX data=0x%llX | loose=%s pass=%s lock=%s prompt=%s body=%s roll=%s slots=%s "
             "placed=%s rights=%s rightsTest=%s",
            static_cast<unsigned long long>(plan.magnet), static_cast<unsigned long long>(plan.magnetCallSite),
            static_cast<unsigned long long>(w.codePage), static_cast<unsigned long long>(w.dataPage), withLoose ? "ok" : "off",
            w.passOk ? "ok" : "off", w.lockOk ? "ok" : "off", w.promptOk ? "ok" : "off", w.bodyOk ? "ok" : "off",
            w.rollOk ? "ok" : "off", plan.slotLayout ? "ok" : "unknown", plan.sceneIds ? "ok" : "off",
            plan.rightsHelper != 0 ? "ok" : "off", plan.rightsTest ? "ok" : "unknown");
        Logf("[Loot] world evidence | role=frame+0x%X | world changes=%s (tick +0x%X, sim +0x%X)", plan.frameRole,
            plan.worldTracking ? "detected" : "not detected", plan.frameTick, plan.frameSim);
        return true;
    }

    // ---- per-tick work ----

    void ApplySettingsToHooks(const Worker& w)
    {
        g_groundRadius.store(w.values.groundRadius);
        g_dropsRadius.store(w.values.dropsRadius);
        g_corpseRadius.store(w.values.corpseRadius);
        g_chestRadius.store(w.values.chestRadius);
        g_corpseDelayMs.store(static_cast<std::uint32_t>(w.values.corpseDelay * 1000.0f + 0.5f));
        g_debug.store(w.values.debug ? 1u : 0u);
    }

    void LogNotes(const LootSettings::ParseResult& result)
    {
        for (std::size_t i = 0; i < result.noteCount; ++i)
            Logf("[Loot] settings: %s", result.notes[i]);
    }

    void LoadSettingsInitial(Worker& w)
    {
        wchar_t directory[MAX_PATH] = {};
        if (!ModuleDirectory(directory, MAX_PATH))
            return;
        wchar_t path[MAX_PATH] = {};
        if (swprintf_s(path, L"%s\\loot_settings.json", directory) < 0)
            return;
        w.file.SetPath(path);
        if (!w.file.Exists())
        {
            if (w.file.Save(w.values))
                Log("[Loot] settings: loot_settings.json created with defaults");
            else
                Log("[Loot] settings: could not write loot_settings.json (defaults in use)");
            return;
        }
        LootSettings::ParseResult result;
        if (w.file.Load(w.values, result))
        {
            if (result.malformed)
            {
                w.settingsMalformed = true;
                Log("[Loot] settings: loot_settings.json malformed - keeping last values");
            }
            LogNotes(result);
        }
    }

    void HotReload(Worker& w, std::uint32_t now)
    {
        if (now - w.lastMtimeCheck < 1000)
            return;
        w.lastMtimeCheck = now;
        if (!w.file.ChangedOnDisk())
            return;
        LootSettings::Values next = w.values;
        LootSettings::ParseResult result;
        if (!w.file.Load(next, result))
            return;
        if (result.malformed)
        {
            if (!w.settingsMalformed)
                Log("[Loot] settings: loot_settings.json malformed - keeping last values");
            w.settingsMalformed = true;
            return;
        }
        w.settingsMalformed = false;
        LogNotes(result);
        for (int r = 0; r < kRows; ++r)
            if (next.rows[r] != w.values.rows[r])
                Logf("[Loot] toggle %s -> %s (settings)", kRowNames[r], next.rows[r] ? "on" : "off");
        w.values = next;
        ApplySettingsToHooks(w);
    }

    void SaveIfDue(Worker& w, std::uint32_t now, bool force)
    {
        if (!w.saveDirty || (!force && now - w.dirtyTick < 500))
            return;
        // A malformed file is overwritten only after a menu change (saveDirty comes from one).
        if (w.file.Save(w.values))
        {
            w.settingsMalformed = false;
            w.saveDirty = false;
        }
        else
            w.dirtyTick = now; // retry later
    }

    void ProcessToggles(Worker& w, std::uint32_t now)
    {
        EmbervaleLoot::LootShared* s = w.shared;
        if (s == nullptr || !EmbervaleLoot::IsReady(s))
            return;
        LONG requests[kRows], acked[kRows];
        for (int r = 0; r < kRows; ++r)
        {
            requests[r] = LoadShared(&s->toggleRequests[r]);
            // Acks of an earlier tick that are not published yet are the base (never twice).
            acked[r] = w.acksPending ? w.acks[r] : LoadShared(&s->ackedRequests[r]);
        }
        const LootSettings::ToggleOutcome outcome =
            LootSettings::ApplyToggleRequests(w.values.EnabledMask(), LootSettings::EditableMask(w.reasons), requests, acked);
        if (!outcome.anyAck)
            return;
        if (outcome.garbage != 0 && !w.garbageLogged)
        {
            w.garbageLogged = true;
            Logf("[Loot] toggle requests out of range (mask 0x%X) - acked without effect", outcome.garbage);
        }
        if (outcome.flipped != 0)
        {
            w.values.SetEnabledMask(outcome.enabled);
            for (int r = 0; r < kRows; ++r)
                if ((outcome.flipped & (1u << r)) != 0)
                    Logf("[Loot] toggle %s -> %s (menu)", kRowNames[r], w.values.rows[r] ? "on" : "off");
            w.saveDirty = true;
            w.dirtyTick = now;
        }
        // Published by PublishShared later in this tick, after the new enabled/available/effective
        // masks (F-ack-before-enabled).
        for (int r = 0; r < kRows; ++r)
            w.acks[r] = acked[r];
        w.acksPending = true;
    }

    void UpdateUi(Worker& w, std::uint32_t now, const MinimapView& view)
    {
        bool ui = false;
        if (view.fresh)
            ui = view.ui;
        else
        {
            // No minimap: GetCursorInfo at 10 Hz (cursor showing = world map, inventory, menus).
            if (now - w.lastCursorCheck >= 100)
            {
                w.lastCursorCheck = now;
                CURSORINFO info{};
                info.cbSize = sizeof(info);
                w.cursorUi = GetCursorInfo(&info) && (info.flags & CURSOR_SHOWING) != 0;
            }
            ui = w.cursorUi;
        }
        g_uiOpen.store(ui ? 1u : 0u, std::memory_order_relaxed);
    }

    const char* ProofName(LocalProof proof)
    {
        return proof == kProofId ? "id" : proof == kProofHeld ? "held" : "none";
    }

    void FormatAge(std::uint32_t now, std::uint32_t tick, char* out, std::size_t size)
    {
        if (tick == 0)
            std::snprintf(out, size, "never");
        else
            std::snprintf(out, size, "%ums", TickAge(now, tick));
    }

    // One line for what the mode and the identity rest on. Formatted when the state changes,
    // logged at once or after kModeLogMs (then with the last change and how many were skipped).
    void NoteModeChange(Worker& w, std::uint32_t now, const ModeDecision& d, const ModeInputs& in, const MinimapView& view)
    {
        char serverAge[16], clientAge[16], sample[48], note[96] = {};
        FormatAge(now, g_lastServerTick.load(std::memory_order_relaxed), serverAge, sizeof(serverAge));
        FormatAge(now, g_lastClientTick.load(std::memory_order_relaxed), clientAge, sizeof(clientAge));
        if (view.haveSample)
            std::snprintf(sample, sizeof(sample), "id=%u age=%ums", view.playerId, view.sampleAgeMs);
        else
            std::snprintf(sample, sizeof(sample), "none (heartbeat %s)", view.fresh ? "ok" : "stale");
        if (d.mode == EmbervaleLoot::kModeClient)
            std::snprintf(note, sizeof(note), " | this game only plays here: looting runs on the server, the rows have no effect");
        else if (d.unidentified)
            std::snprintf(note, sizeof(note), " | rows paused: %s",
                d.who.ringOverflow ? "too many players" : d.who.worldConflict ? "server worlds keep changing"
                : !view.sampleFresh ? "no current sample of our own player" : d.who.refusedSwitch ? "another player (switch refused)"
                : "our player is not proven to be the one seen");
        char distance[16] = "-";
        if (d.who.matchDistance >= 0.0)
            std::snprintf(distance, sizeof(distance), "%.1fm", d.who.matchDistance);
        std::snprintf(w.modeLogText, sizeof(w.modeLogText),
            "[Loot] mode %s (was %s) | server_calls=%u age=%s client_calls=%u age=%s client_only=%ums | world=%u players=%d player=%u "
            "proof=%s d=%s | minimap %s | ui=%u%s",
            ModeName(d.mode), ModeName(w.loggedMode), in.serverCalls, serverAge, in.clientCalls, clientAge, w.machine.ClientOnlyMs(),
            in.local.world, d.who.playersSeen, d.localId, ProofName(d.who.proof), distance, sample,
            g_uiOpen.load(std::memory_order_relaxed), note);
        if (w.modeLogPending)
            ++w.modeLogSuppressed;
        w.modeLogPending = true;
    }

    void FlushModeLog(Worker& w, std::uint32_t now, bool force)
    {
        if (!w.modeLogPending || (!force && w.lastModeLogTick != 0 && now - w.lastModeLogTick < kModeLogMs))
            return;
        w.modeLogPending = false;
        w.lastModeLogTick = now;
        if (w.modeLogSuppressed != 0)
            Logf("%s | %u earlier changes not logged", w.modeLogText, w.modeLogSuppressed);
        else
            Log(w.modeLogText);
        w.modeLogSuppressed = 0;
        w.loggedMode = w.mode;
    }

    void UpdateMode(Worker& w, std::uint32_t now, const MinimapView& view)
    {
        // Counters before the generation and the ring: the wrapper writes them the other way
        // round, so a new count always comes with its world and its player.
        ModeInputs in;
        in.now = now;
        in.serverCalls = g_serverCalls.load(std::memory_order_acquire);
        in.clientCalls = g_clientCalls.load(std::memory_order_acquire);
        in.local.world = g_worldGeneration.load(std::memory_order_seq_cst);
        in.local.worldTracked = g_frame.worldTracking;
        in.local.worldConflict = WorldConflict(g_worldConflictTick.load(std::memory_order_relaxed), now);
        in.local.id = view.playerId;
        in.local.pos = view.haveSample ? view.pos : nullptr;
        in.local.fresh = view.sampleFresh;

        ModeMachine next = w.machine;
        const ModeDecision d = next.Step(in, g_ring);
        if (g_worldGeneration.load(std::memory_order_seq_cst) != in.local.world)
        {
            // A new world began during this step: nothing of it counts, the next step repeats it.
            g_localIdentity.store(0, std::memory_order_relaxed);
            return;
        }
        w.machine = next;
        g_localIdentity.store(PackIdentity(in.local.world, d.localId), std::memory_order_relaxed);

        if (d.who.ringOverflow && !w.ringOverflowLogged)
            Log("[Loot] more than 16 players seen within 10 s: players cannot be told apart - rows paused for 10 min");
        w.ringOverflowLogged = d.who.ringOverflow;
        if (in.local.worldConflict && !w.worldConflictLogged)
            Log("[Loot] the server world changed 3 times within 10 s: nobody is taken as the local player for 10 min");
        w.worldConflictLogged = in.local.worldConflict;

        w.mode = d.mode;
        w.client = d.authority == kAuthorityClient;
        w.localUnidentified = d.unidentified;
        w.waiting = d.waiting;
        w.localId = d.localId;
        w.world = in.local.world;
        w.playersSeen = d.who.playersSeen;

        // While nobody is seen (pause, loading) the identity is open, not changed: no line.
        Worker::ModeKey key = w.modeKey;
        key.mode = d.mode;
        key.world = in.local.world;
        if (d.who.playersSeen > 0 || d.authority != kAuthorityServer)
        {
            key.localId = d.localId;
            key.unidentified = d.unidentified;
        }
        if (!(key == w.modeKey))
        {
            w.modeKey = key;
            NoteModeChange(w, now, d, in, view);
        }
        FlushModeLog(w, now, false);
    }

    void CheckFaults(Worker& w)
    {
        const std::uint32_t entry = g_entryFaults.load(std::memory_order_relaxed);
        const std::uint32_t loose = g_looseFaults.load(std::memory_order_relaxed);
        const std::uint32_t pass = g_passFaults.load(std::memory_order_relaxed);
        if (entry != w.entryFaults && !w.entryFaulted)
        {
            w.entryFaulted = true;
            Log("[Loot] disabled all rows: access fault while reading the player in the magnet wrapper");
        }
        if (loose != w.looseFaults && !w.looseFaulted)
        {
            // Fail closed: the wrapper stops extending at once (stubs pass through, box back to 7 m,
            // the prompt is restored by UpdatePrompt). Row 1 keeps only its plant part.
            w.looseFaulted = true;
            g_looseInstalled.store(0, std::memory_order_relaxed);
            Log("[Loot] disabled rows ground_pickables,mined_drops (loose items; wild plants stay): access fault while classifying a loose item");
        }
        if (pass != w.passFaults && !w.passFaulted)
        {
            w.passFaulted = true;
            Log("[Loot] disabled rows enemy_corpses,world_chests and wild plants: access fault in the interact pass");
        }
        if (g_lockQueryOff.load(std::memory_order_relaxed) != 0 && !w.lockQueryFaulted)
        {
            w.lockQueryFaulted = true;
            Log("[Loot] disabled world_chests: access fault in the RandomLootLock query");
        }
        if (g_rightsOff.load(std::memory_order_relaxed) != 0 && !w.rightsFaulted)
        {
            w.rightsFaulted = true;
            Log("[Loot] access fault while reading the player's rights: wild plants, enemy_corpses and world_chests send nothing until "
                "the game is restarted");
        }
        if (g_itemReadOff.load(std::memory_order_relaxed) != 0 && !w.itemReadFaulted)
        {
            w.itemReadFaulted = true;
            Log("[Loot] access fault while reading a loose item's data: until the game is restarted, the log can't tell why one was left, "
                "and there are no quick retries. Items are still collected as before");
        }
        w.entryFaults = entry;
        w.looseFaults = loose;
        w.passFaults = pass;
    }

    // Our rights, when they are first read in a world and when they change, at most one line per
    // kModeLogMs. Rows can be on and blocked by them. Also each missing accessor, once.
    void RightsLines(Worker& w, std::uint32_t now)
    {
        const std::uint32_t seen = g_rightsSeen.load(std::memory_order_relaxed);
        if (seen != 0 && (seen != w.loggedRights || w.world != w.loggedRightsWorld) &&
            (w.lastRightsTick == 0 || now - w.lastRightsTick >= kModeLogMs))
        {
            w.loggedRights = seen;
            w.loggedRightsWorld = w.world;
            w.lastRightsTick = now;
            const Rights rights{ (seen & kRightsKnown) != 0, static_cast<std::uint8_t>(seen) };
            char value[16] = "unknown";
            if (rights.known)
                std::snprintf(value, sizeof(value), "0x%02X", rights.value);
            Logf("[Loot] rights=%s may_loot=%d | world=%u player=%u | wild plants, enemy_corpses and world_chests %s | loose items %s", value,
                LootInteract::MayLoot(rights) ? 1 : 0, w.world, w.localId,
                LootInteract::MayLoot(rights) ? "allowed" : "BLOCKED: they need 0x0E (AccessInventories, EditBase, EditWorld)",
                !rights.known || (rights.value & LootPlan::kRightEditWorld) != 0 ? "left to the game's own check"
                                                                                 : "not extended (no EditWorld, 0x08)");
        }
        static const char* names[kAccessorBits] = { "Inventory", "Actor", "AreaLootOverride", "Velocity", "AreaLoot", "CurrentTransform",
            "RuntimePickupItem", "DynamicRuntimePickupItem", "InteractionLock", "DynamicInteractionLock" };
        const std::uint32_t missing = g_missingAccessors.load(std::memory_order_relaxed) & ~w.loggedAccessors;
        w.loggedAccessors |= missing;
        for (int i = 0; i < kAccessorBits; ++i)
            if ((missing & (1u << i)) != 0)
                Logf("[Loot] the world had no accessor for %s when it was needed: %s", names[i],
                    i < 2 ? "no loose items extended and no bodies looted"
                    : i < 6 ? "no loose items extended"
                    : i < 8 ? "no bodies looted, and the data of loose items can't be read" : "no chests looted");
    }

    void UpdateRows(Worker& w)
    {
        LootSettings::RowInputs in;
        in.armed = w.armed;
        in.needsRestart = w.worldSeen; // arming waits for a game restart (CurrentArmGate)
        in.conflict = w.conflict;
        in.dedicatedServer = g_isServer;
        in.inactive = !g_activeFlag.load(std::memory_order_relaxed);
        in.armFailed = w.armFailed || w.entryFaulted;
        in.client = w.client;
        in.localUnidentified = w.localUnidentified;
        in.waiting = w.waiting;
        in.looseOk = w.looseInstalled && !w.looseFaulted;
        // g_passLatchedOff is set by the pass itself on a fault and never cleared, so a fault that
        // happens after CheckFaults in this tick cannot be switched back on below (R2-3).
        in.passOk = w.passOk && !w.passFaulted && g_passLatchedOff.load(std::memory_order_relaxed) == 0;
        in.lockOk = w.lockOk;
        in.bodyOk = w.bodyOk;
        in.rollOk = w.rollOk && g_lockQueryOff.load(std::memory_order_relaxed) == 0;
        in.plantsAllowed = LootInteract::kPlantsAllowed;
        in.chestsAllowed = LootInteract::kChestsAllowed;
        const LootSettings::RowState rows = LootSettings::ComputeRows(in);
        w.available = rows.available;
        w.reasons = rows.reasons;
        const bool active = g_activeFlag.load(std::memory_order_relaxed);
        w.effective = active ? (w.values.EnabledMask() & w.available) : 0;
        g_passEnabled.store(in.passOk && w.armed ? 1u : 0u, std::memory_order_relaxed);
        g_plantsAllowed.store(in.passOk && LootInteract::kPlantsAllowed ? 1u : 0u, std::memory_order_relaxed);
        g_effective.store(w.effective, std::memory_order_relaxed);
    }

    void UpdatePrompt(Worker& w)
    {
        if (!w.promptOk || w.plan.sites[LootPlan::kSitePrompt].rva == 0)
            return;
        // Only row 1 extends ground items far enough to need it (docs/loot-menu.md 2.1.5); with row 1
        // off the vanilla "Hold E" hint is the way to gather stones and twigs, so it stays.
        const bool looseActive = w.looseInstalled && !w.looseFaulted;
        const bool hide = looseActive && (w.effective & kRowGroundBit) != 0 && w.values.hidePrompt;
        const std::uint8_t want = hide ? 0xEB : w.promptVanilla;
        if (want == w.promptByte)
            return;
        char message[200] = {};
        if (LootPatch::WritePromptByte(w.exeBase + w.plan.sites[LootPlan::kSitePrompt].rva, want, message, sizeof(message)))
            w.promptByte = want;
        else
        {
            w.promptOk = false;
            if (!w.promptFailedLogged)
            {
                w.promptFailedLogged = true;
                Logf("[Loot] \"Hold E\" prompt patch off: %s", message);
            }
        }
    }

    void FormatStatus(Worker& w, char* out, std::size_t size)
    {
        int n = std::snprintf(out, size, "[Loot] status | build=%s exe=%llu | mode=%s%s |", w.buildId, w.exeSize, ModeName(w.mode),
            g_activeFlag.load(std::memory_order_relaxed) ? "" : " (deactivated)");
        for (int r = 0; r < kRows && n > 0 && static_cast<std::size_t>(n) < size; ++r)
        {
            const LONG reason = EmbervaleLoot::RowReason(w.reasons, r);
            n += std::snprintf(out + n, size - static_cast<std::size_t>(n), " %s=%s(%s)", kRowNames[r], w.values.rows[r] ? "on" : "off",
                ReasonTag(reason));
        }
        const char* prompt = !w.promptOk ? "off" : (w.promptByte == 0xEB ? "hidden" : "shown");
        char g[16], d[16], c[16], ch[16];
        std::snprintf(g, sizeof(g), "%.1f", w.values.groundRadius);
        std::snprintf(d, sizeof(d), "%.1f", w.values.dropsRadius);
        std::snprintf(c, sizeof(c), "%.1f", w.values.corpseRadius);
        std::snprintf(ch, sizeof(ch), "%.1f", w.values.chestRadius);
        if (n > 0 && static_cast<std::size_t>(n) < size)
            std::snprintf(out + n, size - static_cast<std::size_t>(n), " | sites=%d/%d helpers=%d/%d | prompt=%s | radii=%s/%s/%s/%s delay=%.1f",
                w.plan.sitesResolved, static_cast<int>(LootPlan::kSiteCount), w.plan.helpersResolved, static_cast<int>(LootPlan::kHelperCount),
                prompt, g, d, c, ch, w.values.corpseDelay);
    }

    void StatusLine(Worker& w, std::uint32_t now)
    {
        char status[600];
        FormatStatus(w, status, sizeof(status));
        if (std::strcmp(status, w.lastStatus) != 0)
        {
            std::memcpy(w.lastStatus, status, sizeof(status));
            w.statusPending = true;
        }
        if (w.statusPending && (w.lastStatusTick == 0 || now - w.lastStatusTick >= 10000))
        {
            w.statusPending = false;
            w.lastStatusTick = now;
            Log(w.lastStatus);
        }
    }

    // One line per attempt at a body or chest, with its result. Also one when such an entity got no
    // event at all. Attempts, bodies and chests without an event each have their own limit per game
    // session; the activity line counts what was left out.
    void AttemptLines(Worker& w)
    {
        LootInteract::AttemptLine line;
        for (std::uint32_t i = 0; i < LootInteract::AttemptRing::kSize && LootInteract::g_attempts.Pop(line); ++i)
        {
            if (!w.attemptLimit.Allow(line))
                continue;
            char text[700];
            Logf("[Loot] %s | %s", LootInteract::AttemptLimit::IsAttempt(line) ? "attempt" : "no event",
                LootInteract::FormatAttempt(line, text, sizeof(text)));
        }
        const std::uint32_t full = LootInteract::g_recordsFull.load(std::memory_order_relaxed) & ~w.recordsFullLogged;
        w.recordsFullLogged |= full;
        if ((full & 1u) != 0)
            Logf("[Loot] the record of handled bodies and plants is full (%d): new ones are left to the player until others are gone",
                LootInteract::HandledRecord::kBodies);
        if ((full & 2u) != 0)
            Logf("[Loot] the record of handled chests is full (%d): new ones are left to the player until another world is loaded",
                LootInteract::HandledRecord::kChests);
    }

    // Per row: the first loot event and the first result that something changed, one line each, and
    // the totals of this game session at most every 30 s while they change. No result proves who
    // got the items. For every row, the results and the pending checks add up to "sent".
    void ActivityLines(Worker& w, std::uint32_t now, bool force)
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
            changed = changed || std::memcmp(totals[r], w.loggedTotals[r], sizeof(totals[r])) != 0;
            if (totals[r][2] != 0 && !w.firstActionLogged[r])
            {
                w.firstActionLogged[r] = true;
                Logf("[Loot] first action | row=%s | loot event sent | mode=%s world=%u player=%u", kRowNames[r], ModeName(w.mode), w.world,
                    w.localId);
            }
            const std::uint32_t first = t.firstMs.load(std::memory_order_relaxed);
            if (first != 0 && !w.firstResultLogged[r])
            {
                w.firstResultLogged[r] = true;
                Logf("[Loot] first result | row=%s | %s %u ms after the loot event", kRowNames[r], r >= 2 ? "slots changed" : "gone",
                    first - 1);
            }
        }
        if (!changed || (!force && w.lastActivityTick != 0 && now - w.lastActivityTick < kActivityLogMs))
            return;
        w.lastActivityTick = now;
        std::memcpy(w.loggedTotals, totals, sizeof(totals));
        char text[1200];
        int n = std::snprintf(text, sizeof(text), "[Loot] activity");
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
                " | handled bodies=%u chests=%u | lines skipped=%u repeated=%u lost=%u | faults e/l/p=%u/%u/%u%s",
                LootInteract::g_handledBodies.load(), LootInteract::g_handledChests.load(), w.attemptLimit.skipped,
                w.attemptLimit.repeated, LootInteract::g_attempts.Lost(), g_entryFaults.load(), g_looseFaults.load(), g_passFaults.load(),
                g_resultsOff.load() != 0 ? " | result check off (fault)" : "");
        Log(text);
    }

    // How far the extended loose items came: at most every 30 s, while the totals of this game
    // session change, the lines for single items and then the totals (docs/loot-menu.md 5.2).
    void LooseLines(Worker& w, std::uint32_t now, bool force)
    {
        std::uint32_t totals[kLooseTotals];
        for (int i = 0; i < kLooseTotals; ++i)
            totals[i] = g_looseTotals[i].load(std::memory_order_relaxed);
        if (std::memcmp(totals, w.loggedLoose, sizeof(totals)) == 0 ||
            (!force && w.lastLooseTick != 0 && now - w.lastLooseTick < kActivityLogMs))
            return;
        w.lastLooseTick = now;
        std::memcpy(w.loggedLoose, totals, sizeof(totals));
        char text[700];
        LooseTry line;
        for (std::uint32_t i = 0; i < LooseRing::kSize && g_looseRing.Pop(line); ++i)
            if (w.looseLimit.Allow(line))
                Logf("[Loot] %s", FormatLooseTry(line, text, sizeof(text)));
        Logf("[Loot] %s | item lines skipped=%u repeated=%u lost=%u%s", FormatLooseTotals(totals, text, sizeof(text)),
            w.looseLimit.skipped, w.looseLimit.repeated, g_looseRing.Lost(), g_itemReadOff.load() != 0 ? " | item data off (fault)" : "");
    }

    void DebugLines(Worker& w, std::uint32_t now, const MinimapView& view)
    {
        if (!w.values.debug)
        {
            w.lastDebugTick = 0;
            return;
        }
        if (w.lastDebugTick == 0)
        {
            w.lastDebugTick = now;
            for (TimingSlot& slot : g_timing)
            {
                slot.calls.store(0);
                slot.total.store(0);
                slot.max.store(0);
            }
            return;
        }
        const std::uint32_t window = now - w.lastDebugTick;
        if (window < 15000)
            return;
        w.lastDebugTick = now;
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        const double ticksPerMs = frequency.QuadPart > 0 ? static_cast<double>(frequency.QuadPart) / 1000.0 : 1.0;
        static const char* names[kTimingSlots] = { "wrapper", "ext_calls", "pass", "hookA", "near" };
        char text[700];
        int n = std::snprintf(text, sizeof(text), "[Loot] hook timing | window_s=%.1f", window / 1000.0);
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
        std::int64_t magnetPos[3];
        for (int k = 0; k < 3; ++k)
            magnetPos[k] = c.lastPos[k].load();
        const bool havePos = c.lastPosTick.load() != 0 && view.sampleFresh;
        const double d = havePos ? FixedDistance(magnetPos, view.pos) : -1.0;
        Logf("[Loot] debug | cls drop=%u ground=%u vanilla_only=%u | taken ext=%u repeat_skip=%u capped=%u | accept=%u loot=%u "
             "alloc_failed=%u | chests hit=%u locked_skip=%u corpses hit=%u plants hit=%u crops_refused=%u | results=%u lock_queries=%u "
             "budget_stops=%u foreign_owned=%u | drops_yielded=%u | localPos d=%.1fm scale_ok=%d | players=%d | "
             "loose_cache=%u tracked=%u",
            c.clsDrop.exchange(0), c.clsGround.exchange(0), c.clsVanillaOnly.exchange(0), c.takenExt.exchange(0),
            c.repeatSkipped.exchange(0), c.capped.exchange(0), c.accept.exchange(0), c.loot.exchange(0),
            c.allocFailed.exchange(0), c.chestHit.exchange(0), c.lockedSkip.exchange(0), c.corpseHit.exchange(0),
            c.plantHit.exchange(0), c.cropRefused.exchange(0), c.queryResults.exchange(0), c.lockQueries.exchange(0), c.budgetStops.exchange(0),
            c.foreignOwned.exchange(0), c.dropsYielded.exchange(0), d, havePos && d >= 0.0 && d < 3.0 ? 1 : 0, w.playersSeen,
            g_looseCache.LiveCount(now), LootInteract::g_tracked.LiveCount(LootInteract::g_passClock.load(std::memory_order_relaxed)));
        const std::uint32_t seen = g_rightsSeen.load();
        const Rights rights{ (seen & kRightsKnown) != 0, static_cast<std::uint8_t>(seen) };
        Logf("[Loot] debug world | server_calls=%u client_calls=%u client_only=%ums | world=%u | unknown_roles=%u lock_busy=%u | "
             "minimap id=%u | pos_proven=%d id_proven=%d | rights=%s0x%02X may_loot=%d blocked_passes=%u",
            g_serverCalls.load(), g_clientCalls.load(), w.machine.ClientOnlyMs(), w.world, g_unknownRoles.load(), g_worldLockBusy.load(),
            view.playerId, w.machine.History().posProven ? 1 : 0, w.machine.History().idProven ? 1 : 0, rights.known ? "" : "unknown ",
            rights.value, LootInteract::MayLoot(rights) ? 1 : 0, c.rightsBlocked.exchange(0));
    }

    DWORD WINAPI WorkerMain(LPVOID parameter)
    {
        Worker& w = *g_state;
        const HANDLE stop = static_cast<HANDLE>(parameter);
        w.stopEvent = stop;
        w.startTick = Now();
        ReadBuildInfo(w);
        LoadSettingsInitial(w);
        ApplySettingsToHooks(w);
        g_localIdentity.store(0);
        w.machine.Restart();
        bool firstStatus = true;
        while (WaitForSingleObject(stop, 50) == WAIT_TIMEOUT)
        {
            const std::uint32_t now = Now();
            EnsureShared(w, now);
            CheckSharedLayout(w);

            if (!w.armed && !w.armFailed && !w.planConflict && !g_isServer)
            {
                // 4 Hz until the image resolves; AutolootCoop.dll re-check every 5 s. Code is
                // written only while no world is loaded (R2-2): deferred attempts do not count.
                const std::uint32_t interval = w.conflict ? 5000 : w.retryInterval;
                if (w.lastArmTry == 0 || now - w.lastArmTry >= interval)
                {
                    w.lastArmTry = now;
                    const LootSettings::ArmGate gate = CurrentArmGate(w, now);
                    LogArmGate(w, gate);
                    if (gate == LootSettings::kArmNow)
                    {
                        if (w.firstArmTick == 0)
                            w.firstArmTick = now;
                        const bool done = TryArm(w);
                        if (!done && !w.armDeferred && !w.conflict && now - w.firstArmTick > 120000)
                        {
                            Log("[Loot] disabled all rows: the game image did not resolve within 120 s");
                            w.armFailed = true;
                        }
                    }
                }
            }
            else if (w.armed && now - w.lastConflictCheck >= 5000)
            {
                w.lastConflictCheck = now;
                if (AlcLoaded() && !w.conflict)
                {
                    w.conflict = true;
                    Log("[Loot] conflict: AutolootCoop.dll is loaded - all rows off. Remove AutolootCoop (docs/loot-menu.md 6.2).");
                }
            }

            const MinimapView view = ReadMinimap(w, now);
            if (view.worldSeen)
                w.worldSeen = true;
            HotReload(w, now);
            UpdateUi(w, now, view);
            if (w.armed)
            {
                CheckFaults(w);
                UpdateMode(w, now, view);
                RightsLines(w, now);
            }
            UpdateRows(w);
            ProcessToggles(w, now);
            UpdateRows(w);
            UpdatePrompt(w);
            SaveIfDue(w, now, false);
            PublishShared(w, now, firstStatus);
            if (w.armed || w.armFailed || w.conflict || g_isServer)
            {
                StatusLine(w, now);
                firstStatus = false;
            }
            if (w.armed)
            {
                AttemptLines(w);
                ActivityLines(w, now, false);
                LooseLines(w, now, false);
            }
            DebugLines(w, now, view);
        }
        // Stop: hooks become pass-through; the prompt byte goes back to vanilla.
        g_effective.store(0);
        g_localIdentity.store(0);
        if (w.armed)
        {
            FlushModeLog(w, Now(), true);
            AttemptLines(w);
            ActivityLines(w, Now(), true);
            LooseLines(w, Now(), true);
        }
        w.effective = 0;
        UpdatePrompt(w);
        SaveIfDue(w, Now(), true);
        PublishShared(w, Now(), true);
        return 0;
    }

    // Frees what only a stopped worker may lose: its handles and the shared view.
    void ReleaseStoppedWorker()
    {
        CloseHandle(g_worker);
        CloseHandle(g_stopEvent);
        g_worker = nullptr;
        g_stopEvent = nullptr;
        g_workerLeaked = false;
        if (g_state != nullptr)
            EmbervaleLoot::CloseShared(g_state->shared, g_state->mapping);
    }

    void StartWorker()
    {
        if (!g_pinned)
            return;
        if (g_worker != nullptr)
        {
            // Still running (Load twice) or a leaked worker that has not finished yet: never two
            // workers on one g_state. A leaked worker that has exited is released here.
            if (!g_workerLeaked || WaitForSingleObject(g_worker, 0) != WAIT_OBJECT_0)
            {
                if (g_workerLeaked)
                    Log("[Loot] the previous worker is still stopping - not restarted yet");
                return;
            }
            ReleaseStoppedWorker();
        }
        if (g_state == nullptr)
            g_state = new Worker();
        g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (g_stopEvent == nullptr)
            return;
        g_worker = CreateThread(nullptr, 0, &WorkerMain, g_stopEvent, 0, nullptr);
        if (g_worker != nullptr)
            SetThreadPriority(g_worker, THREAD_PRIORITY_BELOW_NORMAL);
        else
        {
            CloseHandle(g_stopEvent);
            g_stopEvent = nullptr;
        }
    }

    void StopWorker()
    {
        g_effective.store(0);
        if (g_worker == nullptr || g_workerLeaked)
            return;
        SetEvent(g_stopEvent);
        // The worker's ticks are bounded (the plan scan is the longest, ~0.5 s); 5 s means it is
        // starved or stuck. Then nothing it uses is freed: the thread and event handles, the shared
        // view and g_state stay (R2-5). The module is pinned in Load, so its code stays too.
        if (WaitForSingleObject(g_worker, 5000) != WAIT_OBJECT_0)
        {
            g_workerLeaked = true;
            Log("[Loot] worker did not stop within 5 s - left to finish; its memory and the shared block stay mapped");
            return;
        }
        ReleaseStoppedWorker();
        // g_state stays allocated: the pinned stubs may still read the hook globals.
    }

    // Pins loot_mod.dll for the life of the process before any thread or patch of ours exists, so
    // a FreeLibrary after Unload can never unmap code the worker or the stubs may run (R2-5).
    bool PinModule()
    {
        if (g_pinned)
            return true;
        HMODULE self = nullptr;
        g_pinned = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&PinModule), &self) != FALSE;
        return g_pinned;
    }

    class LootMod : public Mod
    {
    public:
        void Load(ModContext* modContext) override
        {
            g_context = modContext;
            g_isServer = modContext != nullptr && modContext->game.isServer;
            if (g_isServer)
                Log("[Loot] dedicated server not supported in v1 - all rows off");
            loaded = true;
            if (!PinModule())
            {
                Log("[Loot] could not pin loot_mod.dll - not started (all rows off)");
                return;
            }
            StartWorker();
        }

        void Unload(ModContext*) override
        {
            g_activeFlag.store(false);
            StopWorker();
            loaded = false;
            Log("[Loot] unloaded (patches stay installed as pass-through)");
        }

        void Activate(ModContext*) override
        {
            active = true;
            g_activeFlag.store(true);
            // Flags only: arming happened once (or waits for the main menu); nothing is re-written.
            if (loaded)
                StartWorker(); // no-op while the worker runs; restarts after a leaked worker exited
            Log("[Loot] activated");
        }

        void Deactivate(ModContext*) override
        {
            active = false;
            g_activeFlag.store(false);
            g_effective.store(0); // the worker also restores the prompt byte within 50 ms
            Log("[Loot] deactivated");
        }

        void Update(ModContext*) override
        {
            // All work happens on the worker thread (bounded, 50 ms period).
        }

        ModMetaData GetMetaData() override
        {
            return g_metaData;
        }
    };
}

extern "C" __declspec(dllexport) Mod* CreateModInstance()
{
    return new LootMod();
}

BOOL APIENTRY DllMain(HMODULE, DWORD, LPVOID)
{
    return TRUE;
}
