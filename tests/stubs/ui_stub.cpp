// Stand-in for src/menu/loot_ui.cpp, so that loot_mod.dll builds and runs without the menu:
// an empty exclusion list, no menu, and "a window with a pointer is open" from the mouse pointer.
// loot_mod.vcxproj compiles it only while src/menu/loot_ui.cpp does not exist. Never shipped.

#include "menu/menu_state.h"

namespace LootUi
{
    namespace
    {
        const LootFilter::ItemFilter g_empty;
        const LootFilter::ItemFilter* g_current = nullptr;
    }

    bool Start(const StartParams& params)
    {
        g_current = &g_empty;
        params.log("[Loot] test build without the menu");
        return true;
    }

    void Tick(std::uint32_t)
    {
        DWORD process = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &process);
        if (process != GetCurrentProcessId())
            return; // not in front: the last value stays
        CURSORINFO cursor{};
        cursor.cbSize = sizeof(cursor);
        const bool shown = GetCursorInfo(&cursor) && (cursor.flags & CURSOR_SHOWING) != 0;
        InterlockedExchange(&EmbervaleLoot::State().gameUiOpen, shown ? 1 : 0);
    }

    void Stop() {}
    void SetActive(bool) {}

    const LootFilter::ItemFilter* CurrentFilter() { return g_current; }

    void NoteSeen(const LootEngine::SeenItem&) {}
}
