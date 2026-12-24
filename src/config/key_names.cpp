#include "config/key_names.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace LootConfig
{
    namespace
    {
        struct NamedKey
        {
            const char* name;                            // as compared: lower case letters and digits only
            std::uint32_t vk;
            const char* configName;                      // set on the first entry of each key
        };
        constexpr NamedKey kNamedKeys[] = {
            { "insert", VK_INSERT, "Insert" }, { "ins", VK_INSERT, nullptr },
            { "delete", VK_DELETE, "Delete" }, { "del", VK_DELETE, nullptr },
            { "home", VK_HOME, "Home" }, { "end", VK_END, "End" },
            { "pageup", VK_PRIOR, "PageUp" }, { "pgup", VK_PRIOR, nullptr },
            { "pagedown", VK_NEXT, "PageDown" }, { "pgdn", VK_NEXT, nullptr },
            { "backspace", VK_BACK, "Backspace" },
            { "numpadmultiply", VK_MULTIPLY, "NumpadMultiply" }, { "numpadstar", VK_MULTIPLY, nullptr },
            { "multiply", VK_MULTIPLY, nullptr }, { "asterisk", VK_MULTIPLY, nullptr }, { "star", VK_MULTIPLY, nullptr },
        };
    }

    std::uint32_t ParseKeyName(const std::string& name)
    {
        std::string n;
        for (char ch : name)
        {
            if (ch >= 'A' && ch <= 'Z')
                ch = static_cast<char>(ch - 'A' + 'a');
            if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'))
                n.push_back(ch);
        }
        if (n.size() >= 2 && n.size() <= 3 && n[0] == 'f' && n[1] >= '1' && n[1] <= '9' && (n.size() == 2 || (n[2] >= '0' && n[2] <= '9')))
        {
            const int number = n.size() == 2 ? n[1] - '0' : (n[1] - '0') * 10 + (n[2] - '0');
            return number <= 24 ? static_cast<std::uint32_t>(VK_F1 + number - 1) : 0;
        }
        for (const NamedKey& key : kNamedKeys)
            if (n == key.name)
                return key.vk;
        return 0;
    }

    bool IsAllowedMenuKey(std::uint32_t vk)
    {
        return vk != VK_F1 && vk != VK_F12 && vk != VK_MULTIPLY && !KeyConfigName(vk).empty();
    }

    std::string KeyConfigName(std::uint32_t vk)
    {
        if (vk >= VK_F1 && vk <= VK_F24)
            return "F" + std::to_string(vk - VK_F1 + 1);
        for (const NamedKey& key : kNamedKeys)
            if (key.vk == vk)
                return key.configName;
        return {};
    }
}
