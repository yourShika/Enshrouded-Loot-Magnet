#pragma once

// Names of the menu key in the config files.
// After ParseKeyName/ResolveMenuKey in src/rework/loot_menu.cpp of Enshrouded Minimap Plus,
// commit 0c9796b (MIT).

#include <cstdint>
#include <string>

namespace LootConfig
{
    // F1-F24, Insert, Delete, Home, End, PageUp, PageDown, Backspace, NumpadMultiply and their short
    // forms, upper or lower case. 0 when unknown.
    std::uint32_t ParseKeyName(const std::string& name);
    // A key the menu may use: known, and not F1, F12 or Num *.
    bool IsAllowedMenuKey(std::uint32_t vk);
    // The name ParseKeyName reads back ("F9", "PageUp"). Empty for any other key.
    std::string KeyConfigName(std::uint32_t vk);
}
