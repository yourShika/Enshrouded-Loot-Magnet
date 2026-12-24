// loot_ui.cpp - the interface of the menu side for src/loot/loot_mod.cpp (LootUi in menu_state.h).

#include <atomic>
#include <string>

#include "config/file_io.h"
#include "config/menu_config.h"
#include "menu/loot_menu.h"
#include "menu/menu_state.h"
#include "overlay/overlay_host.h"

namespace LootUi
{
    namespace
    {
        constexpr std::uint32_t kFileCheckMs = 1000;

        // Worker thread only.
        void (*g_log)(const char*) = nullptr;
        std::wstring g_menuPath;
        std::uint64_t g_menuStamp = 0;
        std::uint32_t g_lastFileCheck = 0;
        LootConfig::MenuConfig g_config;

        LootFilter::ItemFilter g_filter;
        std::atomic<const LootFilter::ItemFilter*> g_published{ nullptr };

        LootMenu::Environment ReadEnvironment()
        {
            LootMenu::Environment environment;
            DWORD process = 0;
            const HWND front = GetForegroundWindow();
            if (front != nullptr)
                GetWindowThreadProcessId(front, &process);
            environment.foreground = process == GetCurrentProcessId();
            CURSORINFO cursor{};
            cursor.cbSize = sizeof(cursor);
            environment.cursorVisible = GetCursorInfo(&cursor) && (cursor.flags & CURSOR_SHOWING) != 0;
            environment.canDraw = LootOverlay::CanDraw();
            return environment;
        }
    }

    bool Start(const StartParams& params)
    {
        if (params.log == nullptr || params.configDir == nullptr)
            return false;
        g_log = params.log;
        const std::wstring directory = params.configDir;
        const std::uint32_t now = GetTickCount();

        // The list itself is not read yet. If the player has one, nothing may be collected against it.
        const bool hasList = LootConfig::FileStamp(directory + L"\\loot_exclusions.json") != 0;
        g_filter.state = hasList ? LootFilter::kPaused : LootFilter::kReady;
        g_filter.version = 1;
        if (hasList)
            g_log("[Loot] menu | loot_exclusions.json cannot be read by this version: automatic collecting paused");
        g_published.store(&g_filter, std::memory_order_release);

        g_menuPath = directory + L"\\loot_menu.json";
        g_config = LootConfig::LoadMenuConfig(g_menuPath, params.legacyConfigFile != nullptr ? params.legacyConfigFile : L"", g_log);
        g_menuStamp = LootConfig::FileStamp(g_menuPath);
        g_lastFileCheck = now;
        LootMenu::Initialize(g_log, g_config, now);
        return true;
    }

    void Tick(std::uint32_t nowMs)
    {
        if (nowMs - g_lastFileCheck >= kFileCheckMs)
        {
            g_lastFileCheck = nowMs;
            const std::uint64_t stamp = LootConfig::FileStamp(g_menuPath);
            if (stamp != g_menuStamp)
            {
                g_menuStamp = stamp;
                if (LootConfig::ReloadMenuConfig(g_menuPath, g_config, g_log))
                    LootMenu::SetOptions(g_config);
            }
        }
        LootMenu::Tick(nowMs, ReadEnvironment());
        LootOverlay::FlushLog(g_log);
    }

    void Stop()
    {
        LootMenu::Shutdown();
        LootOverlay::FlushLog(g_log);
    }

    const LootFilter::ItemFilter* CurrentFilter()
    {
        return g_published.load(std::memory_order_acquire);
    }

    // Nothing shows "Zuletzt gesehen" yet.
    void NoteSeen(const LootEngine::SeenItem& /*item*/) {}
}
