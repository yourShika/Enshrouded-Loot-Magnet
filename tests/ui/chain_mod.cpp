// loot_mod.dll of the chain test and of two_layers_gpu.cpp: the whole menu side as it ships, with a
// small stand-in for src\loot that owns the state block and turns the worker by hand.

#include "menu/loot_menu.h"
#include "overlay/overlay_host.h"
#include "test_common.h"

extern "C" __declspec(dllexport) void TestStart()
{
    EmbervaleLoot::State().playerKnown = 1;
    EmbervaleLoot::State().availableMask = 0xF;
    LootConfig::MenuConfig config;
    config.menuVk = VK_F9;
    LootMenu::Initialize(&Test::Log, config, GetTickCount());
}

// One round of the worker, with the game in front.
extern "C" __declspec(dllexport) bool TestTick()
{
    LootMenu::Tick(GetTickCount(), { true, false, LootOverlay::CanDraw() });
    LootOverlay::FlushLog(&Test::Log);
    return LootMenu::IsOpen();
}

extern "C" __declspec(dllexport) std::size_t TestLogCount(const char* text) { return Test::LogCount(text); }
extern "C" __declspec(dllexport) void TestStop() { LootMenu::Shutdown(); }
