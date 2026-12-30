// The finished loot_server.dll against a copy of a game file, one process per case:
//   enshrouded_server.exe <case> <loot_server.dll> <exe copy> <folder for files>
//
// The exe copy is only read. Its sections are laid out in memory at the address they were linked for,
// and this process then says that this is its main program. So the DLL finds, checks and patches the
// real machine code. None of that code is ever run: no thread of a game exists here.
// The test itself is built as enshrouded_server.exe, the only program in which the DLL does anything.

#include "test_common.h"

#include "loot/loot_plan.h"
#include "sdk/esl_sdk.h"
#include "server/known_code.h"

#include <winternl.h>

#include <algorithm>
#include <cstring>

namespace
{
    std::wstring g_folder;
    int g_status = -1;
    std::string g_statusText;
    std::vector<int> g_statusHistory;

    void ESL_CALL HostLog(void*, int32_t, const char* text) { TakeLog(std::string(text)); }
    void ESL_CALL HostStatus(void*, int32_t status, const char* text)
    {
        CHECK(status != g_status || text != g_statusText, "a status is only reported when it changed: %s", text);
        g_status = status;
        g_statusText = text;
        g_statusHistory.push_back(status);
        TakeLog("status " + std::to_string(status) + ": " + text);
    }

    // ---- the image ----

    struct Image
    {
        std::uint8_t* base = nullptr;
        std::size_t size = 0;
        std::vector<std::uint8_t> original;

        const IMAGE_NT_HEADERS64& Headers() const
        {
            return *reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        }
        MinimapImage::ImageView View() const { return { base, size, reinterpret_cast<std::uint64_t>(base) }; }
        void Remember() { original.assign(base, base + size); }

        struct Range
        {
            std::uint64_t rva;
            std::size_t length;
        };
        // Changed bytes, with gaps of up to 3 equal bytes joined.
        std::vector<Range> Changes() const
        {
            std::vector<Range> out;
            for (std::size_t i = 0; i < size; ++i)
            {
                if (base[i] == original[i])
                    continue;
                if (!out.empty() && i - (out.back().rva + out.back().length) <= 3)
                    out.back().length = i + 1 - out.back().rva;
                else
                    out.push_back({ i, 1 });
            }
            return out;
        }
    };
    Image g_image;

    bool MapExe(const std::wstring& path)
    {
        const std::string file = ReadAll(path);
        if (file.size() < 0x1000)
            return false;
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(file.data());
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(bytes + reinterpret_cast<const IMAGE_DOS_HEADER*>(bytes)->e_lfanew);
        Image& image = g_image;
        image.size = nt->OptionalHeader.SizeOfImage;
        // At the address it was linked for, nothing has to be relocated.
        image.base = static_cast<std::uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(nt->OptionalHeader.ImageBase), image.size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (image.base == nullptr)
            return false;
        std::memcpy(image.base, bytes, nt->OptionalHeader.SizeOfHeaders);
        const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
        for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i)
            std::memcpy(image.base + section[i].VirtualAddress, bytes + section[i].PointerToRawData, (std::min)(section[i].SizeOfRawData, section[i].Misc.VirtualSize));
        DWORD old = 0;
        for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i)
            if ((section[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0)
                VirtualProtect(image.base + section[i].VirtualAddress, section[i].Misc.VirtualSize, PAGE_EXECUTE_READ, &old);
        const IMAGE_DATA_DIRECTORY& functions = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
        return RtlAddFunctionTable(reinterpret_cast<PRUNTIME_FUNCTION>(image.base + functions.VirtualAddress), functions.Size / sizeof(RUNTIME_FUNCTION),
            reinterpret_cast<DWORD64>(image.base)) != FALSE;
    }

    // The changed copy.
    void Poke(std::uint64_t rva, const void* bytes, std::size_t length)
    {
        DWORD old = 0;
        CHECK(VirtualProtect(g_image.base + rva, length, PAGE_EXECUTE_READWRITE, &old), "test change");
        std::memcpy(g_image.base + rva, bytes, length);
        VirtualProtect(g_image.base + rva, length, old, &old);
    }

    // Every direct call of a function goes one byte beside it, as if it were not there any more: the
    // plan finds most helpers by the places that call them, not by their own bytes.
    int BendCalls(std::uint64_t function)
    {
        int count = 0;
        const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(&g_image.Headers());
        for (unsigned i = 0; i < g_image.Headers().FileHeader.NumberOfSections; ++i)
            for (std::uint64_t at = section[i].VirtualAddress; (section[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0 && at + 5 <= section[i].VirtualAddress + section[i].Misc.VirtualSize; ++at)
            {
                std::int32_t relative = 0;
                std::memcpy(&relative, g_image.base + at + 1, 4);
                if (g_image.base[at] != 0xE8 || at + 5 + static_cast<std::int64_t>(relative) != function)
                    continue;
                ++relative;
                Poke(at + 1, &relative, 4);
                ++count;
            }
        return count;
    }

    // PEB::ImageBaseAddress: what GetModuleHandleW(nullptr) answers.
    void*& MainModule() { return *reinterpret_cast<void**>(reinterpret_cast<std::uint8_t*>(NtCurrentTeb()->ProcessEnvironmentBlock) + 0x10); }

    // ---- the host ----

    EslHost g_host{};
    EslMod g_mod{};

    EslHost MakeHost()
    {
        static const std::wstring config = g_folder + L"\\config", data = g_folder + L"\\data";
        CreateDirectoryW(config.c_str(), nullptr);
        CreateDirectoryW(data.c_str(), nullptr);
        EslHost host{};
        host.struct_size = sizeof(host);
        host.abi_major = ESL_ABI_MAJOR;
        host.side = ESL_SIDE_SERVER;
        host.loader_version = "0.9.0";
        host.game_build = "unknown";
        host.mod_id = "loot_mod_server";
        host.install_dir = host.mod_dir = g_folder.c_str();
        host.config_dir = config.c_str();
        host.data_dir = data.c_str();
        host.log = &HostLog;
        host.set_status = &HostStatus;
        return host;
    }

    std::wstring SettingsPath() { return g_folder + L"\\config\\loot_server_settings.json"; }
    std::string Settings(const char* top, bool withPlayer = true)
    {
        return std::string(R"({"schema":1,"revision":3,)") + top +
            R"(,"limits":{"categories":["ground_pickables","enemy_corpses","world_chests"],"max_radius_m":8.0,"events_per_player_pass":2,"events_per_tick":4},"players":{)" +
            (withPlayer ? R"("0x0123456789abcdef":{"enabled":true,"categories":["enemy_corpses"],"label":"Geheimname","consent":{"confirmed_by_player":true,"at":"2026-12-24T12:00:00Z"}})" : "") + "}}";
    }

    // Ticks like the loader. Returns after how many ms the status was there, -1 = never.
    int TickUntil(int status, const char* text, int maxMs)
    {
        const ULONGLONG start = GetTickCount64();
        while (GetTickCount64() - start < static_cast<ULONGLONG>(maxMs))
        {
            g_mod.tick(g_mod.self);
            if (g_status == status && g_statusText.find(text) != std::string::npos)
                return static_cast<int>(GetTickCount64() - start);
            if (g_status == ESL_STATUS_FAILED)
                break;
            Sleep(g_mod.tick_ms);
        }
        return -1;
    }
    void TickFor(int ms) { TickUntil(-2, "", ms); }

    constexpr int kStartMs = 90000; // at idle priority on a busy PC

    bool Start()
    {
        CHECK(g_mod.start(g_mod.self) == ESL_OK && g_status == ESL_STATUS_STARTING, "started");
        return g_status == ESL_STATUS_STARTING;
    }

    // Every changed byte belongs to a place that the plan names.
    void CheckPatches(bool expected)
    {
        LootPlan::Plan plan;
        const MinimapImage::ImageView before{ g_image.original.data(), g_image.size, reinterpret_cast<std::uint64_t>(g_image.base) };
        LootPlan::ResolvePlan(before, plan);
        const std::vector<Image::Range> changes = g_image.Changes();
        if (!expected)
        {
            CHECK(changes.empty(), "no byte of the server is changed (%zu places are)", changes.size());
            return;
        }
        std::vector<const LootPlan::Site*> places;
        for (int i = 0; i < LootPlan::kSitePatchedCount; ++i)
            if (i != LootPlan::kSitePrompt)
                places.push_back(&plan.sites[i]);
        for (const LootPlan::Site& extra : plan.extras)
            places.push_back(&extra);
        std::size_t used = 0;
        for (const LootPlan::Site* place : places)
            used += std::any_of(changes.begin(), changes.end(), [&](const Image::Range& c) { return c.rva >= place->rva && c.rva + c.length <= place->rva + place->length; }) ? 1 : 0;
        CHECK(changes.size() == used && used == places.size() && g_image.base[plan.magnet] == 0xE9, "exactly the known places are changed: %zu places, %zu changed ranges", places.size(),
            changes.size());
        std::printf("changed:");
        for (const Image::Range& c : changes)
            std::printf(" 0x%llX+%zu", static_cast<unsigned long long>(c.rva), c.length);
        std::printf("\n");
    }

    // ---- the cases ----

    // From the first start, which needs nothing, to everything an administrator can do by hand.
    void CaseServer()
    {
        Start();
        const int armed = TickUntil(ESL_STATUS_ACTIVE, "Sammelt für alle Spieler.", kStartMs);
        CHECK(armed >= 0 && LogCount("found 7 of 7 sites and 13 of 13 helpers") == 1 && LogCount("armed | ") == 1 &&
                LogCount("accepted: revision 0, everyone on, 0 of 0 players with own settings on") == 1, "found, armed, and on for everybody");
        CheckPatches(true);
        CHECK(Exists(SettingsPath()) && !Exists(g_folder + L"\\data\\seen_players.json"), "the settings are there, and nothing about players before one was seen");

        WriteAll(SettingsPath(), Settings(R"("enabled":true,"observe_only":false)"));
        const int accepted = TickUntil(ESL_STATUS_ACTIVE, "Sammelt für 1 eingetragenen Spieler.", 5000);
        CHECK(accepted >= 0 && accepted <= 2000 && LogCount("accepted: revision 3, everyone off, 1 of 1 players with own settings on") == 1, "accepted after %d ms", accepted);
        WriteAll(SettingsPath(), "{");
        const int refused = TickUntil(ESL_STATUS_LIMITED, "die letzte gültige", 5000);
        CHECK(refused >= 0 && refused <= 2000 && LogCount("NOT accepted") == 1, "refused after %d ms", refused);
        std::printf("a changed file is accepted after %d ms, a damaged one refused after %d ms\n", accepted, refused);
        WriteAll(SettingsPath(), Settings(R"("enabled":true,"observe_only":true)"));
        CHECK(TickUntil(ESL_STATUS_WAITING, "Nur prüfen", 5000) >= 0, "observe only, live");
        WriteAll(SettingsPath(), Settings(R"("enabled":false,"observe_only":false)"));
        CHECK(TickUntil(ESL_STATUS_WAITING, "Ausgeschaltet", 5000) >= 0, "main switch");
        WriteAll(SettingsPath(), Settings(R"("enabled":true,"observe_only":false)", false));
        CHECK(TickUntil(ESL_STATUS_WAITING, "noch kein Spieler", 5000) >= 0, "nobody switched on");
        WriteAll(SettingsPath(), Settings(R"("enabled":true,"observe_only":false,"everyone":{"enabled":true,"categories":["enemy_corpses"]})"));
        CHECK(TickUntil(ESL_STATUS_ACTIVE, "Sammelt für alle Spieler, 1 hat eigene Einstellungen.", 5000) >= 0, "everybody, one with own settings");
        WriteAll(SettingsPath(), Settings(R"("enabled":true,"observe_only":false,"everyone":{"enabled":true})", false));
        CHECK(TickUntil(ESL_STATUS_WAITING, "nichts zum Sammeln gewählt", 5000) >= 0, "on for everybody, but no categories");
        WriteAll(SettingsPath(), Settings(R"("enabled":true,"observe_only":false,"everyone":{"enabled":true})"));
        CHECK(TickUntil(ESL_STATUS_ACTIVE, "Sammelt für 1 eingetragenen Spieler.", 5000) >= 0, "categories only for one player");
        CheckPatches(true);
        CHECK(LogCount("armed | ") == 1, "the code was written once");
        g_mod.stop(g_mod.self);
    }

    void CaseObserve()
    {
        WriteAll(SettingsPath(), Settings(R"("enabled":true,"observe_only":true)"));
        Start();
        CHECK(TickUntil(ESL_STATUS_WAITING, "Nur prüfen", kStartMs) >= 0 && LogCount("found 7 of 7 sites and 13 of 13 helpers") == 1, "observes");
        TickFor(1500);
        CheckPatches(false);
        WriteAll(SettingsPath(), Settings(R"("enabled":true,"observe_only":false)"));
        CHECK(TickUntil(ESL_STATUS_ACTIVE, "Sammelt für 1 eingetragenen Spieler.", 20000) >= 0, "and starts when it may");
        CheckPatches(true);
    }

    // Damaged at the start: nobody is on, and as nobody knows about observe_only, nothing is written.
    void CaseDamaged()
    {
        WriteAll(SettingsPath(), "{\"schema\":1");
        Start();
        CHECK(TickUntil(ESL_STATUS_LIMITED, "niemanden", kStartMs) >= 0 && LogCount("NOT accepted: line 1") == 1, "damaged at the start");
        TickFor(1500);
        CheckPatches(false);
        CHECK(ReadAll(SettingsPath()) == "{\"schema\":1" && !Exists(SettingsPath() + L".bad"), "the file is left alone");
        WriteAll(SettingsPath(), Settings(R"("enabled":true,"observe_only":false)"));
        CHECK(TickUntil(ESL_STATUS_ACTIVE, "Sammelt für 1 eingetragenen Spieler.", 20000) >= 0, "repaired without a restart");
    }

    // Any file that is not this server: no write, and no second look at the game.
    void Refused(int status, const char* text)
    {
        g_image.Remember();
        WriteAll(SettingsPath(), Settings(R"("enabled":true,"observe_only":false)"));
        Start();
        CHECK(TickUntil(status, text, kStartMs) >= 0, "refused with status %d (now %d: %s)", status, g_status, g_statusText.c_str());
        TickFor(1500);
        CHECK(g_status == status && LogCount("armed | ") == 0, "and it stays so");
        CheckPatches(false);
    }

    // The same for a copy with one change, whatever the reason: it does not fit, or somebody was here.
    void RefusedAsChanged(const char* what)
    {
        g_image.Remember();
        WriteAll(SettingsPath(), Settings(R"("enabled":true,"observe_only":false)"));
        Start();
        const ULONGLONG start = GetTickCount64();
        while (g_status == ESL_STATUS_STARTING && GetTickCount64() - start < kStartMs)
            TickFor(200);
        CHECK(g_status == ESL_STATUS_UNSUPPORTED || g_status == ESL_STATUS_CONFLICT, "%s differs: refused (%d: %s)", what, g_status, g_statusText.c_str());
        CheckPatches(false);
    }

    void CaseDuplicate()
    {
        CHECK(EslClaimMod(L"loot_mod_server") == 1, "another copy was here first");
        CHECK(g_mod.start(g_mod.self) == ESL_E_DUPLICATE && g_status == -1, "a second copy stays passive");
        CheckPatches(false);
    }

    // Its place in the plan of this image, before the change.
    std::uint64_t PlaceOf(const std::string& name)
    {
        LootPlan::Plan plan;
        LootPlan::ResolvePlan(g_image.View(), plan);
        const int number = std::atoi(name.substr(name.find('-') + 1).c_str());
        return name.rfind("site-", 0) == 0 ? plan.sites[number].rva : plan.helpers[number];
    }

    // The functions of known_code.h, then the three that the plan compares whole.
    std::vector<LootServer::CodePlace> AllPlaces()
    {
        LootPlan::Plan plan;
        LootPlan::ResolvePlan(g_image.View(), plan);
        std::vector<LootServer::CodePlace> places = LootServer::PlacesOf(g_image.View(), plan);
        places.push_back({ "gate helper", plan.gateHelper });
        places.push_back({ "rights helper", plan.rightsHelper });
        places.push_back({ "pickup resolver", plan.pickupResolver });
        return places;
    }

    // For known_code.py.
    void CasePlaces()
    {
        const std::vector<LootServer::CodePlace> places = AllPlaces();
        for (std::size_t i = 0; i + 3 < places.size(); ++i)
            std::printf("place %zu 0x%llX %s\n", i, static_cast<unsigned long long>(places[i].rva), places[i].name);
    }

    // Every single byte of every function counts, except the addresses of other code and data.
    void CaseKnownCode()
    {
        LootPlan::Plan plan;
        LootPlan::ResolvePlan(g_image.View(), plan);
        std::vector<std::uint8_t> copy(g_image.original);
        const MinimapImage::ImageView view{ copy.data(), copy.size(), g_image.View().runtimeBase };
        const char* first = LootServer::FirstUnknownCode(view, plan);
        CHECK(first == nullptr, "the unchanged code is known, but not %s", first != nullptr ? first : "");
        const std::vector<LootServer::CodePlace> places = LootServer::PlacesOf(view, plan);
        std::size_t changed = 0;
        for (std::size_t i = 0; i < places.size(); ++i)
        {
            const std::string name = places[i].name;
            const std::vector<std::uint16_t> fields = LootServer::AddressFieldsOf(i);
            std::uint8_t* const code = copy.data() + places[i].rva;
            std::vector<bool> address(LootServer::LengthOf(i));
            for (const std::uint16_t field : fields)
                for (int k = 0; k < 4; ++k)
                    address[field + k] = true;
            std::size_t missed = 0;
            for (std::size_t at = 0; at < address.size(); ++at)
            {
                if (address[at])
                    continue;
                code[at] ^= 1;
                const char* found = LootServer::FirstUnknownCode(view, plan);
                missed += found == nullptr || name != found ? 1 : 0;
                code[at] ^= 1;
                ++changed;
            }
            CHECK(missed == 0, "%s: %zu changed bytes were not noticed", name.c_str(), missed);
            // The jumps of these two are followed, so they must lead to the known code.
            const bool followed = name == "query" || name == "keyHeld";
            for (const std::uint16_t field : fields)
                code[field] ^= 0x40;
            CHECK((LootServer::FirstUnknownCode(view, plan) == nullptr) == !followed, "%s: only its addresses differ", name.c_str());
            for (const std::uint16_t field : fields)
                code[field] ^= 0x40;
        }
        std::printf("%zu functions, %zu single changed bytes\n", places.size(), changed);
        LootPlan::Plan nothing;
        CHECK(LootServer::FirstUnknownCode(view, nothing) != nullptr, "nothing found is not known");
    }

    using OpenFn = int32_t(ESL_CALL*)(const EslHost*, EslMod*);
    void CheckInterface(OpenFn open, bool serverProgram)
    {
        EslMod room{};
        room.struct_size = sizeof(room);
        EslHost host = g_host;
        CHECK(open(nullptr, &room) == ESL_E_ABI && open(&host, nullptr) == ESL_E_ABI, "nothing given");
        host.abi_major = 2;
        CHECK(open(&host, &room) == ESL_E_ABI, "another major version");
        host = g_host;
        host.struct_size = offsetof(EslHost, set_status);
        CHECK(open(&host, &room) == ESL_E_ABI, "an older host");
        host = g_host;
        host.side = ESL_SIDE_CLIENT;
        CHECK(open(&host, &room) == ESL_E_SIDE, "the client");
        room.struct_size = offsetof(EslMod, stop);
        CHECK(open(&g_host, &room) == ESL_E_ABI, "no room for the functions");
        CHECK(room.start == nullptr && room.tick == nullptr, "nothing was filled");
        g_mod.struct_size = sizeof(g_mod);
        const int32_t result = open(&g_host, &g_mod);
        if (serverProgram)
            CHECK(result == ESL_OK && g_mod.struct_size == sizeof(EslMod) && g_mod.tick_ms == 50 && g_mod.start != nullptr && g_mod.tick != nullptr && g_mod.stop != nullptr, "opened");
        else
            CHECK(result == ESL_E_SIDE && g_mod.start == nullptr, "in any other program, whatever the host says: refused");
        CHECK(g_status == -1 && g_log.empty(), "opening alone does nothing");
    }
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 5)
        return 2;
    const std::wstring wide = argv[1];
    std::string name;
    for (const wchar_t c : wide)
        name += static_cast<char>(c);
    g_folder = argv[4];
    g_host = MakeHost();
    const HMODULE dll = LoadLibraryW(argv[2]);
    const auto open = dll != nullptr ? reinterpret_cast<OpenFn>(reinterpret_cast<void*>(GetProcAddress(dll, ESL_ENTRY_NAME))) : nullptr;
    CHECK(open != nullptr, "loot_server.dll");
    if (open == nullptr)
        return Finish("engine_test");
    CheckInterface(open, name != "other-program");
    if (name != "other-program")
    {
        const bool mapped = MapExe(argv[3]);
        CHECK(mapped, "the copy of the game file can be laid out");
        if (!mapped)
            return Finish("engine_test");
        g_image.Remember();
        void* const own = MainModule();
        MainModule() = g_image.base;
        CHECK(static_cast<void*>(GetModuleHandleW(nullptr)) == g_image.base, "this process shows the copy as its program");

        if (name == "server")
            CaseServer();
        else if (name == "observe")
            CaseObserve();
        else if (name == "damaged")
            CaseDamaged();
        else if (name == "duplicate")
            CaseDuplicate();
        else if (name == "client")
        {
            Refused(ESL_STATUS_UNSUPPORTED, "noch nicht unterstützt");
            CHECK(LogCount("this is not a dedicated server") + LogCount("not every place was found") >= 1, "the log says why");
            // The client is another program with the same functions at other addresses. So a build in which
            // they only moved is not taken for a changed one.
            LootPlan::Plan plan;
            LootPlan::ResolvePlan(g_image.View(), plan);
            const char* const unknown = LootServer::FirstUnknownCode(g_image.View(), plan);
            CHECK(unknown == nullptr, "moved code is known code, but not %s", unknown != nullptr ? unknown : "");
        }
        else if (name == "autoloot")
            Refused(ESL_STATUS_CONFLICT, "Eine andere Mod");
        else if (name == "hooked")
        {
            const std::uint64_t entry = PlaceOf("site-0");
            const std::uint8_t jump = 0xE9; // somebody else was here
            Poke(entry, &jump, 1);
            Refused(ESL_STATUS_CONFLICT, "Eine andere Mod");
        }
        else if (name == "places")
            CasePlaces();
        else if (name == "known-code")
            CaseKnownCode();
        else if (name.rfind("body-", 0) == 0)
        {
            // Only the function itself differs. All its callers still lead to it.
            const std::vector<LootServer::CodePlace> places = AllPlaces();
            const std::size_t number = static_cast<std::size_t>(std::atoi(name.c_str() + 5));
            CHECK(number < places.size() && places[number].rva != 0, "%s is in the unchanged file", name.c_str());
            // Of the magnet a byte in the middle: its first one is a patched place.
            const std::uint64_t at = places[number].rva + (number == 0 ? LootServer::LengthOf(0) / 2 : 0);
            const auto other = static_cast<std::uint8_t>(g_image.base[at] ^ 0x5A);
            Poke(at, &other, 1);
            RefusedAsChanged(places[number].name);
        }
        else if (name.rfind("site-", 0) == 0 || name.rfind("helper-", 0) == 0)
        {
            const std::uint64_t place = PlaceOf(name);
            CHECK(place != 0, "%s is in the unchanged file", name.c_str());
            const auto other = static_cast<std::uint8_t>(g_image.base[place] ^ 0x5A);
            Poke(place, &other, 1);
            if (name[0] == 'h')
                CHECK(BendCalls(place) > 0, "%s has callers", name.c_str());
            RefusedAsChanged(name.c_str());
        }
        else
            CHECK(false, "unknown case %s", name.c_str());
        MainModule() = own;
    }
    for (const std::string& line : g_log)
        std::printf("  | %s\n", line.c_str());
    return Finish(("engine_test " + name).c_str());
}
