// Offline check: does loot_mod find its game code in a given enshrouded.exe?
//
// It maps the exe file as an image (sections only, never LoadLibrary), runs the same
// LootPlan::ResolvePlan that the mod runs in game, and prints what resolved. Use it after a
// game update, before you start the game with the new build. It reads the file only.
//
// Build (x64 Native Tools prompt, repository root):
//   cl /nologo /O2 /EHsc /W4 /std:c++17 /I src /I include tools\plan_check.cpp src\loot\loot_plan.cpp
//      /Fe:build\tests\plan_check.exe
// Run:
//   build\tests\plan_check.exe "<Enshrouded folder>\enshrouded.exe"
// Exit code 0: every feature resolved (sites 8/8, helpers 13/13, no conflict). 1: something did
// not resolve; the mod would switch the rows that need it off (see the printed messages). 2: the
// file could not be read or is not an x64 PE image.

#include "loot/loot_plan.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
    bool ReadWholeFile(const char* path, std::vector<std::uint8_t>& out)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
            return false;
        out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        return !out.empty();
    }

    bool MapImage(const std::vector<std::uint8_t>& file, std::vector<std::uint8_t>& image, MinimapImage::ImageView& view)
    {
        if (file.size() < 0x400)
            return false;
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 ||
            static_cast<std::size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > file.size())
            return false;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data() + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
            return false;
        if (nt->OptionalHeader.SizeOfHeaders > file.size() || nt->OptionalHeader.SizeOfHeaders > nt->OptionalHeader.SizeOfImage)
            return false;
        image.assign(nt->OptionalHeader.SizeOfImage, 0);
        std::memcpy(image.data(), file.data(), nt->OptionalHeader.SizeOfHeaders);
        const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
        for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        {
            const std::size_t n = (std::min)(section[i].SizeOfRawData, section[i].Misc.VirtualSize);
            if (section[i].PointerToRawData + n > file.size() || section[i].VirtualAddress + n > image.size())
                return false;
            std::memcpy(image.data() + section[i].VirtualAddress, file.data() + section[i].PointerToRawData, n);
        }
        view.bytes = image.data();
        view.size = image.size();
        view.runtimeBase = nt->OptionalHeader.ImageBase;
        return true;
    }

    const char* const kFeatureNames[LootPlan::kFeatureCount] = {
        "entry  (magnet entry hook: every row)",
        "loose  (rows 1 and 2: loose items)",
        "pass   (rows 3, 4 and the wild plants of row 1)",
        "lock   (row 4: chest locks)",
        "prompt (optional: hide the hold-E prompt)",
        "body   (row 3: checks before every corpse)",
        "roll   (row 4: random loot proven)",
    };
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::printf("usage: plan_check <path to enshrouded.exe>\n");
        return 2;
    }
    std::vector<std::uint8_t> file, image;
    MinimapImage::ImageView view;
    if (!ReadWholeFile(argv[1], file))
    {
        std::printf("cannot read '%s'\n", argv[1]);
        return 2;
    }
    if (!MapImage(file, image, view))
    {
        std::printf("'%s' is not an x64 PE image\n", argv[1]);
        return 2;
    }
    std::printf("exe: %zu bytes\n", file.size());

    LootPlan::Plan plan;
    LootPlan::ResolvePlan(view, plan);

    std::printf("sites=%d/%d helpers=%d/%d conflict=%s\n", plan.sitesResolved, static_cast<int>(LootPlan::kSiteCount),
        plan.helpersResolved, static_cast<int>(LootPlan::kHelperCount), plan.conflict ? "yes" : "no");
    if (plan.conflict)
        std::printf("  conflict: %s\n", plan.conflictMessage);
    bool all = !plan.conflict;
    for (int f = 0; f < LootPlan::kFeatureCount; ++f)
    {
        const bool ok = (plan.okFeatures & (1u << f)) != 0;
        all = all && ok;
        std::printf("  %-4s %s\n", ok ? "ok" : "FAIL", kFeatureNames[f]);
        if (!ok && plan.failMessage[f][0] != 0)
            std::printf("       %s\n", plan.failMessage[f]);
    }
    std::printf("magnet=0x%llX call=0x%llX worldTracking=%d rights=%d rightsTest=%d slots=%d sceneIds=%d\n",
        static_cast<unsigned long long>(plan.magnet), static_cast<unsigned long long>(plan.magnetCallSite),
        plan.worldTracking ? 1 : 0, plan.rightsHelper != 0 ? 1 : 0, plan.rightsTest ? 1 : 0, plan.slotLayout ? 1 : 0,
        plan.sceneIds ? 1 : 0);
    std::printf("extras: ray=%s (0x%llX, 0x%llX) partial=%s (0x%llX)\n", plan.raySites ? "ok" : "FAIL",
        static_cast<unsigned long long>(plan.extras[LootPlan::kExtraRayPlayer].rva),
        static_cast<unsigned long long>(plan.extras[LootPlan::kExtraRayItem].rva), plan.partialSite ? "ok" : "FAIL",
        static_cast<unsigned long long>(plan.extras[LootPlan::kExtraPartial].rva));
    std::printf(all ? "result: every feature resolved\n" : "result: NOT every feature resolved - the mod turns the affected rows off\n");
    return all ? 0 : 1;
}
