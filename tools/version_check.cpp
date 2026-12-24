// version_check - prints the version that a built loot_mod.dll reports to Shroudtopia (GetMetaData).
// build-release.ps1 compares it with assets/loot_mod/mod.json. Loading the DLL starts nothing: its
// worker and its patches come with Activate.
//
// Usage: version_check.exe <full path of loot_mod.dll>

#include <windows.h>

#include <cstdio>

#include "shroudtopia.h"

int wmain(int argc, wchar_t** argv)
{
    const HMODULE dll = argc == 2 ? LoadLibraryExW(argv[1], nullptr, LOAD_WITH_ALTERED_SEARCH_PATH) : nullptr;
    if (dll == nullptr)
    {
        std::fprintf(stderr, "usage: version_check.exe <full path of loot_mod.dll> (error %lu)\n", GetLastError());
        return 2;
    }
    const auto create = reinterpret_cast<Mod* (*)()>(GetProcAddress(dll, "CreateModInstance"));
    if (create == nullptr || GetProcAddress(dll, "EslModOpen") == nullptr)
    {
        std::fprintf(stderr, "an entry is missing: CreateModInstance or EslModOpen\n");
        return 1;
    }
    const ModMetaData data = create()->GetMetaData();
    std::printf("%s %s\n", data.name.c_str(), data.version.c_str());
    return 0;
}
