#include "config/menu_config.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <iterator>

#include "config/file_io.h"
#include "config/json.h"
#include "config/key_names.h"

namespace LootConfig
{
    namespace
    {
        constexpr std::int64_t kSchema = 1;
        constexpr const char* kPositionNames[] = { "left-center", "left-top", "left-bottom", "center", "right-center" };

        void WarnSharedKey(std::uint32_t vk, void (*log)(const char*))
        {
            if (vk == VK_F7 || vk == VK_F10)
                log(("[Loot] menu | menu_key " + KeyConfigName(vk) + " is also a key of Enshrouded Minimap Plus").c_str());
        }

        // nullptr: `config` is filled. Otherwise why the file cannot be used; `config` is unchanged.
        const char* Read(const std::string& bytes, MenuConfig& config, void (*log)(const char*))
        {
            Json root;
            std::int64_t schema = 0;
            if (!ParseJson(bytes, root) || root.type != Json::Type::Object)
                return "not a JSON object";
            const Json* const schemaValue = root.Find("schema");
            if (schemaValue == nullptr || !schemaValue->ReadInteger(schema) || schema < 1)
                return "no valid schema";
            const Json* const key = root.Find("menu_key");
            const std::uint32_t vk = key != nullptr && key->IsString() ? ParseKeyName(key->text) : 0;
            if (!IsAllowedMenuKey(vk))
                return "no valid menu_key";

            config.menuVk = vk;
            config.position = MenuPosition::LeftCenter;
            if (const Json* const position = root.Find("position"))
            {
                bool known = false;
                for (std::size_t i = 0; i < std::size(kPositionNames); ++i)
                    if (position->IsString() && position->text == kPositionNames[i])
                    {
                        config.position = static_cast<MenuPosition>(i);
                        known = true;
                    }
                if (!known)
                    log("[Loot] menu | loot_menu.json: unknown position, using left-center");
            }
            WarnSharedKey(vk, log);
            return nullptr;
        }

        // The key the menu of Minimap Plus 1.0.0 really used, 0 when shroudtopia.json names none.
        std::uint32_t LegacyKey(const std::wstring& legacyPath)
        {
            std::string bytes;
            Json root;
            if (legacyPath.empty() || ReadFileBytes(legacyPath, bytes) != ReadResult::Ok || !ParseJson(bytes, root))
                return 0;
            const Json* const mods = root.Find("mods");
            const Json* const minimap = mods != nullptr ? mods->Find("minimap_mod") : nullptr;
            if (minimap == nullptr)
                return 0;
            const auto key = [minimap](const char* name) {
                const Json* const value = minimap->Find(name);
                return value != nullptr && value->IsString() ? ParseKeyName(value->text) : 0u;
            };
            const std::uint32_t loot = key("loot_menu_key"), toggle = key("toggle_key");
            if (IsAllowedMenuKey(loot) && loot != toggle)
                return loot;
            return toggle == VK_F9 ? static_cast<std::uint32_t>(VK_F8) : 0u;   // F9 was the minimap's own key
        }
    }

    MenuConfig LoadMenuConfig(const std::wstring& path, const std::wstring& legacyPath, void (*log)(const char*))
    {
        MenuConfig config;
        config.menuVk = VK_F9;
        std::string bytes;
        const ReadResult read = ReadFileBytes(path, bytes);
        if (read != ReadResult::Missing)
        {
            const char* const problem = read == ReadResult::Failed ? "cannot be read" : Read(bytes, config, log);
            if (problem != nullptr)
                log((std::string("[Loot] menu | loot_menu.json: ") + problem + "; using F9 in this session, file unchanged").c_str());
            return config;
        }

        const std::uint32_t legacy = LegacyKey(legacyPath);
        if (legacy != 0)
            config.menuVk = legacy;
        Json root = Json::Object();
        root.Set("schema", Json::Number(kSchema));
        root.Set("menu_key", Json::String(KeyConfigName(config.menuVk)));
        root.Set("position", Json::String(kPositionNames[static_cast<std::size_t>(config.position)]));
        root.Set("migrated_from", Json::String(legacy != 0 ? "minimap_mod" : "default"));
        const bool written = WriteFileAtomic(path, WriteJson(root));
        log(("[Loot] menu | menu_key=" + KeyConfigName(config.menuVk) + (legacy != 0 ? " taken from the old minimap settings" : " (default)") +
            (written ? "" : "; loot_menu.json could not be written")).c_str());
        WarnSharedKey(config.menuVk, log);
        return config;
    }

    bool ReloadMenuConfig(const std::wstring& path, MenuConfig& config, void (*log)(const char*))
    {
        std::string bytes;
        const ReadResult read = ReadFileBytes(path, bytes);
        if (read == ReadResult::Missing)
            return false;
        const char* const problem = read == ReadResult::Failed ? "cannot be read" : Read(bytes, config, log);
        if (problem != nullptr)
            log((std::string("[Loot] menu | loot_menu.json: ") + problem + "; keeping the current values").c_str());
        return problem == nullptr;
    }
}
