// Enshrouded Loot Magnet (loot_mod.dll, internal name "Embervale Loot"), client build. This file
// joins the parts: both loader entries, the settings, our own player (loot_identity.h), the engine
// (loot_engine.h) and the menu (menu/menu_state.h). docs/loot-menu.md sections 1-3 and 5.
// The worker thread (50 ms) arms the patches once, then publishes the player's wishes to
// LootIdentity::ClientPolicy and the state to the menu. Hooks never log; only this thread does.

#include "../../sdk/esl_shroudtopia_shim.h"

#include "config/file_io.h"
#include "loot/loot_engine.h"
#include "loot/loot_identity.h"
#include "loot/loot_interact.h"
#include "loot/loot_mode.h"
#include "loot/loot_settings.h"
#include "menu/menu_state.h"

#include <psapi.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>

#ifndef LOOT_MOD_VERSION
#error LOOT_MOD_VERSION comes from assets/loot_mod/mod.json (loot_mod.vcxproj)
#endif
#define LOOT_TEXT2(x) #x
#define LOOT_TEXT(x) LOOT_TEXT2(x)

EmbervaleLoot::MenuState& EmbervaleLoot::State()
{
    static MenuState state{};
    return state;
}

namespace
{
    using namespace LootRuntime;
    using LootSettings::kRows;

    // loot_settings.* and loot_mode.* know no menu header.
    static_assert(kRows == EmbervaleLoot::kRowCount, "rows");
    static_assert(static_cast<LONG>(LootSettings::kReasonOk) == EmbervaleLoot::kReasonOk &&
        static_cast<LONG>(LootSettings::kReasonClient) == EmbervaleLoot::kReasonClient &&
        static_cast<LONG>(LootSettings::kReasonSiteFailed) == EmbervaleLoot::kReasonSiteFailed &&
        static_cast<LONG>(LootSettings::kReasonConflict) == EmbervaleLoot::kReasonConflict &&
        static_cast<LONG>(LootSettings::kReasonStarting) == EmbervaleLoot::kReasonStarting &&
        static_cast<LONG>(LootSettings::kReasonUnsafe) == EmbervaleLoot::kReasonUnsafe &&
        static_cast<LONG>(LootSettings::kReasonNoLocalPlayer) == EmbervaleLoot::kReasonNoLocalPlayer &&
        static_cast<LONG>(LootSettings::kReasonWaiting) == EmbervaleLoot::kReasonWaiting &&
        static_cast<LONG>(LootSettings::kReasonRestart) == EmbervaleLoot::kReasonRestart &&
        static_cast<LONG>(LootSettings::kReasonListPaused) == EmbervaleLoot::kReasonListPaused, "reasons");
    static_assert(static_cast<LONG>(kPlayUnknown) == EmbervaleLoot::kModeUnknown && static_cast<LONG>(kPlaySolo) == EmbervaleLoot::kModeSolo &&
        static_cast<LONG>(kPlayHost) == EmbervaleLoot::kModeHost && static_cast<LONG>(kPlayClient) == EmbervaleLoot::kModeClient, "modes");

    ModMetaData g_metaData = {
        "loot_mod",
        "Enshrouded Loot Magnet: auto-loot switches (ground, mined drops, corpses, chests) with an in-game menu.",
        LOOT_TEXT(LOOT_MOD_VERSION),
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
    bool g_passive = false;        // another copy runs: this one never does anything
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

    // The engine's lines come without the prefix.
    void LogEngine(const char* line)
    {
        char text[1400];
        std::snprintf(text, sizeof(text), "[Loot] %s", line);
        Log(text);
    }

    constexpr std::uint32_t kModeLogMs = 5000;           // mode/identity lines at most this often
    constexpr int kMaxIdentityTries = 4;                 // the image may still be unpacking
    constexpr int kMaxIdentityInstalls = 120;            // attempts that could not stop the threads
    constexpr std::uint32_t kPlayerKnownMs = 15000;      // MenuState::playerKnown
    constexpr std::uint32_t kSaveDelayMs = 500;          // after the last switch
    constexpr std::uint32_t kLockPatienceMs = 500;       // another program holds a file (contract 5.1)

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
        case EmbervaleLoot::kReasonListPaused: return "list_paused";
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

    // What the client says about our own player (LootIdentity::ReadSample).
    struct OwnPlayer
    {
        LootIdentity::Sample sample;
        std::uint32_t ageMs = 0;
        bool known = false;          // there was one in this process
        bool Fresh() const { return known && ageMs < kEvidenceFreshMs; }
    };

    // ---- worker state (worker thread only) ----
    struct Worker
    {
        HANDLE stopEvent = nullptr;      // this worker's stop event
        // arming
        LootEngine::Config config;
        LootEngine::Status engine;
        LootEngine::Options options;
        bool armFailed = false;
        bool conflict = false;           // now
        bool engineConflict = false;     // foreign patches found by the engine: final until restart
        std::uint32_t lastArmTry = 0;
        std::uint32_t lastConflictCheck = 0;
        LootSettings::ArmGate armDeferLogged = LootSettings::kArmNow;
        bool worldSeen = false;          // our player was seen in this process (latched)

        // our own player
        LootIdentity::Site site;
        bool siteFound = false;
        bool identityInstalled = false;
        bool identityFailed = false;
        int identityTries = 0, identityInstalls = 0;
        std::uint32_t lastIdentityTry = 0;
        std::uint32_t identityTick = 0;  // when it was installed

        // settings
        LootSettings::SettingsFile file;
        LootSettings::Values values;
        bool settingsMalformed = false;
        std::uint32_t dirtyRows = 0;     // switched in the menu, not saved yet
        std::uint32_t dirtyTick = 0;
        std::uint32_t lastMtimeCheck = 0;
        bool saveFailedLogged = false;
        bool lockBusyLogged = false;
        bool listPaused = true;

        // menu
        LONG acks[kRows] = {};           // acked request counters to publish after the masks
        bool acksPending = false;
        bool playerKnown = false;
        bool uiRunning = false;          // LootUi::Start was called, Stop not yet

        // mode
        ModeMachine machine;
        LONG mode = EmbervaleLoot::kModeUnknown;
        bool client = false;
        bool localUnidentified = false;
        bool waiting = true;
        std::uint32_t localId = 0;
        std::uint32_t world = 0;
        int playersSeen = 0;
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

        // published
        std::uint32_t available = 0;
        std::uint32_t effective = 0;
        LONG reasons = 0;
        bool garbageLogged = false;
        int32_t loaderStatus = -1;       // last EslShim::SetStatus
        char loaderText[200] = {};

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

    // Another DLL with our file name, from any folder: two copies must not patch the same places.
    bool OtherCopyLoaded()
    {
        HMODULE self = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(&OtherCopyLoaded), &self))
            return false;
        std::vector<HMODULE> modules(1024);
        DWORD bytes = 0;
        if (!K32EnumProcessModules(GetCurrentProcess(), modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)), &bytes))
            return false;
        modules.resize(bytes / sizeof(HMODULE) < modules.size() ? bytes / sizeof(HMODULE) : modules.size());
        for (const HMODULE module : modules)
        {
            wchar_t path[MAX_PATH] = {};
            if (module == self || GetModuleFileNameW(module, path, MAX_PATH) == 0)
                continue;
            const wchar_t* name = wcsrchr(path, L'\\');
            if (_wcsicmp(name != nullptr ? name + 1 : path, L"loot_mod.dll") == 0)
                return true;
        }
        return false;
    }

    void ReadBuildInfo(Worker& w)
    {
        wchar_t exePath[MAX_PATH] = {};
        if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0)
            return;
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (GetFileAttributesExW(exePath, GetFileExInfoStandard, &data))
            w.exeSize = (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
        if (EslShim::Host() != nullptr)
        {
            strncpy_s(w.buildId, EslShim::Host()->game_build, _TRUNCATE);
            return;
        }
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

    bool AlcLoaded()
    {
        return GetModuleHandleW(L"AutolootCoop.dll") != nullptr;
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

    // ---- our own player ----

    OwnPlayer ReadOwnPlayer(Worker& w, std::uint32_t now)
    {
        OwnPlayer own;
        own.known = LootIdentity::ReadSample(own.sample);
        if (own.known)
        {
            own.ageMs = TickAge(now, own.sample.tickMs);
            w.worldSeen = true;
        }
        return own;
    }

    // Before the patches of the engine: the silence of this site proves that no world is loaded.
    void InstallIdentity(Worker& w, std::uint32_t now)
    {
        if (w.identityInstalled || w.identityFailed || (w.lastIdentityTry != 0 && now - w.lastIdentityTry < (w.siteFound ? 250u : 2000u)))
            return;
        w.lastIdentityTry = now;
        char message[200] = {};
        if (!w.siteFound)
        {
            w.siteFound = LootIdentity::ResolveSite(MinimapImage::CurrentProcessImage(), w.site, message, sizeof(message));
            if (!w.siteFound)
            {
                w.identityFailed = ++w.identityTries >= kMaxIdentityTries;
                if (w.identityFailed)
                    Logf("[Loot] our own player can't be recognized: %s - all rows paused", message);
                return;
            }
        }
        const LootIdentity::InstallResult result = LootIdentity::Install(w.site, message, sizeof(message));
        if (result == LootIdentity::kInstalled)
        {
            w.identityInstalled = true;
            w.identityTick = now;
            Logf("[Loot] own player | client_player_focus=0x%llX call=0x%llX", static_cast<unsigned long long>(w.site.function),
                static_cast<unsigned long long>(w.site.call));
        }
        else if (result == LootIdentity::kInstallFailed || ++w.identityInstalls >= kMaxIdentityInstalls)
        {
            w.identityFailed = true;
            Logf("[Loot] our own player can't be recognized: %s - all rows paused", message);
        }
    }

    // ---- arming ----

    LootSettings::ArmGate CurrentArmGate(Worker& w, std::uint32_t now)
    {
        ReadOwnPlayer(w, now);
        const bool quiet = w.identityInstalled && now - w.identityTick >= LootSettings::kIdentityQuietMs;
        return LootSettings::ArmGateFor(quiet, w.worldSeen, ProcessAgeMs());
    }

    void LogArmGate(Worker& w, LootSettings::ArmGate gate)
    {
        if (gate == LootSettings::kArmNow || w.armDeferLogged == gate)
            return;
        w.armDeferLogged = gate;
        if (gate == LootSettings::kArmWaitWorld)
            Log("[Loot] arming deferred: a world was loaded in this game session - the patches are written only before the first world; restart the game to use the loot rows");
        else
            Log("[Loot] arming deferred: the game started more than 45 s ago, and it is not known yet that no world is loaded");
    }

    // The engine asks right before the first code write: the stop event (Unload) and the world gate
    // again (R2-2, R2-5). False = do not write now.
    bool MayWriteCode()
    {
        Worker& w = *g_state;
        if (WaitForSingleObject(w.stopEvent, 0) == WAIT_OBJECT_0)
            return false;
        const LootSettings::ArmGate gate = CurrentArmGate(w, Now());
        LogArmGate(w, gate);
        return gate == LootSettings::kArmNow;
    }

    void CheckConflict(Worker& w, std::uint32_t now)
    {
        if (w.engineConflict || (w.lastConflictCheck != 0 && now - w.lastConflictCheck < 5000))
            return;
        w.lastConflictCheck = now;
        const bool loaded = AlcLoaded();
        if (loaded && !w.conflict)
            Log("[Loot] conflict: AutolootCoop.dll is loaded - all rows off. Remove AutolootCoop (docs/loot-menu.md 6.2).");
        w.conflict = loaded;
    }

    void ArmIfDue(Worker& w, std::uint32_t now)
    {
        if (w.engine.armed || w.armFailed || w.conflict || (w.lastArmTry != 0 && now - w.lastArmTry < 250))
            return;
        w.lastArmTry = now;
        const LootSettings::ArmGate gate = CurrentArmGate(w, now);
        LogArmGate(w, gate);
        if (gate != LootSettings::kArmNow)
            return;
        const LootEngine::ArmResult result = LootEngine::Arm(w.config, w.engine);
        w.armFailed = result == LootEngine::kFailed;
        w.engineConflict = result == LootEngine::kConflict;
        w.conflict = w.engineConflict;
    }

    // ---- settings ----

    void ApplySettings(const Worker& w)
    {
        LootIdentity::g_groundRadius.store(w.values.groundRadius);
        LootIdentity::g_dropsRadius.store(w.values.dropsRadius);
        LootIdentity::g_corpseRadius.store(w.values.corpseRadius);
        LootIdentity::g_chestRadius.store(w.values.chestRadius);
        LootIdentity::g_corpseDelayMs.store(static_cast<std::uint32_t>(w.values.extraCorpseDelay * 1000.0f + 0.5f));
        g_debug.store(w.values.debug ? 1u : 0u);
    }

    void LogNotes(const LootSettings::ParseResult& result)
    {
        for (std::size_t i = 0; i < result.noteCount; ++i)
            Logf("[Loot] settings: %s", result.notes[i]);
    }

    void LoadSettingsInitial(Worker& w, const wchar_t* directory)
    {
        wchar_t path[MAX_PATH] = {};
        if (swprintf_s(path, L"%s\\loot_settings.json", directory) < 0)
            return;
        w.file.SetPath(path);
        if (!w.file.Exists())
        {
            const LootConfig::FileLock lock(path, kLockPatienceMs);
            if (!w.file.Exists())                // else the launcher has just made it
            {
                if (lock.Held() && w.file.Save(w.values))
                    Log("[Loot] settings: loot_settings.json created with defaults");
                else
                    Log("[Loot] settings: could not write loot_settings.json (defaults in use)");
                return;
            }
        }
        LootSettings::ParseResult result;
        if (!w.file.Load(w.values, result))
        {
            Log("[Loot] settings: loot_settings.json could not be read - defaults in use");
            return;
        }
        w.settingsMalformed = result.malformed;
        if (result.malformed)
            Log("[Loot] settings: loot_settings.json malformed - defaults in use until it is repaired");
        LogNotes(result);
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
        {
            if ((w.dirtyRows & (1u << r)) != 0)
                next.rows[r] = w.values.rows[r]; // the key press is newer; it is saved next
            else if (next.rows[r] != w.values.rows[r])
                Logf("[Loot] toggle %s -> %s (settings)", kRowNames[r], next.rows[r] ? "on" : "off");
        }
        w.values = next;
        ApplySettings(w);
    }

    void SaveIfDue(Worker& w, std::uint32_t now, bool force)
    {
        if (w.dirtyRows == 0 || (!force && now - w.dirtyTick < kSaveDelayMs))
            return;
        // The launcher writes this file, too: it reads, changes and writes under this lock, and so do we.
        const LootConfig::FileLock lock(w.file.Path(), force ? kLockPatienceMs : 5);
        if (!lock.Held())
        {
            if (!w.lockBusyLogged && (force || now - w.dirtyTick >= kSaveDelayMs + kLockPatienceMs))
            {
                w.lockBusyLogged = true;
                Log("[Loot] settings: loot_settings.json is in use by another program - the switches of the menu are not saved yet");
            }
            return; // again in the next round
        }
        w.lockBusyLogged = false;
        // Somebody else may have changed the file since: keep that, only our rows are ours.
        w.lastMtimeCheck = now - 1000;
        HotReload(w, now);
        // A malformed file is replaced only after a menu change; Save keeps a copy.
        if (w.file.Save(w.values))
        {
            w.settingsMalformed = false;
            w.dirtyRows = 0;
            w.saveFailedLogged = false;
            return;
        }
        w.dirtyTick = now; // retry later
        if (!w.saveFailedLogged)
            Log("[Loot] settings: loot_settings.json could not be written - trying again");
        w.saveFailedLogged = true;
    }

    // ---- menu ----

    // Plain aligned loads of fields the menu writes (x86 loads are atomic and ordered).
    LONG LoadShared(const volatile LONG* field)
    {
        const LONG value = *field;
        _ReadWriteBarrier();
        return value;
    }

    void ProcessToggles(Worker& w, std::uint32_t now)
    {
        EmbervaleLoot::MenuState& s = EmbervaleLoot::State();
        LONG requests[kRows], acked[kRows];
        for (int r = 0; r < kRows; ++r)
        {
            requests[r] = LoadShared(&s.toggleRequests[r]);
            // Acks of an earlier tick that are not published yet are the base (never twice).
            acked[r] = w.acksPending ? w.acks[r] : LoadShared(&s.ackedRequests[r]);
        }
        // A request that reaches a switched-off mod is acked without effect.
        const std::uint32_t editable = LootIdentity::g_active.load(std::memory_order_relaxed) ? LootSettings::EditableMask(w.reasons) : 0;
        const LootSettings::ToggleOutcome outcome = LootSettings::ApplyToggleRequests(w.values.EnabledMask(), editable, requests, acked);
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
            w.dirtyRows |= outcome.flipped;
            w.dirtyTick = now;
        }
        // Published by PublishMenu later in this tick, after the new enabled/available/effective
        // masks (F-ack-before-enabled).
        for (int r = 0; r < kRows; ++r)
            w.acks[r] = acked[r];
        w.acksPending = true;
    }

    // Masks first, acks after them, then one stateSeq bump (LootSettings::PublishState): the menu
    // reads the acks before the masks, so it never clears "pending" against an enabled mask from
    // before the toggle (F-ack-before-enabled).
    void PublishMenu(Worker& w)
    {
        LootSettings::PublishedState state;
        state.enabled = static_cast<LONG>(w.values.EnabledMask());
        state.available = static_cast<LONG>(w.available);
        state.effective = static_cast<LONG>(w.effective);
        state.reasons = w.reasons;
        state.mode = w.mode;
        state.playerKnown = w.playerKnown ? 1 : 0;
        state.skippedSources = static_cast<LONG>(w.engine.skippedSources);
        LootSettings::PublishState(EmbervaleLoot::State(), state, w.acksPending ? w.acks : nullptr);
        w.acksPending = false;
    }

    // ---- mode and rows ----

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
    void NoteModeChange(Worker& w, std::uint32_t now, const ModeDecision& d, const ModeInputs& in, const OwnPlayer& own)
    {
        char serverAge[16], clientAge[16], sample[48], note[96] = {};
        FormatAge(now, g_lastServerTick.load(std::memory_order_relaxed), serverAge, sizeof(serverAge));
        FormatAge(now, g_lastClientTick.load(std::memory_order_relaxed), clientAge, sizeof(clientAge));
        if (own.known)
            std::snprintf(sample, sizeof(sample), "id=%u age=%ums", own.sample.id, own.ageMs);
        else
            std::snprintf(sample, sizeof(sample), "none (site %s)", w.identityInstalled ? "ok" : "off");
        if (d.mode == EmbervaleLoot::kModeClient)
            std::snprintf(note, sizeof(note), " | this game only plays here: looting runs on the server, the rows have no effect");
        else if (d.unidentified)
            std::snprintf(note, sizeof(note), " | rows paused: %s",
                d.who.ringOverflow ? "too many players" : d.who.worldConflict ? "server worlds keep changing"
                : !own.Fresh() ? "no current sample of our own player" : d.who.refusedSwitch ? "another player (switch refused)"
                : "our player is not proven to be the one seen");
        char distance[16] = "-";
        if (d.who.matchDistance >= 0.0)
            std::snprintf(distance, sizeof(distance), "%.1fm", d.who.matchDistance);
        std::snprintf(w.modeLogText, sizeof(w.modeLogText),
            "[Loot] mode %s (was %s) | server_calls=%u age=%s client_calls=%u age=%s client_only=%ums | world=%u players=%d player=%u "
            "proof=%s d=%s | sample %s | ui=%u%s",
            ModeName(d.mode), ModeName(w.loggedMode), in.serverCalls, serverAge, in.clientCalls, clientAge, w.machine.ClientOnlyMs(),
            in.local.world, d.who.playersSeen, d.localId, ProofName(d.who.proof), distance, sample,
            LootIdentity::g_uiOpen.load(std::memory_order_relaxed), note);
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

    void UpdateMode(Worker& w, std::uint32_t now, const OwnPlayer& own)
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
        in.local.id = own.sample.id;
        in.local.pos = own.known ? own.sample.pos : nullptr;
        in.local.fresh = own.Fresh();

        ModeMachine next = w.machine;
        const ModeDecision d = next.Step(in, g_ring);
        if (g_worldGeneration.load(std::memory_order_seq_cst) != in.local.world)
        {
            // A new world began during this step: nothing of it counts, the next step repeats it.
            LootIdentity::g_localIdentity.store(0, std::memory_order_relaxed);
            return;
        }
        w.machine = next;
        LootIdentity::g_localIdentity.store(LootIdentity::PackIdentity(in.local.world, d.localId), std::memory_order_relaxed);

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
            NoteModeChange(w, now, d, in, own);
        }
        FlushModeLog(w, now, false);
    }

    void UpdateRows(Worker& w)
    {
        const bool active = LootIdentity::g_active.load(std::memory_order_relaxed);
        LootSettings::RowInputs in;
        in.armed = w.engine.armed;
        in.needsRestart = w.worldSeen; // arming waits for a game restart (CurrentArmGate)
        in.conflict = w.conflict;
        in.dedicatedServer = g_isServer;
        in.inactive = !active;
        in.armFailed = w.armFailed || w.engine.entryFaults != 0;
        in.client = w.client;
        in.localUnidentified = w.localUnidentified || w.identityFailed;
        in.waiting = w.waiting;
        in.listPaused = w.listPaused;
        in.looseOk = w.engine.loose;
        in.inputOk = g_inputOff.load(std::memory_order_relaxed) == 0;
        in.passOk = w.engine.pass;
        in.lockOk = w.engine.lock;
        in.bodyOk = w.engine.body;
        in.rollOk = w.engine.roll;
        in.plantsAllowed = LootInteract::kPlantsAllowed;
        in.chestsAllowed = LootInteract::kChestsAllowed;
        const LootSettings::RowState rows = LootSettings::ComputeRows(in);
        w.available = rows.available;
        w.reasons = rows.reasons;
        w.effective = active ? (w.values.EnabledMask() & w.available) : 0;
        LootIdentity::g_effective.store(w.effective, std::memory_order_relaxed);
    }

    void UpdateOptions(Worker& w)
    {
        const LootFilter::ItemFilter* filter = LootUi::CurrentFilter();
        w.listPaused = LootFilter::Check(filter, false, 0) == LootFilter::kListPaused;
        w.options.filterGamePickup = w.values.filterGamePickup;
        w.options.protectPartialStacks = w.values.protectPartialStacks;
        w.options.shelfRays = w.values.shelfRays;
        w.options.fastSecondPhase = w.values.fastSecondPhase;
        // Only row 1 extends ground items far enough to need no hint (docs/loot-menu.md 2.1.5). With
        // row 1 off, or with an item on the list, it is the way to gather things by hand: it stays.
        w.options.hideHoldEPrompt = w.values.hidePrompt && (w.effective & kRowGroundBit) != 0 &&
            LootFilter::Check(filter, false, 0) == LootFilter::kAllow;
        LootEngine::SetOptions(w.options);
    }

    // ---- what the player reads in the launcher ----

    void ReportToLoader(Worker& w)
    {
        static const char* names[kRows] = { "Gegenstände am Boden", "eigene Abbau-Beute", "Leichen", "Truhen und Behälter" };
        int32_t status = ESL_STATUS_ACTIVE;
        char text[sizeof(w.loaderText)] = "Sammelt automatisch ein.";
        const auto set = [&](int32_t value, const char* message) {
            status = value;
            std::snprintf(text, sizeof(text), "%s", message);
        };
        const std::uint32_t broken = ~LootSettings::EditableMask(w.reasons) & ((1u << kRows) - 1u);
        if (w.conflict)
            set(ESL_STATUS_CONFLICT, "Ein anderer Mod sammelt schon automatisch ein, zum Beispiel AutolootCoop. Bitte nur einen davon benutzen.");
        else if (w.engine.entryFaults != 0)
            set(ESL_STATUS_FAILED, "Es ist ein Fehler aufgetreten. Das automatische Einsammeln ist aus, bis das Spiel neu startet.");
        else if (w.armFailed || w.identityFailed)
            set(ESL_STATUS_UNSUPPORTED, "Diese Version des Spiels wird noch nicht unterstützt. Das automatische Einsammeln ist aus.");
        else if (!w.engine.armed && w.worldSeen)
            set(ESL_STATUS_WAITING, "Bitte das Spiel neu starten, dann kann das Einsammeln beginnen.");
        else if (!w.engine.armed)
            set(ESL_STATUS_STARTING, "Wird vorbereitet.");
        else if (w.client)
            set(ESL_STATUS_INACTIVE_ON_SERVER, "Auf diesem Server kann nur der Server automatisch sammeln.");
        else if (w.listPaused)
            set(ESL_STATUS_LIMITED, "Die Ausschlussliste ist beschädigt. Das automatische Einsammeln macht so lange Pause.");
        else if (broken != 0)
        {
            status = ESL_STATUS_LIMITED;
            int n = std::snprintf(text, sizeof(text), "%s", "Zurzeit nicht möglich:");
            for (int r = 0; r < kRows; ++r)
                if ((broken & (1u << r)) != 0)
                    n += std::snprintf(text + n, sizeof(text) - static_cast<std::size_t>(n), "%s %s", n > 23 ? "," : "", names[r]);
            const bool listHolds = g_looseInstalled.load(std::memory_order_relaxed) != 0 && g_inputOff.load(std::memory_order_relaxed) == 0;
            std::snprintf(text + n, sizeof(text) - static_cast<std::size_t>(n), "%s",
                listHolds ? "." : ". Das Spiel selbst hebt auch Ausgeschlossenes auf.");
        }
        else if (w.engine.overlapSeen)
            set(ESL_STATUS_LIMITED, "Lose Gegenstände werden bis zum nächsten Spielstart nur aus der Nähe eingesammelt.");
        else if (w.values.EnabledMask() == 0)
            set(ESL_STATUS_WAITING, "Alle Schalter sind aus.");
        else if (w.localUnidentified)
            set(ESL_STATUS_WAITING, "Deine Spielfigur ist noch nicht erkannt.");
        else if (w.waiting)
            set(ESL_STATUS_WAITING, "Wartet auf eine Spielwelt.");
        if (status == w.loaderStatus && std::strcmp(text, w.loaderText) == 0)
            return;
        w.loaderStatus = status;
        std::memcpy(w.loaderText, text, sizeof(text));
        EslShim::SetStatus(status, text);
    }

    // ---- log ----

    void FormatStatus(Worker& w, char* out, std::size_t size)
    {
        int n = std::snprintf(out, size, "[Loot] status | build=%s exe=%llu | mode=%s%s |", w.buildId, w.exeSize, ModeName(w.mode),
            LootIdentity::g_active.load(std::memory_order_relaxed) ? "" : " (deactivated)");
        for (int r = 0; r < kRows && n > 0 && static_cast<std::size_t>(n) < size; ++r)
        {
            const LONG reason = EmbervaleLoot::RowReason(w.reasons, r);
            n += std::snprintf(out + n, size - static_cast<std::size_t>(n), " %s=%s(%s)", kRowNames[r], w.values.rows[r] ? "on" : "off",
                ReasonTag(reason));
        }
        char g[16], d[16], c[16], ch[16];
        std::snprintf(g, sizeof(g), "%.1f", w.values.groundRadius);
        std::snprintf(d, sizeof(d), "%.1f", w.values.dropsRadius);
        std::snprintf(c, sizeof(c), "%.1f", w.values.corpseRadius);
        std::snprintf(ch, sizeof(ch), "%.1f", w.values.chestRadius);
        if (n > 0 && static_cast<std::size_t>(n) < size)
            std::snprintf(out + n, size - static_cast<std::size_t>(n), " | sites=%d/%d helpers=%d/%d identity=%s | hide_prompt=%d | radii=%s/%s/%s/%s delay=%.1f",
                w.engine.sitesFound, w.engine.sitesNeeded, w.engine.helpersFound, w.engine.helpersNeeded, w.identityInstalled ? "ok" : "off",
                w.options.hideHoldEPrompt ? 1 : 0, g, d, c, ch, w.values.extraCorpseDelay);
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

    // What only the client knows; the engine writes its own lines.
    void DebugLines(Worker& w, std::uint32_t now, const OwnPlayer& own)
    {
        if (!w.values.debug || now - w.lastDebugTick < 15000)
            return;
        w.lastDebugTick = now;
        const Counters& c = g_counters;
        std::int64_t magnetPos[3];
        for (int k = 0; k < 3; ++k)
            magnetPos[k] = c.lastPos[k].load();
        const bool havePos = c.lastPosTick.load() != 0 && own.Fresh();
        const double d = havePos ? FixedDistance(magnetPos, own.sample.pos) : -1.0;
        Logf("[Loot] debug world | server_calls=%u client_calls=%u client_only=%ums | world=%u players=%d | sample id=%u | localPos d=%.1fm "
             "scale_ok=%d | pos_proven=%d id_proven=%d",
            w.engine.serverCalls, w.engine.predictionCalls, w.machine.ClientOnlyMs(), w.world, w.playersSeen, own.sample.id, d,
            havePos && d >= 0.0 && d < 3.0 ? 1 : 0, w.machine.History().posProven ? 1 : 0, w.machine.History().idProven ? 1 : 0);
    }

    void NoteSeen(std::uint32_t, const LootEngine::SeenItem& item) { LootUi::NoteSeen(item); }

    void StopUi(Worker& w)
    {
        if (w.uiRunning)
            LootUi::Stop();
        w.uiRunning = false;
    }

    // The first Activate, and every one after a Deactivate.
    void StartUi(Worker& w)
    {
        wchar_t own[MAX_PATH] = {}, game[MAX_PATH] = {}, legacy[MAX_PATH] = {};
        ModuleDirectory(own, MAX_PATH);
        if (GetModuleFileNameW(nullptr, game, MAX_PATH) != 0)
            if (wchar_t* slash = wcsrchr(game, L'\\'))
                *slash = 0;
        LootUi::StartParams params;
        params.log = &Log;
        params.configDir = own;
        params.dataDir = own;
        params.gameDir = game;
        if (const EslHost* host = EslShim::Host())
        {
            params.configDir = host->config_dir;
            params.dataDir = host->data_dir;
            params.gameDir = host->install_dir;
            params.legacyConfigFile = host->legacy_config_file;
        }
        else if (g_context != nullptr && !g_context->shroudtopia.config_file.empty() &&
            MultiByteToWideChar(CP_ACP, 0, g_context->shroudtopia.config_file.c_str(), -1, legacy, MAX_PATH) != 0)
            params.legacyConfigFile = legacy;
        if (!LootUi::Start(params))
            Log("[Loot] the menu is off");
        LootIdentity::g_filter.store(&LootUi::CurrentFilter);
        w.uiRunning = true;
    }

    DWORD WINAPI WorkerMain(LPVOID parameter)
    {
        Worker& w = *g_state;
        w.stopEvent = static_cast<HANDLE>(parameter);
        ReadBuildInfo(w);
        wchar_t folder[MAX_PATH] = {};
        ModuleDirectory(folder, MAX_PATH);
        LoadSettingsInitial(w, EslShim::Host() != nullptr ? EslShim::Host()->config_dir : folder);
        ApplySettings(w);
        LootIdentity::g_localIdentity.store(0);
        w.machine.Restart();
        w.config.side = LootEngine::kClient;
        w.config.policy = &LootIdentity::ClientPolicy;
        w.config.log = &LogEngine;
        w.config.seen = &NoteSeen;
        w.config.mayWriteCode = &MayWriteCode;
        while (WaitForSingleObject(w.stopEvent, 50) == WAIT_TIMEOUT)
        {
            const std::uint32_t now = Now();
            if (!g_isServer)
            {
                CheckConflict(w, now);
                if (!w.conflict)
                    InstallIdentity(w, now);
                ArmIfDue(w, now);
            }
            const OwnPlayer own = ReadOwnPlayer(w, now);
            w.playerKnown = own.known && own.ageMs < kPlayerKnownMs;
            // Switched off, the mod has no menu and leaves the window alone.
            const bool active = LootIdentity::g_active.load(std::memory_order_relaxed);
            if (active && !w.uiRunning)
                StartUi(w);
            if (active)
                LootUi::Tick(now);
            LootIdentity::g_uiOpen.store(LoadShared(&EmbervaleLoot::State().gameUiOpen) != 0 ? 1u : 0u, std::memory_order_relaxed);
            HotReload(w, now);
            LootEngine::SetPassThrough(!LootIdentity::g_active.load(std::memory_order_relaxed) || w.conflict);
            LootEngine::Pump(now);
            LootEngine::GetStatus(w.engine);
            if (w.engine.armed)
                UpdateMode(w, now, own);
            UpdateRows(w);
            ProcessToggles(w, now);
            UpdateRows(w);
            UpdateOptions(w);
            SaveIfDue(w, now, false);
            PublishMenu(w);
            ReportToLoader(w);
            if (w.engine.armed || w.armFailed || w.conflict || g_isServer)
                StatusLine(w, now);
            DebugLines(w, now, own);
            if (!active)
                StopUi(w);                       // last: it may wait for a file or the names thread
        }
        // Stop: the hooks do only the game's own work, and the prompt byte goes back to vanilla.
        LootEngine::SetPassThrough(true);
        LootIdentity::g_effective.store(0);
        LootIdentity::g_localIdentity.store(0);
        const std::uint32_t now = Now();
        FlushModeLog(w, now, true);
        LootEngine::Pump(now);
        SaveIfDue(w, now, true);
        StopUi(w);
        w.effective = 0;
        PublishMenu(w);
        return 0;
    }

    // Frees what only a stopped worker may lose: its handles.
    void ReleaseStoppedWorker()
    {
        CloseHandle(g_worker);
        CloseHandle(g_stopEvent);
        g_worker = nullptr;
        g_stopEvent = nullptr;
        g_workerLeaked = false;
    }

    void StartWorker()
    {
        if (!g_pinned || g_passive)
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
        LootEngine::SetPassThrough(true);
        if (g_worker == nullptr || g_workerLeaked)
            return;
        SetEvent(g_stopEvent);
        // The worker's ticks are bounded (the plan scan is the longest, ~0.5 s); 5 s means it is
        // starved or stuck. Then nothing it uses is freed: the thread and event handles and
        // g_state stay (R2-5). The module is pinned in Load, so its code stays too.
        if (WaitForSingleObject(g_worker, 5000) != WAIT_OBJECT_0)
        {
            g_workerLeaked = true;
            Log("[Loot] worker did not stop within 5 s - left to finish; its memory stays");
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
            loaded = true;
            if (g_worker != nullptr || g_passive)
                return; // Load twice
            if (OtherCopyLoaded() || !EslClaimMod(L"loot_mod"))
            {
                g_passive = true;
                Log("[Loot] another copy of loot_mod.dll already runs in this game - this one does nothing");
                EslShim::MarkDuplicate();
                return;
            }
            if (g_isServer)
                Log("[Loot] this build is for the game client only - all rows off");
            if (!PinModule())
            {
                Log("[Loot] could not pin loot_mod.dll - not started (all rows off)");
                return;
            }
            StartWorker();
        }

        void Unload(ModContext*) override
        {
            LootIdentity::g_active.store(false);
            LootUi::SetActive(false);
            StopWorker();
            loaded = false;
            Log("[Loot] unloaded (patches stay installed as pass-through)");
        }

        void Activate(ModContext*) override
        {
            active = true;
            if (g_passive)
                return;
            LootUi::SetActive(true);
            LootIdentity::g_active.store(true);
            // Flags only: arming happened once (or waits for the main menu); nothing is re-written.
            if (loaded)
                StartWorker(); // no-op while the worker runs; restarts after a leaked worker exited
            Log("[Loot] activated");
        }

        void Deactivate(ModContext*) override
        {
            active = false;
            LootIdentity::g_active.store(false);
            LootUi::SetActive(false);         // the worker also gives the window back,
            LootEngine::SetPassThrough(true); // and the prompt byte, within 50 ms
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

    Mod* MakeMod()
    {
        static LootMod mod;
        return &mod;
    }

    // The Vulkan loader of the game finds the layer of our menu through this list of folders
    // (loot_layer.json next to the DLL). It reads the list when the game starts Vulkan, so it must
    // be set before any thread of ours runs. Entries of others stay.
    void AddLayerFolder(HMODULE self)
    {
        static const wchar_t name[] = L"VK_ADD_IMPLICIT_LAYER_PATH";
        wchar_t folder[MAX_PATH] = {};
        const DWORD length = GetModuleFileNameW(self, folder, MAX_PATH);
        wchar_t* const slash = length != 0 && length < MAX_PATH ? wcsrchr(folder, L'\\') : nullptr;
        if (slash == nullptr)
            return;
        *slash = 0;
        const std::size_t folderLength = static_cast<std::size_t>(slash - folder);
        const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0); // with the terminator; 0 = not set
        auto* list = static_cast<wchar_t*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (needed + folderLength + 2) * sizeof(wchar_t)));
        if (list == nullptr)
            return;
        std::size_t used = needed != 0 ? GetEnvironmentVariableW(name, list, needed) : 0;
        bool add = needed == 0 || used < needed; // else it changed meanwhile: leave it alone
        for (const wchar_t* entry = list; add && *entry != 0;)
        {
            const std::size_t n = wcscspn(entry, L";");
            add = n != folderLength || _wcsnicmp(entry, folder, n) != 0;
            entry += entry[n] == 0 ? n : n + 1;
        }
        if (add)
        {
            if (used != 0 && list[used - 1] != L';')
                list[used++] = L';';
            wmemcpy(list + used, folder, folderLength + 1);
            SetEnvironmentVariableW(name, list);
        }
        HeapFree(GetProcessHeap(), 0, list);
    }
}

extern "C" __declspec(dllexport) Mod* CreateModInstance()
{
    return new LootMod();
}

extern "C" __declspec(dllexport) int32_t EslModOpen(const EslHost* host, EslMod* out)
{
    return EslShim::Open(host, out, ESL_SIDE_CLIENT, &MakeMod, 500);
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
        AddLayerFolder(module);
    return TRUE;
}
