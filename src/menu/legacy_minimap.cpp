#include "menu/legacy_minimap.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <string>

namespace LegacyMinimap
{
    bool IsRunning(std::uint32_t nowMs)
    {
        constexpr LONG kMagic = 0x54534C45, kLayout = 4;
        constexpr std::size_t kMagicIndex = 0, kLayoutIndex = 1, kHeartbeatIndex = 92 / sizeof(LONG);   // minimapHeartbeat
        constexpr std::int32_t kFreshMs = 3000;

        const std::wstring name = L"Local\\EmbervaleLootState-" + std::to_wstring(GetCurrentProcessId());
        const HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
        if (mapping == nullptr)
            return false;
        bool running = false;
        if (const void* const view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 256))
        {
            const volatile LONG* const block = static_cast<const volatile LONG*>(view);
            const LONG heartbeat = block[kHeartbeatIndex];
            const std::int32_t age = static_cast<std::int32_t>(nowMs - static_cast<std::uint32_t>(heartbeat));   // may be written after nowMs
            running = block[kMagicIndex] == kMagic && block[kLayoutIndex] == kLayout && heartbeat != 0 && age > -1000 && age < kFreshMs;
            UnmapViewOfFile(view);
        }
        CloseHandle(mapping);
        return running;
    }
}
