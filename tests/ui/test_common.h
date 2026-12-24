#pragma once

// Shared by the menu-side tests: checks, the log sink, the state block of src\loot and a hidden game
// window, so that keys take the real way (window message -> subclass -> menu) and nothing polls the
// keyboard of the PC.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "menu/menu_state.h"

namespace Test
{
    inline int g_failures = 0, g_checks = 0;

    inline bool Check(bool condition, const std::string& what)
    {
        ++g_checks;
        if (!condition)
        {
            ++g_failures;
            std::printf("  [FAIL] %s\n", what.c_str());
        }
        return condition;
    }

    inline int Finish(const char* name)
    {
        std::printf("%s: %s (%d of %d checks failed)\n", name, g_failures == 0 ? "PASS" : "FAIL", g_failures, g_checks);
        return g_failures == 0 ? 0 : 1;
    }

    inline std::vector<std::string> g_log;
    inline void Log(const char* line) { g_log.emplace_back(line); }
    inline std::size_t LogCount(const char* text)
    {
        std::size_t count = 0;
        for (const std::string& line : g_log)
            count += line.find(text) != std::string::npos ? 1 : 0;
        return count;
    }

    // What reached the "game": the messages the subclass did not swallow.
    struct Received { UINT message; WPARAM key; };
    inline std::vector<Received> g_received;
    inline LRESULT CALLBACK GameProc(HWND window, UINT message, WPARAM w, LPARAM l)
    {
        if (message == WM_KEYDOWN || message == WM_KEYUP || message == WM_CHAR)
            g_received.push_back({ message, w });
        return DefWindowProcW(window, message, w, l);
    }

    // Never shown, never active, no taskbar entry.
    inline HWND CreateHiddenGameWindow()
    {
        WNDCLASSW type{};
        type.lpfnWndProc = &GameProc;
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = L"localWindowClass";
        RegisterClassW(&type);
        return CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, type.lpszClassName, L"", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, type.hInstance, nullptr);
    }

    // Down and up. True when the game got neither.
    inline bool Press(HWND window, std::uint32_t vk)
    {
        const std::size_t before = g_received.size();
        const LPARAM scan = static_cast<LPARAM>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)) << 16;
        SendMessageW(window, WM_KEYDOWN, vk, scan | 1);
        SendMessageW(window, WM_KEYUP, vk, scan | 1 | (1 << 30) | (static_cast<LPARAM>(1) << 31));
        return g_received.size() == before;
    }
}

#ifndef TEST_STATE_OF_THE_MOD   // mod_test.cpp has the one of the mod itself
namespace EmbervaleLoot
{
    // In the DLL this one lives in src\loot\loot_mod.cpp.
    MenuState& State()
    {
        static MenuState state{};
        return state;
    }
}
#endif
