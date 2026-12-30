// loot_server.dll: the server part of Enshrouded Loot Magnet (CONTRACTS.md 8, 11). It runs the same
// engine as the client, with the rules of loot_server_settings.json instead of a menu: for everybody,
// or for single players. Everything here runs on the loader's host thread; the hooks run on game
// threads and use only ServerPolicy.

#include "sdk/esl_sdk.h"

#include "loot/loot_engine.h"
#include "loot/loot_plan.h"
#include "server/known_code.h"
#include "server/seen_players.h"
#include "server/settings_file.h"
#include "server/server_policy.h"

#include <algorithm>
#include <exception>
#include <memory>

using namespace LootServer;

namespace
{
    constexpr const wchar_t* kModId = L"loot_mod_server";
    constexpr const wchar_t* kServerExe = L"enshrouded_server.exe";
    constexpr std::uint32_t kTickMs = 50;           // what LootEngine::Pump wants
    constexpr std::uint32_t kFilesMs = 1000;
    constexpr std::uint32_t kResolveRetryMs = 2000; // right after the start the image may still be unpacking
    constexpr int kResolveTries = 4;
    constexpr std::uint32_t kArmRetryMs = 250;
    constexpr const char* kFaultText = "Es ist ein Fehler aufgetreten. Das automatische Sammeln ist aus, bis der Server neu startet.";

    enum class Stage
    {
        kResolving,
        kReady,        // every place was found, nothing is written yet; only now it may be
        kArmed,
        kUnsupported,  // final, like the two below
        kConflict,
        kFaulted,
    };

    struct ServerMod
    {
        const EslHost* host = nullptr;
        std::unique_ptr<SettingsFile> settings;
        std::unique_ptr<SeenPlayers> seen;
        LootEngine::Config config;
        LootEngine::Status engine;
        Stage stage = Stage::kResolving;
        int resolveTries = 0;
        std::uint32_t nextFiles = 0, nextTry = 0;
        bool firstCallLogged = false, otherRoleLogged = false;
        int32_t status = -1;
        std::string statusText;
    };
    ServerMod g_mod;

    void Log(int32_t level, const std::string& line) { g_mod.host->log(g_mod.host->ctx, level, line.c_str()); }
    void LogEngine(const char* line) { Log(ESL_LOG_INFO, line); }
    bool MayWriteCode() { return g_mod.stage == Stage::kReady; }

    bool IsDue(std::uint32_t now, std::uint32_t& next, std::uint32_t period)
    {
        if (static_cast<std::int32_t>(now - next) < 0)
            return false;
        next = now + period;
        return true;
    }

    bool IsServerExe()
    {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
        return _wcsicmp(path.substr(path.find_last_of(L'\\') + 1).c_str(), kServerExe) == 0;
    }

    void Arm(ServerMod& mod)
    {
        switch (LootEngine::Arm(mod.config, mod.engine))
        {
        case LootEngine::kArmed: mod.stage = Stage::kArmed; break;
        case LootEngine::kConflict: mod.stage = Stage::kConflict; break;
        case LootEngine::kFailed: mod.stage = Stage::kUnsupported; break;
        case LootEngine::kRetryLater: break;
        }
    }

    void PollFiles(ServerMod& mod, std::uint32_t now)
    {
        std::vector<std::string> lines;
        mod.settings->Poll(now, lines);
        const ServerRules* rules = mod.settings->Rules();
        if (rules != nullptr && rules->eventsPerTick != mod.config.eventsPerTick)
        {
            mod.config.eventsPerTick = rules->eventsPerTick;
            if (mod.stage == Stage::kArmed)
                Arm(mod); // already armed: only takes the new number
        }
        if (mod.stage == Stage::kArmed)
            mod.seen->Update(now, UtcNow(), lines);
        for (const std::string& line : lines)
            Log(ESL_LOG_INFO, line);
        if (mod.stage != Stage::kConflict && GetModuleHandleW(L"AutolootCoop.dll") != nullptr)
        {
            mod.stage = Stage::kConflict;
            Log(ESL_LOG_WARN, "conflict: AutolootCoop.dll is loaded, everything is off");
        }
    }

    bool ObserveOnly(const ServerMod& mod) { return mod.settings->Rules() != nullptr && mod.settings->Rules()->observeOnly; }

    // Without a valid file nobody knows whether the administrator wants to observe only.
    bool MayArm(const ServerMod& mod)
    {
        return mod.settings->Rules() != nullptr && !ObserveOnly(mod);
    }

    // Everything or nothing: a server build that fits only in part is an unknown one, so there may be no
    // message about a part that is off either. The client has the same places, so it is told apart by a
    // system that only the client has. And the counts say nothing about what the functions do, so their
    // code has to be the known one.
    void Resolve(ServerMod& mod)
    {
        const bool ok = LootEngine::Resolve(mod.config, mod.engine);
        if (!ok && ++mod.resolveTries < kResolveTries)
            return;
        const LootEngine::Status& engine = mod.engine;
        const bool complete = ok && engine.sitesFound == engine.sitesNeeded && engine.helpersFound == engine.helpersNeeded && engine.message[0] == 0;
        const MinimapImage::ImageView image = MinimapImage::CurrentProcessImage();
        const bool client = ok && LootPlan::FindNamedSystemDescriptorRva(image, "client_player_focus") != 0;
        const char* changed = nullptr;
        if (complete && !client)
        {
            LootPlan::Plan plan;
            LootPlan::ResolvePlan(image, plan);
            changed = FirstUnknownCode(image, plan);
        }
        Log(ESL_LOG_INFO, "found " + std::to_string(engine.sitesFound) + " of " + std::to_string(engine.sitesNeeded) + " sites and " +
            std::to_string(engine.helpersFound) + " of " + std::to_string(engine.helpersNeeded) + " helpers");
        if (complete && !client && changed == nullptr)
        {
            mod.stage = Stage::kReady;
            return;
        }
        Log(ESL_LOG_WARN, "this build is not supported, nothing is changed: " +
            (client ? "this is not a dedicated server"
             : changed != nullptr ? std::string("the code of ") + changed + " is not the known one"
             : engine.message[0] != 0 ? engine.message : "not every place was found"));
        // Only the engine knows whether another mod is the reason. MayWriteCode still says no.
        if (!ok && !ObserveOnly(mod))
            Arm(mod);
        if (mod.stage != Stage::kConflict)
            mod.stage = Stage::kUnsupported;
    }

    void NoteCalls(ServerMod& mod)
    {
        const LootEngine::Status& engine = mod.engine;
        if (engine.serverCalls != 0 && !mod.firstCallLogged)
        {
            mod.firstCallLogged = true;
            Log(ESL_LOG_INFO, "the first magnet call of the server world was seen");
        }
        if ((engine.predictionCalls != 0 || engine.unknownRoleCalls != 0) && !mod.otherRoleLogged)
        {
            mod.otherRoleLogged = true;
            Log(ESL_LOG_WARN, "magnet calls with another role than the server's: they are left alone");
        }
    }

    bool Collects(const PlayerRules& rules) { return rules.on && rules.rows != 0; }

    std::string ForWhom(const ServerRules& rules)
    {
        if (!Collects(rules.everyone))
        {
            const auto on = std::count_if(rules.players.begin(), rules.players.end(), Collects);
            return "Sammelt für " + std::to_string(on) + (on == 1 ? " eingetragenen Spieler." : " eingetragene Spieler.");
        }
        const std::size_t own = rules.players.size();
        return own == 0 ? "Sammelt für alle Spieler."
                        : "Sammelt für alle Spieler, " + std::to_string(own) + (own == 1 ? " hat" : " haben") + " eigene Einstellungen.";
    }

    // What the administrator reads in the launcher and in the console.
    void Report(ServerMod& mod)
    {
        const LootEngine::Status& engine = mod.engine;
        const ServerRules* rules = mod.settings->Rules();
        int32_t status = ESL_STATUS_WAITING;
        std::string text;
        if (mod.stage == Stage::kConflict)
            status = ESL_STATUS_CONFLICT, text = "Eine andere Mod sammelt schon automatisch ein, zum Beispiel AutolootCoop. Bitte nur eine davon benutzen.";
        else if (mod.stage == Stage::kFaulted)
            status = ESL_STATUS_FAILED, text = kFaultText;
        else if (mod.stage == Stage::kUnsupported)
            status = ESL_STATUS_UNSUPPORTED, text = "Diese Version des Servers wird noch nicht unterstützt. Das automatische Sammeln ist aus.";
        else if (mod.stage == Stage::kResolving)
            status = ESL_STATUS_STARTING, text = "Wird vorbereitet.";
        else if (mod.settings->State() == SettingsState::kDamaged || mod.settings->State() == SettingsState::kUnread)
            status = ESL_STATUS_LIMITED, text = rules != nullptr
                ? "Die Datei mit den Spielern ist nicht lesbar. Es gilt die letzte gültige Auswahl."
                : "Die Datei mit den Spielern ist nicht lesbar. Bis sie stimmt, wird für niemanden gesammelt.";
        else if (ObserveOnly(mod))
            text = "Nur prüfen: Die Mod passt zu diesem Server. Sie ändert und sammelt nichts.";
        else if (mod.stage != Stage::kArmed)
            status = ESL_STATUS_STARTING, text = "Wird vorbereitet.";
        else if (rules == nullptr || !rules->enabled)
            text = "Ausgeschaltet. Es wird für niemanden gesammelt.";
        else if (!rules->everyone.on && rules->PlayersOn() == 0)
            text = "Es ist noch kein Spieler eingeschaltet.";
        else if (!Collects(rules->everyone) && std::none_of(rules->players.begin(), rules->players.end(), Collects))
            text = "Eingeschaltet, aber es ist nichts zum Sammeln gewählt.";
        else if (PolicyFaults() >= kMaxPolicyFaults)
            status = ESL_STATUS_LIMITED, text = "Die Spieler auf dem Server sind nicht zu erkennen. Bis zum Neustart wird für niemanden gesammelt.";
        else if (!engine.pass || !engine.body || !engine.lock || !engine.roll || !engine.rights)
            status = ESL_STATUS_LIMITED, text = "Leichen, Truhen oder Pflanzen können zurzeit nicht gesammelt werden.";
        else if (engine.overlapSeen || !engine.loose)
            status = ESL_STATUS_LIMITED, text = "Lose Gegenstände werden bis zum Neustart des Servers nur aus der Nähe eingesammelt.";
        else
            status = ESL_STATUS_ACTIVE, text = ForWhom(*rules);
        if (status == mod.status && text == mod.statusText)
            return;
        mod.status = status;
        mod.statusText = text;
        mod.host->set_status(mod.host->ctx, status, text.c_str());
    }

    void TickOnce(ServerMod& mod)
    {
        const std::uint32_t now = GetTickCount();
        if (IsDue(now, mod.nextFiles, kFilesMs))
            PollFiles(mod, now);
        if (mod.stage == Stage::kResolving && IsDue(now, mod.nextTry, kResolveRetryMs))
            Resolve(mod);
        else if (mod.stage == Stage::kReady && MayArm(mod) && IsDue(now, mod.nextTry, kArmRetryMs))
            Arm(mod);
        LootEngine::GetStatus(mod.engine);
        if (mod.engine.entryFaults != 0)
            mod.stage = Stage::kFaulted;
        LootEngine::SetPassThrough(mod.stage != Stage::kArmed || ObserveOnly(mod));
        LootEngine::Pump(now);
        NoteCalls(mod);
        Report(mod);
    }

    void PassOnly()
    {
        LootEngine::SetPassThrough(true);
        PublishRules(nullptr);
    }

    void ESL_CALL Tick(void*)
    {
        try
        {
            TickOnce(g_mod);
        }
        catch (const std::exception&) // out of memory: no C++ exception may reach the loader
        {
            PassOnly();
            g_mod.stage = Stage::kFaulted;
            g_mod.host->set_status(g_mod.host->ctx, ESL_STATUS_FAILED, kFaultText);
        }
    }

    void StartOnce(ServerMod& mod)
    {
        mod.settings = std::make_unique<SettingsFile>(std::wstring(mod.host->config_dir) + L"\\loot_server_settings.json");
        mod.seen = std::make_unique<SeenPlayers>(std::wstring(mod.host->data_dir) + L"\\seen_players.json");
        mod.config.side = LootEngine::kServer;
        mod.config.policy = &ServerPolicy;
        mod.config.log = &LogEngine;
        mod.config.mayWriteCode = &MayWriteCode;
        mod.config.maxPlayers = 16;
        mod.config.eventsPerTick = 1;
        mod.nextFiles = mod.nextTry = GetTickCount();
        LootEngine::SetOptions(LootEngine::Options{});
        Report(mod);
    }

    int32_t ESL_CALL Start(void*)
    {
        if (!EslClaimMod(kModId))
            return ESL_E_DUPLICATE;
        try
        {
            StartOnce(g_mod);
            return ESL_OK;
        }
        catch (const std::exception&)
        {
            return ESL_E_FAILED;
        }
    }

    void ESL_CALL Stop(void*) { PassOnly(); }
}

extern "C" __declspec(dllexport) int32_t ESL_CALL EslModOpen(const EslHost* host, EslMod* out)
{
    if (host == nullptr || out == nullptr || host->abi_major != ESL_ABI_MAJOR || !ESL_HAS_FIELD(host, EslHost, set_status) ||
        !ESL_HAS_FIELD(out, EslMod, stop))
        return ESL_E_ABI;
    if (host->side != ESL_SIDE_SERVER || !IsServerExe())
        return ESL_E_SIDE;
    g_mod.host = host;
    out->struct_size = sizeof(EslMod);
    out->tick_ms = kTickMs;
    out->self = &g_mod;
    out->start = &Start;
    out->tick = &Tick;
    out->stop = &Stop;
    return ESL_OK;
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(module);
    return TRUE;
}
