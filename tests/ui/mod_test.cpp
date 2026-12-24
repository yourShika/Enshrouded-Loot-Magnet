// The whole loot_mod.dll, opened as our loader does it and switched as both loaders do: src\loot\loot_mod.cpp with its
// real worker thread, the menu, the overlay and the settings files. Checked here is what no part can show
// alone: a switched-off mod leaves the window, the keys, the presents and the files alone, and a switch
// flipped in the menu survives the launcher that writes the same file.
//
//   mod_test.exe <work folder>
//
// No game, no GPU, no visible window. Simulated are only: which window is in front, the mouse pointer, the
// sample of our own player, and the fake vulkan-1.dll.

#define TEST_STATE_OF_THE_MOD
#include "fake_vulkan.h"
#include "test_common.h"

namespace
{
    HWND g_window = nullptr;
    HWND WINAPI FrontWindow() { return g_window; }
    BOOL WINAPI NoPointer(CURSORINFO* info)
    {
        info->flags = 0;
        return TRUE;
    }
}
#define GetForegroundWindow FrontWindow
#define GetCursorInfo NoPointer
#include "../../src/menu/loot_ui.cpp"
#undef GetForegroundWindow
#undef GetCursorInfo
#define LOOT_MOD_VERSION 0.0.0
#include "../../src/loot/loot_mod.cpp"

#include "config/file_io.h"
#include "menu/game_input.h"

#include <mutex>

extern "C" std::int32_t LootOverlay_OnPresent(void* queue, std::uint32_t family, void* device, const void* presentInfo, void* nextPresent);
extern "C" void LootOverlay_OnSwapchain(void* device, const void* createInfo, void* swapchain);
extern "C" void LootOverlay_OnDevice(void* device, const void* memoryProperties, std::uint32_t size);

namespace
{
    using Test::Check;
    void* const kDevice = reinterpret_cast<void*>(0xD0);
    void* const kQueue = reinterpret_cast<void*>(0xE0);

    // ---------------------------------------------------------------- the loader

    std::mutex g_logMutex;                               // the worker and the names thread write lines
    void ESL_CALL HostLog(void*, std::int32_t, const char* text)
    {
        std::lock_guard<std::mutex> lock(g_logMutex);
        Test::Log(text);
    }
    std::size_t LogCount(const char* text)
    {
        std::lock_guard<std::mutex> lock(g_logMutex);
        return Test::LogCount(text);
    }
    void ESL_CALL HostStatus(void*, std::int32_t, const char*) {}

    // ---------------------------------------------------------------- the game

    // What the hook in client_player_focus hands over in every frame of a world.
    void SeePlayer()
    {
        const std::uint32_t localPlayerData[2] = { 0, 1 };
        static const std::int64_t position[3] = {};
        const void* record[LootIdentity::kRecordSize / sizeof(void*)] = {};
        record[LootIdentity::kTransformSlot] = position;
        LootFocusCompare(1, localPlayerData, record, nullptr);
    }

    const void* g_nextInfo = nullptr;
    std::int32_t __fastcall Next(void*, const LootVk::VkPresentInfoKHR* info)
    {
        g_nextInfo = info;
        for (std::uint32_t i = 0; i < info->waitSemaphoreCount; ++i)
            FakeVk::g_device.Wait(info->pWaitSemaphores[i], "vkQueuePresentKHR");
        return LootVk::VK_SUCCESS;
    }

    // One frame. True when the menu was drawn; otherwise next got the game's own present info.
    bool Present()
    {
        static std::uint32_t image = 0;
        image = (image + 1) % 3;
        void* const swapchain = reinterpret_cast<void*>(0x5C);
        LootVk::VkPresentInfoKHR info{};
        info.swapchainCount = 1;
        info.pSwapchains = &swapchain;
        info.pImageIndices = &image;
        const std::size_t submits = FakeVk::g_device.submits.size();
        LootOverlay_OnPresent(kQueue, 0, kDevice, &info, reinterpret_cast<void*>(&Next));
        const bool drawn = FakeVk::g_device.submits.size() != submits;
        Check(drawn != (g_nextInfo == &info), "a frame is drawn, or goes on as it was");
        return drawn;
    }

    // The game runs on until `done`. False after `ms`.
    template <typename Done>
    bool RunUntil(std::uint32_t ms, Done done)
    {
        for (const std::uint32_t start = GetTickCount(); !done(); Sleep(10))
        {
            if (GetTickCount() - start >= ms)
                return false;
            SeePlayer();
            Present();
        }
        return true;
    }
    void Run(std::uint32_t ms) { RunUntil(ms, [] { return false; }); }

    LONG_PTR Procedure() { return GetWindowLongPtrW(g_window, GWLP_WNDPROC); }
    bool OwnProcedure() { return Procedure() == reinterpret_cast<LONG_PTR>(&Test::GameProc); }
    bool MenuOpen() { return LootMenu::IsOpen() && EmbervaleLoot::State().menuOpen != 0; }

    constexpr std::uint32_t kPatience = 10000;           // the worker of this process has a low priority
    bool OpenMenu()
    {
        if (!RunUntil(kPatience, [] { return !OwnProcedure(); }))
            return false;
        for (int attempt = 0; attempt < 10; ++attempt)   // a press before the worker has looked at the game opens nothing
        {
            Test::Press(g_window, VK_F9);
            if (RunUntil(1000, &MenuOpen))
                return true;
        }
        return false;
    }

    // ---------------------------------------------------------------- the files

    std::wstring g_settings, g_exclusions;
    std::string ReadSettings()
    {
        std::string bytes;
        LootConfig::ReadFileBytes(g_settings, bytes);
        return bytes;
    }
    bool Has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

    // Row 2 (mined_drops) is the second one. A menu that was set up anew starts on the first.
    void SelectRow2()
    {
        Check(Test::Press(g_window, VK_DOWN), "the arrows belong to the open menu");
    }
    void Flip()
    {
        Check(Test::Press(g_window, VK_RETURN), "Enter belongs to the open menu");
    }

    LRESULT CALLBACK OtherSubclass(HWND window, UINT message, WPARAM w, LPARAM l);
    WNDPROC g_belowOther = nullptr;
    LRESULT CALLBACK OtherSubclass(HWND window, UINT message, WPARAM w, LPARAM l) { return CallWindowProcW(g_belowOther, window, message, w, l); }

    // ---------------------------------------------------------------- tests

    void CheckOff(const std::string& when)
    {
        const std::string before = ReadSettings();
        const std::size_t toggles = LogCount("[Loot] toggle");
        const int calls = FakeVk::g_device.calls;
        for (const std::uint32_t vk : { VK_DOWN, VK_RETURN, VK_F9, VK_ESCAPE, VK_F9 })
        {
            Check(!Test::Press(g_window, vk), when + ": the game gets key " + std::to_string(vk));
            Run(120);
            Check(!MenuOpen(), when + ": the menu stays closed");
        }
        // A request that is still on its way.
        InterlockedIncrement(&EmbervaleLoot::State().toggleRequests[1]);
        const bool acked = RunUntil(kPatience, [] { return EmbervaleLoot::State().ackedRequests[1] == EmbervaleLoot::State().toggleRequests[1]; });
        Run(1000);                                       // longer than the wait before a save
        Check(acked && LogCount("[Loot] toggle") == toggles && ReadSettings() == before,
            when + ": no switch flips, the file stays");
        Check(FakeVk::g_device.calls == calls && !Present(), when + ": every present goes straight on, no Vulkan call");
    }

    void TestSwitchedOff(Mod& mod, ModContext& context)
    {
        std::printf("loaded, but never activated\n");
        mod.Load(&context);
        Check(mod.loaded && RunUntil(kPatience, [] { return !ReadSettings().empty(); }), "the worker runs");
        Run(300);
        Check(OwnProcedure() && LogCount("[Loot] menu") == 0, "nobody touches the window");
        CheckOff("before Activate");
        Check(OwnProcedure(), "nor later");

        std::printf("activated\n");
        mod.Activate(&context);
        Check(OpenMenu() && RunUntil(kPatience, &Present), "F9 opens the menu, and it is drawn");
        SelectRow2();
        Flip();
        Check(RunUntil(kPatience, [] { return Has(ReadSettings(), "\"mined_drops\": false"); }) && LogCount("[Loot] toggle mined_drops -> off (menu)") == 1, "a switch is flipped and saved");

        std::printf("deactivated with an open menu\n");
        Check(MenuOpen(), "the menu is open");
        SendMessageW(g_window, WM_KEYDOWN, VK_LEFT, 0x14B0001);
        const std::size_t submits = FakeVk::g_device.submits.size();
        mod.Deactivate(&context);
        Check(!MenuOpen() && !Present() && FakeVk::g_device.submits.size() == submits, "it is gone at once, nothing more is drawn");
        Check(!Test::Press(g_window, VK_DOWN), "and the game has its keys back");
        Check(RunUntil(kPatience, &OwnProcedure), "the window has its own procedure back");
        SendMessageW(g_window, WM_KEYUP, VK_LEFT, 0xC14B0001);
        CheckOff("after Deactivate");
        Check(OwnProcedure(), "nobody touches the window again");

        std::printf("activated again\n");
        mod.Activate(&context);
        Check(RunUntil(kPatience, [] { return !OwnProcedure(); }), "the window is ours again");
        Test::g_received.clear();
        Test::Press(g_window, VK_LEFT);
        Check(Test::g_received.size() == 2, "a key that was held when the mod was switched off reaches the game, press and release");
        Check(OpenMenu() && RunUntil(kPatience, &Present), "the menu works again");
        SelectRow2();
        Flip();
        Check(RunUntil(kPatience, [] { return Has(ReadSettings(), "\"mined_drops\": true"); }), "and its switches");

        // Our procedure has to stay below a foreign one. It lets everything through and keeps nothing for later.
        g_belowOther = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&OtherSubclass)));
        mod.Deactivate(&context);
        Run(300);
        CheckOff("below a foreign procedure");
        Check(Procedure() == reinterpret_cast<LONG_PTR>(&OtherSubclass), "the foreign procedure is left alone");
        const std::size_t lines = LogCount("input=subclass");
        mod.Activate(&context);
        Check(RunUntil(kPatience, [&] { return LogCount("input=subclass") > lines; }), "activated again");
        Run(300);
        Check(!MenuOpen(), "the keys of the time in between open nothing");
        SetWindowLongPtrW(g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_belowOther));
        Check(OpenMenu(), "a new press does");
        SelectRow2();
    }

    // The page "Ausschlüsse": Enter on the item that was seen last excludes it, or allows it again.
    void FlipSeenItem()
    {
        Check(OpenMenu() && Test::Press(g_window, VK_TAB) && Test::Press(g_window, VK_RETURN), "Enter on the item seen last");
        Present();                                       // carries out the keys
    }

    // The list is still the same one after the mod was switched off and on, also what the file does not have yet.
    void TestListSurvives(Mod& mod, ModContext& context)
    {
        std::printf("switched off and on with changes that are not in loot_exclusions.json yet\n");
        constexpr std::uint32_t kItem = 0xACB994B8;
        const auto excluded = [] { const LootFilter::ItemFilter* const f = LootUi::CurrentFilter(); return f->count == 1 && f->ids[0] == kItem; };
        const auto saved = [] { std::string bytes; LootConfig::ReadFileBytes(g_exclusions, bytes); return Has(bytes, "0xACB994B8"); };
        const auto off = [&] {
            mod.Deactivate(&context);
            Check(RunUntil(kPatience, &OwnProcedure), "switched off");
            Run(1500);                                   // the worker waits half a second for the list
        };
        const auto on = [&] {
            mod.Activate(&context);
            Check(RunUntil(kPatience, [] { return !OwnProcedure(); }), "switched on");
        };
        off();                                           // the menu is closed
        Check(LootConfig::WriteFileAtomic(g_exclusions, "{\"schema\": 1, \"revision\": 1, \"items\": []}") &&
            SetFileAttributesW(g_exclusions.c_str(), FILE_ATTRIBUTE_READONLY), "a write-protected list");
        on();
        LootEngine::SeenItem item{};
        item.itemId = kItem;
        item.tickMs = GetTickCount();
        LootUi::NoteSeen(item);
        Run(500);
        FlipSeenItem();
        Check(RunUntil(kPatience, excluded) && LogCount("the change counts until the game ends") == 1, "excluded, but only in memory");
        off();
        SetFileAttributesW(g_exclusions.c_str(), FILE_ATTRIBUTE_NORMAL);
        on();
        Run(500);
        Check(excluded(), "still excluded");
        Check(RunUntil(kPatience, saved), "and saved, now that the file can be written");

        // The launcher has the list while the mod is switched off.
        const std::size_t refused = LogCount("change refused");
        LootUi::NoteSeen(item);
        Run(500);
        {
            const LootConfig::FileLock lock(g_exclusions, 500);
            Check(lock.Held(), "the launcher has the lock");
            FlipSeenItem();
            off();
        }
        on();
        Check(RunUntil(kPatience, [&] { return LogCount("change refused") > refused || (!excluded() && !saved()); }), "the change is made up for, or refused with a line");
        Check(OpenMenu(), "the menu is open");
        SelectRow2();
    }

    // The launcher changes one value of loot_settings.json: lock, read, change, <file>.tmp, replace
    // (Esl.Core, Settings.Set). In the meantime the player flips a switch in the menu.
    void TestLauncherWrites()
    {
        std::printf("the launcher writes loot_settings.json at the same time\n");
        Check(MenuOpen() && Has(ReadSettings(), "\"mined_drops\": true"), "the menu is open, row 2 is on");
        std::string mine;
        {
            const LootConfig::FileLock lock(g_settings, 500);
            Check(lock.Held(), "the launcher has the lock");
            mine = ReadSettings();
            const std::string from = "\"ground_radius_m\": 8.0", to = "\"ground_radius_m\": 5.5";
            const std::size_t at = mine.find(from);
            if (Check(at != std::string::npos, "the value to change"))
                mine.replace(at, from.size(), to);
            const std::string before = ReadSettings();
            Flip();
            Check(RunUntil(kPatience, [] { return LogCount("[Loot] toggle mined_drops -> off (menu)") == 2; }), "the switch flips at once");
            Check(RunUntil(kPatience, [] { return LogCount("loot_settings.json is in use by another program") != 0; }), "after a second the log says why it is not saved");
            Run(300);
            Check(ReadSettings() == before, "the mod does not write while the launcher does");
            Check(LootConfig::WriteFileAtomic(g_settings, mine), "the launcher saves");
        }
        Check(RunUntil(kPatience, [] { return Has(ReadSettings(), "\"mined_drops\": false"); }), "then the switch is saved");
        Check(Has(ReadSettings(), "\"ground_radius_m\": 5.5"), "and the value of the launcher stays");
        Check(LogCount("loot_settings.json is in use by another program") == 1, "only one line about the wait");
        Check(GetFileAttributesW((g_settings + L".lock").c_str()) == INVALID_FILE_ATTRIBUTES, "no lock file is left");
    }

    // The end of the mod saves at once what waits for its half second.
    void TestUnload(Mod& mod, ModContext& context)
    {
        std::printf("unloaded\n");
        Check(MenuOpen(), "the menu is open");
        Flip();
        Check(RunUntil(kPatience, [] { return LogCount("[Loot] toggle mined_drops -> on (menu)") == 2; }), "a switch is flipped");
        mod.Unload(&context);
        Check(!mod.loaded && !MenuOpen() && OwnProcedure(), "the menu is closed, the window has its own procedure back");
        Check(Has(ReadSettings(), "\"mined_drops\": true"), "the switch is saved");
    }
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2)
        return 2;
    g_window = Test::CreateHiddenGameWindow();
    if (!Check(FakeVk::InstallLoader(&FakeVk::Resolve), "the fake vulkan-1.dll is the only one") || !Check(g_window != nullptr && !IsWindowVisible(g_window), "hidden window"))
        return Test::Finish("mod_test");
    const std::wstring work = argv[1], config = work + L"\\config", game = work + L"\\game";
    for (const std::wstring& folder : { work, config, game })
        CreateDirectoryW(folder.c_str(), nullptr);
    g_exclusions = config + L"\\loot_exclusions.json";
    SetFileAttributesW(g_exclusions.c_str(), FILE_ATTRIBUTE_NORMAL);   // of a run that was cut off
    for (const wchar_t* name : { L"loot_settings.json", L"loot_menu.json", L"loot_exclusions.json", L"loot_exclusions.json.bak" })
        DeleteFileW((config + L"\\" + name).c_str());
    g_settings = config + L"\\loot_settings.json";

    LootVk::VkPhysicalDeviceMemoryProperties memory{};
    LootOverlay_OnDevice(kDevice, &memory, sizeof(memory));
    LootVk::VkSwapchainCreateInfoKHR swapchain{};
    swapchain.imageFormat = LootVk::VK_FORMAT_B8G8R8A8_UNORM;
    swapchain.imageColorSpace = LootVk::VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    swapchain.imageExtent = { 1920, 1080 };
    swapchain.minImageCount = 3;
    swapchain.imageUsage = LootVk::VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    LootOverlay_OnSwapchain(kDevice, &swapchain, reinterpret_cast<void*>(0x5C));
    SeePlayer();                                         // a world is loaded: no patch is ever written in this process

    EslHost host{};
    host.struct_size = sizeof(host);
    host.abi_major = ESL_ABI_MAJOR;
    host.abi_minor = ESL_ABI_MINOR;
    host.side = ESL_SIDE_CLIENT;
    host.loader_version = "test";
    host.game_build = "test";
    host.mod_id = "loot_mod";
    host.install_dir = game.c_str();
    host.mod_dir = work.c_str();
    host.config_dir = config.c_str();
    host.data_dir = config.c_str();
    host.log = &HostLog;
    host.set_status = &HostStatus;
    EslMod entry{};
    entry.struct_size = sizeof(entry);
    if (Check(EslModOpen(&host, &entry) == ESL_OK, "EslModOpen"))
    {
        // Load alone, as Shroudtopia does it with "active": false.
        EslShim::State& state = EslShim::GetState();
        TestSwitchedOff(*state.mod, state.context);
        TestListSurvives(*state.mod, state.context);
        TestLauncherWrites();
        TestUnload(*state.mod, state.context);
        Check(LogCount("[Loot] overlay") == 0, "no drawing error");
        for (const std::string& violation : FakeVk::g_device.violations)
            Check(false, violation);
    }
    return Test::Finish("mod_test");
}
