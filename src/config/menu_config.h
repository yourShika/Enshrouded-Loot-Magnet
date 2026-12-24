#pragma once

// loot_menu.json: the menu key and the place of the panel, with the one-time import of the old key
// from shroudtopia.json (analysis contract 5.3). The menu never changes this file afterwards; the
// player or the launcher does. Worker thread only.

#include <cstdint>
#include <string>

namespace LootConfig
{
    enum class MenuPosition : std::uint8_t { LeftCenter, LeftTop, LeftBottom, Center, RightCenter };

    struct MenuConfig
    {
        std::uint32_t menuVk = 0;
        MenuPosition position = MenuPosition::LeftCenter;
    };

    // At start. Always gives a usable config:
    //   file with a valid menu_key            -> that key, nothing is written
    //   damaged file                          -> F9 for this run, the file stays as it is
    //   no file, legacy file with a valid key -> imported and written once
    //   no file, no legacy key                -> F9 (F8 if the old minimap itself used F9), written
    // `legacyPath` is shroudtopia.json (may be empty) and only read. `log` gets one line per event.
    MenuConfig LoadMenuConfig(const std::wstring& path, const std::wstring& legacyPath, void (*log)(const char* line));

    // While running, after the file changed. False: missing or damaged, `config` keeps its values.
    bool ReloadMenuConfig(const std::wstring& path, MenuConfig& config, void (*log)(const char* line));
}
