// Offline tests for the loot mod core (docs/loot-menu.md 2.7).
//
// Build (x64 Native Tools prompt, repository root):
//   cl /nologo /O2 /EHsc /W4 /std:c++17 /I src /I include tests\loot_core_test.cpp src\loot\loot_plan.cpp
//      src\loot\loot_magnet.cpp src\loot\loot_interact.cpp src\loot\loot_settings.cpp src\loot\loot_patch.cpp
//      src\loot\loot_mode.cpp src\loot\loot_identity.cpp src\loot\loot_engine.cpp tests\stubs\settings_v1.cpp
//      tests\stubs\corpse_rules_v1.cpp
//      /Fe:build\tests\loot_core_test.exe
// Run:
//   build\tests\loot_core_test.exe <exe of 27093864> --prev <exe of 27063612> --prev <exe of 27054636>
//      --old <exe of 26430625> --client <exe of 27234833> --client <exe of 27410447>
//      --server <enshrouded_server.exe of 27410843> [--alc <folder>]
// All seven copies are needed (checked by SHA256): if one is missing or wrong, the run fails. The
// two --prev are taken in this order. Every supported build gets the same tests (kBuilds); the old
// one must resolve nothing. Only with
// --no-exe (and no path) are the parts that need them skipped, and the run says that this is not
// enough for a release. --alc: AutolootCoop's live bytes (rva_*.bin), only used in the old exe and
// required with it; the default is <old exe>\..\..\alc\rpm\live. tools\lootdata\chest_components.tsv
// is found from the current folder or from the test exe in build\tests, and is required. The exes
// are loaded as file images (sections mapped), never with LoadLibrary. Nothing here touches the game
// process.

#include "loot/loot_engine.h"
#include "loot/loot_identity.h"
#include "loot/loot_interact.h"
#include "loot/loot_magnet.h"
#include "loot/loot_mode.h"
#include "loot/loot_patch.h"
#include "loot/loot_plan.h"
#include "loot/loot_settings.h"
#include "loot/loot_tables.h"

#include "menu/menu_state.h"
#include "rework/local_player_layout.h"
#include "stubs/corpse_rules_v1.h"
#include "stubs/settings_v1.h"

#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <regex>
#include <string>
#include <thread>
#include <vector>

// The import of this program for the clock that the hooks read (FakeTicks).
extern "C" DWORD(WINAPI* __imp_GetTickCount)();

namespace
{
    int g_checks = 0;
    int g_failures = 0;

#define CHECK(cond, ...)                                                                    \
    do                                                                                      \
    {                                                                                       \
        ++g_checks;                                                                         \
        if (!(cond))                                                                        \
        {                                                                                   \
            ++g_failures;                                                                   \
            std::printf("FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond);                    \
            std::printf(__VA_ARGS__);                                                       \
            std::printf("\n");                                                              \
        }                                                                                   \
    } while (0)

// In the fake game, called thousands of times: only a failure counts.
#define REQUIRE(cond, ...)                                                                  \
    do                                                                                      \
    {                                                                                       \
        if (!(cond))                                                                        \
        {                                                                                   \
            ++g_failures;                                                                   \
            std::printf("FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond);                    \
            std::printf(__VA_ARGS__);                                                       \
            std::printf("\n");                                                              \
        }                                                                                   \
    } while (0)

    // The exe copies: the supported builds (kBuilds), and 26430625, where nothing may resolve.
    const char* kOldExe = "5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77";
    // Only for the site of our own player: two later clients, and the server of build 27410843.
    const struct FocusBuild
    {
        const char* name;
        const char* sha256;
        std::uint64_t function; // client_player_focus
    } kFocusBuilds[] = { { "27234833", "598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6", 0x2B8100 },
        { "27410447", "189a2b130a91ebcd87a5735c48e54ec6f6e29f8c91db6d49c3fece672add8478", 0x2B8100 } };
    const char* kServerExe = "8fbc801bcbe6645cf0a37f8f98a7d9352e475506bb7118640f55e9037814a427";

    // What differs between the supported builds. The hotfix 27063612 left the code below 0x816700
    // where it was (the magnet, the HUD, E, the roll, the pickup resolver, the rights function).
    // The update 27093864 moved all of that code (0x1EA730 to 0x84C1B0) by +0x130 and changed
    // none of it. So the tests write out those RVAs as they are on 27063612 and 27054636, and At()
    // moves them to the build. Code from 0x816700 on and .rdata moved by other amounts.
    struct Build
    {
        const char* name;
        const char* sha256;
        std::int64_t shift;                           // of the code from 0x1EA730 to 0x816700, against 27063612
        std::uint64_t descriptor;                    // player_control_action_sequence
        std::uint8_t box[4];                          // the box disp32 at 0x2F49C3
        std::uint64_t boxConstant, otherConstant;     // its 7.0, and another float constant
        std::uint64_t pickupHash;                     // the query hash global
        std::uint64_t helpers[LootPlan::kHelperTotal];
        std::uint64_t hostGroup;                      // 302AF18F 3F: the first group of every hosted game
        std::uint64_t guidGetter;                     // the template GUID getter (32 bytes)
        std::uint64_t placedIds;                      // the code that makes the ids of placed entities
        std::uint64_t spare;                          // code after hasComponent that no pattern needs
        std::uint64_t rdataBegin, rdataEnd;
        // Type data: InventorySetup, InteractionOfferRuntime, RandomLootLock, Inventory, ItemStack,
        // ItemData, RuntimePickupItem, DynamicRuntimePickupItem, PickupItemData, InteractionLock,
        // DynamicInteractionLock, and DestroyOnLoot (which the plan does not check).
        std::uint64_t inventorySetup, offer, randomLootLock, inventory, itemStack, itemData, pickup, dynamicPickup, pickupData,
            lock, dynamicLock, otherType;

        // An RVA of that code on 27063612, on this build.
        std::uint32_t At(std::uint32_t rva) const { return static_cast<std::uint32_t>(rva + shift); }
    };

    // [0] is the release build: its plan drives the stub tests. The others come with --prev, in order.
    const Build kBuilds[] = {
        { "27093864", "12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33", 0x130, 0x1E58C00, { 0xD5, 0x10, 0x11, 0x01 },
            0x1405BCC, 0x140165C, 0x155A838,
            { 0x9E52B0, 0x9B8FC0, 0x9C5F30, 0x9C63D0, 0x9CB7B0, 0x2C33F0, 0x9CA150, 0x9CBD60, 0x967C20, 0x21B9E0, 0x9D7DE0, 0x9C6690,
                0x9CE430, 0x2B1BA0, 0x2B61D0, 0x2C5170, 0x220A90 },
            0x85AE56, 0x9C6810, 0x9D940C, 0x9D94E0, 0x13FE000, 0x201402E, 0x1AB8740, 0x1AB4BD0, 0x1A938E0, 0x1AB8B60, 0x1714A70,
            0x1714070, 0x1AB9CD0, 0x19BA9D0, 0x19B8480, 0x1AB4E60, 0x1972560, 0x1ABA240 },
        { "27063612", "20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d", 0, 0x1E59C00, { 0x05, 0x22, 0x11, 0x01 },
            0x1406BCC, 0x140265C, 0x155B838,
            { 0x9E4F70, 0x9B8C80, 0x9C5BF0, 0x9C6090, 0x9CB470, 0x2C32C0, 0x9C9E10, 0x9CBA20, 0x967B20, 0x21B8B0, 0x9D7AA0, 0x9C6350,
                0x9CE0F0, 0x2B1A70, 0x2B60A0, 0x2C5040, 0x220960 },
            0x85AD56, 0x9C64D0, 0x9D90CC, 0x9D91A0, 0x13FF000, 0x201512E, 0x1AB9740, 0x1AB5BD0, 0x1A948E0, 0x1AB9B60, 0x1715A70,
            0x1715070, 0x1ABACD0, 0x19BB9D0, 0x19B9480, 0x1AB5E60, 0x1973560, 0x1ABB240 },
        { "27054636", "9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c", 0, 0x1E584B0, { 0x05, 0x12, 0x11, 0x01 },
            0x1405BCC, 0x140165C, 0x155A838,
            { 0x9E5000, 0x9B8D10, 0x9C5C80, 0x9C6120, 0x9CB500, 0x2C32C0, 0x9C9EA0, 0x9CBAB0, 0x967BB0, 0x21B8B0, 0x9D7B30, 0x9C63E0,
                0x9CE180, 0x2B1A70, 0x2B60A0, 0x2C5040, 0x220960 },
            0x85AD96, 0x9C6560, 0x9D915C, 0x9D9230, 0x13FE000, 0x20139BE, 0x1AB7780, 0x1AB3D10, 0x1A92E10, 0x1AB7B40, 0x17143C0,
            0x17137D0, 0x1AB8CF0, 0x19B9CB0, 0x19B7B60, 0x1AB3F90, 0x1971480, 0x1AB92D0 },
    };

    // ---- the player of the tests ----

    // The policy is the client's own (LootIdentity::ClientPolicy) with the values the worker
    // publishes, so the tests set these. World 1 and player 5 unless a test says otherwise.
    using LootIdentity::g_chestRadius;
    using LootIdentity::g_corpseDelayMs;
    using LootIdentity::g_corpseRadius;
    using LootIdentity::g_dropsRadius;
    using LootIdentity::g_effective;
    using LootIdentity::g_groundRadius;
    using LootIdentity::g_localIdentity;
    using LootIdentity::g_uiOpen;
    using LootIdentity::PackIdentity;
    constexpr std::uint64_t kMe = PackIdentity(1, 5);
    const LootFilter::ItemFilter g_emptyList;
    const LootFilter::ItemFilter* g_itemList = &g_emptyList;

    LootFilter::ItemFilter ListOf(std::uint32_t id)
    {
        LootFilter::ItemFilter list;
        CHECK(LootFilter::Build(list, &id, 1, 1), "list");
        return list;
    }

    struct SeenBy
    {
        std::uint32_t player, item;
        std::uint8_t verdict;
    };
    std::vector<SeenBy> g_seenBy;

    void NoteSeenBy(std::uint32_t player, const LootEngine::SeenItem& item) { g_seenBy.push_back({ player, item.itemId, item.verdict }); }

    LootInteract::PlayerState& Me() { return LootInteract::g_players[0]; } // the only one on a client
    void ResetPassState() { LootInteract::ResetPlayers(); }

    // GetTickCount of the hooks and of this program, while it lives: a busy PC changes nothing then.
    struct FakeTicks
    {
        static DWORD now;
        FakeTicks()
        {
            now = GetTickCount() - 86400000u; // behind the real clock, so that time never goes back afterwards
            real = __imp_GetTickCount;
            Set(&Now);
        }
        ~FakeTicks() { Set(real); }

    private:
        static DWORD WINAPI Now() { return now; }
        static void Set(DWORD(WINAPI* function)())
        {
            DWORD old = 0;
            CHECK(VirtualProtect(&__imp_GetTickCount, sizeof(void*), PAGE_READWRITE, &old), "import table");
            __imp_GetTickCount = function;
        }
        DWORD(WINAPI* real)();
    };
    DWORD FakeTicks::now = 0;

    // The interact key and the option "auto-collect", as the magnet finds them (CONTRACTS.md 8.4).
    struct FakeInput
    {
        std::uint8_t options[0x600] = {};
        bool held = false;
        bool fault = false;
        int asked = 0;
    };
    FakeInput g_input;
    bool FakeKeyHeld(const void* input, std::uint8_t key)
    {
        ++g_input.asked;
        if (input != &g_input || key != LootPlan::kInteractKey || g_input.fault)
            *static_cast<volatile int*>(nullptr) = 1;
        return g_input.held;
    }
    void SetGameFns(LootRuntime::GameFns fns)
    {
        fns.keyHeld = &FakeKeyHeld;
        LootRuntime::g_fns = fns;
    }
    void SetInput(std::uint8_t* record)
    {
        LootRuntime::g_offsets.playerOptions = 0x80;
        LootRuntime::g_offsets.autoCollect = 0x5B8;
        LootRuntime::g_offsets.keyInput = 0x2F8;
        const void* options = g_input.options;
        const void* input = &g_input;
        std::memcpy(record + 0x80, &options, 8);
        std::memcpy(record + 0x2F8, &input, 8);
    }

    // ---- file image ----

    bool ReadFile(const std::string& path, std::vector<std::uint8_t>& out)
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
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return false;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data() + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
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

    std::string Sha256(const std::vector<std::uint8_t>& data)
    {
        std::uint8_t hash[32] = {};
        std::string out;
        if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(data.data()), static_cast<ULONG>(data.size()), hash,
                sizeof(hash)) != 0)
            return out;
        char text[3];
        for (std::uint8_t byte : hash)
        {
            std::snprintf(text, sizeof(text), "%02x", byte);
            out += text;
        }
        return out;
    }

    // A missing or wrong exe is a failure.
    bool LoadExe(const char* what, const std::string& path, const char* sha256, std::vector<std::uint8_t>& image, MinimapImage::ImageView& view)
    {
        std::vector<std::uint8_t> file;
        const bool ok = ReadFile(path, file) && Sha256(file) == sha256 && MapImage(file, image, view);
        CHECK(ok, "%s: '%s' (%zu bytes) is missing or not the file with SHA256 %s", what, path.c_str(), file.size(), sha256);
        if (ok)
            std::printf("%s: %s (%zu bytes)\n", what, path.c_str(), file.size());
        return ok;
    }

    std::uint32_t ReadU32(const MinimapImage::ImageView& v, std::uint64_t rva)
    {
        std::uint32_t value = 0;
        v.ReadRva(rva, value);
        return value;
    }

    // ---- plan (2.0.1, 2.1, 2.2.2, 9.11) ----

    void TestPlan(const Build& b, const MinimapImage::ImageView& image)
    {
        using namespace LootPlan;
        Plan plan;
        ResolvePlan(image, plan);
        CHECK(!plan.conflict, "conflict on the vanilla exe: %s", plan.conflictMessage);
        for (int i = 0; i < kFeatureCount; ++i)
            CHECK(plan.failMessage[i][0] == 0, "feature %d failed: %s", i, plan.failMessage[i]);
        CHECK(plan.okFeatures == 0x7F && plan.failedFeatures == 0 && plan.slotLayout && plan.sceneIds && plan.rightsTest,
            "features 0x%X, slot layout %d, placed ids %d, rights test %d", plan.okFeatures, plan.slotLayout ? 1 : 0, plan.sceneIds ? 1 : 0,
            plan.rightsTest ? 1 : 0);
        CHECK(plan.systemFunction == b.At(0x2DFC40), "system 0x%llX", plan.systemFunction);
        CHECK(plan.systemDescriptor == b.descriptor, "descriptor 0x%llX", plan.systemDescriptor);
        CHECK(plan.magnet == b.At(0x2F4960), "magnet 0x%llX", plan.magnet);
        CHECK(plan.magnetCallSite == b.At(0x2E146E), "call site 0x%llX", plan.magnetCallSite);
        CHECK(plan.hudFunction == b.At(0x2BB1F0), "hud 0x%llX", plan.hudFunction);

        const struct { int site; std::uint64_t rva; int length; std::uint64_t root; } sites[] = {
            { kSiteEntry, b.At(0x2F4960), 12, b.At(0x2F4960) }, { kSiteBox, b.At(0x2F49C3), 4, b.At(0x2F4960) }, { kSiteHookA, b.At(0x2F4F1B), 22, b.At(0x2F4960) },
            { kSiteHookB, b.At(0x2F52B8), 9, b.At(0x2F4960) }, { kSiteHookN, b.At(0x2F52E2), 10, b.At(0x2F4960) }, { kSitePrompt, b.At(0x2BE71B), 1, b.At(0x2BB1F0) },
            { kSiteQueryList, b.At(0x2F4B4B), 0, b.At(0x2F4960) }, { kSiteListRelease, b.At(0x2F57C1), 0, b.At(0x2F4960) } };
        for (const auto& s : sites)
        {
            CHECK(plan.sites[s.site].rva == s.rva, "site %d rva 0x%llX want 0x%llX", s.site, plan.sites[s.site].rva, s.rva);
            CHECK(plan.sites[s.site].length == s.length, "site %d length %d", s.site, plan.sites[s.site].length);
            CHECK(plan.sites[s.site].functionRoot == s.root, "site %d root 0x%llX", s.site, plan.sites[s.site].functionRoot);
        }
        CHECK(plan.sitesResolved == 8, "sites %d/8", plan.sitesResolved);
        CHECK(plan.sites[kSiteEntry].writeLength == 9 && plan.sites[kSiteHookA].writeLength == 8 && plan.sites[kSiteHookB].writeLength == 9 &&
                plan.sites[kSiteHookN].writeLength == 10 && plan.sites[kSiteBox].writeLength == 4 && plan.sites[kSitePrompt].writeLength == 1,
            "write lengths");

        // Vanilla bytes (2.0.1, 2.1.1-2.1.5).
        const std::uint8_t entry[12] = { 0x88, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x57 };
        CHECK(std::memcmp(plan.sites[kSiteEntry].vanilla, entry, 12) == 0, "entry bytes");
        CHECK(std::memcmp(plan.sites[kSiteBox].vanilla, b.box, 4) == 0, "box disp32");
        const std::uint8_t hookA[22] = { 0xF3, 0x0F, 0x5C, 0xC6, 0x41, 0x0F, 0x28, 0xFB, 0xF3, 0x0F, 0x5F, 0xF8, 0x41, 0x0F, 0x2F, 0xFD, 0x0F, 0x87, 0x89, 0x07, 0x00, 0x00 };
        CHECK(std::memcmp(plan.sites[kSiteHookA].vanilla, hookA, 22) == 0, "hook A bytes");
        const std::uint8_t hookB[9] = { 0x0F, 0x2F, 0xF8, 0x0F, 0x87, 0xF9, 0x03, 0x00, 0x00 };
        CHECK(std::memcmp(plan.sites[kSiteHookB].vanilla, hookB, 9) == 0, "hook B bytes");
        const std::uint8_t hookN[10] = { 0x44, 0x0F, 0x2F, 0xE7, 0x0F, 0x86, 0xA7, 0x00, 0x00, 0x00 };
        CHECK(std::memcmp(plan.sites[kSiteHookN].vanilla, hookN, 10) == 0, "hook N bytes");
        CHECK(plan.sites[kSitePrompt].vanilla[0] == 0x74, "prompt byte 0x%02X", plan.sites[kSitePrompt].vanilla[0]);
        CHECK(ReadU32(image, b.At(0x2F52EC)) == 0x68838B48 && ReadU32(image, b.At(0x2F52EF)) == 0x568, "take bytes mov rax,[rbx+568h]");

        // Branch targets (2.1.2-2.1.4).
        CHECK(plan.skipTarget == b.At(0x2F56BA), "skip 0x%llX", plan.skipTarget);
        CHECK(plan.hookAContinue == b.At(0x2F4F31), "A continue 0x%llX", plan.hookAContinue);
        CHECK(plan.hookBContinue == b.At(0x2F52C1), "B continue 0x%llX", plan.hookBContinue);
        CHECK(plan.hookBAfterGate == b.At(0x2F52CE) && plan.gateSlot == 0x5C8, "B after the collect gate 0x%llX, slot 0x%X", plan.hookBAfterGate,
            plan.gateSlot);
        {
            const std::uint8_t gate[13] = { 0x80, 0xBD, 0xC8, 0x05, 0x00, 0x00, 0x00, 0x0F, 0x84, 0xEC, 0x03, 0x00, 0x00 };
            const std::uint8_t* code = image.At(plan.hookBContinue, sizeof(gate));
            CHECK(code != nullptr && std::memcmp(code, gate, sizeof(gate)) == 0, "exactly the gate lies between 0x2F52C1 and 0x2F52CE");
        }
        CHECK(plan.gateHelper == b.At(0x2C2540), "the gate's argument comes from 0x%llX", plan.gateHelper);
        // Job frame (9.9): decoded offsets, and what depends on them.
        CHECK(plan.frameRole == 0xA1 && plan.frameTick == 0x6C && plan.frameSim == 0x30 && plan.worldTracking, "frame role 0x%X tick 0x%X sim 0x%X",
            plan.frameRole, plan.frameTick, plan.frameSim);
        LocalPlayerLayout::Layout local;
        const std::uint64_t camera = MinimapImage::FindNamedSystemFunctionRva(image, "player_camera_transform");
        CHECK(camera == b.At(0x2BA6C0) && LocalPlayerLayout::Decode(image, camera, local) && local.entityList == 0x838,
            "local player filter of the camera system: function 0x%llX, entity list 0x%X", camera, local.entityList);
        CHECK(local.entityIdHelper == plan.helpers[kHelperPlayerId],
            "the camera system and the magnet get their player ids from the same helper (0x%llX)", local.entityIdHelper);
        CHECK(!LocalPlayerLayout::Decode(image, plan.magnet, local) && local.entityList == 0, "another function is refused");
        CHECK(plan.nearTake == b.At(0x2F52EC), "take 0x%llX", plan.nearTake);
        CHECK(plan.nearPull == b.At(0x2F5393), "pull 0x%llX", plan.nearPull);
        CHECK(plan.boxConstant == b.boxConstant, "box constant 0x%llX", plan.boxConstant);
        CHECK(plan.pickupHashGlobal == b.pickupHash, "pickup hash 0x%llX", plan.pickupHashGlobal);
        CHECK(plan.positionScale == std::ldexp(1.0f, -32) && plan.playerPosOffset == 0x28, "position scale / offset");
        CHECK(plan.nearRange == 0.5f && plan.holdRange == 3.5f && plan.passiveRange == 1.75f, "ranges %g %g %g", plan.nearRange,
            plan.holdRange, plan.passiveRange);

        // Helpers (2.7), the function that reads the pickup data, and the one that reads the rights.
        for (int i = 0; i < kHelperTotal; ++i)
            CHECK(plan.helpers[i] == b.helpers[i], "helper %d 0x%llX want 0x%llX", i, plan.helpers[i], b.helpers[i]);
        CHECK(plan.helpersResolved == 13, "helpers %d/13", plan.helpersResolved);
        CHECK(plan.pickupResolver == b.At(0x3BB9B0) && plan.rightsHelper == b.At(0x3BD4E0), "pickup data 0x%llX, rights 0x%llX", plan.pickupResolver,
            plan.rightsHelper);

        // Record offsets (2.7) from code anchors and descriptor slot names.
        const RecordOffsets& o = plan.offsets;
        const struct { std::uint32_t got, want; const char* name; } offsets[] = {
            { o.basicPlayerInfos, 0x3C8, "BasicPlayerInfos" }, { o.entityGrid, 0x408, "ecs::EntityGrid" },
            { o.interactionLock, 0x458, "InteractionLock" }, { o.movementColliderCfg, 0x460, "MovementColliderConfig" },
            { o.pickupItemStatic, 0x468, "RuntimePickupItem" }, { o.areaLoot, 0x470, "AreaLoot" },
            { o.areaLootOverride, 0x478, "AreaLootOverride" }, { o.currentTransform, 0x480, "CurrentTransform" },
            { o.despawnLink, 0x488, "DespawnLink" }, { o.dynInteractionLock, 0x498, "DynamicInteractionLock" },
            { o.offer, 0x4A0, "InteractionOfferRuntime" }, { o.knowledgeTrigger, 0x4B0, "KnowledgeTrigger" },
            { o.pickupItemDynamic, 0x4D0, "DynamicRuntimePickupItem" }, { o.velocity, 0x4E0, "Velocity" }, { o.actor, 0x4E8, "Actor" },
            { o.inventory, 0x510, "Inventory" }, { o.inventorySetup, 0x520, "InventorySetup" },
            { o.acceptEvent, 0x550, "AcceptOfferedInteractionEvent" }, { o.inventoryFull, 0x560, "InventoryFull" },
            { o.lootEvent, 0x568, "LootInteractionEvent" } };
        for (const auto& e : offsets)
        {
            CHECK(e.got == e.want, "offset %s 0x%X want 0x%X", e.name, e.got, e.want);
            char name[96];
            CHECK(RecordNameForOffset(image, plan.systemDescriptor, 0x3B8, e.want, name, sizeof(name)) && std::strcmp(name, e.name) == 0,
                "slot name at 0x%X is '%s', want '%s'", e.want, name, e.name);
        }
        CHECK(o.currentTransform - o.areaLootOverride == 8, "AreaLootOverride/CurrentTransform adjacent");
        // The disp32s at 0x2F4D37+3 and 0x2F4DC5+3 are the code anchors of 0x478/0x480.
        CHECK(ReadU32(image, b.At(0x2F4D37) + 3) == 0x478 && ReadU32(image, b.At(0x2F4DC5) + 3) == 0x480, "ALO/CT code anchors");
        // E reads the offer and both locks from the same slots (0x2C81EC, 0x2C81FF, 0x2C8263).
        CHECK(ReadU32(image, b.At(0x2C81EC) + 3) == 0x4A0 && ReadU32(image, b.At(0x2C81FF) + 3) == 0x498 && ReadU32(image, b.At(0x2C8263) + 3) == 0x458,
            "offer and locks in E's code: 0x%X 0x%X 0x%X", ReadU32(image, b.At(0x2C81EC) + 3), ReadU32(image, b.At(0x2C81FF) + 3),
            ReadU32(image, b.At(0x2C8263) + 3));

        // List lifetime (2.2.2): construction and release exactly as the magnet does it.
        const ListLayout& l = plan.list;
        CHECK(l.frameOffset == 0x2A0 && l.dataOffset == 0 && l.countOffset == 8 && l.capacityOffset == 0x10 && l.allocFnOffset == 0x18 &&
                l.zeroOffset == 0x20 && l.inlineOffset == 0x28 && l.inlineCapacity == 0x20,
            "list layout frame 0x%X", l.frameOffset);

        // pdata gates (2.0 step 5): the magnet's chunks chain back to it.
        CHECK(MinimapImage::IsFunctionStartRva(image, b.At(0x2F4960)), "magnet is a primary function start");
        for (std::uint64_t chunk : { b.At(0x2F4996u), b.At(0x2F4C54u), b.At(0x2F5751u), b.At(0x2F5776u) })
            CHECK(MinimapImage::FunctionRootRva(image, chunk) == b.At(0x2F4960), "chunk 0x%llX root", chunk);
        CHECK(MinimapImage::FunctionRootRva(image, b.At(0x2BE71B)) == b.At(0x2BB1F0), "HUD root");

        // Hashes (2.7): FNV-1a 32 of "keen::ecs::<Name>".
        CHECK(Fnv1a32("keen::ecs::RuntimePickupItem") == kHashRuntimePickupItem && ReadU32(image, b.pickupHash) == kHashRuntimePickupItem,
            "RuntimePickupItem hash");
        CHECK(Fnv1a32("keen::ecs::Inventory") == kHashInventory, "Inventory hash");
        CHECK(Fnv1a32("keen::ecs::DestroyOnLoot") == kHashDestroyOnLoot, "DestroyOnLoot hash");
        CHECK(Fnv1a32("keen::ecs::DisableColliderModeChanges") == kHashDisableColliderModeChanges, "DisableColliderModeChanges hash");
        CHECK(Fnv1a32("keen::ecs::RandomLootLock") == kHashRandomLootLock && ReadU32(image, b.At(0x40FBDA)) == kHashRandomLootLock,
            "RandomLootLock hash, also in the roll");
        // Every use of +0x53, +0x2D and +0x2E in remove_interaction_on_empty_inventory.
        CHECK((ReadU32(image, b.At(0x2AEFA4)) & 0xFFFFFF) == 0x537880 && (ReadU32(image, b.At(0x2AEFE1)) & 0xFFFFFF) == 0x2D7A80 &&
                ReadU32(image, b.At(0x2AF054)) == 0x012E42C6,
            "isInitialized, isOffered and isDisabled in the game's code");
        CHECK(Fnv1a32("keen::ecs::LootInteractionEvent") == kHashLootInteractionEvent, "LootInteractionEvent hash");
        CHECK(Fnv1a32("keen::ecs::AcceptOfferedInteractionEvent") == kHashAcceptOfferedInteractionEvent, "Accept hash");
        // What gives a solo player or host their rights: the first group of every game that this
        // program hosts is 302AF18F with 3F (9.11). kPassRights is part of that.
        const std::uint8_t* rights = image.At(b.hostGroup + 7, 1);
        CHECK(ReadU32(image, b.hostGroup) == 0x302AF18F && (ReadU32(image, b.hostGroup + 4) & 0xFFFFFF) == 0x4C45C6 && rights != nullptr &&
                rights[0] == 0x3F && ReadU32(image, b.hostGroup + 0xE) == 0x302AF18F,
            "the host's group and its rights");
        std::printf("%s plan: magnet 0x%llX, %d sites, %d helpers, features 0x%X\n", b.name, plan.magnet, plan.sitesResolved,
            plan.helpersResolved, plan.okFeatures);
    }

    // Made-up addresses for the golden stubs and for plans that must be refused.
    constexpr std::uint64_t kGoldenExe = 0x140000000ull;
    constexpr std::uint64_t kGoldenCode = 0x13FFF0000ull;
    constexpr std::uint64_t kGoldenData = 0x13FFE0000ull;
    constexpr std::uint64_t kGoldenWrapper = 0x7FF812345000ull;
    constexpr std::uint64_t kGoldenExt = 0x7FF812346000ull;
    constexpr std::uint64_t kGoldenNear = 0x7FF812347000ull;

    LootPatch::Addresses TestAddresses()
    {
        LootPatch::Addresses a;
        a.exeBase = kGoldenExe;
        a.codePage = kGoldenCode;
        a.dataPage = kGoldenData;
        a.magnetWrapper = kGoldenWrapper;
        a.extRangeA = kGoldenExt;
        a.hookN = kGoldenNear;
        return a;
    }

    // Build 26430625 (image = the old exe): nothing may be found, assembled or written. Also with
    // AutolootCoop's live bytes of that build, if they are there (they don't fit any other build).
    void TestOldExe(const std::vector<std::uint8_t>& vanilla, const MinimapImage::ImageView& base, const Build& b,
        const MinimapImage::ImageView& supported, const std::string& dumps)
    {
        static const unsigned kRvas[] = { 0x2bb900, 0x2c0480, 0x2cbe00, 0x2d3400, 0x2f1800, 0x2f2040, 0x3eff40, 0x404300, 0x404600, 0x412300 };
        std::vector<std::uint8_t> image = vanilla;
        MinimapImage::ImageView view = base;
        view.bytes = image.data();
        int applied = 0;
        for (unsigned rva : kRvas)
        {
            char path[600];
            std::snprintf(path, sizeof(path), "%s\\rva_%x.bin", dumps.c_str(), rva);
            std::vector<std::uint8_t> bytes;
            if (!ReadFile(path, bytes) || rva + bytes.size() > image.size())
                continue;
            std::memcpy(image.data() + rva, bytes.data(), bytes.size());
            ++applied;
        }
        CHECK(applied == static_cast<int>(sizeof(kRvas) / sizeof(kRvas[0])), "old exe: %d of %zu rva_*.bin of AutolootCoop in '%s' (--alc)",
            applied, sizeof(kRvas) / sizeof(kRvas[0]), dumps.c_str());
        const std::vector<std::uint8_t> before = image;
        static LootPatch::Assembled out;
        char message[200] = {};
        for (int patched = 0; patched < (applied != 0 ? 2 : 1); ++patched)
        {
            static LootPlan::Plan plan;
            LootPlan::ResolvePlan(patched != 0 ? view : base, plan);
            CHECK(plan.okFeatures == 0 && plan.failedFeatures == LootPlan::kFeatureEntry && !plan.conflict && plan.failMessage[0][0] != 0 &&
                    plan.sitesResolved == 0 && plan.helpersResolved == 0,
                "old exe, dumps %d: features 0x%X, failed 0x%X, conflict '%s', %d sites, %d helpers", patched, plan.okFeatures,
                plan.failedFeatures, plan.conflictMessage, plan.sitesResolved, plan.helpersResolved);
            bool none = plan.magnet == 0 && plan.magnetCallSite == 0 && plan.skipTarget == 0 && plan.hookAContinue == 0 &&
                plan.hookBContinue == 0 && plan.hookBAfterGate == 0 && plan.nearTake == 0 && plan.nearPull == 0 && plan.pickupResolver == 0 &&
                plan.rightsHelper == 0 && !plan.rightsTest && !plan.slotLayout && !plan.sceneIds;
            for (const auto& site : plan.sites)
                none = none && site.rva == 0 && site.length == 0;
            for (std::uint64_t helper : plan.helpers)
                none = none && helper == 0;
            static const LootPlan::RecordOffsets kNoOffsets;
            none = none && std::memcmp(&plan.offsets, &kNoOffsets, sizeof(kNoOffsets)) == 0;
            CHECK(none, "old exe: no address or offset");
            for (bool loose : { true, false })
            {
                CHECK(!LootPatch::AssembleStubs(plan, TestAddresses(), loose, out, message, sizeof(message)), "old exe: nothing is assembled");
                const LootPatch::SitesResult written = LootPatch::WriteSitesFrozen(out, reinterpret_cast<std::uint64_t>(image.data()), loose);
                CHECK(!written.entryWritten && !written.looseWritten, "old exe: nothing is written");
            }
        }
        CHECK(image == before, "old exe: nothing was written");

        // The patches of the supported build don't fit the old exe either: the bytes are compared
        // right before each write.
        LootPlan::Plan plan;
        LootPlan::ResolvePlan(supported, plan);
        CHECK(LootPatch::AssembleStubs(plan, TestAddresses(), true, out, message, sizeof(message)), "control: the new exe assembles: %s", message);
        auto* copy = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        CHECK(copy != nullptr, "memory");
        if (copy != nullptr)
        {
            std::memcpy(copy, vanilla.data(), 0x300000);
            const LootPatch::SitesResult written = LootPatch::WriteSitesFrozen(out, reinterpret_cast<std::uint64_t>(copy), true);
            CHECK(!written.entryWritten && !written.looseWritten && written.failedEntry == 1 && std::memcmp(copy, vanilla.data(), 0x300000) == 0,
                "the new patches are not written over the old exe");
            VirtualFree(copy, 0, MEM_RELEASE);
        }
        // Nothing of the new pickup code or type data is in the old exe.
        CHECK(ReadU32(base, 0x1529C8C) == 0x08775A90 && LootPlan::Fnv1a32("keen::ecs::PickupItem") == 0x08775A90, "its query hash is PickupItem");
        std::uint64_t found = 0;
        const char* pickup = "48 8B 83 ?? ?? ?? ?? 48 8D 8D ?? ?? ?? ?? 4C 8B 8B ?? ?? ?? ?? 4C 8B 44 24 50 48 8B 54 24 30 "
            "48 89 44 24 20 E8 ?? ?? ?? ?? 80 BD ?? ?? ?? ?? 00 0F 85 ?? ?? ?? ??";
        CHECK(MinimapImage::FindPatternRvas(base, 0x1000, base.size - 0x1000, pickup, &found, 1) == 0 &&
                MinimapImage::FindPatternRvas(supported, b.At(0x2F4960), 0x1000, pickup, &found, 1) == 1 && found == b.At(0x2F513B),
            "the new pickup check is only in the new exe");
        if (applied == 0)
            std::printf("old exe: nothing resolves (AutolootCoop's live bytes not there: not tried)\n");
        else
            std::printf("old exe: nothing resolves, also with %d blocks of AutolootCoop's live bytes\n", applied);
    }

    constexpr std::uint32_t kNoLoose = 0x7F & ~LootPlan::kFeatureLoose;
    constexpr std::uint32_t kNoPass = 0x7F & ~LootPlan::kFeaturePass;
    constexpr std::uint32_t kNoBody = 0x7F & ~LootPlan::kFeatureBody;
    constexpr std::uint32_t kNoRoll = 0x7F & ~LootPlan::kFeatureRoll;
    constexpr std::uint32_t kNoLock = 0x7F & ~LootPlan::kFeatureLock;

    // Copies of the exe image with one change at a time (9.9-9.11). What isn't proven must be off,
    // and nothing else.
    struct Drift
    {
        const std::vector<std::uint8_t>& vanilla;
        std::vector<std::uint8_t> copy;
        MinimapImage::ImageView view;
        LootPlan::Plan plan;
        int cases = 0;

        Drift(const std::vector<std::uint8_t>& image, const MinimapImage::ImageView& base) : vanilla(image), copy(image), view(base)
        {
            view.bytes = copy.data();
        }

        // features = those that still resolve. rightsTest, slots, placed = those plan results.
        struct Want
        {
            std::uint32_t features = 0x7F;
            bool rightsTest = true, slots = true, placed = true, conflict = false;
        };
        void Expect(const char* what, std::uint64_t rva, const Want& want)
        {
            using namespace LootPlan;
            ++cases;
            ResolvePlan(view, plan);
            CHECK(plan.okFeatures == want.features && plan.conflict == want.conflict && (plan.conflictMessage[0] != 0) == want.conflict,
                "%s, 0x%llX: features 0x%X, want 0x%X, conflict '%s'", what, rva, plan.okFeatures, want.features, plan.conflictMessage);
            CHECK(plan.rightsTest == want.rightsTest && plan.slotLayout == want.slots && plan.sceneIds == want.placed,
                "%s, 0x%llX: rights test %d, slots %d, placed ids %d", what, rva, plan.rightsTest ? 1 : 0, plan.slotLayout ? 1 : 0,
                plan.sceneIds ? 1 : 0);
            bool messages = want.conflict || plan.failedFeatures == (want.features == 0 ? kFeatureEntry : 0x7F & ~want.features);
            for (int i = 0; i < kFeatureCount && !want.conflict && want.features != 0; ++i)
                messages = messages && (plan.failMessage[i][0] != 0) == ((want.features & (1u << i)) == 0);
            CHECK(messages, "%s, 0x%llX: failed 0x%X and the messages", what, rva, plan.failedFeatures);
            CHECK((plan.Has(kFeatureLoose) || want.conflict || plan.hookBAfterGate == 0) && (plan.rightsHelper != 0 || !plan.Has(kFeaturePass)) &&
                    (plan.Has(kFeatureBody) || want.conflict || (plan.helpers[kHelperActorState] == 0 && plan.offsets.inventorySetup == 0)),
                "%s, 0x%llX: nothing that isn't proven can be used", what, rva);
            if (!plan.Has(kFeatureLoose))
            {
                static LootPatch::Assembled out;
                char message[200];
                CHECK(!LootPatch::AssembleStubs(plan, TestAddresses(), true, out, message, sizeof(message)), "%s, 0x%llX: no loose-item stubs",
                    what, rva);
            }
        }
        // Every byte of a pattern at rva that is not a wildcard, one at a time. Returns the pattern's length.
        std::uint32_t Pattern(const char* what, std::uint64_t rva, const char* text, const Want& want)
        {
            MinimapImage::BytePattern pattern;
            MinimapImage::ParsePattern(text, pattern);
            CHECK(MinimapImage::MatchPatternAt(view, rva, pattern), "%s is at 0x%llX", what, rva);
            std::uint32_t length = 0;
            for (const char* p = text; *p != 0; ++length)
            {
                if (*p != '?')
                    Byte(what, rva + length, want);
                p += p[2] == 0 ? 2 : 3;
            }
            return length;
        }
        void Byte(const char* what, std::uint64_t rva, const Want& want, std::uint8_t change = 8)
        {
            copy[rva] ^= change;
            Expect(what, rva, want);
            copy[rva] = vanilla[rva];
        }
        void Set(const char* what, std::uint64_t rva, const std::vector<std::uint8_t>& bytes, const Want& want)
        {
            std::copy(bytes.begin(), bytes.end(), copy.begin() + rva);
            Expect(what, rva, want);
            Restore(rva, bytes.size());
        }
        // Another target for the rel32 (or rip-relative disp32) at rva.
        void Target(const char* what, std::uint64_t rva, std::uint64_t target, const Want& want)
        {
            SetTarget(rva, target);
            Expect(what, rva, want);
            Restore(rva, 4);
        }
        void SetTarget(std::uint64_t rva, std::uint64_t target)
        {
            const std::int32_t rel = static_cast<std::int32_t>(static_cast<std::int64_t>(target) - static_cast<std::int64_t>(rva + 4));
            std::memcpy(copy.data() + rva, &rel, 4);
        }
        void Copy(std::uint64_t to, std::uint64_t from, std::size_t length) { std::memcpy(copy.data() + to, vanilla.data() + from, length); }
        void Restore(std::uint64_t rva, std::size_t length) { std::memcpy(copy.data() + rva, vanilla.data() + rva, length); }
    };

    // The first bytes of every function of the game that the mod calls or relies on. Any other code
    // there turns off what needs it, and the message names it; an address inside it may differ. The
    // table is written down here on its own, not taken from loot_plan.cpp. Every eighth byte is
    // changed, and the last one. For any supported exe, also the server's.
    void TestHelperEntries(const char* name, const std::vector<std::uint8_t>& vanilla, const MinimapImage::ImageView& base)
    {
        using namespace LootPlan;
        constexpr std::uint32_t kAll = 0x7F & ~kFeaturePrompt; // the server has no prompt
        constexpr std::uint32_t kBoth = kFeatureLoose | kFeaturePass, kKeyHeld = kHelperTotal;
        struct Entry
        {
            std::uint32_t helper;
            const char* named;                    // in one of the messages
            std::uint32_t off;                    // the features that need it
            std::uint32_t length;                 // whole functions, or up to a whole instruction
            std::initializer_list<std::uint32_t> addresses; // rel32 and disp32 fields that may differ
            std::uint32_t jump = 0;               // offset of the jmp to the rest of it, which is meant then
        };
        const Entry entries[] = {
            { kHelperQuery, "query", kFeaturePass, 0x21, {} },
            { kHelperQuery, "query", kFeaturePass, 0x31, {}, 0x20 },
            { kHelperLookup, "lookup", kBoth, 0x4C, { 0x1E } },
            { kHelperGetComponent, "getComponent", kBoth, 0x76, { 0x6B } },
            { kHelperPlayerId, "playerId", kAll, 0x2A, {} },
            { kHelperTime, "time", kFeaturePass, 0x35, {} },
            { kHelperAcceptAlloc, "AcceptOfferedInteractionEvent", kFeaturePass, 0x0E, {} },
            { kHelperQueueHandle, "queueHandle", kFeaturePass, 8, {} },
            { kHelperQueueStorage, "queueStorage", kFeaturePass, 8, {} },
            { kHelperEventAlloc, "eventAlloc", kFeaturePass, 0x7B, { 0x62 } },
            { kHelperKnowledge, "knowledge", kFeaturePass, 0x3C, { 0x1D, 0x30 } },
            { kHelperIsRemote, "world role", kAll, 0x0E, { 0x05 } }, // the offset of the role: read from here
            { kHelperStatic, "staticComponent", kBoth, 0x4D, {} },
            { kHelperHas, "hasComponent", kBoth | kFeatureBody, 0x17, {} },
            { kHelperListAllocFn, "listAlloc", kFeaturePass, 0x43, { 0x3F } },
            { kHelperListCleanup, "listCleanup", kFeaturePass, 0x40, {} },
            { kHelperCanTake, "canTake", kFeatureLoose, 0x4D, { 0x08, 0x34, 0x42 } },
            { kHelperActorState, "actorState", kFeatureBody, 0x3D, {} },
            { kKeyHeld, "keyHeld", kFeatureLoose, 1, {} },
            { kKeyHeld, "keyHeld", kFeatureLoose, 0x1F, {}, kHelperTotal },
        };

        std::vector<std::uint8_t> copy = vanilla;
        MinimapImage::ImageView view = base;
        view.bytes = copy.data();
        static Plan plan, changed;
        ResolvePlan(view, plan);
        const std::uint32_t before = plan.okFeatures;
        CHECK((before & kAll) == kAll && !plan.conflict && plan.helpersResolved == kHelperCount && plan.worldTracking,
            "%s: accepted (features 0x%X, %d of %d helpers)", name, before, plan.helpersResolved, static_cast<int>(kHelperCount));
        if ((before & kAll) != kAll)
            return;
        int refused = 0, accepted = 0, wrong = 0;
        for (const Entry& e : entries)
        {
            std::uint64_t rva = e.helper == kKeyHeld ? plan.keyHeld : plan.helpers[e.helper];
            if (e.jump != 0)
            {
                const std::uint64_t jump = rva + (e.jump == kHelperTotal ? 0 : e.jump);
                rva = jump + 5 + static_cast<std::int64_t>(static_cast<std::int32_t>(ReadU32(view, jump + 1)));
            }
            int missed = 0, firstMissed = -1;
            for (std::uint32_t i = 0; i < e.length; ++i)
            {
                bool address = false, lowByte = false;
                for (std::uint32_t field : e.addresses)
                {
                    address = address || (i >= field && i < field + 4);
                    lowByte = lowByte || i == field;
                }
                if (address ? !lowByte : i % 8 != 0 && i + 1 != e.length)
                    continue;
                copy[rva + i] ^= 8;
                ResolvePlan(view, changed);
                copy[rva + i] = vanilla[rva + i];
                bool named = false;
                for (const auto& message : changed.failMessage)
                    named = named || std::strstr(message, e.named) != nullptr;
                const std::uint32_t want = address ? before : e.off == kAll ? 0u : before & ~e.off;
                const bool ok = changed.okFeatures == want && !changed.conflict && named != address;
                if (!ok)
                {
                    ++missed;
                    firstMissed = firstMissed < 0 ? static_cast<int>(i) : firstMissed;
                }
                (address ? accepted : refused) += ok ? 1 : 0;
            }
            CHECK(missed == 0, "%s: %s%s at 0x%llX: %d changes not refused for the right rows with its name, the first at +0x%X", name, e.named,
                e.jump != 0 ? ", behind its jump" : "", rva, missed, firstMissed);
            wrong += missed;
        }
        // Another program's jump at the start of canTake: the mod must not build on it.
        copy[plan.helpers[kHelperCanTake]] = 0xE9;
        ResolvePlan(view, changed);
        CHECK(!changed.Has(kFeatureLoose) && std::strstr(changed.failMessage[1], "canTake") != nullptr, "%s: hooked canTake: '%s'", name, changed.failMessage[1]);
        std::printf("%s: %zu entries, %d changed bytes refused, %d other addresses accepted, %d wrong\n", name,
            sizeof(entries) / sizeof(entries[0]), refused, accepted, wrong);
    }

    void TestLayoutDrift(const Build& b, const std::vector<std::uint8_t>& vanilla, const MinimapImage::ImageView& base)
    {
        using namespace LootPlan;
        using Want = Drift::Want;
        Drift d(vanilla, base);
        const std::uint64_t remote = b.helpers[kHelperIsRemote], time = b.helpers[kHelperTime], get = b.helpers[kHelperGetComponent],
                            stat = b.helpers[kHelperStatic], has = b.helpers[kHelperHas];
        const Want nothing{ 0, false, false, false };
        const Want noLoose{ kNoLoose };
        const Want noPass{ kNoPass };
        const Want noRights{ kNoPass, false };           // the function: the test can't be trusted either
        const Want noTest{ 0x7F, false };
        const Want noPickup{ kNoLoose & kNoBody, false };
        const Want noBody{ kNoBody };
        const Want conflict{ kFeatureEntry, true, true, true, true };

        // The role byte (9.9).
        d.Set("the role check compares another role", remote + 9, { 2 }, nothing);
        CHECK(d.plan.frameRole == 0, "no role offset");
        d.Byte("another register in the tick load", time + 5, noPass, 1);
        CHECK(!d.plan.worldTracking, "changed time helper: no world tracking, the loose items still armed");

        // Entry, player position and scale, box.
        d.Pattern("entry", b.At(0x2F4960),
            "88 54 24 10 48 89 4C 24 08 55 53 57 48 8D AC 24 ?? ?? ?? ?? 48 81 EC ?? ?? ?? ?? 48 8B 39 48 8B D9 "
            "48 8B CF 48 89 7C 24 30 E8 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 48 89 B4 24 ?? ?? ?? ?? 48 8D 54 24 48 "
            "48 8B CF 44 0F 29 ?? 24 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 43 ?? 48 8D 95 ?? ?? ?? ?? F3 0F 10 2D", nothing);
        d.Target("another function decides the role", b.At(0x2F498A), time, nothing);
        d.Target("another function gives the player id", b.At(0x2F49B0), time, nothing);
        d.Byte("another frame base", b.At(0x2F4970), Want{ kNoLoose & kNoPass });
        d.Pattern("scale", b.At(0x2F49C7), "0F 57 C9 F3 44 0F 10 15", Want{ kNoLoose & kNoPass });
        d.Byte("player position from another slot", b.At(0x2F49B7), Want{ kNoLoose & kNoPass });
        d.Target("another scale", b.At(0x2F49CF), b.boxConstant, Want{ kNoLoose & kNoPass });
        d.Target("another box size", b.At(0x2F49C3), b.otherConstant, conflict);

        // The zero register and the range constants. Both are only looked for in the magnet.
        d.Pattern("range constants", b.At(0x2F4C97),
            "45 0F 57 DB 44 0F 29 A4 24 ?? ?? ?? ?? F3 44 0F 10 25 ?? ?? ?? ?? 44 0F 29 AC 24 ?? ?? ?? ?? "
            "F3 44 0F 10 2D ?? ?? ?? ?? 44 0F 29 B4 24 ?? ?? ?? ?? F3 44 0F 10 35 ?? ?? ?? ?? 44 0F 29 BC 24", noLoose);
        for (std::uint32_t rva : { b.At(0x2F4CA9u), b.At(0x2F4CBBu), b.At(0x2F4CCDu) })
            d.Target("another range", rva, b.boxConstant, conflict);

        // The result list, the record in rbx, Inventory and InventorySetup. Without EntityGrid no
        // offset can be found by name.
        const Want noList{ kFeatureEntry | kFeaturePrompt | kFeatureRoll, false, false, true };
        const char* list =
            "48 8B 9D ?? ?? ?? ?? 4C 8D 4D F0 40 88 74 24 28 48 8D 95 ?? ?? ?? ?? 48 8B CF 48 89 B5 ?? ?? ?? ?? "
            "48 89 B5 ?? ?? ?? ?? 48 8B 83 ?? ?? ?? ?? 4C 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? 48 8B 83 ?? ?? ?? ?? "
            "48 89 85 ?? ?? ?? ?? 48 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? 48 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? "
            "48 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? 48 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? 48 8B 83 ?? ?? ?? ?? "
            "48 89 85 ?? ?? ?? ?? 48 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? 48 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? "
            "8B 44 24 48 89 85 ?? ?? ?? ?? 48 8D 85 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? "
            "48 89 85 ?? ?? ?? ?? 8B 05 ?? ?? ?? ?? 89 44 24 20 48 C7 85 ?? ?? ?? ?? 20 00 00 00 E8";
        const std::uint32_t listLength = d.Pattern("list", b.At(0x2F4B4B), list, noList);
        d.Byte("rbx from another home slot", b.At(0x2F4B4E), noPass);
        for (std::uint32_t rva : { b.At(0x2F4B5Eu), b.At(0x2F4B68u), b.At(0x2F4B6Fu), b.At(0x2F4C05u), b.At(0x2F4C0Cu), b.At(0x2F4C1Au), b.At(0x2F4C2Bu) })
            d.Byte("list layout", rva, noPass);
        for (std::uint32_t rva : { b.At(0x2F4B99u), b.At(0x2F4BA0u), b.At(0x2F4BA7u), b.At(0x2F4BAEu) })
            d.Byte("Inventory and InventorySetup", rva, noBody);
        d.Byte("another grid", b.At(0x2F4B7D), Want{ kFeatureEntry | kFeatureLock | kFeaturePrompt | kFeatureRoll, false });
        d.Target("the growth function is no function start", b.At(0x2F4C13), b.At(0x2B1A78), noPass);
        d.Target("another query hash", b.At(0x2F4C20), b.boxConstant, conflict);
        d.Target("the query is no function start", b.At(0x2F4C34), b.helpers[kHelperQuery] + 8, conflict);
        d.Target("another list in the loop", b.At(0x2F4D13), b.At(0x2F4D13) + 4 + 0x2A8, noPass);

        // The loop, CurrentTransform and the two component helpers.
        d.Byte("AreaLootOverride from another slot", b.At(0x2F4D3A), noLoose);
        d.Byte("CurrentTransform from another slot", b.At(0x2F4DC8), Want{ kNoLoose & kNoPass });
        d.Byte("MovementColliderConfig from another slot", b.At(0x2F4DF1), noLoose);
        d.Target("another skip target in the loop", b.At(0x2F4D33), b.At(0x2F4DC5), noPickup);
        d.Target("another getComponent in the loop", b.At(0x2F4D49), stat, Want{ kNoLoose & kNoPass & kNoBody, false });
        d.Target("another staticComponent", b.At(0x2F4DFB), get, Want{ kNoLoose & kNoPass & kNoBody, false });

        // hasComponent: the same function after hook A, found by its body.
        const char* hasBody = "48 8B 41 18 0F B7 0A 8B D1 48 C1 EA 06 48 8B 04 D0 48 D3 E8 24 01 C3";
        const Want noHas{ kNoLoose & kNoPass & kNoBody, false };
        d.Pattern("hasComponent", has, hasBody, noHas);
        d.Target("another function after hook A", b.At(0x2F4F3E), stat, noLoose);
        for (std::uint64_t rva : { std::uint64_t{ b.At(0x2F5800) }, b.spare }) // before and after it
        {
            d.Copy(rva, has, 23);
            d.Expect("hasComponent found twice", rva, noHas);
            d.Restore(rva, 23);
        }
        d.Set("hasComponent has no padding before it", has - 1, { 0 }, noHas);
        d.copy[has] ^= 8;
        d.Copy(b.At(0x2BC1F0), has, 23); // in the HUD function
        d.SetTarget(b.At(0x2F4F3E), b.At(0x2BC1F0));
        d.Expect("hasComponent in the middle of a function", b.At(0x2BC1F0), noHas);
        d.Restore(b.At(0x2BC1F0), 23);
        d.Restore(b.At(0x2F4F3E), 4);
        d.Restore(has, 1);

        // Hook A, hook B, the gate, canTake. Only the loose items depend on them.
        d.Pattern("hook A", b.At(0x2F4F1B), "F3 0F 5C C6 41 0F 28 FB F3 0F 5F F8 41 0F 2F FD 0F 87 ?? ?? ?? ?? 48 8B 93 ?? ?? ?? ?? 48 8B 4C 24 50 E8", noLoose);
        d.Set("the old zero register", b.At(0x2F4F22), { 0xFA }, noLoose);
        d.Target("hook A skips to another place", b.At(0x2F4F2D), b.At(0x2F4DC5), noLoose);
        d.Byte("AreaLoot from another slot", b.At(0x2F4F34), noLoose);
        const Want noHookB{ kNoLoose, false };
        d.Pattern("hook B", b.At(0x2F52AE),
            "41 0F 28 C6 EB 04 41 0F 28 C5 0F 2F F8 0F 87 ?? ?? ?? ?? 80 BD ?? ?? ?? ?? 00 0F 84 ?? ?? ?? ?? 48 8D 8D ?? ?? ?? ?? E8", noHookB);
        CHECK(d.plan.Has(kFeatureBody | kFeatureRoll) && d.plan.offsets.pickupItemStatic == 0x468 && d.plan.offsets.pickupItemDynamic == 0x4D0 &&
                d.plan.offsets.actor == 0x4E8,
            "loose items off: rows 3 and 4 keep their checks");
        d.Target("hook B skips to another place", b.At(0x2F52BD), b.At(0x2F4DC5), noLoose);
        d.Byte("the gate tests another stack slot", b.At(0x2F52C3), noLoose);
        d.Target("the gate skips to another place", b.At(0x2F52CA), b.At(0x2F4DC5), noLoose);
        d.Pattern("canTake", b.At(0x2F52DA), "84 C0 0F 84", noLoose);
        d.Target("canTake skips to another place", b.At(0x2F52DE), b.At(0x2F4DC5), noLoose);
        d.copy[b.At(0x2F52DA)] ^= 8; // the canTake call after the gate is gone, the same code is elsewhere
        d.Copy(b.At(0x2F5800), b.At(0x2F52CE), 20);
        d.Expect("another canTake call than the one after the gate", b.At(0x2F5800), noLoose);
        d.Restore(b.At(0x2F5800), 20);
        d.Restore(b.At(0x2F52DA), 1);
        d.Byte("another loot queue", b.At(0x2F52EF), noPass);

        // Where the gate's argument comes from: one changed byte in any of these ranges turns the
        // loose items off (and, except for the call of the magnet itself, nothing else).
        const struct { std::uint32_t begin, end; const char* what; } ranges[] = {
            { b.At(0x2C2540), b.At(0x2C2564), "the function that computes it" },
            { b.At(0x2E1454), b.At(0x2E146E), "its call before the magnet call" },
            { b.At(0x2F5287), b.At(0x2F528E), "the component with the auto-collect bit in the magnet" },
            { b.At(0x2F528E), b.At(0x2F529C), "the auto-collect bit in the magnet" },
            { b.At(0x2F52A3), b.At(0x2F52AE), "the key check in the magnet" },
            { b.At(0x2F57B3), b.At(0x2F57C1), "the \"item in reach\" bit" } };
        for (const auto& range : ranges)
            for (std::uint32_t rva = range.begin; rva < range.end; ++rva)
            {
                d.Byte(range.what, rva, noLoose);
                CHECK(d.plan.gateHelper == 0, "%s, byte 0x%X: the argument is unknown", range.what, rva);
            }
        d.Target("another function computes it", b.At(0x2E1463), remote, noLoose);

        // The template GUID getter: with another offset no thrown bait would be recognised.
        const Want noGuid{ kNoLoose & kNoPass };
        for (std::uint64_t rva = b.guidGetter; rva < b.guidGetter + 0x20; ++rva)
            d.Byte("template GUID getter", rva, noGuid);
        d.Set("the GUID getter has no padding before it", b.guidGetter - 1, { 0 }, noGuid);
        for (std::uint64_t rva : { std::uint64_t{ b.At(0x2F5800) }, b.spare })
        {
            d.Copy(rva, b.guidGetter, 32);
            d.Expect("template GUID getter found twice", rva, noGuid);
            d.Restore(rva, 32);
        }

        // The pickup data (9.11). Loose items and row 3 need it, nothing else does.
        const char* pickup = "48 8B 83 ?? ?? ?? ?? 48 8D 8D ?? ?? ?? ?? 4C 8B 8B ?? ?? ?? ?? 4C 8B 44 24 50 48 8B 54 24 30 "
            "48 89 44 24 20 E8 ?? ?? ?? ?? 80 BD ?? ?? ?? ?? 00 0F 85 ?? ?? ?? ??";
        const std::uint32_t pickupLength = d.Pattern("pickup data", b.At(0x2F513B), pickup, noPickup);
        CHECK(d.plan.offsets.pickupItemStatic == 0 && d.plan.offsets.pickupItemDynamic == 0 && d.plan.pickupResolver == 0, "no offset is kept");
        for (std::uint32_t rva : { b.At(0x2F513Eu), b.At(0x2F514Cu) }) // the code is fine, but it disagrees with the slot names
            d.Byte("a pickup component from another slot", rva, Want{ kNoLoose & kNoBody });
        d.Set("the two pickup slots are swapped", b.At(0x2F513E), { 0xD0, 4, 0, 0, 0x48, 0x8D, 0x8D, 0x10, 1, 0, 0, 0x4C, 0x8B, 0x8B, 0x68, 4 },
            Want{ kNoLoose & kNoBody });
        d.Byte("another result", b.At(0x2F5145), noPickup);
        d.Byte("another tested result", b.At(0x2F5166), noPickup);
        d.Target("an item without data isn't skipped", b.At(0x2F516D), b.At(0x2F5171), noPickup);
        d.Target("another resolver", b.At(0x2F5160), get, noPickup);
        d.Target("the resolver is no function start", b.At(0x2F5160), b.At(0x3BB9B8), noPickup);
        d.Pattern("resolver", b.At(0x3BB9B0),
            "48 89 5C 24 08 57 48 83 EC 30 49 8B F8 48 8B D9 48 8B D7 48 8D 4C 24 20 4D 8B C1 E8 ?? ?? ?? ?? "
            "48 8B 00 48 85 C0 74 50 83 38 00 74 1F 48 8B 00 48 89 43 08 48 8B C3 C7 43 04 00 00 00 00 C6 03 00 "
            "48 8B 5C 24 40 48 83 C4 30 5F C3 48 8B 54 24 60 48 8B CF E8 ?? ?? ?? ?? 48 8B 08 48 8B C3 "
            "48 89 4B 08 C7 43 04 00 00 00 00 C6 03 00 48 8B 5C 24 40 48 83 C4 30 5F C3 "
            "48 89 43 08 89 43 04 48 8B C3 C6 03 1F 48 8B 5C 24 40 48 83 C4 30 5F C3", noPickup);
        d.Target("the resolver reads the live data with another function", b.At(0x3BB9CC), has, noPickup);
        d.Target("the resolver reads the static data with another function", b.At(0x3BBA05), has, noPickup);
        d.SetTarget(b.At(0x3BB9CC), stat);
        d.SetTarget(b.At(0x3BBA05), get);
        d.Expect("the resolver's two functions are swapped", b.At(0x3BB9CC), noPickup);
        d.Restore(b.At(0x3BB9B0), 0x90);
        d.Copy(b.At(0x2BC1F0), b.At(0x3BB9B0), 0x90);
        d.SetTarget(b.At(0x2BC1F0) + 0x1C, get);
        d.SetTarget(b.At(0x2BC1F0) + 0x55, stat);
        d.Target("the resolver is in the middle of a function", b.At(0x2F5160), b.At(0x2BC1F0), noPickup);
        d.Restore(b.At(0x2BC1F0), 0x90);
        d.Copy(b.At(0x2F5800), b.At(0x2F513B), pickupLength);
        d.Expect("pickup data found twice", b.At(0x2F5800), noPickup);
        d.Restore(b.At(0x2F5800), pickupLength);

        // The same code elsewhere, with the targets of its calls and jumps (rels = their rel32s):
        // early in the magnet, late in it (both in code without anchors), and behind its end.
        const std::uint32_t kEarly = b.At(0x2F4A60), kLate = b.At(0x2F5500), kOutside = b.At(0x2F5800);
        const auto moved = [&](const char* what, std::uint32_t to, std::uint32_t from, std::uint32_t length, std::vector<std::uint32_t> rels,
                               const Want& want) {
            d.Copy(to, from, length);
            for (std::uint32_t rel : rels)
                d.SetTarget(to + rel, from + rel + 4 + ReadU32(base, from + rel));
            d.copy[from] ^= 8;
            d.Expect(what, to, want);
            d.Restore(to, length);
            d.Restore(from, 1);
        };
        moved("pickup data before hook A", kEarly, b.At(0x2F513B), pickupLength, { 0x25, 0x32 }, noLoose);
        moved("pickup data after hook B", kLate, b.At(0x2F513B), pickupLength, { 0x25, 0x32 }, Want{ kNoLoose, false });
        moved("pickup data in another function", kOutside, b.At(0x2F513B), pickupLength, { 0x25, 0x32 }, noPickup);

        // The function that reads the rights: without it there is no pass.
        const char* rightsCall = "E8 ?? ?? ?? ?? 4C 8B C3 48 8D 8D ?? ?? ?? ?? 8B 10 E8 ?? ?? ?? ?? 0F B6 08 88 8D ?? ?? ?? ??";
        const char* rightsBody = "8D 42 FF 3D FE 03 00 00 77 1D 4C 8D 0C 80 49 C1 E1 05 43 39 14 01 75 0F 43 0F B6 84 01 9D 00 00 00 "
            "88 01 48 8B C1 C3 C6 01 00 48 8B C1 C3";
        const std::uint32_t callLength = d.Pattern("rights call", b.At(0x2F4B1C), rightsCall, noRights);
        const std::uint32_t bodyLength = d.Pattern("rights function", b.At(0x3BD4E0), rightsBody, noRights);
        const std::uint32_t infosLength = d.Pattern("BasicPlayerInfos", b.At(0x2F4A29), "48 8B 9B ?? ?? ?? ?? F3 41 0F 59 D2", noRights);
        CHECK(d.plan.offsets.basicPlayerInfos == 0 && d.plan.rightsHelper == 0, "nothing is kept");
        d.Target("rights of another player", b.At(0x2F4B1D), time, noRights);
        d.Target("another rights function", b.At(0x2F4B2E), b.At(0x3BB1A0), noRights);
        d.Target("the rights function is no function start", b.At(0x2F4B2E), b.At(0x3BD4E3), noRights);
        d.Byte("BasicPlayerInfos from another slot", b.At(0x2F4A2C), noRights);
        d.Set("the rights function has no padding before it", b.At(0x3BD4DF), { 0 }, noRights);
        d.Copy(b.spare, b.At(0x3BD4E0), bodyLength);
        d.Expect("rights function found twice", b.spare, noRights);
        d.Restore(b.spare, bodyLength);
        d.Copy(b.At(0x2BC1F0), b.At(0x3BD4E0), bodyLength);
        d.Expect("rights function found twice", b.At(0x2BC1F0), noRights);
        d.copy[b.At(0x3BD4E0)] ^= 8;
        d.Target("the rights function is in the middle of a function", b.At(0x2F4B2E), b.At(0x2BC1F0), noRights);
        d.Restore(b.At(0x3BD4E0), 1);
        d.Restore(b.At(0x2BC1F0), bodyLength);
        d.Copy(b.At(0x2F5800), b.At(0x2F4B1C), callLength);
        d.Expect("rights call found twice", b.At(0x2F5800), noRights);
        d.Restore(b.At(0x2F5800), callLength);
        d.Copy(b.At(0x2F5800), b.At(0x2F4A29), infosLength);
        d.Expect("BasicPlayerInfos found twice", b.At(0x2F5800), noRights);
        d.Copy(b.At(0x2F4A29), b.At(0x2F4A35), infosLength); // now only after the call, and not in the magnet
        d.Expect("BasicPlayerInfos loaded elsewhere", b.At(0x2F5800), noRights);
        d.Restore(b.At(0x2F4A29), infosLength);
        d.Restore(b.At(0x2F5800), infosLength);
        moved("BasicPlayerInfos loaded after the rights call", kLate, b.At(0x2F4A29), infosLength, {}, noRights);
        moved("rights call in another function", kOutside, b.At(0x2F4B1C), callLength, { 0x01, 0x12 }, noRights);

        // The magnet's own rights test: no hook skips it, so every feature stays on without it.
        const char* test = "0F B6 85 ?? ?? ?? ?? 0F 10 01 0F 29 85 ?? ?? ?? ?? F2 0F 10 49 10 F2 0F 11 8D ?? ?? ?? ?? "
            "A8 08 0F 84 ?? ?? ?? ?? A8 04 0F 85 ?? ?? ?? ??";
        const std::uint32_t testLength = d.Pattern("rights test", b.At(0x2F5184), test, noTest);
        d.Pattern("after the base check", b.At(0x2F5243), "48 8B 8B ?? ?? ?? ?? C6 85 ?? ?? ?? ?? 01", noTest);
        d.Byte("it tests another slot", b.At(0x2F5187), noTest);
        d.Byte("the result goes to another slot", b.At(0x2F4B37), noTest);
        d.Target("without EditWorld the item isn't skipped", b.At(0x2F51A6), b.At(0x2F51AA), noTest);
        d.Target("with EditBase it goes elsewhere", b.At(0x2F51AE), b.At(0x2F5251), noTest);
        d.Target("with EditBase it goes back", b.At(0x2F51AE), b.At(0x2F4DC5), noTest);
        for (std::uint32_t rva : { kEarly, kLate }) // the same code, but not between the test and hook B
        {
            d.Copy(rva, b.At(0x2F5243), 14);
            d.Target("with EditBase it goes outside the checks", b.At(0x2F51AE), rva, noTest);
            d.Restore(rva, 14);
        }
        moved("rights test before the pickup data", kEarly, b.At(0x2F5184), testLength, { 0x22, 0x2A }, noTest);
        moved("rights test in another function", kOutside, b.At(0x2F5184), testLength, { 0x22, 0x2A }, noTest);
        d.Copy(b.At(0x2F5800), b.At(0x2F5184), testLength);
        d.Expect("rights test found twice", b.At(0x2F5800), noTest);
        d.Restore(b.At(0x2F5800), testLength);
        d.Copy(b.At(0x2F5800), b.At(0x2F4B4B), listLength);
        d.Expect("list found twice", b.At(0x2F5800), noList);
        d.Restore(b.At(0x2F5800), listLength);

        // The roll's own checks (9.10; not the jump offsets and the call target).
        for (std::uint32_t rva = b.At(0x40F651); rva < b.At(0x40F66A); ++rva)
            if (!(rva >= b.At(0x40F656) && rva < b.At(0x40F65A)) && !(rva >= b.At(0x40F662) && rva < b.At(0x40F666)))
                d.Byte("roll checks", rva, noBody);
        CHECK(vanilla[b.At(0x40F660)] == 7, "it asks for Dead");
        d.Set("another state", b.At(0x40F660), { 5 }, noBody);
        d.Target("the state test is no function start", b.At(0x40F662), b.At(0x220963), noBody);
        const Want noRoll{ kNoRoll };
        for (std::uint32_t rva = b.At(0x40FBD2); rva < b.At(0x40FBEF); ++rva)
            if (rva != b.At(0x40FBEC)) // where the new version is kept on the stack
                d.Byte("the roll's RandomLootLock", rva, noRoll);
        // How the ids of entities placed in the world are made (not the stack and field offsets),
        // and the part of them that stays the same. Row 3 goes on, but without placed corpses.
        const Want noPlaced{ kNoRoll, true, true, false };
        const std::uint64_t ids = b.placedIds; // build 27054636: 0x9D915C
        for (std::uint64_t rva = ids; rva < ids + 0x28; ++rva)
            if (rva != ids + 9 && rva != ids + 0xD && rva != ids + 0x1B)
                d.Byte("ids of entities placed in the world", rva, noPlaced);
        for (std::uint32_t at : { 0x5Au, 0x5Cu, 0x60u, 0x61u, 0x67u, 0x9Fu, 0xA0u, 0xA1u, 0xA2u, 0xA3u, 0xA4u, 0xACu, 0xAEu })
            d.Byte("the part of an id that stays the same", ids + at, noPlaced);
        d.Copy(b.spare, ids, 40);
        d.Expect("a second place that makes such ids", b.spare, noPlaced);
        d.Restore(b.spare, 40);
        d.copy[b.At(0x40FBD2)] ^= 8;
        d.Byte("the roll's RandomLootLock and the ids", ids + 0x9F, noPlaced);
        d.Restore(b.At(0x40FBD2), 1);
        CHECK(ReadU32(base, ids + 0xA1) == kSceneIdKey && kSceneIdBit == 0xFFFFF800u << 20 && (kSceneIdBit & kSceneIdKey) != 0 &&
                ~kSceneIdKey == 3u << 18,
            "the key is the id without the load count");

        // The game's type data: size, hash and name of each type, name and offset of each field, and
        // a second type with the same name.
        IMAGE_SECTION_HEADER rdata{};
        {
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(vanilla.data() + reinterpret_cast<const IMAGE_DOS_HEADER*>(vanilla.data())->e_lfanew);
            const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
            for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i)
                if (std::strncmp(reinterpret_cast<const char*>(section[i].Name), ".rdata", 8) == 0)
                    rdata = section[i];
        }
        CHECK(rdata.VirtualAddress == b.rdataBegin && rdata.VirtualAddress + rdata.Misc.VirtualSize == b.rdataEnd, ".rdata 0x%lX..0x%lX",
            rdata.VirtualAddress, rdata.VirtualAddress + rdata.Misc.VirtualSize);
        const auto text = [&](std::uint64_t pointerRva) { // a string in the image, or ""
            std::uint64_t pointer = 0;
            if (pointerRva + 8 > vanilla.size())
                return "";
            std::memcpy(&pointer, vanilla.data() + pointerRva, 8);
            return pointer > base.runtimeBase && pointer - base.runtimeBase < base.size
                ? reinterpret_cast<const char*>(vanilla.data() + (pointer - base.runtimeBase)) : "";
        };
        const auto typeOf = [&](const char* name) {
            const std::uint32_t hash = Fnv1a32(name);
            std::uint64_t type = 0;
            for (std::uint64_t rva = rdata.VirtualAddress; rva + 8 <= rdata.VirtualAddress + rdata.Misc.VirtualSize; rva += 8)
            {
                std::uint32_t value = 0;
                std::memcpy(&value, vanilla.data() + rva, 4);
                if (value == hash && std::strcmp(text(rva - 0x30), name) == 0)
                    type = rva - 0x50;
            }
            return type;
        };
        const struct { const char* name; std::uint64_t rva; Want want; std::vector<const char*> fields; } types[] = {
            { "keen::ecs::InventorySetup", b.inventorySetup, noBody, { "isInitialized" } },
            { "keen::ecs::InteractionOfferRuntime", b.offer, Want{ kNoBody & kNoRoll }, { "lastAcceptData", "offerId", "isOffered", "isDisabled" } },
            { "keen::ecs::RandomLootLock", b.randomLootLock, noRoll, { "isEmpty" } },
            { "keen::ecs::Inventory", b.inventory, Want{ 0x7F, true, false }, { "slots" } },
            { "keen::ItemStack", b.itemStack, Want{ 0x7F, true, false }, { "id", "data" } },
            { "keen::ItemData", b.itemData, Want{ 0x7F, true, false }, { "count" } },
            { "keen::ecs::RuntimePickupItem", b.pickup, noPickup, { "data" } },
            { "keen::ecs::DynamicRuntimePickupItem", b.dynamicPickup, noPickup, { "data" } },
            { "keen::ecs::PickupItemData", b.pickupData, noPickup, { "itemId", "level", "rarity", "pickupAmount" } },
            { "keen::ecs::InteractionLock", b.lock, Want{ kNoLock },
                { "requiredItem", "requiredPermission", "enableWaterLock", "enableToggleLock", "enableBuffLock", "enableDaytimeLock" } },
            { "keen::ecs::DynamicInteractionLock", b.dynamicLock, Want{ kNoLock }, { "itemUsed" } } };
        const std::uint64_t kOtherType = b.otherType; // DestroyOnLoot, which the plan does not check
        const bool otherFound = typeOf("keen::ecs::DestroyOnLoot") == kOtherType;
        CHECK(otherFound, "DestroyOnLoot at 0x%llX", typeOf("keen::ecs::DestroyOnLoot"));
        for (const auto& t : types)
        {
            // A wrong address fails here; the type's own pointers are only followed when it is right.
            const bool found = typeOf(t.name) == t.rva;
            CHECK(found, "%s at 0x%llX", t.name, typeOf(t.name));
            if (!found || !otherFound)
                continue;
            std::uint64_t fields = 0, name = 0;
            std::memcpy(&fields, vanilla.data() + t.rva + 0x58, 8);
            std::memcpy(&name, vanilla.data() + t.rva + 0x20, 8);
            fields -= base.runtimeBase;
            for (std::uint64_t rva : { t.rva + 0x40, t.rva + 0x50, name - base.runtimeBase })
                d.Byte(t.name, rva, t.want, 1);
            for (const char* field : t.fields)
            {
                std::uint64_t at = 0;
                for (std::uint32_t i = 0; i < ReadU32(base, t.rva + 0x48) && at == 0; ++i)
                    if (std::strncmp(text(fields + 0x30ull * i), field, std::strlen(field)) == 0 &&
                        ReadU32(base, fields + 0x30ull * i + 8) == std::strlen(field))
                        at = fields + 0x30ull * i;
                CHECK(at != 0, "%s has %s", t.name, field);
                if (at == 0)
                    continue;
                d.Byte(field, at + 0x18, t.want, 1); // at another offset
                d.Byte(field, at + 8, t.want, 1);    // another name
            }
            d.Copy(kOtherType, t.rva, 0xA0);
            d.Expect("a second type with this name", t.rva, t.want);
            d.Restore(kOtherType, 0xA0);
        }

        // The names in the descriptors of the two systems, one letter short.
        const auto entryOf = [&](const char* system, const char* name) {
            const std::uint64_t descriptor = FindNamedSystemDescriptorRva(base, system);
            std::uint64_t found = 0;
            for (std::uint32_t slot = 0x98; slot < 0x1A0; slot += 8)
            {
                std::uint64_t names = 0, count = 0;
                std::memcpy(&names, vanilla.data() + descriptor + slot, 8);
                std::memcpy(&count, vanilla.data() + descriptor + slot + 8, 8);
                if (names <= base.runtimeBase || names - base.runtimeBase >= base.size || count == 0 || count >= 64)
                    continue;
                for (std::uint64_t i = 0; i < count; ++i)
                    if (std::strcmp(text(names - base.runtimeBase + 16 * i), name) == 0)
                        found = names - base.runtimeBase + 16 * i;
            }
            return found;
        };
        const char* magnetSystem = "player_control_action_sequence";
        const struct { const char* system; const char* name; Want want; } names[] = {
            { magnetSystem, "InventorySetup", noBody }, { "random_loot_on_interaction", "RandomLootLock", noRoll },
            { magnetSystem, "RuntimePickupItem", Want{ kNoLoose & kNoBody } },
            { magnetSystem, "DynamicRuntimePickupItem", Want{ kNoLoose & kNoBody } },
            { magnetSystem, "BasicPlayerInfos", noRights }, { magnetSystem, "InteractionLock", Want{ kNoLock } },
            { magnetSystem, "DynamicInteractionLock", Want{ kNoLock } }, { magnetSystem, "Actor", Want{ kNoLoose & kNoBody } },
            { magnetSystem, "Inventory", Want{ kNoLoose & kNoPass & kNoBody, true, false } } };
        for (const auto& n : names)
        {
            const std::uint64_t entry = entryOf(n.system, n.name);
            CHECK(entry != 0, "%s lists %s", n.system, n.name);
            --d.copy[entry + 8];
            d.Expect(n.name, entry, n.want);
            d.Restore(entry + 8, 1);
        }
        {
            // Neither the names nor the code give the pickup offsets: they stay 0, and no body is
            // looted. The name of the old build doesn't count.
            for (const char* name : { "RuntimePickupItem", "DynamicRuntimePickupItem" })
                d.copy[entryOf(magnetSystem, name) + 8] = 10; // "RuntimePic" and "DynamicRun"
            d.copy[b.At(0x2F513B)] ^= 8;
            d.Expect("pickup components unknown", b.At(0x2F513B), noPickup);
            CHECK(d.plan.offsets.pickupItemStatic == 0 && d.plan.offsets.pickupItemDynamic == 0, "no offset is made up");
            d.copy = vanilla;
            d.view.bytes = d.copy.data();
        }
        // The roll not found at all: rows 3 and 4 off, nothing else.
        d.Byte("no random loot system", FindNamedSystemDescriptorRva(base, "random_loot_on_interaction") + 8, Want{ kNoBody & kNoRoll }, 1);
        d.Expect("restored", 0, Want{});
        CHECK(d.copy == vanilla && d.plan.gateHelper == b.At(0x2C2540) && d.plan.hookBAfterGate == b.At(0x2F52CE), "every change was undone");
        std::printf("%s layout drift: %d changed images\n", b.name, d.cases);

        // What the minimap reads for the same player (its code and these values are the minimap's).
        LocalPlayerLayout::Layout local;
        d.copy[b.At(0x3C0810) + 2] = 8; // LocalPlayerData compares another field
        CHECK(!LocalPlayerLayout::Decode(d.view, b.At(0x2BA6C0), local) && local.entityList == 0, "changed local player compare: filter unknown");
        d.copy[b.At(0x3C0810) + 2] = 4;
        d.copy[b.At(0x2BA7A0) + 4] = 0x80; // another record slot
        CHECK(!LocalPlayerLayout::Decode(d.view, b.At(0x2BA6C0), local), "LocalPlayerData in another record slot: filter unknown");
        d.copy[b.At(0x2BA7A0) + 4] = 0x78;
        CHECK(LocalPlayerLayout::Decode(d.view, b.At(0x2BA6C0), local) && local.entityList == 0x838, "restored");
    }

    // Patches of other mods in the supported exe. They need no dumps, so nothing can skip them.
    void TestConflict(const Build& b, const std::vector<std::uint8_t>& vanilla, const MinimapImage::ImageView& base)
    {
        using namespace LootPlan;
        using Want = Drift::Want;
        Drift d(vanilla, base);
        const Want conflict{ kFeatureEntry, true, true, true, true };
        const std::vector<std::uint8_t> jump = { 0xE9, 0x9D, 0xDF, 0xCE, 0xFF };
        d.Set("box disp32 elsewhere", b.At(0x2F49C3), { 0x74, 0xE7, 0xCF, 0xFF }, conflict);
        d.Set("xmm13 constant elsewhere", b.At(0x2F4CBB), { 0xEA, 0xE4, 0xCF, 0xFF }, conflict);
        d.Set("jump at hook N", b.At(0x2F52E2), jump, conflict);
        d.Set("jump at the take", b.At(0x2F52EC), jump, Want{ kFeatureEntry, true, true, true, true });
        d.Set("box query call to outside the exe", b.At(0x2F4C34), { 0x69, 0xE5, 0xCD, 0xFF }, conflict);
        const std::uint32_t inside = static_cast<std::uint32_t>(b.helpers[kHelperQuery] + 8 - (b.At(0x2F4C34) + 4));
        d.Set("box query call into a function", b.At(0x2F4C34), { static_cast<std::uint8_t>(inside), static_cast<std::uint8_t>(inside >> 8),
            static_cast<std::uint8_t>(inside >> 16), static_cast<std::uint8_t>(inside >> 24) }, conflict);
        for (std::uint32_t hash : { 0x08775A90u, kHashInventory, 0u }) // the old build's PickupItem too
            d.Set("another query hash", b.pickupHash, { static_cast<std::uint8_t>(hash), static_cast<std::uint8_t>(hash >> 8),
                static_cast<std::uint8_t>(hash >> 16), static_cast<std::uint8_t>(hash >> 24) }, conflict);
        // A jump at the entry is recognised, although nothing else can be resolved then.
        for (std::uint8_t first : { std::uint8_t{ 0xE9 }, std::uint8_t{ 0xFF }, std::uint8_t{ 0xCC } })
        {
            d.Set("jump at the entry", b.At(0x2F4960), { first }, Want{ 0, false, false, false, true });
            CHECK(std::strstr(d.plan.conflictMessage, "already hooked") != nullptr && d.plan.magnet == 0, "entry: '%s'", d.plan.conflictMessage);
        }
        // At hook A or the start of hook B, the anchor is missing: a site failure (reason 2), not a
        // conflict. Rows 1 and 2 can't be installed next to it, the others can.
        d.Set("jump at hook A", b.At(0x2F4F1B), jump, Want{ kNoLoose });
        d.Set("jump at hook B", b.At(0x2F52B8), jump, Want{ kNoLoose, false });
        CHECK(d.plan.failMessage[1][0] != 0 && d.plan.sites[kSiteHookB].rva == 0, "hook B: '%s'", d.plan.failMessage[1]);
        for (std::uint32_t rva : { b.At(0x2F4F1Bu), b.At(0x2F52B8u), b.At(0x2F52E2u) })
            std::copy(jump.begin(), jump.end(), d.copy.begin() + rva);
        d.Expect("jumps at all three loose-item sites", b.At(0x2F4F1B), Want{ kNoLoose, false });
        d.copy[b.At(0x2F4960)] = 0xE9;
        d.Expect("and at the entry", b.At(0x2F4960), Want{ 0, false, false, false, true });
        d.copy = vanilla;
        d.view.bytes = d.copy.data();
        // The prompt byte may already be EB (hidden): still fine.
        d.Set("prompt hidden", b.At(0x2BE71B), { 0xEB }, Want{});
        CHECK(d.plan.sites[kSitePrompt].vanilla[0] == 0xEB, "prompt EB accepted");
        d.Set("another prompt byte", b.At(0x2BE71B), { 0x75 }, Want{ 0x7F & ~kFeaturePrompt });
        d.Expect("restored", 0, Want{});
        CHECK(d.cases == 19, "every edit was tried (%d)", d.cases);
        std::printf("%s conflict test: %d changed images\n", b.name, d.cases);
    }

    // ---- stubs (2.0 stub rules, 2.1.2-2.1.4) ----

    LootPlan::Plan SyntheticPlan()
    {
        // The RVAs of build 27054636; used when the exe copy is missing as well.
        LootPlan::Plan plan;
        plan.okFeatures = LootPlan::kFeatureEntry | LootPlan::kFeatureLoose | LootPlan::kFeaturePass;
        plan.magnet = 0x2F4960;
        const std::uint8_t entry[12] = { 0x88, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x57 };
        plan.sites[LootPlan::kSiteEntry].rva = 0x2F4960;
        plan.sites[LootPlan::kSiteEntry].length = 12;
        plan.sites[LootPlan::kSiteEntry].writeLength = 9;
        std::memcpy(plan.sites[LootPlan::kSiteEntry].vanilla, entry, 12);
        plan.sites[LootPlan::kSiteBox].rva = 0x2F49C3;
        plan.sites[LootPlan::kSiteBox].length = 4;
        plan.sites[LootPlan::kSiteBox].writeLength = 4;
        const std::uint8_t box[4] = { 0x05, 0x12, 0x11, 0x01 };
        std::memcpy(plan.sites[LootPlan::kSiteBox].vanilla, box, 4);
        const std::uint8_t hookA[22] = { 0xF3, 0x0F, 0x5C, 0xC6, 0x41, 0x0F, 0x28, 0xFB, 0xF3, 0x0F, 0x5F, 0xF8, 0x41, 0x0F, 0x2F, 0xFD, 0x0F, 0x87, 0x89, 0x07, 0x00, 0x00 };
        plan.sites[LootPlan::kSiteHookA].rva = 0x2F4F1B;
        plan.sites[LootPlan::kSiteHookA].length = 22;
        plan.sites[LootPlan::kSiteHookA].writeLength = 8;
        std::memcpy(plan.sites[LootPlan::kSiteHookA].vanilla, hookA, 22);
        const std::uint8_t hookB[9] = { 0x0F, 0x2F, 0xF8, 0x0F, 0x87, 0xF9, 0x03, 0x00, 0x00 };
        plan.sites[LootPlan::kSiteHookB].rva = 0x2F52B8;
        plan.sites[LootPlan::kSiteHookB].length = 9;
        plan.sites[LootPlan::kSiteHookB].writeLength = 9;
        std::memcpy(plan.sites[LootPlan::kSiteHookB].vanilla, hookB, 9);
        const std::uint8_t hookN[10] = { 0x44, 0x0F, 0x2F, 0xE7, 0x0F, 0x86, 0xA7, 0x00, 0x00, 0x00 };
        plan.sites[LootPlan::kSiteHookN].rva = 0x2F52E2;
        plan.sites[LootPlan::kSiteHookN].length = 10;
        plan.sites[LootPlan::kSiteHookN].writeLength = 10;
        std::memcpy(plan.sites[LootPlan::kSiteHookN].vanilla, hookN, 10);
        plan.skipTarget = 0x2F56BA;
        plan.hookAContinue = 0x2F4F31;
        plan.hookBContinue = 0x2F52C1;
        plan.hookBAfterGate = 0x2F52CE;
        plan.nearTake = 0x2F52EC;
        plan.nearPull = 0x2F5393;
        const struct { std::uint64_t rva; std::uint8_t length, bytes[7]; } extras[LootPlan::kExtraCount] = {
            { 0x2F4F98, 4, { 0x80, 0xD9, 0x10, 0x01 } }, { 0x2F4FC8, 4, { 0x50, 0xD9, 0x10, 0x01 } },
            { 0x2C5121, 7, { 0x0F, 0xB7, 0x83, 0x0E, 0x01, 0x00, 0x00 } } };
        for (int i = 0; i < LootPlan::kExtraCount; ++i)
        {
            plan.extras[i].rva = extras[i].rva;
            plan.extras[i].length = plan.extras[i].writeLength = extras[i].length;
            std::memcpy(plan.extras[i].vanilla, extras[i].bytes, extras[i].length);
        }
        plan.raySites = plan.partialSite = true;
        return plan;
    }

    // Golden assembly for TestAddresses(). Verified by disassembling with dumpbin
    // (docs/loot-menu.md 2.7 "stubs").
    // GOLDEN_BYTES_BEGIN
    const char* kGoldenStubA =
        "F3 0F 5C C6 41 0F 28 FB F3 0F 5F F8 80 3D B1 FF FE FF 00 0F 85 0F 00 00 00 41 0F 2F FD 0F 87 57 "
        "56 30 00 E9 C9 4E 30 00 48 83 EC 08 50 51 52 41 50 41 51 41 52 41 53 53 48 8B DC 48 83 E4 F0 48 "
        "81 EC 80 00 00 00 0F 29 44 24 20 0F 29 4C 24 30 0F 29 54 24 40 0F 29 5C 24 50 0F 29 64 24 60 0F "
        "29 6C 24 70 48 8B 0B 48 8B 93 98 00 00 00 44 8B C7 0F 28 DF FF 15 76 FF FF FF F3 41 0F 5F C5 F3 "
        "0F 11 43 40 0F 28 44 24 20 0F 28 4C 24 30 0F 28 54 24 40 0F 28 5C 24 50 0F 28 64 24 60 0F 28 6C "
        "24 70 48 8B E3 5B 41 5B 41 5A 41 59 41 58 5A 59 58 0F 2F 3C 24 48 8D 64 24 08 0F 87 BA 55 30 00 "
        "E9 2C 4E 30 00";
    const char* kGoldenStubB =
        "80 3D BD FE FE FF 00 0F 85 0E 00 00 00 0F 2F F8 0F 87 64 55 30 00 E9 66 51 30 00 50 65 8B 04 25 "
        "48 00 00 00 3B 05 9E FE FE FF 58 0F 85 DC FF FF FF 3B 3D 95 FE FE FF 0F 85 D0 FF FF FF C7 05 8D "
        "FE FE FF 01 00 00 00 48 83 EC 10 0F 11 0C 24 F3 0F 10 0D 79 FE FE FF F3 0F 5F C8 0F 2F F9 0F 10 "
        "0C 24 48 8D 64 24 10 0F 87 0D 55 30 00 E9 1C 51 30 00";
    const char* kGoldenStubN =
        "83 3D 59 FE FE FF 00 0F 85 0F 00 00 00 44 0F 2F E7 0F 86 BC 51 30 00 E9 10 51 30 00 48 83 EC 08 "
        "50 51 52 41 50 41 51 41 52 41 53 53 48 8B DC 48 83 E4 F0 48 81 EC 80 00 00 00 0F 29 44 24 20 0F "
        "29 4C 24 30 0F 29 54 24 40 0F 29 5C 24 50 0F 29 64 24 60 0F 29 6C 24 70 48 8B 0B 48 8B 93 98 00 "
        "00 00 44 8B C7 0F 28 DF FF 15 0A FE FF FF 89 43 40 0F 28 44 24 20 0F 28 4C 24 30 0F 28 54 24 40 "
        "0F 28 5C 24 50 0F 28 64 24 60 0F 28 6C 24 70 48 8B E3 5B 41 5B 41 5A 41 59 41 58 5A 59 58 83 3C "
        "24 01 48 8D 64 24 08 0F 84 7F 50 30 00 0F 82 47 54 30 00 E9 55 FF FF FF";
    const char* kGoldenStubPartial =
        "0F B7 83 0E 01 00 00 51 39 44 24 60 0F 83 73 00 00 00 83 7C 24 60 01 0F 82 68 00 00 00 65 8B 0C "
        "25 48 00 00 00 3B 0D 3D FD FE FF 0F 84 5A 00 00 00 3B 0D 35 FD FE FF 0F 84 4E 00 00 00 3B 0D 2D "
        "FD FE FF 0F 84 42 00 00 00 3B 0D 25 FD FE FF 0F 84 36 00 00 00 3B 0D 1D FD FE FF 0F 84 2A 00 00 "
        "00 3B 0D 15 FD FE FF 0F 84 1E 00 00 00 3B 0D 0D FD FE FF 0F 84 12 00 00 00 3B 0D 05 FD FE FF 0F "
        "84 06 00 00 00 59 E9 00 00 00 00 89 0D D3 FC FE FF B8 01 00 00 00 E9 EA FF FF FF";
    // GOLDEN_BYTES_END

    constexpr std::uint32_t kPartialBack = 0x87; // disp32 of its jump back, 0 in the text above
    std::string Hex(const std::uint8_t* bytes, std::size_t n)
    {
        std::string out;
        char b[4];
        for (std::size_t i = 0; i < n; ++i)
        {
            std::snprintf(b, sizeof(b), i == 0 ? "%02X" : " %02X", bytes[i]);
            out += b;
        }
        return out;
    }

    void TestStubsGolden(const LootPlan::Plan& plan, const char* dumpPath)
    {
        // The golden bytes were assembled for 27063612, whose magnet is at 0x2F4960. On a build
        // whose code moved, the exe is placed so that the magnet lands at the same address: every
        // target of the stubs moved with it, so the bytes must be the same.
        LootPatch::Addresses a = TestAddresses();
        a.exeBase = kGoldenExe - (plan.magnet - 0x2F4960);
        static LootPatch::Assembled out;
        char message[200] = {};
        CHECK(LootPatch::AssembleStubs(plan, a, true, out, message, sizeof(message)), "assemble: %s", message);
        CHECK(out.stubASize == 0xC5 && out.stubBSize == 0x72 && out.stubNSize == 0xB8 && out.stubPartialSize == 0x9B,
            "stub sizes 0x%X 0x%X 0x%X 0x%X", out.stubASize, out.stubBSize, out.stubNSize, out.stubPartialSize);
        // The jump back to canTake is the only part that depends on where that function is.
        std::int32_t back4 = 0;
        const std::string partialBytes = Hex(out.code + LootPatch::kCodeStubPartial, out.stubPartialSize);
        if (dumpPath != nullptr)
        {
            FILE* f = nullptr;
            if (fopen_s(&f, dumpPath, "wb") == 0 && f != nullptr)
            {
                std::fwrite(out.code, 1, LootPatch::kPageSize, f);
                std::fclose(f);
            }
            std::printf("A %u: %s\nB %u: %s\nN %u: %s\nP %u: %s\n", out.stubASize, Hex(out.code + LootPatch::kCodeStubA, out.stubASize).c_str(),
                out.stubBSize, Hex(out.code + LootPatch::kCodeStubB, out.stubBSize).c_str(), out.stubNSize,
                Hex(out.code + LootPatch::kCodeStubN, out.stubNSize).c_str(), out.stubPartialSize, partialBytes.c_str());
        }
        CHECK(Hex(out.code + LootPatch::kCodeStubA, out.stubASize) == kGoldenStubA, "stub A bytes differ from the golden assembly");
        CHECK(Hex(out.code + LootPatch::kCodeStubB, out.stubBSize) == kGoldenStubB, "stub B bytes differ from the golden assembly");
        CHECK(Hex(out.code + LootPatch::kCodeStubN, out.stubNSize) == kGoldenStubN, "stub N bytes differ from the golden assembly");
        std::memcpy(&back4, out.code + LootPatch::kCodeStubPartial + kPartialBack, 4);
        std::memset(out.code + LootPatch::kCodeStubPartial + kPartialBack, 0, 4);
        CHECK(Hex(out.code + LootPatch::kCodeStubPartial, out.stubPartialSize) == kGoldenStubPartial, "canTake stub bytes differ from the golden assembly");
        CHECK(kGoldenCode + LootPatch::kCodeStubPartial + kPartialBack + 4 + back4 == a.exeBase + plan.extras[LootPlan::kExtraPartial].rva + 7,
            "canTake stub returns behind the replaced instruction");

        // Entry jump: jmp [rip+0]; dq wrapper. Trampoline: 12 stolen bytes; jmp entry+12.
        const std::uint8_t jump[6] = { 0xFF, 0x25, 0, 0, 0, 0 };
        std::uint64_t wrapper = 0;
        std::memcpy(&wrapper, out.code + 6, 8);
        CHECK(std::memcmp(out.code, jump, 6) == 0 && wrapper == kGoldenWrapper, "entry jump");
        CHECK(out.trampoline == kGoldenCode + LootPatch::kCodeTrampoline, "trampoline address");
        CHECK(std::memcmp(out.code + LootPatch::kCodeTrampoline, plan.sites[LootPlan::kSiteEntry].vanilla, 12) == 0, "stolen bytes");
        const std::uint8_t* back = out.code + LootPatch::kCodeTrampoline + 12;
        std::int32_t rel = 0;
        std::memcpy(&rel, back + 1, 4);
        CHECK(back[0] == 0xE9 && kGoldenCode + LootPatch::kCodeTrampoline + 17 + rel == a.exeBase + plan.magnet + 12, "trampoline returns to entry+12");

        // Site patches: jmp rel32 to the stub + NOP fill; the box disp32 targets F_box.
        // Written bytes: the jmp plus the rest of the instruction it overlaps (entry: up to the
        // pushes, A: subss+movaps); later instructions of the site stay intact.
        const struct { int site; std::uint32_t stub; int length; } jumps[] = {
            { LootPlan::kSiteEntry, LootPatch::kCodeEntryJump, 9 }, { LootPlan::kSiteHookA, LootPatch::kCodeStubA, 8 },
            { LootPlan::kSiteHookB, LootPatch::kCodeStubB, 9 }, { LootPlan::kSiteHookN, LootPatch::kCodeStubN, 10 } };
        for (const auto& j : jumps)
        {
            const LootPatch::SitePatch& p = out.sites[j.site];
            std::int32_t r = 0;
            std::memcpy(&r, p.bytes + 1, 4);
            CHECK(p.length == j.length && p.bytes[0] == 0xE9 && a.exeBase + p.rva + 5 + r == kGoldenCode + j.stub, "site %d jump", j.site);
            bool nops = true;
            for (int k = 5; k < p.length; ++k)
                nops = nops && p.bytes[k] == 0x90;
            CHECK(nops, "site %d NOP fill", j.site);
            CHECK(std::memcmp(p.expected, plan.sites[j.site].vanilla, p.length) == 0, "site %d expected bytes", j.site);
        }
        std::int32_t disp = 0;
        std::memcpy(&disp, out.sites[LootPlan::kSiteBox].bytes, 4);
        CHECK(out.sites[LootPlan::kSiteBox].length == 4 && a.exeBase + plan.sites[LootPlan::kSiteBox].rva + 4 + disp == kGoldenData + LootPatch::kDataBox, "box disp32 -> F_box");

        // The extra sites: two heights of the sight ray, and the jump out of canTake.
        CHECK(plan.raySites && plan.partialSite, "extra sites");
        const std::uint32_t heights[2] = { LootPatch::kDataRayPlayer, LootPatch::kDataRayItem };
        for (int i = 0; i < 2; ++i)
        {
            const LootPatch::SitePatch& p = out.extras[LootPlan::kExtraRayPlayer + i];
            std::memcpy(&disp, p.bytes, 4);
            CHECK(p.length == 4 && a.exeBase + p.rva + 4 + disp == kGoldenData + heights[i] &&
                    std::memcmp(p.expected, plan.extras[LootPlan::kExtraRayPlayer + i].vanilla, 4) == 0,
                "ray height %d -> data page", i);
        }
        const LootPatch::SitePatch& partial = out.extras[LootPlan::kExtraPartial];
        std::memcpy(&disp, partial.bytes + 1, 4);
        CHECK(partial.length == 7 && partial.bytes[0] == 0xE9 && partial.bytes[5] == 0x90 && partial.bytes[6] == 0x90 &&
                a.exeBase + partial.rva + 5 + disp == kGoldenCode + LootPatch::kCodeStubPartial,
            "canTake jumps to its stub");

        // rel32 reach: a code page 3 GB away must be refused.
        LootPatch::Addresses farCode = a;
        farCode.codePage = kGoldenExe + 0xC0000000ull;
        CHECK(!LootPatch::AssembleStubs(plan, farCode, true, out, message, sizeof(message)), "far code page refused");
        LootPatch::Addresses farData = a;
        farData.dataPage = kGoldenExe - 0xC0000000ull;
        CHECK(!LootPatch::AssembleStubs(plan, farData, true, out, message, sizeof(message)), "far data page refused");
        CHECK(LootPatch::Rel32Reachable(0x140000000ull, 0x1C0000000ull - 1) && !LootPatch::Rel32Reachable(0x140000000ull, 0x1C0000001ull),
            "Rel32Reachable bounds");
    }

    // ---- stub execution (machine-code harness, no game) ----

    // ml64 output of the MASM source at the end of this file (kept inline so the test needs only cl):
    // harness_entry +0x000, harness_common +0x144, fake_c +0x28B, fake_data +0x308; one REL32 at
    // +0x28E (mov rax,[fake_data]) is fixed up at load.
    const std::uint8_t kHarness[] = {
        0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8B, 0xE9, 0x0F,
        0x11, 0xB5, 0xB0, 0x02, 0x00, 0x00, 0x0F, 0x11, 0xBD, 0xC0, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x11,
        0x85, 0xD0, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x11, 0x8D, 0xE0, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x11,
        0x95, 0xF0, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x11, 0x9D, 0x00, 0x03, 0x00, 0x00, 0x44, 0x0F, 0x11,
        0xA5, 0x10, 0x03, 0x00, 0x00, 0x44, 0x0F, 0x11, 0xAD, 0x20, 0x03, 0x00, 0x00, 0x44, 0x0F, 0x11,
        0xB5, 0x30, 0x03, 0x00, 0x00, 0x44, 0x0F, 0x11, 0xBD, 0x40, 0x03, 0x00, 0x00, 0x48, 0x89, 0x65,
        0x08, 0x48, 0x81, 0xEC, 0x00, 0x02, 0x00, 0x00, 0x48, 0x83, 0xE4, 0xF0, 0x48, 0x8B, 0x45, 0x20,
        0x48, 0x89, 0x44, 0x24, 0x50, 0x48, 0x89, 0xA5, 0xB0, 0x03, 0x00, 0x00, 0x0F, 0x10, 0x45, 0x30,
        0x0F, 0x10, 0x4D, 0x40, 0x0F, 0x10, 0x55, 0x50, 0x0F, 0x10, 0x5D, 0x60, 0x0F, 0x10, 0x65, 0x70,
        0x0F, 0x10, 0xAD, 0x80, 0x00, 0x00, 0x00, 0x0F, 0x10, 0xB5, 0x90, 0x00, 0x00, 0x00, 0x0F, 0x10,
        0xBD, 0xA0, 0x00, 0x00, 0x00, 0x44, 0x0F, 0x10, 0x85, 0xB0, 0x00, 0x00, 0x00, 0x44, 0x0F, 0x10,
        0x8D, 0xC0, 0x00, 0x00, 0x00, 0x44, 0x0F, 0x10, 0x95, 0xD0, 0x00, 0x00, 0x00, 0x44, 0x0F, 0x10,
        0x9D, 0xE0, 0x00, 0x00, 0x00, 0x44, 0x0F, 0x10, 0xA5, 0xF0, 0x00, 0x00, 0x00, 0x44, 0x0F, 0x10,
        0xAD, 0x00, 0x01, 0x00, 0x00, 0x44, 0x0F, 0x10, 0xB5, 0x10, 0x01, 0x00, 0x00, 0x44, 0x0F, 0x10,
        0xBD, 0x20, 0x01, 0x00, 0x00, 0x48, 0x8B, 0x5D, 0x10, 0x48, 0x8B, 0x7D, 0x18, 0x48, 0x8B, 0x85,
        0x50, 0x03, 0x00, 0x00, 0x48, 0x8B, 0x8D, 0x58, 0x03, 0x00, 0x00, 0x48, 0x8B, 0x95, 0x60, 0x03,
        0x00, 0x00, 0x48, 0x8B, 0xB5, 0x68, 0x03, 0x00, 0x00, 0x4C, 0x8B, 0x85, 0x70, 0x03, 0x00, 0x00,
        0x4C, 0x8B, 0x8D, 0x78, 0x03, 0x00, 0x00, 0x4C, 0x8B, 0x95, 0x80, 0x03, 0x00, 0x00, 0x4C, 0x8B,
        0x9D, 0x88, 0x03, 0x00, 0x00, 0x4C, 0x8B, 0xA5, 0x90, 0x03, 0x00, 0x00, 0x4C, 0x8B, 0xAD, 0x98,
        0x03, 0x00, 0x00, 0x4C, 0x8B, 0xB5, 0xA0, 0x03, 0x00, 0x00, 0x4C, 0x8B, 0xBD, 0xA8, 0x03, 0x00,
        0x00, 0xFF, 0x65, 0x00, 0x48, 0x89, 0x85, 0x30, 0x01, 0x00, 0x00, 0x48, 0x89, 0x8D, 0x38, 0x01,
        0x00, 0x00, 0x48, 0x89, 0x95, 0x40, 0x01, 0x00, 0x00, 0x48, 0x89, 0x9D, 0x48, 0x01, 0x00, 0x00,
        0x48, 0x89, 0xA5, 0x50, 0x01, 0x00, 0x00, 0x48, 0x89, 0xAD, 0x58, 0x01, 0x00, 0x00, 0x48, 0x89,
        0xB5, 0x60, 0x01, 0x00, 0x00, 0x48, 0x89, 0xBD, 0x68, 0x01, 0x00, 0x00, 0x4C, 0x89, 0x85, 0x70,
        0x01, 0x00, 0x00, 0x4C, 0x89, 0x8D, 0x78, 0x01, 0x00, 0x00, 0x4C, 0x89, 0x95, 0x80, 0x01, 0x00,
        0x00, 0x4C, 0x89, 0x9D, 0x88, 0x01, 0x00, 0x00, 0x4C, 0x89, 0xA5, 0x90, 0x01, 0x00, 0x00, 0x4C,
        0x89, 0xAD, 0x98, 0x01, 0x00, 0x00, 0x4C, 0x89, 0xB5, 0xA0, 0x01, 0x00, 0x00, 0x4C, 0x89, 0xBD,
        0xA8, 0x01, 0x00, 0x00, 0x0F, 0x11, 0x85, 0xB0, 0x01, 0x00, 0x00, 0x0F, 0x11, 0x8D, 0xC0, 0x01,
        0x00, 0x00, 0x0F, 0x11, 0x95, 0xD0, 0x01, 0x00, 0x00, 0x0F, 0x11, 0x9D, 0xE0, 0x01, 0x00, 0x00,
        0x0F, 0x11, 0xA5, 0xF0, 0x01, 0x00, 0x00, 0x0F, 0x11, 0xAD, 0x00, 0x02, 0x00, 0x00, 0x0F, 0x11,
        0xB5, 0x10, 0x02, 0x00, 0x00, 0x0F, 0x11, 0xBD, 0x20, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x11, 0x85,
        0x30, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x11, 0x8D, 0x40, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x11, 0x95,
        0x50, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x11, 0x9D, 0x60, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x11, 0xA5,
        0x70, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x11, 0xAD, 0x80, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x11, 0xB5,
        0x90, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x11, 0xBD, 0xA0, 0x02, 0x00, 0x00, 0x48, 0x8B, 0x65, 0x08,
        0x0F, 0x10, 0xB5, 0xB0, 0x02, 0x00, 0x00, 0x0F, 0x10, 0xBD, 0xC0, 0x02, 0x00, 0x00, 0x44, 0x0F,
        0x10, 0x85, 0xD0, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x10, 0x8D, 0xE0, 0x02, 0x00, 0x00, 0x44, 0x0F,
        0x10, 0x95, 0xF0, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x10, 0x9D, 0x00, 0x03, 0x00, 0x00, 0x44, 0x0F,
        0x10, 0xA5, 0x10, 0x03, 0x00, 0x00, 0x44, 0x0F, 0x10, 0xAD, 0x20, 0x03, 0x00, 0x00, 0x44, 0x0F,
        0x10, 0xB5, 0x30, 0x03, 0x00, 0x00, 0x44, 0x0F, 0x10, 0xBD, 0x40, 0x03, 0x00, 0x00, 0x41, 0x5F,
        0x41, 0x5E, 0x41, 0x5D, 0x41, 0x5C, 0x5F, 0x5E, 0x5D, 0x5B, 0xC3, 0x48, 0x8B, 0x05, 0x00, 0x00,
        0x00, 0x00, 0x48, 0x89, 0x08, 0x48, 0x89, 0x50, 0x08, 0x4C, 0x89, 0x40, 0x10, 0x4C, 0x8B, 0xCC,
        0x49, 0x83, 0xE1, 0x0F, 0x4C, 0x89, 0x48, 0x18, 0xFF, 0x40, 0x20, 0xF3, 0x0F, 0x10, 0x40, 0x24,
        0x48, 0xB9, 0xD1, 0xBA, 0xD0, 0xBA, 0xD0, 0xBA, 0xD0, 0xBA, 0x48, 0xBA, 0xD2, 0xBA, 0xD0, 0xBA,
        0xD0, 0xBA, 0xD0, 0xBA, 0x49, 0xB8, 0xD3, 0xBA, 0xD0, 0xBA, 0xD0, 0xBA, 0xD0, 0xBA, 0x49, 0xB9,
        0xD4, 0xBA, 0xD0, 0xBA, 0xD0, 0xBA, 0xD0, 0xBA, 0x49, 0xBA, 0xD5, 0xBA, 0xD0, 0xBA, 0xD0, 0xBA,
        0xD0, 0xBA, 0x49, 0xBB, 0xD6, 0xBA, 0xD0, 0xBA, 0xD0, 0xBA, 0xD0, 0xBA, 0x66, 0x0F, 0x76, 0xC9,
        0x66, 0x0F, 0x76, 0xD2, 0x66, 0x0F, 0x76, 0xDB, 0x66, 0x0F, 0x76, 0xE4, 0x66, 0x0F, 0x76, 0xED,
        0x8B, 0x40, 0x28, 0xC3, 0x0F, 0x1F, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    constexpr std::size_t kHarnessCommon = 0x144;
    constexpr std::size_t kHarnessFakeC = 0x28B;
    constexpr std::size_t kHarnessFakeData = 0x308;
    constexpr std::size_t kHarnessReloc = 0x28E;

#pragma pack(push, 1)
    struct HarnessCtx
    {
        std::uint64_t stub;          // 0x000
        std::uint64_t savedRsp;      // 0x008
        std::uint64_t inRbx;         // 0x010
        std::uint64_t inRdi;         // 0x018
        std::uint64_t entity;        // 0x020 -> [rsp+50h] of the fake magnet frame
        std::uint32_t exitCode;      // 0x028
        std::uint32_t pad0;
        float inXmm[16][4];          // 0x030
        std::uint64_t outGpr[16];    // 0x130 rax rcx rdx rbx rsp rbp rsi rdi r8..r15
        float outXmm[16][4];         // 0x1B0
        std::uint8_t savedXmm[160];  // 0x2B0
        std::uint64_t inGpr[12];     // 0x350 rax rcx rdx rsi r8 r9 r10 r11 r12 r13 r14 r15
        std::uint64_t frameRsp;      // 0x3B0
    };
#pragma pack(pop)
    static_assert(offsetof(HarnessCtx, exitCode) == 0x28 && offsetof(HarnessCtx, inXmm) == 0x30 && offsetof(HarnessCtx, outGpr) == 0x130 &&
            offsetof(HarnessCtx, outXmm) == 0x1B0 && offsetof(HarnessCtx, savedXmm) == 0x2B0 && offsetof(HarnessCtx, inGpr) == 0x350 &&
            offsetof(HarnessCtx, frameRsp) == 0x3B0, "HarnessCtx layout");

    struct FakeData
    {
        std::uint64_t rcx, rdx, r8, rspMod16; // 0x00
        std::uint32_t calls;                  // 0x20
        float retFloat;                       // 0x24
        std::int32_t retInt;                  // 0x28
    };

    enum Exit : std::uint32_t { kExitNone = 0, kExitSkip = 1, kExitContA = 2, kExitContB = 3, kExitTake = 4, kExitPull = 5, kExitEntry12 = 6,
        kExitWrapper = 7, kExitAfterGate = 8, kExitCanTake = 9 };
    constexpr std::uint32_t kRigWrapperPad = 0x2F0000; // landing pad that stands in for LootMagnetWrapper

    struct StubRig
    {
        std::uint8_t* block = nullptr;   // fake exe (landing pads) + code + data + harness
        std::uint8_t* code = nullptr;
        LootPatch::StubData* data = nullptr;
        std::uint8_t* harness = nullptr;
        FakeData* fake = nullptr;
        LootPatch::Assembled assembled;
        bool ok = false;
    };

    void WriteLanding(std::uint8_t* at, std::uint32_t exitCode, std::uint8_t* common)
    {
        // mov dword [rbp+28h], exitCode ; jmp common
        at[0] = 0xC7;
        at[1] = 0x45;
        at[2] = 0x28;
        std::memcpy(at + 3, &exitCode, 4);
        at[7] = 0xE9;
        const std::int32_t rel = static_cast<std::int32_t>(common - (at + 12));
        std::memcpy(at + 8, &rel, 4);
    }

    StubRig& BuildRig(const LootPlan::Plan& plan)
    {
        static StubRig rig;
        rig = StubRig{};
        rig.block = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x400000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
        if (rig.block == nullptr)
            return rig;
        std::memset(rig.block, 0xCC, 0x300000);
        rig.code = rig.block + 0x300000;
        rig.data = reinterpret_cast<LootPatch::StubData*>(rig.block + 0x301000);
        rig.harness = rig.block + 0x302000;
        std::memcpy(rig.harness, kHarness, sizeof(kHarness));
        const std::int32_t fix = static_cast<std::int32_t>(kHarnessFakeData - (kHarnessReloc + 4));
        std::memcpy(rig.harness + kHarnessReloc, &fix, 4);
        rig.fake = reinterpret_cast<FakeData*>(rig.block + 0x303000);
        const std::uint64_t fakeAddress = reinterpret_cast<std::uint64_t>(rig.fake);
        std::memcpy(rig.harness + kHarnessFakeData, &fakeAddress, 8);
        std::uint8_t* common = rig.harness + kHarnessCommon;
        WriteLanding(rig.block + plan.skipTarget, kExitSkip, common);
        WriteLanding(rig.block + plan.hookAContinue, kExitContA, common);
        WriteLanding(rig.block + plan.hookBContinue, kExitContB, common);
        WriteLanding(rig.block + plan.hookBAfterGate, kExitAfterGate, common);
        WriteLanding(rig.block + plan.nearTake, kExitTake, common);
        WriteLanding(rig.block + plan.nearPull, kExitPull, common);
        WriteLanding(rig.block + plan.magnet + 12, kExitEntry12, common);
        WriteLanding(rig.block + kRigWrapperPad, kExitWrapper, common);
        WriteLanding(rig.block + plan.extras[LootPlan::kExtraPartial].rva + 7, kExitCanTake, common);

        LootPatch::Addresses a;
        a.exeBase = reinterpret_cast<std::uint64_t>(rig.block);
        a.codePage = reinterpret_cast<std::uint64_t>(rig.code);
        a.dataPage = reinterpret_cast<std::uint64_t>(rig.data);
        a.magnetWrapper = reinterpret_cast<std::uint64_t>(rig.block + kRigWrapperPad);
        a.extRangeA = reinterpret_cast<std::uint64_t>(rig.harness + kHarnessFakeC);
        a.hookN = reinterpret_cast<std::uint64_t>(rig.harness + kHarnessFakeC);
        char message[200] = {};
        if (!LootPatch::AssembleStubs(plan, a, true, rig.assembled, message, sizeof(message)))
        {
            std::printf("rig assemble failed: %s\n", message);
            return rig;
        }
        std::memcpy(rig.code, rig.assembled.code, LootPatch::kPageSize);
        std::memset(rig.data, 0, sizeof(*rig.data));
        rig.data->boxSize = 7.0f;
        rig.data->rayPlayer = rig.data->rayItem = LootPatch::kRayVanilla;
        rig.ok = true;
        return rig;
    }

    using HarnessFn = void (*)(HarnessCtx*);

    void PrepareCtx(HarnessCtx& c, std::uint64_t stub)
    {
        std::memset(&c, 0, sizeof(c));
        c.stub = stub;
        c.inRbx = 0x1111222233334444ull;
        c.inRdi = 0x00000000DEADBEEFull; // edi = entity id 0xDEADBEEF
        c.entity = 0x5555666677778888ull;
        for (int i = 0; i < 16; ++i)
            for (int k = 0; k < 4; ++k)
                c.inXmm[i][k] = 100.0f * i + k;
        const std::uint64_t canary[12] = { 0xA0A0A0A0A0A0A0A0ull, 0xC1C1C1C1C1C1C1C1ull, 0xD2D2D2D2D2D2D2D2ull, 0x5151515151515151ull,
            0x0808080808080808ull, 0x0909090909090909ull, 0x1010101010101010ull, 0x1111111111111111ull, 0x1212121212121212ull,
            0x1313131313131313ull, 0x1414141414141414ull, 0x1515151515151515ull };
        std::memcpy(c.inGpr, canary, sizeof(canary));
    }

    // Registers the stub must leave exactly as the vanilla instructions would (except those listed).
    void CheckPreserved(const HarnessCtx& c, const char* what, std::uint32_t xmmChanged)
    {
        const int gprIndex[12] = { 0, 1, 2, 6, 8, 9, 10, 11, 12, 13, 14, 15 };
        for (int i = 0; i < 12; ++i)
            CHECK(c.outGpr[gprIndex[i]] == c.inGpr[i], "%s: gpr %d changed 0x%llX", what, gprIndex[i], c.outGpr[gprIndex[i]]);
        CHECK(c.outGpr[3] == c.inRbx && c.outGpr[7] == c.inRdi, "%s: rbx/rdi changed", what);
        CHECK(c.outGpr[4] == c.frameRsp, "%s: rsp 0x%llX != frame 0x%llX", what, c.outGpr[4], c.frameRsp);
        for (int i = 0; i < 16; ++i)
        {
            if ((xmmChanged & (1u << i)) != 0)
                continue;
            CHECK(std::memcmp(c.outXmm[i], c.inXmm[i], 16) == 0, "%s: xmm%d changed", what, i);
        }
    }

    void SetXmm(HarnessCtx& c, int reg, float value)
    {
        c.inXmm[reg][0] = value;
    }

    // Stands in for LootExtRangeA: the harness's own fake does not see the float argument.
    struct ExtArgs
    {
        void* record;
        void* entity;
        std::uint32_t id;
        float distance;
        int calls;
    };
    ExtArgs g_extArgs;
    float CaptureExtRange(void* record, void* entity, std::uint32_t id, float distance)
    {
        g_extArgs = ExtArgs{ record, entity, id, distance, g_extArgs.calls + 1 };
        return 8.0f;
    }

    // canTake from the replaced instruction on: eax = the amount of the stack (item +0x10E), which the
    // game then compares with what doesn't fit ([rsp+58h]). True = the game refuses the item.
    bool RunCanTake(StubRig& rig, std::uint64_t target, std::uint32_t rest, std::uint16_t amount, HarnessCtx& c)
    {
        static std::uint8_t item[0x200];
        std::memcpy(item + 0x10E, &amount, 2);
        // mov dword [rsp+58h],rest ; jmp [rip+0] ; dq target
        const std::uint8_t code[14] = { 0xC7, 0x44, 0x24, 0x58, 0, 0, 0, 0, 0xFF, 0x25, 0, 0, 0, 0 };
        std::uint8_t* const shim = rig.block + 0x305000;
        std::memcpy(shim, code, sizeof(code));
        std::memcpy(shim + 4, &rest, 4);
        std::memcpy(shim + sizeof(code), &target, 8);
        FlushInstructionCache(GetCurrentProcess(), shim, 32);
        PrepareCtx(c, reinterpret_cast<std::uint64_t>(shim));
        c.inRbx = reinterpret_cast<std::uint64_t>(item);
        reinterpret_cast<HarnessFn>(rig.harness)(&c);
        CHECK(c.exitCode == kExitCanTake, "canTake stub returns (exit %u)", c.exitCode);
        return rest >= static_cast<std::uint32_t>(c.outGpr[0]);
    }

    // installed: entered through the patched site.
    void TestPartialStub(StubRig& rig, const LootPlan::Plan& plan, bool installed)
    {
        const DWORD self = GetCurrentThreadId();
        static HarnessCtx c;
        const std::uint64_t target = installed ? reinterpret_cast<std::uint64_t>(rig.block + plan.extras[LootPlan::kExtraPartial].rva)
                                               : reinterpret_cast<std::uint64_t>(rig.code + LootPatch::kCodeStubPartial);
        const auto take = [&](std::uint32_t rest, std::uint16_t amount, bool& partial) {
            rig.data->partial = 0;
            const bool refused = RunCanTake(rig, target, rest, amount, c);
            partial = rig.data->partial == self;
            CHECK(partial || rig.data->partial == 0, "nobody else's thread");
            HarnessCtx expect = c;
            expect.inGpr[0] = c.outGpr[0];
            CheckPreserved(expect, "canTake stub", 0);
            CHECK((c.outGpr[0] >> 32) == 0, "eax is written as a dword");
            return refused;
        };
        const struct { std::uint32_t rest; std::uint16_t amount; bool vanilla, whole; } rows[] = {
            { 0, 1, false, false }, { 1, 1, true, true }, { 0, 40, false, false }, { 1, 40, false, true }, { 39, 40, false, true },
            { 40, 40, true, true }, { 41, 40, true, true }, { 0, 0, true, true }, { 5, 0, true, true }, { 1, 65535, false, true },
            { 0, 65535, false, false }, { 65534, 65535, false, true } };
        for (int slot = -1; slot <= LootPatch::kWatchSlots; ++slot)
            for (const auto& row : rows)
            {
                // -1: nobody; kWatchSlots: every slot belongs to another thread.
                for (int i = 0; i < LootPatch::kWatchSlots; ++i)
                    rig.data->wholeOnly[i] = slot == i ? static_cast<LONG>(self) : slot == LootPatch::kWatchSlots ? static_cast<LONG>(self + 4 + i) : 0;
                const bool guarded = slot >= 0 && slot < LootPatch::kWatchSlots;
                bool partial = false;
                const bool refused = take(row.rest, row.amount, partial);
                CHECK(refused == (guarded ? row.whole : row.vanilla), "slot %d, rest %u of %u: refused %d", slot, row.rest, row.amount, refused);
                CHECK(partial == (guarded && row.whole && !row.vanilla), "slot %d, rest %u of %u: partial %d", slot, row.rest, row.amount, partial);
            }
        for (int i = 0; i < LootPatch::kWatchSlots; ++i)
            rig.data->wholeOnly[i] = 0;
        rig.data->partial = 0;
    }

    void TestStubsExecute(const LootPlan::Plan& plan)
    {
        StubRig& rig = BuildRig(plan);
        CHECK(rig.ok, "stub rig");
        if (!rig.ok)
            return;
        auto run = reinterpret_cast<HarnessFn>(rig.harness);
        const std::uint64_t stubA = reinterpret_cast<std::uint64_t>(rig.code + LootPatch::kCodeStubA);
        const std::uint64_t stubB = reinterpret_cast<std::uint64_t>(rig.code + LootPatch::kCodeStubB);
        const std::uint64_t stubN = reinterpret_cast<std::uint64_t>(rig.code + LootPatch::kCodeStubN);
        const std::uint64_t tramp = reinterpret_cast<std::uint64_t>(rig.code + LootPatch::kCodeTrampoline);
        HarnessCtx c;

        // Hook A, fast path (ext byte 0): d = xmm0 - xmm6, xmm7 = max(xmm11, d), compare with xmm13.
        // xmm10 (the position scale in this build) is 1000 and more in every lane. movaps copies all
        // lanes of xmm11, so its other lanes are not 0 here.
        auto runA = [&](float xmm0, float xmm6, float xmm13, std::uint8_t ext, float extRange, std::uint32_t& exit, float& xmm7) {
            PrepareCtx(c, stubA);
            SetXmm(c, 0, xmm0);
            SetXmm(c, 6, xmm6);
            c.inXmm[11][0] = 0.0f;
            SetXmm(c, 13, xmm13);
            rig.data->extActive = ext;
            rig.data->stage = 0xABCD1234u;
            rig.fake->calls = 0;
            rig.fake->retFloat = extRange;
            run(&c);
            exit = c.exitCode;
            xmm7 = c.outXmm[7][0];
            CHECK(rig.data->stage == 0xABCD1234u, "A: the stub itself doesn't write the stage");
        };
        std::uint32_t exit = 0;
        float xmm7 = 0.0f;
        runA(3.0f, 0.5f, 3.5f, 0, 0.0f, exit, xmm7);
        CHECK(exit == kExitContA && xmm7 == 2.5f && rig.fake->calls == 0, "A fast: in range (exit %u xmm7 %g)", exit, xmm7);
        // xmm0 after the replay is d - r/2 (2.5); everything else as entered.
        CHECK(c.outXmm[0][0] == 2.5f, "A fast: xmm0 = subss result %g", c.outXmm[0][0]);
        {
            HarnessCtx expect = c;
            expect.inXmm[0][0] = 2.5f;
            expect.inXmm[7][0] = 2.5f;
            expect.inXmm[7][1] = c.inXmm[11][1];
            expect.inXmm[7][2] = c.inXmm[11][2];
            expect.inXmm[7][3] = c.inXmm[11][3];
            CHECK(c.inXmm[11][1] != 0.0f && c.inXmm[10][0] >= 1000.0f, "the lanes can be told apart");
            CheckPreserved(expect, "A fast", 0);
        }
        runA(5.0f, 0.5f, 3.5f, 0, 0.0f, exit, xmm7);
        CHECK(exit == kExitSkip && xmm7 == 4.5f, "A fast: out of range -> skip (exit %u)", exit);
        runA(0.2f, 0.5f, 3.5f, 0, 0.0f, exit, xmm7);
        CHECK(exit == kExitContA && xmm7 == 0.0f, "A fast: maxss with xmm11 = 0");
        for (float distance : { 0.5f, 0.25f, 0.0f }) // at the item, and inside its radius
        {
            for (std::uint8_t ext : { std::uint8_t{ 0 }, std::uint8_t{ 1 } })
            {
                runA(distance, 0.5f, 3.5f, ext, 8.0f, exit, xmm7);
                CHECK(exit == kExitContA && xmm7 == 0.0f && std::memcmp(&c.outXmm[7][1], &c.inXmm[11][1], 12) == 0 &&
                        std::memcmp(c.outXmm[10], c.inXmm[10], 16) == 0 && std::memcmp(c.outXmm[11], c.inXmm[11], 16) == 0,
                    "A: distance 0 (%g), ext %d: xmm7 %g", distance, ext, xmm7);
            }
        }

        // Hook A, slow path: ExtRangeA(record = rbx, entity = [rsp+50h], id = edi).
        runA(7.0f, 0.5f, 3.5f, 1, 8.0f, exit, xmm7);
        CHECK(exit == kExitContA && rig.fake->calls == 1, "A slow: 6.5 m within 8 m -> continue (exit %u calls %u)", exit, rig.fake->calls);
        CHECK(rig.fake->rcx == c.inRbx && rig.fake->rdx == c.entity && static_cast<std::uint32_t>(rig.fake->r8) == 0xDEADBEEF,
            "A slow: args rcx 0x%llX rdx 0x%llX r8 0x%llX", rig.fake->rcx, rig.fake->rdx, rig.fake->r8);
        CHECK(rig.fake->rspMod16 == 8, "A slow: rsp at the C entry must be 8 mod 16 (aligned call), got %llu", rig.fake->rspMod16);
        CHECK(c.outXmm[0][0] == 6.5f && xmm7 == 6.5f, "A slow: xmm0/xmm7 kept (%g %g)", c.outXmm[0][0], xmm7);
        {
            HarnessCtx expect = c;
            std::memcpy(expect.inXmm[0], c.outXmm[0], 16);
            std::memcpy(expect.inXmm[7], c.outXmm[7], 16);
            CheckPreserved(expect, "A slow", 0);
            CHECK(std::memcmp(&c.outXmm[7][1], &c.inXmm[11][1], 12) == 0, "A slow: the other lanes come from xmm11");
        }
        runA(9.5f, 0.5f, 3.5f, 1, 8.0f, exit, xmm7);
        CHECK(exit == kExitSkip, "A slow: 9 m beyond 8 m -> skip");
        runA(3.0f, 0.5f, 3.5f, 1, 0.0f, exit, xmm7);
        CHECK(exit == kExitContA, "A slow: range 0 keeps the vanilla 3.5 m");
        runA(4.0f, 0.5f, 3.5f, 1, 0.0f, exit, xmm7);
        CHECK(exit == kExitContA, "A slow: range 0, exactly 3.5 m passes like vanilla (ja)");
        runA(4.5f, 0.5f, 3.5f, 1, 0.0f, exit, xmm7);
        CHECK(exit == kExitSkip, "A slow: range 0, 4 m beyond vanilla 3.5 m -> skip");
        runA(4.5f, 0.5f, 3.5f, 1, std::nanf(""), exit, xmm7);
        CHECK(exit == kExitSkip, "A slow: NaN range falls back to xmm13");
        // A real C++ function gets the magnet's own distance (xmm7) as the fourth argument.
        {
            std::uint64_t fake = 0;
            const std::uint64_t capture = reinterpret_cast<std::uint64_t>(&CaptureExtRange);
            std::memcpy(&fake, rig.code + LootPatch::kCodePointers, 8);
            CHECK(fake == reinterpret_cast<std::uint64_t>(rig.harness + kHarnessFakeC), "the first pointer is ExtRangeA");
            std::memcpy(rig.code + LootPatch::kCodePointers, &capture, 8);
            g_extArgs = ExtArgs{};
            runA(7.0f, 0.5f, 3.5f, 1, 0.0f, exit, xmm7);
            CHECK(exit == kExitContA && g_extArgs.calls == 1 && g_extArgs.distance == 6.5f && g_extArgs.id == 0xDEADBEEF &&
                    reinterpret_cast<std::uint64_t>(g_extArgs.record) == c.inRbx && reinterpret_cast<std::uint64_t>(g_extArgs.entity) == c.entity,
                "A slow: ExtRangeA gets the distance %g", g_extArgs.distance);
            HarnessCtx expect = c;
            std::memcpy(expect.inXmm[0], c.outXmm[0], 16);
            std::memcpy(expect.inXmm[7], c.outXmm[7], 16);
            CheckPreserved(expect, "A slow with a C++ function", 0);
            runA(0.2f, 0.5f, 3.5f, 1, 0.0f, exit, xmm7);
            CHECK(exit == kExitContA && g_extArgs.distance == 0.0f, "A slow: the distance after max(0, d - r/2)");
            std::memcpy(rig.code + LootPatch::kCodePointers, &fake, 8);
        }

        // Hook B: comiss xmm7, max(xmm0, scratch.range) only for our thread and scratch.id == edi.
        auto runB = [&](float x7, float x0, std::uint8_t ext, std::uint32_t thread, std::uint32_t id, float range, std::uint32_t& e) {
            PrepareCtx(c, stubB);
            SetXmm(c, 7, x7);
            SetXmm(c, 0, x0);
            rig.data->extActive = ext;
            rig.data->extThread = thread;
            rig.data->scratchId = id;
            rig.data->scratchRange = range;
            rig.data->stage = 0xABCD1234u;
            LootPatch::StubData expected;
            std::memcpy(&expected, rig.data, sizeof(expected));
            // Only for our extended item, on our thread, and whatever the distance is.
            if (ext != 0 && thread == GetCurrentThreadId() && id == 0xDEADBEEF)
                expected.stage = 1;
            run(&c);
            e = c.exitCode;
            CHECK(std::memcmp(&expected, rig.data, sizeof(expected)) == 0, "B: stage 0x%X, expected 0x%X, or something else was written",
                rig.data->stage, expected.stage);
            CheckPreserved(c, "B", 0);
        };
        const std::uint32_t self = GetCurrentThreadId();
        runB(2.0f, 1.75f, 0, 0, 0, 0.0f, exit);
        CHECK(exit == kExitSkip, "B fast: 2.0 > 1.75 skip");
        CheckPreserved(c, "B fast", 0);
        runB(1.5f, 1.75f, 0, 0, 0, 0.0f, exit);
        CHECK(exit == kExitContB, "B fast: within range -> the game's own collect gate");
        runB(6.0f, 1.75f, 1, self, 0xDEADBEEF, 8.0f, exit);
        CHECK(exit == kExitAfterGate, "B slow: an extended item continues behind the collect gate (exit %u)", exit);
        CheckPreserved(c, "B slow", 0);
        runB(1.0f, 1.75f, 1, self, 0xDEADBEEF, 8.0f, exit);
        CHECK(exit == kExitAfterGate, "B slow: an extended item in vanilla range too");
        runB(1.0f, 1.75f, 1, self + 1, 0xDEADBEEF, 8.0f, exit);
        CHECK(exit == kExitContB, "B slow: other thread in range -> vanilla, with the gate");
        runB(1.0f, 1.75f, 1, self, 0x1234, 8.0f, exit);
        CHECK(exit == kExitContB, "B slow: another item in range -> vanilla, with the gate");
        runB(1.0f, 1.75f, 0, self, 0xDEADBEEF, 8.0f, exit);
        CHECK(exit == kExitContB, "B: no extension -> vanilla, with the gate");
        runB(6.0f, 1.75f, 1, self + 1, 0xDEADBEEF, 8.0f, exit);
        CHECK(exit == kExitSkip, "B slow: other thread -> vanilla");
        runB(6.0f, 1.75f, 1, self, 0x1234, 8.0f, exit);
        CHECK(exit == kExitSkip, "B slow: other id -> vanilla");
        runB(1.0f, 1.75f, 1, self + 1, 0x1234, 8.0f, exit);
        CHECK(exit == kExitContB, "B slow: another thread and item -> vanilla, with the gate");
        runB(1.0f, 1.75f, 0xFF, self, 0xDEADBEEF, 8.0f, exit);
        CHECK(exit == kExitAfterGate, "B slow: any ext byte but 0");
        runB(1.0f, 1.75f, 1, self, 0xDEADBEEF, 0.0f, exit);
        CHECK(exit == kExitAfterGate, "B slow: range 0, the game's own limit");
        runB(1.8f, 1.75f, 1, self, 0xDEADBEEF, std::nanf(""), exit);
        CHECK(exit == kExitSkip, "B slow: NaN as the range, the game's own limit");
        runB(9.0f, 1.75f, 1, self, 0xDEADBEEF, 8.0f, exit);
        CHECK(exit == kExitSkip, "B slow: beyond the extended range");
        CheckPreserved(c, "B slow skip", 0);
        // Exactly at the limit and NaN (ja: not above) go on, as in the game's own code.
        for (float x7 : { 1.75f, std::nanf("") })
        {
            runB(x7, 1.75f, 0, self, 0xDEADBEEF, 8.0f, exit);
            CHECK(exit == kExitContB, "B fast: %g goes on to the gate", x7);
            runB(x7, 1.75f, 1, self, 0x1234, 8.0f, exit);
            CHECK(exit == kExitContB, "B slow, another item: %g goes on to the gate", x7);
        }
        for (float x7 : { 8.0f, std::nanf("") })
        {
            runB(x7, 1.75f, 1, self, 0xDEADBEEF, 8.0f, exit);
            CHECK(exit == kExitAfterGate, "B slow: %g goes on behind the gate", x7);
            CheckPreserved(c, "B slow, limit", 0);
        }

        // Hook N: near test (xmm12 = 0.5), or HookN (1 take, 0 skip, 2 vanilla) while a call is watched.
        // Which item it is doesn't matter to the stub: HookN gets the id.
        auto runN = [&](float x7, long watched, std::uint32_t id, std::int32_t decision, std::uint32_t& e) {
            PrepareCtx(c, stubN);
            rig.data->watched = watched;
            SetXmm(c, 7, x7);
            SetXmm(c, 12, 0.5f);
            rig.data->extActive = 0;
            rig.data->scratchId = id;
            rig.data->stage = 0xABCD1234u;
            rig.fake->calls = 0;
            rig.fake->retInt = decision;
            run(&c);
            e = c.exitCode;
            CHECK(rig.data->stage == 0xABCD1234u, "N: the stub itself doesn't write the stage");
        };
        runN(0.3f, 0, 0, 0, exit);
        CHECK(exit == kExitTake && rig.fake->calls == 0, "N fast: 0.3 < 0.5 take");
        CheckPreserved(c, "N fast", 0);
        runN(0.8f, 0, 0, 0, exit);
        CHECK(exit == kExitPull, "N fast: 0.8 pull");
        runN(6.0f, 1, 0xDEADBEEF, 1, exit);
        CHECK(exit == kExitTake && rig.fake->calls == 1 && rig.fake->rcx == c.inRbx && rig.fake->rdx == c.entity &&
                rig.fake->r8 == 0xDEADBEEF,
            "N slow: take, HookN(record, entity, id, distance)");
        CHECK(rig.fake->rspMod16 == 8, "N slow: aligned call");
        CheckPreserved(c, "N slow take", 0);
        runN(6.0f, 1, 0xDEADBEEF, 0, exit);
        CHECK(exit == kExitSkip, "N slow: repeat filter -> skip");
        CheckPreserved(c, "N slow skip", 0);
        runN(6.0f, 1, 0xDEADBEEF, 2, exit);
        CHECK(exit == kExitPull, "N slow: 2 -> vanilla (6 m pull)");
        runN(0.3f, 2, 0xDEADBEEF, 2, exit);
        CHECK(exit == kExitTake && rig.fake->calls == 1, "N slow: 2 -> vanilla (0.3 m take)");
        runN(0.3f, 2, 0x1234, 0, exit);
        CHECK(exit == kExitSkip && rig.fake->calls == 1, "N slow: asked for an item that isn't extended, too");
        {
            // The distance goes in as the fourth argument, a float.
            static float seen;
            int (*const capture)(void*, void*, std::uint32_t, float) = [](void*, void*, std::uint32_t, float distance) { seen = distance; return 0; };
            const std::uint64_t to = reinterpret_cast<std::uint64_t>(capture), fake = reinterpret_cast<std::uint64_t>(rig.harness + kHarnessFakeC);
            std::memcpy(rig.code + LootPatch::kCodePointers + 8, &to, 8);
            runN(4.25f, 1, 0xDEADBEEF, 0, exit);
            CHECK(exit == kExitSkip && seen == 4.25f, "N slow: distance %g", seen);
            CheckPreserved(c, "N slow, C++ function", 0);
            std::memcpy(rig.code + LootPatch::kCodePointers + 8, &fake, 8);
        }
        rig.data->watched = 0;
        TestPartialStub(rig, plan, false);

        // Trampoline: the stolen prologue runs, then entry+12.
        PrepareCtx(c, tramp);
        run(&c);
        CHECK(c.exitCode == kExitEntry12, "trampoline reaches entry+12 (exit %u)", c.exitCode);
        CHECK(c.outGpr[4] == c.frameRsp - 24, "trampoline pushed rbp, rbx, rdi");

        // Installed path: the vanilla bytes in the fake exe, the site patches written with
        // WriteCode (expected-bytes check), then entering at the exe sites.
        const int patched[] = { LootPlan::kSiteEntry, LootPlan::kSiteBox, LootPlan::kSiteHookA, LootPlan::kSiteHookB, LootPlan::kSiteHookN };
        for (int site : patched)
            std::memcpy(rig.block + plan.sites[site].rva, plan.sites[site].vanilla, plan.sites[site].length);
        char message[200] = {};
        {
            LootPatch::SitePatch wrong = rig.assembled.sites[LootPlan::kSiteHookA];
            wrong.expected[0] ^= 0xFF;
            CHECK(!LootPatch::WriteCode(reinterpret_cast<std::uint64_t>(rig.block) + wrong.rva, wrong.bytes, wrong.length, wrong.expected,
                      message, sizeof(message)) && std::memcmp(rig.block + wrong.rva, plan.sites[LootPlan::kSiteHookA].vanilla, 22) == 0,
                "WriteCode refuses when the bytes differ and writes nothing");
        }
        for (int site : patched)
        {
            const LootPatch::SitePatch& p = rig.assembled.sites[site];
            CHECK(LootPatch::WriteCode(reinterpret_cast<std::uint64_t>(rig.block) + p.rva, p.bytes, p.length, p.expected, message, sizeof(message)),
                "WriteCode site %d: %s", site, message);
            CHECK(std::memcmp(rig.block + p.rva + p.length, plan.sites[site].vanilla + p.length, plan.sites[site].length - p.length) == 0,
                "site %d: bytes after the overlapped instruction untouched", site);
        }
        PrepareCtx(c, reinterpret_cast<std::uint64_t>(rig.block + plan.magnet));
        run(&c);
        CHECK(c.exitCode == kExitWrapper, "magnet entry -> code page -> MagnetWrapper (exit %u)", c.exitCode);
        CheckPreserved(c, "entry jump", 0);
        PrepareCtx(c, reinterpret_cast<std::uint64_t>(rig.block + plan.sites[LootPlan::kSiteHookA].rva));
        SetXmm(c, 0, 3.0f);
        SetXmm(c, 6, 0.5f);
        c.inXmm[11][0] = 0.0f;
        SetXmm(c, 13, 3.5f);
        rig.data->extActive = 0;
        run(&c);
        CHECK(c.exitCode == kExitContA, "installed hook A, vanilla path (exit %u)", c.exitCode);
        PrepareCtx(c, reinterpret_cast<std::uint64_t>(rig.block + plan.sites[LootPlan::kSiteHookN].rva));
        SetXmm(c, 7, 0.2f);
        SetXmm(c, 12, 0.5f);
        run(&c);
        CHECK(c.exitCode == kExitTake, "installed hook N, vanilla take (exit %u)", c.exitCode);
        std::int32_t disp = 0;
        std::memcpy(&disp, rig.block + plan.sites[LootPlan::kSiteBox].rva, 4);
        CHECK(rig.block + plan.sites[LootPlan::kSiteBox].rva + 4 + disp == reinterpret_cast<std::uint8_t*>(const_cast<float*>(&rig.data->boxSize)),
            "box disp32 installed");

        // The frozen install path (9.8): ranges, Freeze, WriteSitesFrozen, Thaw on the same rig.
        {
            const std::uint64_t base = reinterpret_cast<std::uint64_t>(rig.block);
            for (const LootPlan::Site& extra : plan.extras)
                std::memcpy(rig.block + extra.rva, extra.vanilla, extra.length);
            LootPatch::CodeRange ranges[LootPatch::kMaxRanges];
            const int n = LootPatch::SiteRanges(rig.assembled, base, true, ranges, LootPatch::kMaxRanges);
            CHECK(n == 8 && ranges[0].address == base + plan.sites[LootPlan::kSiteHookA].rva && ranges[0].length == 8 &&
                    ranges[1].length == 9 && ranges[2].length == 10 && ranges[3].length == 4 &&
                    ranges[7].address == base + plan.magnet && ranges[7].length == 9,
                "SiteRanges: A 8, B 9, N 10, box 4, three extra sites, entry 9 (got %d)", n);
            for (int i = 0; i < LootPlan::kExtraCount; ++i)
                CHECK(ranges[4 + i].address == base + plan.extras[i].rva && ranges[4 + i].length == plan.extras[i].length, "extra range %d", i);
            std::swap(ranges[4], ranges[7]);
            // The addresses inside each site (after its first byte) where no thread may be stopped:
            // on 27063612 0x2F4F1C-0x2F4F22, 0x2F52B9-0x2F52C0, 0x2F52E3-0x2F52EB, 0x2F49C4-0x2F49C6, 0x2F4961-0x2F4968.
            const struct { int site, length; } order[5] = { { LootPlan::kSiteHookA, 8 }, { LootPlan::kSiteHookB, 9 },
                { LootPlan::kSiteHookN, 10 }, { LootPlan::kSiteBox, 4 }, { LootPlan::kSiteEntry, 9 } };
            std::uint64_t inside[5][2] = {};
            for (int i = 0; i < 5; ++i)
            {
                inside[i][0] = plan.sites[order[i].site].rva + 1;
                inside[i][1] = plan.sites[order[i].site].rva + order[i].length - 1;
            }
            for (int i = 0; i < 5; ++i)
                CHECK(ranges[i].address + 1 == base + inside[i][0] && ranges[i].address + ranges[i].length - 1 == base + inside[i][1],
                    "range %d: 0x%llX, %u bytes", i, static_cast<unsigned long long>(ranges[i].address - base), ranges[i].length);
            CHECK(LootPatch::SiteRanges(rig.assembled, base, false, ranges, LootPatch::kMaxRanges) == 1 && ranges[0].length == 9,
                "SiteRanges without loose: the entry only");
            for (int site : patched)
                std::memcpy(rig.block + plan.sites[site].rva, plan.sites[site].vanilla, plan.sites[site].length);
            static LootPatch::ThreadFreeze freeze;
            const int all = LootPatch::SiteRanges(rig.assembled, base, true, ranges, LootPatch::kMaxRanges);
            CHECK(freeze.Freeze(ranges, all) == LootPatch::kFreezeOk, "freeze for the rig write (%s)", freeze.failStep != nullptr ? freeze.failStep : "-");
            const LootPatch::SitesResult ok = LootPatch::WriteSitesFrozen(rig.assembled, base, true);
            freeze.Thaw();
            bool same = true;
            for (int site : patched)
                same = same && std::memcmp(rig.block + rig.assembled.sites[site].rva, rig.assembled.sites[site].bytes, rig.assembled.sites[site].length) == 0;
            CHECK(ok.entryWritten && ok.looseWritten && ok.failedSite == -1 && same, "WriteSitesFrozen writes all five sites");
            CHECK(ok.rayWritten && ok.partialWritten, "and the three extra ones");
            for (int i = 0; i < 2; ++i)
            {
                const std::uint64_t site = plan.extras[LootPlan::kExtraRayPlayer + i].rva;
                std::memcpy(&disp, rig.block + site, 4);
                const volatile float* height = i == 0 ? &rig.data->rayPlayer : &rig.data->rayItem;
                CHECK(rig.block + site + 4 + disp == reinterpret_cast<std::uint8_t*>(const_cast<float*>(height)) && *height == 0.25f,
                    "sight ray: height %d comes from the data page, 0.25 as in the game", i);
            }
            TestPartialStub(rig, plan, true);
            // An extra site that differs turns only its own function off.
            for (int extra = 0; extra < LootPlan::kExtraCount; ++extra)
            {
                for (int site : patched)
                    std::memcpy(rig.block + plan.sites[site].rva, plan.sites[site].vanilla, plan.sites[site].length);
                for (const LootPlan::Site& site : plan.extras)
                    std::memcpy(rig.block + site.rva, site.vanilla, site.length);
                rig.block[plan.extras[extra].rva + 1] ^= 0xFF;
                const LootPatch::SitesResult r = LootPatch::WriteSitesFrozen(rig.assembled, base, true);
                CHECK(r.entryWritten && r.looseWritten && r.failedSite == -1 && r.rayWritten == (extra == LootPlan::kExtraPartial) &&
                        r.partialWritten == (extra != LootPlan::kExtraPartial),
                    "extra site %d differs", extra);
            }
            for (const LootPlan::Site& site : plan.extras)
                std::memcpy(rig.block + site.rva, site.vanilla, site.length);
            // Hook B differs: loose off, the entry still goes in; the message names the site.
            for (int site : patched)
                std::memcpy(rig.block + plan.sites[site].rva, plan.sites[site].vanilla, plan.sites[site].length);
            rig.block[plan.sites[LootPlan::kSiteHookB].rva + 1] ^= 0xFF;
            const LootPatch::SitesResult bad = LootPatch::WriteSitesFrozen(rig.assembled, base, true);
            CHECK(!bad.rayWritten && !bad.partialWritten, "without the loose sites, no extra ones");
            CHECK(!bad.looseWritten && bad.entryWritten && bad.failedSite == LootPlan::kSiteHookB &&
                    std::memcmp(rig.block + plan.magnet, rig.assembled.sites[LootPlan::kSiteEntry].bytes, 9) == 0,
                "loose site differs: loose off, entry written");
            char text[300] = {};
            LootPatch::DescribeSiteFailure(rig.assembled, base, bad.failedSite, text, sizeof(text));
            char hookB[32] = {};
            std::snprintf(hookB, sizeof(hookB), "0x%llX", static_cast<unsigned long long>(plan.sites[LootPlan::kSiteHookB].rva));
            CHECK(std::strstr(text, "want") != nullptr && std::strstr(text, hookB) != nullptr, "failure message: %s", text);
            rig.block[plan.sites[LootPlan::kSiteHookB].rva + 1] ^= 0xFF;
            std::memcpy(rig.block + plan.magnet, plan.sites[LootPlan::kSiteEntry].vanilla, 9);
            const LootPatch::SitesResult none = LootPatch::WriteSitesFrozen(rig.assembled, base, false);
            CHECK(none.entryWritten && !none.looseWritten, "entry alone");
            rig.block[plan.magnet] ^= 0xFF; // entry bytes no longer the expected ones
            const LootPatch::SitesResult entryBad = LootPatch::WriteSitesFrozen(rig.assembled, base, false);
            CHECK(!entryBad.entryWritten && entryBad.failedEntry == 1 && entryBad.failedSite == LootPlan::kSiteEntry, "entry differs: nothing armed");
            rig.block[plan.magnet] ^= 0xFF;
        }

        // WriteCode store paths on a scratch page: inside one qword, spin head, aligned 4, prompt byte.
        std::uint8_t* page = rig.block + 0x304000;
        std::memset(page, 0x11, 0x100);
        const std::uint8_t five[10] = { 0xE9, 1, 2, 3, 4, 0x90, 0x90, 0x90, 0x90, 0x90 };
        const std::uint8_t old[10] = { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11 };
        CHECK(LootPatch::WriteCode(reinterpret_cast<std::uint64_t>(page + 3), five, 5, old, message, sizeof(message)) &&
                std::memcmp(page + 3, five, 5) == 0 && page[8] == 0x11 && page[2] == 0x11,
            "qword-contained write");
        CHECK((plan.sites[LootPlan::kSiteBox].rva & 7) == 3 &&
                LootPatch::WriteCode(reinterpret_cast<std::uint64_t>(page + 0x13), five + 1, 4, old, message, sizeof(message)) &&
                std::memcmp(page + 0x13, five + 1, 4) == 0 && page[0x12] == 0x11 && page[0x17] == 0x11,
            "the box disp32 lies in one qword (3 mod 8) and is written there");
        for (int site : patched)
            CHECK(site == LootPlan::kSiteBox || (plan.sites[site].rva & 7) + 5 <= 8, "site %d: the jump lies in one qword", site);
        CHECK(LootPatch::WriteCode(reinterpret_cast<std::uint64_t>(page + 0x26), five, 10, old, message, sizeof(message)) &&
                std::memcmp(page + 0x26, five, 10) == 0 && page[0x30] == 0x11,
            "spin-head write across a qword");
        CHECK(LootPatch::WriteCode(reinterpret_cast<std::uint64_t>(page + 0x40), five + 1, 4, old, message, sizeof(message)) &&
                std::memcmp(page + 0x40, five + 1, 4) == 0,
            "aligned 4-byte write");
        CHECK(!LootPatch::WritePromptByte(reinterpret_cast<std::uint64_t>(page + 0x50), 0xEB, message, sizeof(message)),
            "prompt write refuses a byte that is neither 74 nor EB");
        page[0x50] = 0x74;
        CHECK(LootPatch::WritePromptByte(reinterpret_cast<std::uint64_t>(page + 0x50), 0xEB, message, sizeof(message)) && page[0x50] == 0xEB &&
                LootPatch::WritePromptByte(reinterpret_cast<std::uint64_t>(page + 0x50), 0x74, message, sizeof(message)) && page[0x50] == 0x74,
            "prompt byte 74 <-> EB");

        // AllocateNear: within rel32 of this test exe.
        const std::uint64_t exeSelf = reinterpret_cast<std::uint64_t>(GetModuleHandleW(nullptr));
        const std::uint64_t near1 = LootPatch::AllocateNear(exeSelf, LootPatch::kPageSize);
        CHECK(near1 != 0 && LootPatch::Rel32Reachable(exeSelf, near1) && LootPatch::Rel32Reachable(near1, exeSelf + 0x1000000), "AllocateNear reach");
        if (near1 != 0)
            VirtualFree(reinterpret_cast<void*>(near1), 0, MEM_RELEASE);
        VirtualFree(rig.block, 0, MEM_RELEASE);
    }

    // ---- tables (2.2-2.4, 2.6) ----

    void TestTables()
    {
        using namespace LootTables;
        std::size_t corpse = 0, creature = 0, wild = 0, pick = 0, crop = 0, chest = 0, exceptions = 0;
        const std::regex all("player|tombstone|storage|npc|merchant|vendor|trader|altar|crafting|workbench|^base_(?!enemy_)", std::regex::icase);
        const std::regex chestRule("lock|trigger|cheat|test|deprecated", std::regex::icase);
        const std::regex harvest("_harvest|plant_growth", std::regex::icase);
        for (std::size_t i = 0; i < kTemplateCount; ++i)
        {
            const TemplateEntry& e = kTemplates[i];
            if (i > 0)
                CHECK(std::memcmp(kTemplates[i - 1].guid, e.guid, 16) < 0, "table not sorted/unique at %zu (%s)", i, e.name);
            const bool isCrop = e.kind == kKindPlant && (e.flags & kFlagCrop) != 0;
            switch (e.kind)
            {
            case kKindCorpse: ++corpse; break;
            case kKindCreature: ++creature; break;
            case kKindPlant:
                if (isCrop)
                    ++crop;
                else
                {
                    ++wild;
                    if ((e.flags & kFlagPick) != 0)
                        ++pick;
                }
                break;
            case kKindChest: ++chest; break;
            default: CHECK(false, "unknown kind %d", e.kind); break;
            }
            const std::string name = e.name;
            const bool hit = std::regex_search(name, all) || (e.kind == kKindChest && std::regex_search(name, chestRule)) ||
                (!isCrop && std::regex_search(name, harvest));
            const bool excepted = (e.flags & kFlagNameException) != 0;
            CHECK(hit == excepted, "forbidden-name rule %s for %s (excepted=%d)", hit ? "matches" : "does not match", e.name, excepted);
            exceptions += excepted ? 1 : 0;
            // Never in any table, whatever the exceptions say.
            const std::regex never("Base_Chest_Player_Storage|Player_LootCorpse_Tombstone|FlameAltar|Merchant|Vendor", std::regex::icase);
            CHECK(!std::regex_search(name, never), "never-touch template in a table: %s", e.name);
        }
        CHECK(corpse == 95 && creature == 857 && wild == 249 && crop == 25 && chest == 108, "counts %zu/%zu/%zu/%zu/%zu", corpse, creature,
            wild, crop, chest);
        CHECK(corpse == kCorpseCount && creature == kCreatureCount && wild == kWildPlantCount && crop == kCropCount && chest == kChestCount &&
                pick == kWildPickPlantCount && exceptions == kNameExceptionCount,
            "header constants");
        std::printf("tables: corpse %zu, creature %zu, wild plant %zu (pick %zu), crop %zu, chest %zu, name exceptions %zu\n", corpse,
            creature, wild, pick, crop, chest, exceptions);

        // Pets (AnimalSaved creatures) (docs/loot-menu.md 2.3).
        std::size_t pets = 0;
        bool petsOk = true;
        for (std::size_t i = 0; i < kTemplateCount; ++i)
        {
            const TemplateEntry& e = kTemplates[i];
            const std::string name = e.name;
            CHECK((e.flags & ~(kFlagCrop | kFlagPick | kFlagNameException | kFlagPet | kFlagFixedLoot)) == 0, "known flags (%s)", e.name);
            if ((e.flags & kFlagPet) != 0)
            {
                ++pets;
                petsOk = petsOk && e.kind == kKindCreature;
            }
            if (e.kind == kKindCreature && ((name.find("Tameable") != std::string::npos && name.find("NonTameable") == std::string::npos) ||
                    (name.rfind("Animal_Wildlife_", 0) == 0 && name.find("_AG2") != std::string::npos)))
                petsOk = petsOk && (e.flags & kFlagPet) != 0;
        }
        CHECK(pets == kPetCount && pets == 27 && petsOk, "pet flags: %zu creatures, every Tameable/Animal_Wildlife_*_AG2 flagged", pets);

        // New in build 27054636 (docs/loot-menu.md 9.12): the seven enemies, and none of the creatures left to the player.
        const char* added[] = { "Enemy_Scavenger_ColdHeights_Melee_Bully", "Enemy_Scavenger_ColdHeights_Melee_Bully_Night_Patrol_Guard",
            "Enemy_Scavenger_Coldheights_Melee_Weakling_Shielded", "Enemy_Scavenger_Coldheights_Melee_Weakling_Shielded_Night_Patrol_Guard",
            "Enemy_Scavenger_Melee_Bully_Night_Patrol_Guard", "Enemy_Scavenger_Melee_Weakling_NIght_Patrol_Guard",
            "Enemy_Scavenger_Melee_Weakling_Shielded_Night_Patrol_Guard" };
        for (const char* name : added)
        {
            int found = 0;
            for (const TemplateEntry& e : kTemplates)
                found += e.kind == kKindCreature && e.flags == 0 && std::strcmp(e.name, name) == 0 ? 1 : 0;
            CHECK(found == 1, "%s", name);
        }
        const char* left[] = { "Enemy_Scavenger_DeepForest_Heavy", "Enemy_Scavenger_DeepForest_Heavy_BossHealthBar",
            "Enemy_Scavenger_Desert_Heavy", "Enemy_Scavenger_Desert_Heavy_BossHealthBar", "Enemy_Scavenger_Desert_Heavy_Harpoon",
            "Enemy_Scavenger_Desert_Heavy_Scarecrow_Turret", "Base_Enemy_Scavenger_Desert_Heavy_Turret",
            "Enemy_Fogger_FogNestDrone_SPARKSYTEM", "Animal_Wildlife_Piglet_01_CozyWinterDLC_AG2", "Lootpickup_Scatter_VFX_Bait" };
        for (const char* name : left)
        {
            int found = 0;
            for (const TemplateEntry& e : kTemplates)
                found += std::strcmp(e.name, name) == 0 ? 1 : 0;
            CHECK(found == 0, "left to the player: %s", name);
        }

        // Lookup.
        for (std::size_t i = 0; i < kTemplateCount; i += 97)
            CHECK(LootInteract::FindTemplate(kTemplates[i].guid) == &kTemplates[i], "lookup %zu", i);
        std::uint8_t missing[16] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F };
        CHECK(LootInteract::FindTemplate(missing) == nullptr, "unknown GUID");
    }

    const LootTables::TemplateEntry* FirstOf(std::uint8_t kind, std::uint8_t flagsMask, std::uint8_t flagsValue)
    {
        for (std::size_t i = 0; i < LootTables::kTemplateCount; ++i)
        {
            const auto& e = LootTables::kTemplates[i];
            if (e.kind == kind && (e.flags & flagsMask) == flagsValue)
                return &e;
        }
        return nullptr;
    }

    // ---- allow-list admission and lock rule ----

    void TestAdmission()
    {
        using namespace LootInteract;
        using LootTables::kFlagCrop;
        const auto* corpse = FirstOf(LootTables::kKindCorpse, 0, 0);
        const auto* creature = FirstOf(LootTables::kKindCreature, LootTables::kFlagPet, 0);
        const auto* pet = FirstOf(LootTables::kKindCreature, LootTables::kFlagPet, LootTables::kFlagPet);
        const auto* plant = FirstOf(LootTables::kKindPlant, kFlagCrop, 0);
        const auto* crop = FirstOf(LootTables::kKindPlant, kFlagCrop, kFlagCrop);
        const auto* chest = FirstOf(LootTables::kKindChest, 0, 0);
        const std::uint32_t all = 0xF;
        bool refused = false;
        CHECK(Admit(corpse, kFromInventory, all, true, true, refused) == kKindCorpse, "corpse via Inventory");
        CHECK(Admit(corpse, kFromDestroyOnLoot, all, true, true, refused) == kKindCorpse, "corpse via DestroyOnLoot");
        CHECK(Admit(corpse, kFromDeadMarker, all, true, true, refused) == kKindNone, "corpse not via dead marker");
        CHECK(Admit(creature, kFromDeadMarker, all, true, true, refused) == kKindCreature, "dead creature");
        CHECK(Admit(creature, kFromInventory, all, true, true, refused) == kKindNone, "living creature (no dead marker) refused");
        CHECK(pet != nullptr && Admit(pet, kFromDeadMarker, all, true, true, refused) == kKindNone, "tameable/pet animal never admitted");
        CHECK(Admit(plant, kFromInventory, all, true, true, refused) == kKindPlant, "wild plant");
        CHECK(Admit(plant, kFromInventory, all, false, true, refused) == kKindNone, "plants kill switch");
        CHECK(Admit(plant, kFromDeadMarker, all, true, true, refused) == kKindNone, "plant via dead marker refused");
        CHECK(Admit(crop, kFromInventory, all, true, true, refused) == kKindNone && refused, "crops refused without the key");
        CHECK(Admit(crop, kFromDestroyOnLoot, all, true, true, refused, true) == kKindPlant && !refused, "crops with the key");
        CHECK(Admit(crop, kFromDestroyOnLoot, all & ~LootRuntime::kRowGroundBit, true, true, refused, true) == kKindNone, "crops with row 1 off");
        CHECK(Admit(crop, kFromDestroyOnLoot, all, false, true, refused, true) == kKindNone, "crops, kill switch");
        CHECK(Admit(pet, kFromDeadMarker, all, true, true, refused, true) == kKindNone, "never a pet, key or not");
        CHECK(Admit(chest, kFromInventory, all, true, true, refused) == kKindChest, "chest via Inventory");
        CHECK(Admit(chest, kFromDestroyOnLoot, all, true, true, refused) == kKindNone, "chest not via DestroyOnLoot");
        CHECK(Admit(chest, kFromInventory, all, true, false, refused) == kKindNone, "chests kill switch");
        CHECK(Admit(nullptr, kFromInventory, all, true, true, refused) == kKindNone, "no table hit, no action");
        CHECK(Admit(chest, kFromDeadMarker, all, true, true, refused) == kKindNone, "chest not via dead marker");
        for (int source = 0; source < 256; ++source)
            CHECK((Admit(chest, static_cast<QuerySource>(source), all, true, true, refused) == kKindChest) == (source == kFromInventory),
                "a chest only from the Inventory query (source %d)", source);
        // Thrown taming bait (rows 1/2 never extend it; the pass does not know it).
        CHECK(LootTables::kThrownBaitCount == 12 && !IsThrownBait(nullptr) && !IsThrownBait(chest->guid) && !IsThrownBait(plant->guid),
            "12 bait templates");
        for (const auto& bait : LootTables::kThrownBaits)
            CHECK(IsThrownBait(bait) && FindTemplate(bait) == nullptr, "bait is known as bait and to no row of the pass");
        {
            std::uint8_t almost[16];
            std::memcpy(almost, LootTables::kThrownBaits[0], 16);
            almost[15] ^= 1;
            CHECK(!IsThrownBait(almost), "all 16 GUID bytes count");
        }
        // Row gating.
        CHECK(Admit(corpse, kFromInventory, all & ~LootRuntime::kRowCorpsesBit, true, true, refused) == kKindNone, "row 3 off");
        CHECK(Admit(plant, kFromInventory, all & ~LootRuntime::kRowGroundBit, true, true, refused) == kKindNone, "row 1 off");
        CHECK(Admit(chest, kFromInventory, all & ~LootRuntime::kRowChestsBit, true, true, refused) == kKindNone, "row 4 off");
        CHECK(Admit(plant, kFromInventory, LootRuntime::kRowDropsBit, true, true, refused) == kKindNone, "row 2 never admits plants");

        // Lock truth table (2.4 check 3). Whatever isn't known counts as locked.
        {
            using LootRuntime::Rights;
            const Rights full{ true, 0x3F }, none{};
            std::uint8_t lock[0x100] = {};
            std::uint8_t used[2] = {};
            const std::uint32_t key = 77;
            const auto ok = [&](const std::uint8_t* dynamic, const Rights& rights) { return ChestLockOk(true, true, lock, dynamic, rights); };
            CHECK(ChestLockOk(true, false, nullptr, nullptr, none), "no InteractionLock -> ok");
            CHECK(!ChestLockOk(false, false, nullptr, nullptr, full) && !ChestLockOk(false, true, lock, used, full),
                "the world doesn't know a lock type -> refuse");
            CHECK(!ChestLockOk(true, true, nullptr, used, full), "a lock without data -> refuse");
            CHECK(ok(nullptr, full) && ok(used, full), "a lock that asks for nothing -> ok");
            CHECK(!ok(used, none), "a lock and unknown rights -> refuse");
            std::memcpy(lock + 0x10, &key, 4);
            CHECK(!ok(nullptr, full) && !ok(used, full), "item lock (key), not yet unlocked -> refuse");
            used[0] = 1;
            CHECK(!ok(used, full), "only itemUsed unlocks it");
            used[1] = 1;
            CHECK(ok(used, full) && !ok(nullptr, full), "item lock already unlocked -> ok");
            for (std::uint32_t offset : { 0x19u, 0x3Cu, 0x64u, 0xA0u })
            {
                lock[offset] = 1;
                CHECK(!ok(used, full), "water, toggle, buff or daytime lock (+0x%X) -> refuse", offset);
                lock[offset] = 0;
            }
            // Each byte alone: only these, the item and the required rights mean anything.
            used[1] = 0;
            std::memset(lock, 0, sizeof(lock));
            int locking = 0;
            for (std::uint32_t i = 0; i < sizeof(lock); ++i)
            {
                lock[i] = 0xC0; // rights that nobody has
                locking += ok(nullptr, full) ? 0 : 1;
                CHECK(ok(nullptr, full) == !((i >= 0x10 && i <= 0x14) || i == 0x19 || i == 0x3C || i == 0x64 || i == 0xA0), "lock byte +0x%X", i);
                lock[i] = 0;
            }
            CHECK(locking == 9, "nine bytes can lock a chest (%d)", locking);
            // Every requiredPermission with all possible rights.
            int wrong = 0;
            for (int required = 0; required < 256; ++required)
                for (int rights = 0; rights < 256; ++rights)
                {
                    lock[0x14] = static_cast<std::uint8_t>(required);
                    const bool enough = (required & rights) == required;
                    wrong += ok(nullptr, Rights{ true, static_cast<std::uint8_t>(rights) }) == enough ? 0 : 1;
                    wrong += ok(nullptr, Rights{ false, static_cast<std::uint8_t>(rights) }) ? 1 : 0;
                }
            CHECK(wrong == 0, "requiredPermission: all its rights, and only if they are known (%d wrong)", wrong);
            // What the pass itself needs.
            for (int value = 0; value < 256; ++value)
            {
                const auto v = static_cast<std::uint8_t>(value);
                wrong += MayLoot(Rights{ true, v }) == ((v & 2) != 0 && (v & 4) != 0 && (v & 8) != 0) ? 0 : 1;
                wrong += MayLoot(Rights{ false, v }) ? 1 : 0;
            }
            CHECK(wrong == 0 && !MayLoot(Rights{}) && kPassRights == 0x0E, "the pass needs 2, 4 and 8, and to know them (%d wrong)", wrong);
        }
    }

    // tools/lootdata/chest_components.tsv: what the chest templates carry. With 8 slots the game's
    // inventory_setup adds an Inventory to the chest itself, so the Inventory query finds it (2.4).
    void TestChestComponents()
    {
        // From the repository root, or from the test exe in build\tests.
        const char* name = "tools\\lootdata\\chest_components.tsv";
        std::ifstream in(name);
        if (!in)
        {
            char module[MAX_PATH] = {};
            const std::string exe(module, GetModuleFileNameA(nullptr, module, MAX_PATH));
            in.open(exe.substr(0, exe.find_last_of("\\/") + 1) + "..\\..\\" + name);
        }
        CHECK(in.good(), "chest components: %s not found (run from the repository root or build\\tests)", name);
        if (!in)
            return;
        std::string line;
        int rows = 0, setup = 0, inventory = 0, slots = 0, matched = 0, random = 0, flagged = 0;
        while (std::getline(in, line))
        {
            if (line.size() < 36 || line[0] == '#')
                continue;
            ++rows;
            std::uint8_t guid[16];
            for (int i = 0; i < 16; ++i)
                guid[i] = static_cast<std::uint8_t>(std::stoi(line.substr(2 * i, 2), nullptr, 16));
            const auto* entry = LootInteract::FindTemplate(guid);
            matched += entry != nullptr && entry->kind == LootTables::kKindChest ? 1 : 0;
            while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back())) != 0)
                line.pop_back();
            // ...<tab>InventorySetup<tab>Inventory<tab>slots<tab>RandomLootContainer
            const bool isRandom = line.substr(line.size() - 2) == "\t1";
            CHECK(isRandom || line.substr(line.size() - 2) == "\t0", "last column of '%s'", line.c_str());
            random += isRandom ? 1 : 0;
            flagged += LootInteract::IsFixedLoot(entry) == !isRandom ? 1 : 0;
            line.resize(line.size() - 2);
            const std::size_t n = line.size();
            setup += line[n - 5] == '1' && line[n - 6] == '\t' ? 1 : 0;
            inventory += line[n - 3] == '1' && line[n - 4] == '\t' ? 1 : 0;
            slots += line[n - 1] == '8' && line[n - 2] == '\t' ? 1 : 0;
        }
        CHECK(rows == 108 && matched == 108, "every chest of the allow-list is listed (%d rows, %d matched)", rows, matched);
        CHECK(setup == 108 && inventory == 20 && slots == 108,
            "all chest templates have InventorySetup (%d) with 8 slots (%d), 20 also an Inventory (%d)", setup, slots, inventory);
        CHECK(random == 87 && rows - random == 21 && flagged == rows, "87 random, 21 fixed, and every flag agrees (%d, %d)", random, flagged);
    }

    // ---- interactable state machine (fake clock) ----

    LootInteract::Tracked NewTracked(LootInteract::Kind kind, std::uint32_t now)
    {
        LootInteract::Tracked t{};
        t.id = 42;
        t.kind = kind;
        t.firstSeenMs = t.limitMs = t.lastLookMs = t.lastSeenMs = now;
        return t;
    }

    // Simulates the game's accept handling: owner = player, acceptedId = id, currentId++.
    void GameAccepts(LootInteract::Observation& o, std::uint32_t player)
    {
        o.owner = player;
        o.acceptedId = o.currentId;
        ++o.currentId;
    }

    // A body or chest offer that meets every rule. The lock of a chest is known but not there.
    LootInteract::Observation ReadyOffer(std::uint32_t offerId)
    {
        LootInteract::Observation o;
        o.offerPresent = true;
        o.active2D = 1;
        o.currentId = offerId;
        o.inventory = true;
        o.pickupKnown = true;
        o.setupDone = true;
        o.lock = LootInteract::kLockNo;
        return o;
    }

    struct Counts
    {
        int accepts = 0, loots = 0;
    };

    // Passes 100 ms apart from `from` to `to`. acceptOn = the accept the game confirms (1 = the
    // first one, 0 = none).
    template <typename Change>
    Counts RunSteps(LootInteract::Tracked& t, LootInteract::Observation& o, std::uint32_t base, std::uint32_t from, std::uint32_t to,
        std::uint32_t player, const LootInteract::StepConfig& cfg, int acceptOn, Change change)
    {
        Counts n;
        for (std::uint32_t ms = from; ms <= to; ms += 100)
        {
            change(ms, o);
            const LootInteract::Action a = LootInteract::Step(t, o, base + ms, player, cfg);
            if (a.type == LootInteract::kActAccept && ++n.accepts == acceptOn)
                GameAccepts(o, player);
            if (a.type == LootInteract::kActLoot)
            {
                ++n.loots;
                CHECK(a.id == t.sentId && t.phase == LootInteract::kPhaseDone, "a loot event has the accepted id and ends the entity");
            }
        }
        return n;
    }

    void TestStateMachine()
    {
        using namespace LootInteract;
        const std::uint32_t P = 7;
        StepConfig cfg;
        cfg.extraDelayMs = 1000;
        const std::uint32_t now = 100000;
        const auto nothing = [](std::uint32_t, Observation&) {};

        // An ordinary body, ready at the first look: 3 passes, accept, 500 ms and 3 confirmed passes, one loot event. +0x2E never
        // changes (the game does not set it after our event) and nothing follows.
        for (Kind kind : { kKindCorpse, kKindCreature })
        {
            Tracked t = NewTracked(kind, now);
            Observation o = ReadyOffer(10);
            for (std::uint32_t ms = 0; ms < 200; ms += 100)
                CHECK(Step(t, o, now + ms, P, cfg).type == kActNone, "two passes are not enough");
            Action a = Step(t, o, now + 200, P, cfg);
            CHECK(a.type == kActAccept && a.id == 10 && t.info.firstReady == 1, "accept in the third pass: extra_corpse_delay_s doesn't count here");
            GameAccepts(o, P);
            for (std::uint32_t ms = 300; ms < 700; ms += 100)
                CHECK(Step(t, o, now + ms, P, cfg).type == kActNone, "the loot event waits 500 ms after the accept");
            o.lock = kLockYes;
            a = Step(t, o, now + 700, P, cfg);
            CHECK(a.type == kActLoot && a.id == 10 && t.info.end == kEndLootSent, "one loot event with the accepted id, 0.7 s after first sight");
            CHECK(t.info.at[kAtReady] == 1 && t.info.at[kAtAccept] == 201 && t.info.at[kAtConfirm] == 301 && t.info.at[kAtRoll] == 701 &&
                    t.info.at[kAtLoot] == 701, "the times after the first look");
            const Counts n = RunSteps(t, o, now, 800, 60000, P, cfg, 0, nothing);
            CHECK(n.accepts == 0 && n.loots == 0 && t.accepts == 1 && t.loots == 1 && t.phase == kPhaseDone, "nothing more for a minute");
        }
        // Seen before it was ready: then extra_corpse_delay_s counts, from the first ready look on.
        for (std::uint32_t delay : { 0u, 150u, 1000u, 5000u })
        {
            StepConfig late = cfg;
            late.extraDelayMs = delay;
            Tracked t = NewTracked(kKindCreature, now);
            Observation o = ReadyOffer(10);
            o.setupDone = false;
            std::uint32_t acceptedAt = 0;
            for (std::uint32_t ms = 0; ms < 9000 && acceptedAt == 0; ms += 50)
            {
                o.setupDone = ms >= 1000 && ms != 1100; // not ready again for one look: the wait goes on, the passes start again
                if (Step(t, o, now + ms, P, late).type == kActAccept)
                    acceptedAt = ms;
            }
            CHECK(acceptedAt == (std::max)(1250u, 1000 + delay) && t.info.firstReady == 0 && t.info.at[kAtReady] == 1001,
                "extra delay %u: accept at %u ms", delay, acceptedAt);
        }
        // fast_second_phase: the loot event follows the proof of the roll. Without the proof, or
        // without the setting, it takes 500 ms. With a list it needs the proof, for 2 s at most.
        for (int fast = 0; fast < 2; ++fast)
            for (int list = 0; list < 2; ++list)
                for (std::uint32_t rollAt : { 150u, 350u, 620u, 1500u, 5000u })
                {
                    StepConfig c = cfg;
                    c.fastSecondPhase = fast != 0;
                    c.needRoll = list != 0;
                    Tracked t = NewTracked(kKindCreature, now);
                    Observation o = ReadyOffer(10);
                    std::uint32_t lootAt = 0;
                    for (std::uint32_t ms = 0; ms < 9000; ms += 50) // accept at 100, confirmed at 150
                    {
                        o.lock = ms >= rollAt ? kLockYes : kLockNo;
                        const Action a = Step(t, o, now + ms, P, c);
                        if (a.type == kActAccept)
                            GameAccepts(o, P);
                        lootAt = a.type == kActLoot ? ms : lootAt;
                    }
                    const std::uint32_t proof = (rollAt + 49) / 50 * 50;
                    const std::uint32_t want = fast != 0 && proof < 600 ? proof : list == 0 ? 600 : rollAt > 2000 ? 0 : (std::max)(600u, proof);
                    CHECK(lootAt == want && t.phase == kPhaseDone && t.info.end == (want != 0 ? kEndLootSent : kEndNotRolled),
                        "fast %d, list %d, roll at %u: loot event at %u, not %u", fast, list, rollAt, lootAt, want);
                }
        // The player leaves and comes back.
        {
            Tracked t = NewTracked(kKindCorpse, now);
            Observation o = ReadyOffer(10);
            StepConfig late = cfg;
            o.setupDone = false;
            Step(t, o, now, P, late);
            o.setupDone = true;
            CHECK(Step(t, o, now + 100, P, late).type == kActNone && !Return(t, now + 100, false), "ready since 100 ms, the wait is 1 s");
            CHECK(!Return(t, now + 20000, true) && t.passes == 0 && t.limitMs == now + 20000, "back after 20 s");
            CHECK(Step(t, o, now + 20000, P, late).type == kActNone && Step(t, o, now + 20016, P, late).type == kActNone &&
                    Step(t, o, now + 20033, P, late).type == kActAccept, "only the three looks start again, not the wait");
            // Never confirmed: 3 accepts, then given up until he has left once more.
            std::uint32_t at = now + 20033;
            int accepts = 1;
            for (; t.phase != kPhaseDone; at += 50)
            {
                Return(t, at, false);
                accepts += Step(t, o, at, P, late).type == kActAccept ? 1 : 0;
            }
            CHECK(accepts == 3 && GaveUp(t) && t.info.end == kEndNotAccepted, "given up after 3 accepts");
            for (std::uint32_t end = at + 60000; at < end; at += 50)
            {
                REQUIRE(!Return(t, at, false) && Step(t, o, at, P, late).type == kActNone, "nothing while he stays");
            }
            CHECK(Return(t, at + kAwayMs + 50, true) && t.phase == kPhaseOffer && t.accepts == 0, "away and back: another attempt");
            t.phase = kPhaseDone;
            t.loots = 1;
            t.info.end = kEndLootSent;
            CHECK(!GaveUp(t) && !Return(t, at + 5000, true) && t.phase == kPhaseDone, "a body that got its loot event stays done");
        }
        // Delay 0: still 3 ready passes before the accept and 3 confirmed ones before the loot event,
        // however much time lies between them.
        for (std::uint32_t gap : { 100u, 200u, 1000u })
        {
            StepConfig fast = cfg;
            fast.extraDelayMs = 0;
            Tracked t = NewTracked(kKindCorpse, now);
            Observation o = ReadyOffer(10);
            CHECK(Step(t, o, now, P, fast).type == kActNone && Step(t, o, now + gap, P, fast).type == kActNone, "two passes are not enough");
            CHECK(Step(t, o, now + 2 * gap, P, fast).type == kActAccept, "accept in the third pass");
            CHECK(Step(t, o, now + 2 * gap + 600, P, fast).type == kActNone && t.confirmed == 0, "not confirmed yet");
            GameAccepts(o, P);
            CHECK(Step(t, o, now + 3 * gap + 600, P, fast).type == kActNone && Step(t, o, now + 4 * gap + 600, P, fast).type == kActNone,
                "two confirmed passes are not enough, also 500 ms after the accept");
            CHECK(Step(t, o, now + 5 * gap + 600, P, fast).type == kActLoot, "loot event in the third confirmed pass");
        }
        // Every rule of BodyReady, missing from the start: no event, and the wait ends after 30 s.
        // Missing between the accept and the loot event: no loot event while it lasts.
        {
            using Break = void (*)(Observation&);
            const struct { const char* what; Break breakIt; Break fixIt; } rules[] = {
                { "no Inventory", [](Observation& o) { o.inventory = false; }, [](Observation& o) { o.inventory = true; } },
                { "pickup components unknown", [](Observation& o) { o.pickupKnown = false; }, [](Observation& o) { o.pickupKnown = true; } },
                { "a pickup component", [](Observation& o) { o.pickupItem = true; }, [](Observation& o) { o.pickupItem = false; } },
                { "setup not done", [](Observation& o) { o.setupDone = false; }, [](Observation& o) { o.setupDone = true; } },
                { "not dead", [](Observation& o) { o.dead = false; }, [](Observation& o) { o.dead = true; } },
                { "not offered", [](Observation& o) { o.active2D = 0; }, [](Observation& o) { o.active2D = 1; } },
                { "disabled", [](Observation& o) { o.state2E = 1; }, [](Observation& o) { o.state2E = 0; } },
                { "no offer", [](Observation& o) { o.offerPresent = false; }, [](Observation& o) { o.offerPresent = true; } } };
            Observation ready = ReadyOffer(1);
            CHECK(BodyReady(ready), "control: the body is ready");
            for (const auto& rule : rules)
            {
                Observation o = ReadyOffer(5);
                rule.breakIt(o);
                CHECK(!BodyReady(o), "%s: not ready", rule.what);
                Tracked t = NewTracked(kKindCreature, now);
                Counts n = RunSteps(t, o, now, 0, 29900, P, cfg, 1, nothing);
                CHECK(n.accepts == 0 && n.loots == 0 && t.accepts == 0 && t.phase == kPhaseOffer, "%s: no event, no attempt used", rule.what);
                n = RunSteps(t, o, now, 30000, 40000, P, cfg, 1, nothing);
                CHECK(n.accepts == 0 && n.loots == 0 && t.phase == kPhaseDone && t.info.end == kEndTimeout, "%s: done after 30 s", rule.what);

                // Late setup: an ordinary body is looted soon after it is ready.
                t = NewTracked(kKindCreature, now);
                n = RunSteps(t, o, now, 0, 6000, P, cfg, 1, [&](std::uint32_t ms, Observation& x) {
                    if (ms == 4000)
                        rule.fixIt(x);
                });
                CHECK(n.accepts == 1 && n.loots == 1, "%s until 4 s: then looted once", rule.what);

                // Broken in every third pass: never 3 ready ones in a row.
                o = ReadyOffer(5);
                t = NewTracked(kKindCreature, now);
                n = RunSteps(t, o, now, 0, 20000, P, cfg, 1, [&](std::uint32_t ms, Observation& x) {
                    (ms / 100) % 3 == 2 ? rule.breakIt(x) : rule.fixIt(x);
                });
                CHECK(n.accepts == 0 && n.loots == 0, "%s in every third pass: no event", rule.what);

                // After the accept.
                o = ReadyOffer(5);
                t = NewTracked(kKindCreature, now);
                CHECK(RunSteps(t, o, now, 0, 400, P, cfg, 1, nothing).accepts == 1, "accepted");
                rule.breakIt(o);
                n = RunSteps(t, o, now, 1100, 10000, P, cfg, 0, nothing);
                CHECK(n.accepts == 0 && n.loots == 0, "%s after the accept: no loot event", rule.what);
                if (t.phase != kPhaseDone)
                {
                    rule.fixIt(o);
                    CHECK(Step(t, o, now + 10100, P, cfg).type == kActNone && Step(t, o, now + 10200, P, cfg).type == kActNone &&
                            Step(t, o, now + 10300, P, cfg).type == kActLoot,
                        "%s is over: the loot event again needs 3 passes", rule.what);
                }
            }
        }
        // 3 declined accepts at least 3 s apart, no loot event. A later one that is confirmed works.
        for (int confirmed = 0; confirmed <= 3; ++confirmed)
        {
            Tracked t = NewTracked(kKindCorpse, now);
            Observation o = ReadyOffer(5);
            std::uint32_t last = 0;
            int accepts = 0, loots = 0;
            for (std::uint32_t ms = 0; ms < 29000; ms += 100)
            {
                const Action a = Step(t, o, now + ms, P, cfg);
                loots += a.type == kActLoot ? 1 : 0;
                if (a.type != kActAccept)
                    continue;
                CHECK(accepts == 0 || ms - last >= kCorpseAcceptGapMs, "accepts at least 3 s apart");
                last = ms;
                if (++accepts == confirmed)
                    GameAccepts(o, P);
            }
            CHECK(accepts == (confirmed == 0 ? 3 : confirmed) && loots == (confirmed == 0 ? 0 : 1) && t.phase == kPhaseDone,
                "accept %d confirmed: %d accepts, %d loot events", confirmed, accepts, loots);
            if (confirmed == 0)
                CHECK(t.info.end == kEndNotAccepted, "3 declines: not accepted");
        }
        // Somebody else's accept, the player's own E included, before or after ours was confirmed.
        for (Kind kind : { kKindCorpse, kKindChest })
        {
            for (int variant = 0; variant < 6; ++variant)
            {
                Tracked t = NewTracked(kind, now);
                Observation o = ReadyOffer(3);
                o.lock = kLockYes;
                RunSteps(t, o, now, 0, 400, P, cfg, variant < 3 ? 0 : 1, nothing);
                CHECK(t.accepts == 1 && t.loots == 0, "control: one accept (%d)", variant);
                if (variant % 3 == 0)
                    GameAccepts(o, P + 1); // another player the magnet has not seen
                else if (variant % 3 == 1)
                    GameAccepts(o, P);     // the player's own E
                else
                    ++o.currentId;         // offered again
                if (variant == 1 || variant == 2)
                    o.acceptedId = 999;    // ours was never confirmed
                if (variant == 5)
                    o.acceptedId = 2;      // ... or not any more
                const Counts n = RunSteps(t, o, now, 1100, 40000, P, cfg, 0, nothing);
                CHECK(n.accepts == 0 && n.loots == 0 && t.phase == kPhaseDone && t.info.end == kEndOfferChanged,
                    "kind %d, variant %d: the offer changed, no more events", kind, variant);
            }
        }
        // A guest has it open.
        {
            Tracked t = NewTracked(kKindCorpse, now);
            Observation o = ReadyOffer(4);
            o.owner = P + 1;
            o.foreignOwner = true;
            Counts n = RunSteps(t, o, now, 0, 30000, P, cfg, 1, nothing);
            CHECK(n.accepts == 0 && n.loots == 0 && t.phase == kPhaseDone, "guest-owned body: nothing");

            t = NewTracked(kKindCorpse, now);
            o = ReadyOffer(6);
            CHECK(RunSteps(t, o, now, 0, 1000, P, cfg, 0, nothing).accepts == 1, "accept before the guest");
            o.owner = P + 1; // the guest accepted the same offer id (currentId unchanged)
            o.foreignOwner = true;
            n = RunSteps(t, o, now, 1100, 30000, P, cfg, 0, nothing);
            CHECK(n.accepts == 0 && n.loots == 0 && t.phase == kPhaseDone, "the guest took the offer: nothing more");

            // One pass with the guest is enough, before the accept (bodies) or after it (both).
            for (int when = 0; when < 3; ++when)
            {
                t = NewTracked(when == 2 ? kKindChest : kKindCorpse, now);
                o = ReadyOffer(6);
                o.lock = kLockYes;
                const std::uint32_t at = when == 0 ? 100u : 400u;
                n = RunSteps(t, o, now, 0, 20000, P, cfg, 1, [&](std::uint32_t ms, Observation& x) { x.foreignOwner = ms == at; });
                CHECK(n.accepts == (when == 0 ? 0 : 1) && n.loots == 0 && t.info.end == kEndOtherPlayer, "a guest for one pass (%d): left alone",
                    when);
            }
            o = ReadyOffer(4);
            o.owner = P + 1;
            o.foreignOwner = true;

            t = NewTracked(kKindPlant, now);
            o = ReadyOffer(12);
            o.foreignOwner = true;
            CHECK(Step(t, o, now, P, cfg).type == kActNone && t.phase == kPhaseDone, "guest-owned plant: nothing");

            t = NewTracked(kKindChest, now);
            n = RunSteps(t, o, now, 0, 5000, P, cfg, 1, nothing);
            CHECK(n.accepts == 0 && t.accepts == 0, "guest-owned chest: no accept");
            o.foreignOwner = false;
            CHECK(RunSteps(t, o, now, 5100, 5300, P, cfg, 0, nothing).accepts == 1, "chest accepted once the guest no longer owns it");
            o.foreignOwner = true;
            n = RunSteps(t, o, now, 5400, 30000, P, cfg, 0, nothing);
            CHECK(n.accepts == 0 && n.loots == 0 && t.phase == kPhaseDone, "a guest took the chest after our accept: done");
        }
        // Plant: offer path only, once per visit (unchanged).
        {
            Tracked t = NewTracked(kKindPlant, now);
            Observation o;
            o.offerPresent = true;
            o.active2D = 1;
            o.currentId = 20;
            Action a = Step(t, o, now, P, cfg);
            CHECK(a.type == kActAccept && a.id == 20, "plant accept in the first pass");
            GameAccepts(o, P);
            CHECK(Step(t, o, now + 400, P, cfg).type == kActNone, "plant loot waits 500 ms");
            a = Step(t, o, now + 600, P, cfg);
            CHECK(a.type == kActLoot && a.id == 20, "plant loot");
            const Counts n = RunSteps(t, o, now, 700, 30000, P, cfg, 1, nothing);
            CHECK(n.accepts == 0 && n.loots == 0, "plant: once per visit");

            t = NewTracked(kKindPlant, now);
            Observation none;
            const Counts m = RunSteps(t, none, now, 0, 30000, P, cfg, 1, nothing);
            CHECK(m.accepts == 0 && m.loots == 0 && t.phase == kPhaseDone, "plant without an offer is skipped");

            t = NewTracked(kKindPlant, now);
            o.owner = o.acceptedId = 0;
            const Counts d = RunSteps(t, o, now, 0, 30000, P, cfg, 0, nothing);
            CHECK(d.accepts == 1 && d.loots == 0 && t.phase == kPhaseDone, "declined plant: no loot, done");
        }
        // Chests. A random one needs the lock in the same pass as the loot event.
        {
            CHECK(ChestRolled(true, kLockNo) && ChestRolled(false, kLockYes) && !ChestRolled(false, kLockNo) &&
                    !ChestRolled(false, kLockUnknown),
                "fixed loot or a proven roll");
            std::size_t fixedLoot = 0, random = 0;
            for (const auto& e : LootTables::kTemplates)
            {
                CHECK(e.kind == LootTables::kKindChest || !IsFixedLoot(&e), "only chests have fixed loot (%s)", e.name);
                if (e.kind == LootTables::kKindChest)
                    ++(IsFixedLoot(&e) ? fixedLoot : random);
            }
            LootTables::TemplateEntry unknown{};
            CHECK(fixedLoot == 21 && random == 87 && fixedLoot == LootTables::kFixedChestCount, "21 fixed chests, 87 random");
            CHECK(!IsFixedLoot(nullptr) && !IsFixedLoot(&unknown), "an unknown template counts as random");
            unknown.kind = LootTables::kKindChest;
            CHECK(!IsFixedLoot(&unknown), "a chest without the flag counts as random");
            unknown.flags = static_cast<std::uint8_t>(~LootTables::kFlagFixedLoot);
            CHECK(!IsFixedLoot(&unknown), "no other flag means fixed loot");
            unknown.kind = LootTables::kKindCorpse;
            unknown.flags = LootTables::kFlagFixedLoot;
            CHECK(!IsFixedLoot(&unknown), "only a chest can have fixed loot");
        }
        for (int fixedLoot = 0; fixedLoot < 2; ++fixedLoot)
        {
            StepConfig chest = cfg;
            chest.fixedLoot = fixedLoot != 0;
            // No lock, for ever: random chests get one accept and no loot event.
            Tracked t = NewTracked(kKindChest, now);
            Observation o = ReadyOffer(30);
            Counts n = RunSteps(t, o, now, 0, 60000, P, chest, 1, nothing);
            CHECK(n.accepts == 1 && n.loots == fixedLoot && t.phase == kPhaseDone && t.info.end == (fixedLoot != 0 ? kEndLootSent : kEndNotRolled),
                "fixed=%d without a lock: %d accepts, %d loot events", fixedLoot, n.accepts, n.loots);
            // The lock appears after the accept: one loot event, whatever happens then.
            for (std::uint32_t lockAt : { 300u, 700u, 1500u, 2300u, 2600u, 5000u })
            {
                t = NewTracked(kKindChest, now);
                o = ReadyOffer(30);
                n = RunSteps(t, o, now, 0, 60000, P, chest, 1, [&](std::uint32_t ms, Observation& x) {
                    x.lock = ms >= lockAt ? kLockYes : kLockNo;
                });
                // Accept at 200 ms, confirmed at 300 ms, so a lock at 2300 ms is the last one in time.
                const int want = fixedLoot != 0 || lockAt <= 2300 ? 1 : 0;
                CHECK(n.accepts == 1 && n.loots == want, "fixed=%d, lock at %u ms: %d accepts, %d loot events", fixedLoot, lockAt, n.accepts, n.loots);
            }
            // The lock is there only until just before the loot event, or the query cannot answer.
            t = NewTracked(kKindChest, now);
            o = ReadyOffer(30);
            n = RunSteps(t, o, now, 0, 60000, P, chest, 1, [&](std::uint32_t ms, Observation& x) { x.lock = ms <= 600 ? kLockYes : kLockNo; });
            CHECK(n.accepts == 1 && n.loots == fixedLoot, "fixed=%d, lock gone before the loot event", fixedLoot);
            t = NewTracked(kKindChest, now);
            o = ReadyOffer(30);
            n = RunSteps(t, o, now, 0, 60000, P, chest, 1, [&](std::uint32_t ms, Observation& x) { x.lock = ms <= 600 ? kLockYes : kLockUnknown; });
            CHECK(n.accepts == 1 && n.loots == 0 && t.phase == kPhaseDone, "fixed=%d, no answer after the accept: no loot event", fixedLoot);
            t = NewTracked(kKindChest, now);
            o = ReadyOffer(30);
            o.lock = kLockUnknown;
            n = RunSteps(t, o, now, 0, 60000, P, chest, 1, nothing);
            CHECK(n.accepts == 0 && n.loots == 0 && t.accepts == 0, "fixed=%d, no answer at all: no accept", fixedLoot);
            // Never an accept for a disabled, locked, unoffered chest or one without an Inventory.
            for (int broken = 0; broken < 5; ++broken)
            {
                t = NewTracked(kKindChest, now);
                o = ReadyOffer(30);
                o.lock = kLockYes;
                o.state2E = broken == 0 ? 1 : 0;
                o.lockOk = broken != 1;
                o.active2D = broken == 2 ? 0 : 1;
                o.inventory = broken != 3;
                o.offerPresent = broken != 4;
                CHECK(!ChestReady(o), "not ready (%d)", broken);
                n = RunSteps(t, o, now, 0, 20000, P, chest, 1, nothing);
                CHECK(n.accepts == 0 && n.loots == 0 && t.phase == kPhaseOffer, "broken rule %d: no accept, the chest is not used up", broken);
                const Observation good = ReadyOffer(30);
                t = NewTracked(kKindChest, now);
                Observation x = good;
                x.lock = kLockYes;
                RunSteps(t, x, now, 0, 300, P, chest, 1, nothing);
                CHECK(t.accepts == 1 && t.confirmed == 1 && t.loots == 0, "accepted");
                x.state2E = o.state2E;
                x.lockOk = o.lockOk;
                x.active2D = o.active2D;
                x.inventory = o.inventory;
                x.offerPresent = o.offerPresent;
                n = RunSteps(t, x, now, 400, 20000, P, chest, 1, nothing);
                CHECK(n.accepts == 0 && n.loots == 0 && t.phase == kPhaseDone, "broken rule %d after the accept: done, no loot event", broken);
            }
            // Disabled or locked in a single pass after the accept: done for good.
            for (int broken = 0; broken < 2; ++broken)
            {
                t = NewTracked(kKindChest, now);
                o = ReadyOffer(30);
                o.lock = kLockYes;
                n = RunSteps(t, o, now, 0, 20000, P, chest, 1, [&](std::uint32_t ms, Observation& x) {
                    x.state2E = broken == 0 && ms == 500 ? 1 : 0;
                    x.lockOk = broken == 0 || ms != 500;
                });
                CHECK(n.accepts == 1 && n.loots == 0 && t.info.end == kEndDisabled, "fixed=%d, case %d: stopped", fixedLoot, broken);
            }
            // Not accepted: one attempt, then done.
            t = NewTracked(kKindChest, now);
            o = ReadyOffer(30);
            o.lock = kLockYes;
            n = RunSteps(t, o, now, 0, 60000, P, chest, 0, nothing);
            CHECK(n.accepts == 1 && n.loots == 0 && t.info.end == kEndNotAccepted, "declined chest: one accept, no loot event");
        }

        // Tracked table: insert, find, expiry after 10 s unseen, capacity, another template, drops.
        {
            static TrackedTable table;
            static int dropped[kEndCount];
            static int droppedTotal;
            droppedTotal = 0;
            std::memset(dropped, 0, sizeof(dropped));
            const TrackedTable::DropFn onDrop = [](Tracked& t, EndReason reason) {
                CHECK(t.id != 0, "the dropped entry is still readable");
                ++dropped[reason];
                ++droppedTotal;
            };
            table.Clear();
            Tracked* a = table.Touch(1, kKindCorpse, 5, 1000, onDrop);
            CHECK(a != nullptr && a->kind == kKindCorpse && a->tmpl == 5 && a->firstSeenMs == 1000 && a->passSeq == 0, "insert");
            CHECK(table.Touch(1, kKindCorpse, 5, 2000, onDrop) == a && a->lastSeenMs == 2000 && droppedTotal == 0, "find");
            CHECK(table.Touch(1, kKindChest, 5, 2000, onDrop) == nullptr, "kind mismatch refused");
            CHECK(table.Touch(1, kKindCorpse, 5, 12000, onDrop) == a && a->firstSeenMs == 1000, "10 s unseen: still the same");
            Tracked* b = table.Touch(1, kKindCorpse, 5, 22001, onDrop);
            CHECK(b != nullptr && b->firstSeenMs == 22001 && dropped[kEndUnseen] == 1, "more than 10 s unseen: fresh state");
            b->accepts = 2;
            b = table.Touch(1, kKindChest, 6, 22100, onDrop);
            CHECK(b != nullptr && b->tmpl == 6 && b->kind == kKindChest && b->accepts == 0 && dropped[kEndGone] == 1 &&
                    table.LiveCount(22100) == 1,
                "another template under the same id is another entity");
            table.Forget(1, 5, onDrop);
            CHECK(table.LiveCount(22100) == 1 && dropped[kEndGone] == 1, "the old one is gone: the new one under its id stays");
            table.Forget(1, 6, onDrop);
            CHECK(table.LiveCount(22100) == 0 && dropped[kEndGone] == 2, "forgotten");
            int inserted = 0;
            for (std::uint32_t id = 100; id < 100 + 400; ++id)
                inserted += table.Touch(id, kKindPlant, 7, 30000) != nullptr ? 1 : 0;
            CHECK(inserted <= 256 && static_cast<int>(table.LiveCount(30000)) == inserted, "at most 256 tracked (%d)", inserted);
            for (std::uint32_t i = 0; i < TrackedTable::kSize / 8; ++i)
                table.Sweep(40000, onDrop);
            CHECK(static_cast<int>(table.LiveCount(40000)) == inserted && dropped[kEndUnseen] == 1, "10 s: nothing swept");
            for (std::uint32_t i = 0; i < TrackedTable::kSize / 8; ++i)
                table.Sweep(40001, onDrop);
            CHECK(dropped[kEndUnseen] == 1 + inserted && table.LiveCount(30000) == 0, "expired entries are swept and reported");
            table.Touch(3, kKindChest, 8, 50000);
            table.Clear(onDrop);
            CHECK(dropped[kEndWorldChange] == 1 && table.LiveCount(50000) == 0, "another world: reported too");
        }
        CHECK(std::fabs(PassHalfExtent(0xF, true, true, 8, 6, 4) - 10.0f) < 1e-6f, "pass box = max radius + 2");
        CHECK(std::fabs(PassHalfExtent(LootRuntime::kRowChestsBit, true, true, 8, 6, 4) - 6.0f) < 1e-6f, "chests only");
        CHECK(PassHalfExtent(LootRuntime::kRowDropsBit, true, true, 8, 6, 4) == 0.0f, "row 2 needs no pass");
    }

    // ---- the record of handled bodies and chests (9.10) ----

    // Entities placed in the world have bit 31. Bits 18 and 19 count how often their part of the
    // world was loaded; the rest stays the same (9.10).
    constexpr std::uint32_t kSceneBit = 0x80000000u;
    std::uint32_t SceneId(std::uint32_t part, std::uint32_t loads, std::uint32_t index)
    {
        return kSceneBit | part << 20 | (loads & 3) << 18 | index;
    }

    struct AliveEntity
    {
        std::uint32_t first;  // id
        std::uint16_t second; // template
        const std::int64_t* place = nullptr; // nullptr = can't be read
    };
    std::vector<AliveEntity> g_aliveNow; // what the fake lookup knows
    bool g_aliveUnknown = false;
    int g_aliveAsked = 0;
    std::vector<std::uint32_t> g_goneIds;

    void TestHandledRecord()
    {
        using namespace LootInteract;
        static HandledRecord record;
        const std::int64_t M = 1ll << 32;
        const HandledRecord::AliveFn alive = [](void*, std::uint32_t id, std::uint16_t tmpl, const std::int64_t** place) {
            ++g_aliveAsked;
            if (g_aliveUnknown)
                return HandledRecord::kUnknown;
            for (const auto& e : g_aliveNow)
            {
                if (e.first != id)
                    continue;
                if (e.second == tmpl && place != nullptr)
                    *place = e.place;
                return e.second == tmpl ? HandledRecord::kSame : HandledRecord::kGone;
            }
            return HandledRecord::kGone;
        };
        const HandledRecord::GoneFn gone = [](void*, std::uint32_t id, std::uint16_t) { g_goneIds.push_back(id); };
        const auto templateIndex = [](const char* name) {
            for (std::uint16_t i = 0; i < LootTables::kTemplateCount; ++i)
                if (std::strcmp(LootTables::kTemplates[i].name, name) == 0)
                    return i;
            return static_cast<std::uint16_t>(0xFFFF);
        };
        const std::uint16_t fixedChest = templateIndex("LootContainer_Prop_Cupboard01_Scraps");
        const std::uint16_t randomChest = templateIndex("LootChest_Random_silver");
        CHECK(fixedChest != 0xFFFF && randomChest != 0xFFFF && LootTables::kTemplates[9].kind != LootTables::kKindChest, "templates");

        // A body belongs to whoever sent the first event for it.
        CHECK(record.ClaimBody(10, 3, false, 70, kMe) == kClaimOk && record.ClaimBody(10, 3, false, 71, kMe + 1) == kClaimHandled &&
                record.ClaimBody(10, 3, true, 70, kMe + 1) == kClaimHandled && record.FindBody(10, 3)->accepts == 1 && record.FindBody(10, 3)->sentId == 70,
            "no accept and no loot event for somebody else");
        record.EndBody(10, 3, kMe + 1);
        CHECK(record.FindBody(10, 3)->done == 0 && record.ClaimBody(10, 3, true, 70, kMe) == kClaimOk, "nor can he end it");
        record.Clear();

        // Bodies: up to 3 accepts until the one loot event.
        record.Clear();
        CHECK(record.FindBody(10, 3) == nullptr && record.ClaimBody(10, 3, false, 70, kMe) == kClaimOk && record.ClaimBody(10, 3, false, 71, kMe) == kClaimOk &&
                record.ClaimBody(10, 3, false, 72, kMe) == kClaimOk,
            "accepts of one body");
        CHECK(record.ClaimBody(10, 3, false, 73, kMe) == kClaimHandled && record.FindBody(10, 3)->accepts == 3 && record.FindBody(10, 3)->sentId == 72 &&
                record.FindBody(10, 3)->done == 0,
            "at most 3, and the last one is known");
        CHECK(record.ClaimBody(10, 3, true, 72, kMe) == kClaimOk && record.BodyCount() == 1 && record.FindBody(10, 3)->done != 0, "one loot event");
        CHECK(record.ClaimBody(10, 3, true, 72, kMe) == kClaimHandled && record.ClaimBody(10, 3, false, 72, kMe) == kClaimHandled, "then nothing");
        CHECK(record.ClaimBody(10, 4, true, 1, kMe) == kClaimOk && record.ClaimBody(11, 3, true, 1, kMe) == kClaimOk && record.BodyCount() == 3,
            "another template or id is another body");
        CHECK(record.ClaimBody(11, 3, true, 1, kMe) == kClaimHandled, "a loot event without an accept counts as well");
        CHECK(record.ClaimBody(12, 3, false, 1, kMe) == kClaimOk, "accepted");
        record.EndBody(12, 4, kMe);
        record.EndBody(13, 3, kMe);
        CHECK(record.FindBody(12, 3)->done == 0 && record.BodyCount() == 4, "the end of another one");
        record.EndBody(12, 3, kMe);
        CHECK(record.ClaimBody(12, 3, false, 1, kMe) == kClaimHandled && record.ClaimBody(12, 3, true, 1, kMe) == kClaimHandled, "ended: no more events");

        // Corpse containers placed in the world keep their id, except for the load count. They stay
        // in the record. An attempt that had not ended is over once the corpse was unloaded.
        {
            const std::uint16_t placed = templateIndex("LootContainer_Enemy_Corpse_Scavenger_01_a"),
                                otherCorpse = templateIndex("LootContainer_Enemy_Fogger_Ranger"),
                                creature = templateIndex("Enemy_Scavenger_ColdHeights_Melee07"),
                                plant = templateIndex("Scatter_Loot_Grassland_Cattails_01_c");
            CHECK(placed != 0xFFFF && otherCorpse != 0xFFFF && creature != 0xFFFF && plant != 0xFFFF, "templates");
            const std::uint32_t id = SceneId(5, 1, 7);
            const auto sweeps = [&](int n) {
                g_goneIds.clear();
                g_aliveAsked = 0;
                for (int i = 0; i < n; ++i)
                    record.Sweep(alive, gone, nullptr);
            };
            for (int looted = 0; looted < 2; ++looted)
            {
                for (std::uint32_t loads = 0; loads < 10; ++loads)
                {
                    // Loaded again at once, after a lookup, or after another template had the id.
                    for (int how = 0; how < 3; ++how)
                    {
                        if (how == 0 && looted == 0 && (loads & 3) == 1)
                            continue; // the same id without a lookup in between: nobody can know
                        record.Clear();
                        g_aliveNow.clear();
                        CHECK(record.ClaimBody(id, placed, false, 70, kMe) == kClaimOk &&
                                (looted == 0 || record.ClaimBody(id, placed, true, 70, kMe) == kClaimOk),
                            "first visit");
                        if (how == 2)
                            g_aliveNow = { { id, otherCorpse } };
                        if (how != 0)
                        {
                            sweeps(1);
                            CHECK(record.BodyCount() == 1 && !g_goneIds.empty() && g_goneIds[0] == id,
                                "unloaded: its entry stays, its tracked state goes");
                            sweeps(5);
                            CHECK(record.BodyCount() == 1 && g_goneIds.empty() && g_aliveAsked == 0, "not asked again until it is seen (%d)",
                                g_aliveAsked);
                        }
                        const std::uint32_t now = SceneId(5, loads, 7);
                        const HandledRecord::Body* body = record.FindBody(now, placed);
                        CHECK(body != nullptr && body->done != 0 && record.ClaimBody(now, placed, false, 71, kMe) == kClaimHandled &&
                                record.ClaimBody(now, placed, true, 70, kMe) == kClaimHandled &&
                                record.ClaimBody(id, placed, true, 70, kMe) == kClaimHandled && record.FindBody(now, placed) == body &&
                                record.BodyCount() == 1,
                            "looted %d, loaded again (%u, case %d): no more events", looted, loads, how);
                        g_aliveNow.clear();
                        sweeps(5);
                        CHECK(g_goneIds.size() == 1 && g_goneIds[0] == now && record.BodyCount() == 1,
                            "the newest id is the one that is looked up");
                    }
                }
            }
            // Other entities with a similar id. Each template has its own entry.
            record.Clear();
            g_aliveNow.clear();
            CHECK(record.ClaimBody(id, placed, true, 70, kMe) == kClaimOk, "looted");
            sweeps(1);
            CHECK(record.FindBody(SceneId(5, 1, 8), placed) == nullptr && record.FindBody(SceneId(4, 1, 7), placed) == nullptr &&
                    record.FindBody(SceneId(5, 1, 7 + (1 << 17)), placed) == nullptr &&
                    record.FindBody(SceneId(5 + 1024, 1, 7), placed) == nullptr && record.FindBody(id & ~kSceneBit, placed) == nullptr &&
                    record.FindBody(id, otherCorpse) == nullptr && record.FindBody(SceneId(5, 2, 7), otherCorpse) == nullptr &&
                    record.BodyCount() == 1,
                "another index, part, kind of id or template is another body");
            CHECK(record.ClaimBody(SceneId(5, 2, 7), otherCorpse, true, 1, kMe) == kClaimOk && record.BodyCount() == 2, "another template");
            sweeps(5);
            CHECK(record.ClaimBody(SceneId(5, 3, 7), placed, true, 1, kMe) == kClaimHandled &&
                    record.ClaimBody(SceneId(5, 0, 7), otherCorpse, true, 1, kMe) == kClaimHandled && record.BodyCount() == 2,
                "neither of them erases the other one");
            // Still loaded, or no clear answer: the attempt may go on.
            for (int unclear = 0; unclear < 2; ++unclear)
            {
                record.Clear();
                g_aliveNow = { { id, placed } };
                CHECK(record.ClaimBody(id, placed, false, 70, kMe) == kClaimOk, "accept");
                g_aliveUnknown = unclear != 0;
                sweeps(5);
                g_aliveUnknown = false;
                CHECK(record.FindBody(id, placed)->done == 0 && g_goneIds.empty() && record.ClaimBody(id, placed, true, 70, kMe) == kClaimOk,
                    "case %d: not unloaded, one loot event", unclear);
            }
            // As before: placed creatures and plants, unknown templates and spawned corpses. All bits
            // of the id count, and an entry goes when the entity does.
            for (int k = 0; k < 4; ++k)
            {
                const std::uint16_t tmpl = k == 0 ? creature : k == 1 ? plant : k == 2 ? static_cast<std::uint16_t>(0xFFFE) : placed;
                const std::uint32_t first = k == 3 ? id & ~kSceneBit : id;
                record.Clear();
                g_aliveNow.clear();
                CHECK(record.ClaimBody(first, tmpl, true, 70, kMe) == kClaimOk && record.FindBody(first ^ 0x40000u, tmpl) == nullptr &&
                        record.FindBody(first ^ 0x80000u, tmpl) == nullptr && record.ClaimBody(first, tmpl, true, 70, kMe) == kClaimHandled,
                    "kind %d: another load count is another entity", k);
                sweeps(1);
                CHECK(record.BodyCount() == 0 && g_goneIds.size() == 1 && record.ClaimBody(first, tmpl, true, 70, kMe) == kClaimOk,
                    "kind %d: gone, so a new one under its id is new", k);
            }
            // An unfinished one is looked up in every pass, also among 4000 others: after 4 loads, its
            // id is the same again.
            record.Clear();
            g_aliveNow.clear();
            for (std::uint32_t i = 0; i < 4000; ++i)
            {
                const std::uint16_t tmpl = i % 2 != 0 ? placed : creature;
                CHECK(record.ClaimBody(1000 + i, tmpl, i % 3 != 0, 1, kMe) == kClaimOk, "fill");
                g_aliveNow.push_back({ 1000 + i, tmpl });
            }
            CHECK(record.ClaimBody(id, placed, false, 70, kMe) == kClaimOk && record.ClaimBody(SceneId(5, 1, 8), placed, true, 1, kMe) == kClaimOk,
                "one is unfinished, the other is looted");
            sweeps(1);
            CHECK(g_aliveAsked == kRecordSweep + 1 && g_goneIds.size() == 1 && g_goneIds[0] == id && record.FindBody(id, placed) != nullptr &&
                    record.FindBody(id, placed)->done != 0,
                "unloaded for one pass: it is over (%d lookups)", g_aliveAsked);
            sweeps(1);
            CHECK(g_aliveAsked == kRecordSweep, "and no more than the usual lookups (%d)", g_aliveAsked);
            // After 10 s without a pass: all of them are over, without a lookup, and nothing else is.
            for (std::uint32_t i = 10; i < 13; ++i)
                CHECK(record.ClaimBody(SceneId(5, 1, i), i == 12 ? otherCorpse : placed, false, 1, kMe) == kClaimOk, "unfinished");
            CHECK(record.ClaimBody(SceneId(5, 1, 13), creature, false, 1, kMe) == kClaimOk, "a placed creature");
            const int count = record.BodyCount();
            g_goneIds.clear();
            g_aliveAsked = 0;
            record.EndPlaced(gone, nullptr);
            CHECK(record.BodyCount() == count && g_aliveAsked == 0 && g_goneIds.size() == 3 && g_goneIds[0] == SceneId(5, 1, 10) &&
                    g_goneIds[2] == SceneId(5, 1, 12) && record.FindBody(g_goneIds[0], placed)->done != 0 &&
                    record.FindBody(g_goneIds[1], placed)->done != 0 && record.FindBody(g_goneIds[2], otherCorpse)->done != 0 &&
                    record.FindBody(SceneId(5, 1, 13), creature)->done == 0 && record.FindBody(1000, creature)->done == 0 &&
                    record.FindBody(1003, placed)->done == 0,
                "only unfinished placed corpses end (%d)", static_cast<int>(g_goneIds.size()));
            record.EndPlaced(gone, nullptr);
            CHECK(g_goneIds.size() == 3, "once");
            // Full of corpses that are not loaded: one lookup for each, and nothing is dropped.
            record.Clear();
            g_aliveNow.clear();
            for (std::uint32_t i = 0; i < HandledRecord::kBodies; ++i)
                CHECK(record.ClaimBody(SceneId(5, 0, i), placed, i % 2 != 0, 1, kMe) == kClaimOk, "fill");
            sweeps(HandledRecord::kBodies);
            CHECK(record.BodyCount() == HandledRecord::kBodies && g_goneIds.size() == static_cast<std::size_t>(HandledRecord::kBodies) &&
                    g_aliveAsked == HandledRecord::kBodies,
                "full: %d entries, %d lookups", record.BodyCount(), g_aliveAsked);
            bool handled = true;
            for (std::uint32_t i = 0; i < HandledRecord::kBodies; ++i)
                handled = handled && record.ClaimBody(SceneId(5, i, i), placed, (i & 4) != 0, 1, kMe) == kClaimHandled;
            CHECK(handled && !record.BodiesFull() && record.ClaimBody(SceneId(6, 0, 1), placed, false, 1, kMe) == kClaimFull &&
                    record.ClaimBody(1, creature, true, 1, kMe) == kClaimFull && record.BodiesFull(),
                "full: the known ones stay handled, and new ones get no event");
            {
                LARGE_INTEGER frequency{};
                QueryPerformanceFrequency(&frequency);
                sweeps(HandledRecord::kBodies); // none is loaded
                const std::uint64_t start = LootRuntime::QpcNow();
                sweeps(1000);
                std::printf("record check per pass, full of placed corpses: %.1f us (%d lookups)\n",
                    static_cast<double>(LootRuntime::QpcNow() - start) * 1e3 / static_cast<double>(frequency.QuadPart), g_aliveAsked);
            }
            record.Clear();
            CHECK(record.FindBody(SceneId(5, 0, 1), placed) == nullptr && record.ClaimBody(SceneId(5, 0, 1), placed, false, 1, kMe) == kClaimOk,
                "another world starts empty");
        }

        // Chests: one accept, then one loot event, by id or by place.
        const std::int64_t at[3] = { 100 * M, 20 * M, -5 * M };
        CHECK(record.ClaimChest(50, 9, at, true) == kClaimHandled && record.ChestCount() == 0, "no loot event without an accept");
        CHECK(record.ClaimChest(50, 9, at, false) == kClaimOk && record.ClaimChest(50, 9, at, false) == kClaimHandled, "one accept");
        CHECK(record.ClaimChest(50, 9, at, true) == kClaimOk && record.ClaimChest(50, 9, at, true) == kClaimHandled && record.ChestCount() == 1,
            "one loot event");
        const std::int64_t beside[3] = { at[0] + M / 4, at[1] - M / 4, at[2] + M / 4 };
        CHECK(record.FindChest(51, 9, beside) != nullptr && record.ClaimChest(51, 9, beside, false) == kClaimHandled && record.ChestCount() == 2,
            "the same place under a new id is the same chest, with one more entry");
        {
            const std::int64_t farther[3] = { at[0] + 3 * M / 5, at[1], at[2] };
            CHECK(record.FindChest(60, 9, farther) == nullptr, "a second id does not make the place larger");
        }
        {
            const std::int64_t away[3] = { at[0] + 50 * M, at[1], at[2] };
            CHECK(record.FindChest(50, 9, away) != nullptr && record.FindChest(51, 9, away) != nullptr && record.FindChest(51, 8, away) == nullptr &&
                    record.FindChest(51, 9, at) == record.FindChest(51, 9, away) && record.FindChest(50, 9, at) != record.FindChest(51, 9, at) &&
                    record.ChestCount() == 3,
                "both ids are known, also after a move, and the new place has one entry (%d)", record.ChestCount());
            CHECK(record.ClaimChest(51, 9, away, true) == kClaimHandled && record.ClaimChest(51, 9, away, false) == kClaimHandled,
                "and the second id gets nothing");
            CHECK(record.ClaimChest(52, 9, away, false) == kClaimHandled && record.ClaimChest(52, 9, away, true) == kClaimHandled,
                "the new place counts for other ids, too");
            CHECK(record.ClaimChest(53, 9, at, false) == kClaimHandled, "and so does the first one");
        }
        // Between the accept and the loot event: the loot event is still allowed, once.
        record.Clear();
        {
            const std::int64_t away[3] = { at[0] + 50 * M, at[1], at[2] };
            CHECK(record.ClaimChest(50, 9, at, false) == kClaimOk && record.ClaimChest(50, 9, away, true) == kClaimOk &&
                    record.ClaimChest(50, 9, away, true) == kClaimHandled && record.ClaimChest(50, 9, at, true) == kClaimHandled &&
                    record.ClaimChest(51, 9, away, true) == kClaimHandled,
                "moved after the accept: one loot event");
        }
        // What counts as the same place: 0.5 m per axis. The height only counts for chests with fixed
        // loot and for those placed in the world (they keep their id).
        for (std::uint16_t tmpl : { static_cast<std::uint16_t>(9), static_cast<std::uint16_t>(0xFFFE), randomChest, fixedChest })
        {
            for (int scene = 0; scene < 2; ++scene)
            {
                const std::uint32_t first = scene != 0 ? SceneId(5, 1, 7) : 50u, second = scene != 0 ? SceneId(5, 1, 8) : 52u;
                for (int k = 0; k < 3; ++k)
                {
                    for (std::int64_t by : { M / 2, -M / 2, M / 2 + 1, -M / 2 - 1, 300 * M, -300 * M })
                    {
                        std::int64_t other[3] = { at[0], at[1], at[2] };
                        other[k] += by;
                        const bool near05 = by == M / 2 || by == -M / 2;
                        const bool same = near05 || (k == 1 && scene == 0 && tmpl != fixedChest);
                        record.Clear();
                        CHECK(record.ClaimChest(first, tmpl, at, false) == kClaimOk && (record.FindChest(second, tmpl, other) != nullptr) == same,
                            "template %u, axis %d, scene id %d, moved by %.3f m: %s", tmpl, k, scene, static_cast<double>(by) / static_cast<double>(M),
                            same ? "the same chest" : "another chest");
                        CHECK(record.FindChest(first, tmpl, other) != nullptr, "the one that is loaded has moved");
                        CHECK(record.FindChest(first, static_cast<std::uint16_t>(tmpl - 1), at) == nullptr, "another template is another chest");
                    }
                }
            }
        }
        // A place farther than 0.25 m from all known ones gets an entry, so a chest can't creep away
        // from them.
        record.Clear();
        CHECK(record.ClaimChest(50, 9, at, false) == kClaimOk, "first");
        for (int i = 1; i <= 8; ++i)
        {
            const std::int64_t step[3] = { at[0] + i * M / 10, at[1], at[2] };
            CHECK(record.FindChest(50, 9, step) != nullptr && record.ChestCount() == 1 + i / 3, "%d cm: %d entries", i * 10, record.ChestCount());
        }
        {
            const std::int64_t end[3] = { at[0] + 11 * M / 10, at[1], at[2] }, after[3] = { at[0] + 2 * M, at[1], at[2] };
            CHECK(record.FindChest(60, 9, after) == nullptr && record.FindChest(60, 9, end) != nullptr, "where it was seen last, +- 0.5 m");
        }

        // Entities placed in the world keep their id, except for the load count. It is also used while
        // the chest is not loaded, and wherever it is.
        {
            const std::int64_t away[3] = { at[0] + 50 * M, at[1] + 9 * M, at[2] }, away2[3] = { at[0] - 50 * M, at[1], at[2] };
            for (std::uint16_t tmpl : { randomChest, fixedChest })
            {
                record.Clear();
                g_goneIds.clear();
                g_aliveNow.clear();
                CHECK(record.ClaimChest(SceneId(5, 1, 7), tmpl, at, false) == kClaimOk, "accept");
                record.Sweep(alive, gone, nullptr);
                CHECK(g_goneIds.size() == 1 && g_goneIds[0] == SceneId(5, 1, 7), "unloaded");
                g_aliveAsked = 0;
                record.Sweep(alive, gone, nullptr);
                CHECK(g_aliveAsked == 0, "not asked again until it is seen");
                CHECK(record.FindChest(SceneId(5, 1, 8), tmpl, away) == nullptr && record.FindChest(SceneId(4, 1, 7), tmpl, away) == nullptr &&
                        record.FindChest(SceneId(5, 1, 7 + (1 << 17)), tmpl, away) == nullptr && record.FindChest(SceneId(5 + 1024, 1, 7), tmpl, away) == nullptr &&
                        record.FindChest(SceneId(5, 1, 7) & ~kSceneBit, tmpl, away) == nullptr &&
                        record.FindChest(SceneId(5, 1, 7), static_cast<std::uint16_t>(tmpl - 1), away) == nullptr && record.ChestCount() == 1,
                    "another index, part, kind of id or template is another chest");
                for (std::uint32_t loads = 1; loads < 10; ++loads)
                    CHECK(record.ClaimChest(SceneId(5, loads, 7), tmpl, (loads & 1) != 0 ? away : away2, false) == kClaimHandled && record.ChestCount() <= 3,
                        "loaded again, %u: the same chest", loads);
                g_goneIds.clear();
                record.Sweep(alive, gone, nullptr);
                CHECK(g_goneIds.size() == 1 && g_goneIds[0] == SceneId(5, 9, 7), "the newest id is the one that is looked up");
            }
            // Other ids are only used while the chest is loaded, and all bits count.
            record.Clear();
            const std::uint32_t other = SceneId(5, 1, 7) & ~kSceneBit;
            CHECK(record.ClaimChest(other, fixedChest, at, false) == kClaimOk && record.FindChest(other ^ 0x40000u, fixedChest, away) == nullptr &&
                    record.FindChest(other ^ 0x80000u, fixedChest, away) == nullptr && record.FindChest(SceneId(5, 1, 7), fixedChest, away) == nullptr,
                "an id of another kind");
            record.Sweep(alive, gone, nullptr);
            CHECK(record.FindChest(other, fixedChest, away) == nullptr && record.FindChest(99, fixedChest, at) != nullptr, "unloaded: only the place");
        }

        // Sweep: bodies leave only when the game says they are gone; chests keep their places.
        record.Clear();
        CHECK(record.ClaimBody(10, 3, true, 1, kMe) == kClaimOk && record.ClaimBody(10, 4, true, 1, kMe) == kClaimOk && record.ClaimBody(11, 3, true, 1, kMe) == kClaimOk &&
                record.ClaimChest(50, 9, at, false) == kClaimOk && record.FindChest(51, 9, at) != nullptr,
            "three bodies, a chest with two ids");
        g_aliveNow = { { 10, 3 }, { 11, 7 }, { 50, 9 }, { 51, 9 } }; // 10/4 and 11/3: the id has another template now
        g_goneIds.clear();
        g_aliveUnknown = true;
        for (int i = 0; i < 10; ++i)
            record.Sweep(alive, gone, nullptr);
        CHECK(record.BodyCount() == 3 && record.ChestCount() == 2 && g_goneIds.empty(), "no clear answer: everything stays");
        g_aliveUnknown = false;
        g_aliveAsked = 0;
        record.Sweep(alive, gone, nullptr);
        CHECK(g_aliveAsked <= 2 * kRecordSweep, "at most %d lookups per pass (%d)", 2 * kRecordSweep, g_aliveAsked);
        for (int i = 0; i < 10; ++i)
            record.Sweep(alive, gone, nullptr);
        CHECK(record.BodyCount() == 1 && record.FindBody(10, 3) != nullptr && g_goneIds.size() == 2, "two bodies gone, one still there");
        CHECK(record.ClaimBody(10, 3, true, 1, kMe) == kClaimHandled && record.ClaimBody(11, 3, true, 1, kMe) == kClaimOk, "a new body under an old id is new");
        CHECK(record.ChestCount() == 2, "places that can't be read change nothing");
        const std::int64_t slid[3] = { at[0] + 3 * M, at[1], at[2] }, elsewhere[3] = { at[0] + 100 * M, at[1], at[2] };
        g_aliveNow = { { 50, 9, slid }, { 51, 9, at } };
        for (int i = 0; i < 10; ++i)
            record.Sweep(alive, gone, nullptr);
        CHECK(record.ChestCount() == 3, "the place of one that moved is kept, once (%d)", record.ChestCount());
        g_aliveNow = { { 50, 9 }, { 51, 9 } };
        for (int i = 0; i < 10; ++i)
            record.Sweep(alive, gone, nullptr);
        g_aliveNow.clear();
        for (int i = 0; i < 10; ++i)
            record.Sweep(alive, gone, nullptr);
        CHECK(record.BodyCount() == 0 && record.ChestCount() == 3 && record.FindChest(50, 9, elsewhere) == nullptr &&
                record.FindChest(51, 9, elsewhere) == nullptr,
            "unloaded: the id may be another chest's, the places stay");
        CHECK(record.ClaimChest(77, 9, slid, false) == kClaimHandled && record.ClaimChest(78, 9, at, false) == kClaimHandled, "both places");
        CHECK(record.FindChest(77, 9, elsewhere) != nullptr, "loaded again under another id: the same chest, also after it moves");
        record.Clear();
        CHECK(record.ChestCount() == 0 && record.FindChest(77, 9, at) == nullptr, "another world starts empty");

        // Loaded again at once, 1000 times, slightly moved each time: always the same chest, three
        // entries (two ids and the second place), and no other place.
        CHECK(record.ClaimChest(100, 9, at, false) == kClaimOk, "first");
        bool known = true;
        for (std::uint32_t id = 101; id <= 1100; ++id)
        {
            const std::int64_t shifted[3] = { at[0] + M / 2, at[1], at[2] };
            known = known && record.ClaimChest(id, 9, shifted, false) == kClaimHandled;
            g_aliveNow = { { id, 9, shifted } };
            record.Sweep(alive, gone, nullptr);
        }
        {
            const std::int64_t farther[3] = { at[0] + M + 1, at[1], at[2] };
            CHECK(known && record.ChestCount() == 3 && record.FindChest(5000, 9, farther) == nullptr, "%d entries", record.ChestCount());
        }
        record.Clear();

        // Full: nothing is evicted and new entities get nothing.
        for (int i = 0; i < HandledRecord::kBodies; ++i)
            CHECK(record.ClaimBody(1000u + i, 1, (i & 1) != 0, 1, kMe) == kClaimOk, "body %d", i);
        CHECK(!record.BodiesFull() && record.ClaimBody(1, 1, true, 1, kMe) == kClaimFull && record.ClaimBody(1, 1, false, 1, kMe) == kClaimFull &&
                record.BodiesFull(),
            "full: no event for a new body");
        CHECK(record.ClaimBody(1001, 1, true, 1, kMe) == kClaimHandled && record.ClaimBody(1000, 1, true, 1, kMe) == kClaimOk, "known bodies keep their state");
        for (int i = 0; i < HandledRecord::kChests; ++i)
        {
            const std::int64_t place[3] = { i * 2 * M, 0, 0 };
            CHECK(record.ClaimChest(1000u + i, 1, place, false) == kClaimOk, "chest %d", i);
        }
        const std::int64_t last[3] = { -2 * M, 0, 0 };
        CHECK(!record.ChestsFull() && record.ClaimChest(1, 1, last, false) == kClaimFull && record.ChestsFull() &&
                record.ClaimChest(1, 1, last, true) == kClaimHandled,
            "full: no event for a new chest");
        {
            LARGE_INTEGER frequency{};
            QueryPerformanceFrequency(&frequency);
            volatile bool sink = false;
            const std::uint64_t start = LootRuntime::QpcNow();
            for (int i = 0; i < 1000; ++i)
                sink = sink || record.FindBody(2, 1) != nullptr;
            const std::uint64_t middle = LootRuntime::QpcNow();
            for (int i = 0; i < 1000; ++i)
                sink = sink || record.FindChest(2, 1, last) != nullptr;
            const double us = 1e3 / static_cast<double>(frequency.QuadPart);
            std::printf("record lookup, full (worst case, not found): body %.1f us, chest %.1f us\n",
                static_cast<double>(middle - start) * us, static_cast<double>(LootRuntime::QpcNow() - middle) * us);
        }
        g_aliveAsked = 0;
        record.Sweep(alive, gone, nullptr);
        CHECK(g_aliveAsked == 4, "two lookups for each list per pass, also when both are full (%d)", g_aliveAsked);
        {
            const std::int64_t place9[3] = { 9 * 2 * M, 0, 0 };
            CHECK(record.FindChest(66666, 1, place9) != nullptr && record.ChestCount() == HandledRecord::kChests &&
                    record.ClaimChest(66666, 1, last, false) == kClaimFull,
                "full: a second id has no room, and gets nothing after a move");
        }
        // One loaded chest among 4096: its stale id is gone after one round of 64 entries per pass.
        for (int i = 0; i < HandledRecord::kChests; ++i)
            record.Sweep(alive, gone, nullptr);
        const std::int64_t place7[3] = { 7 * 2 * M, 0, 0 };
        CHECK(record.FindChest(55555, 1, place7) != nullptr && record.FindChest(55555, 1, last) != nullptr, "loaded again");
        g_aliveAsked = 0;
        for (int i = 0; i < HandledRecord::kChests / kRecordSweepSkip; ++i)
            record.Sweep(alive, gone, nullptr);
        CHECK(record.FindChest(55555, 1, last) == nullptr && g_aliveAsked <= 1, "cleared within 64 passes (%d lookups)", g_aliveAsked);
        CHECK(record.BodyCount() == 0 && record.ChestCount() == HandledRecord::kChests && record.ClaimBody(1, 1, true, 1, kMe) == kClaimOk,
            "gone bodies make room, chests never do");

        // Hours of play: 20,000 bodies and looted plants, 50 of them there at a time, are never
        // refused and never handled twice. 1000 placed corpses that are not loaded change nothing.
        for (const int placed : { 0, 1000 })
        {
            record.Clear();
            g_aliveNow.clear();
            for (int i = 0; i < placed; ++i)
                CHECK(record.ClaimBody(SceneId(9, 0, i), templateIndex("LootContainer_Enemy_Corpse_Scavenger_01_a"), true, 1, kMe) == kClaimOk, "fill");
            bool ok = true;
            int most = 0;
            for (std::uint32_t id = 1; id <= 20000; ++id)
            {
                g_aliveNow.push_back({ id, 2 });
                ok = ok && record.ClaimBody(id, 2, false, 1, kMe) == kClaimOk && record.ClaimBody(id, 2, true, 1, kMe) == kClaimOk;
                if (g_aliveNow.size() > 50)
                    g_aliveNow.erase(g_aliveNow.begin());
                for (int pass = 0; pass < 5; ++pass) // one new body per half second
                    record.Sweep(alive, gone, nullptr);
                for (const auto& e : g_aliveNow)
                    ok = ok && record.ClaimBody(e.first, 2, true, 1, kMe) == kClaimHandled;
                if (id > 2000)
                    most = (std::max)(most, record.BodyCount());
            }
            CHECK(ok && !record.BodiesFull() && most < placed + 100, "20,000 bodies: at most %d entries at a time, %d of them placed", most,
                placed);
        }
        record.Clear();
    }

    // ---- classifier, cache, repeat filter, radii (2.1) ----

    void TestLoose()
    {
        using namespace LootRuntime;
        CHECK(Classify(true, 1, false, 0, false) == kClassVanillaOnly, "ALO exclude=1 -> vanilla only (Pick plants)");
        CHECK(Classify(true, 0, false, 0, false) == kClassDrop, "ALO exclude=0 -> drop");
        CHECK(Classify(true, 0, true, 5.0f, true) == kClassDrop, "ALO wins over velocity");
        CHECK(Classify(false, 0, true, 2.0f, false) == kClassDrop, "moving, no pull -> drop (fresh spawn)");
        CHECK(Classify(false, 0, true, 2.0f, true) == kClassGround, "moving because pulled -> ground");
        CHECK(Classify(false, 0, true, 0.05f, false) == kClassGround, "resting -> ground");
        CHECK(Classify(false, 0, false, 0, false) == kClassGround, "plain -> ground");

        const std::uint32_t g = kRowGroundBit, d = kRowDropsBit;
        CHECK(LooseRadius(kClassDrop, d, 8, 10) == 10.0f, "drop, row 2 -> drops radius");
        CHECK(LooseRadius(kClassDrop, g | d, 12, 10) == 12.0f, "drop, rows 1+2 -> max");
        CHECK(LooseRadius(kClassDrop, g, 9, 10) == 9.0f, "drop, row 1 -> ground radius");
        CHECK(LooseRadius(kClassGround, d, 8, 10) == 0.0f, "ground item, only row 2 -> vanilla");
        CHECK(LooseRadius(kClassGround, g, 8, 10) == 8.0f, "ground item, row 1");
        CHECK(LooseRadius(kClassVanillaOnly, g | d, 8, 10) == 0.0f, "vanilla only never extended");
        CHECK(LooseRadius(kClassDrop, 0, 8, 10) == 0.0f, "nothing effective");
        CHECK(BoxSizeFor(d, 8, 8) == 9.0f && BoxSizeFor(d, 8, 2) == 7.0f && BoxSizeFor(g | d, 15, 8) == 16.0f, "box = max(7, R + 1)");

        static LooseCache cache;
        cache.Clear();
        bool inserted = false;
        LooseCache::Entry* e = cache.Touch(1234, 1000, inserted);
        CHECK(e != nullptr && inserted && e->cls == kClassUnknown, "insert");
        e->cls = kClassDrop;
        CHECK(cache.Touch(1234, 2000, inserted) == e && !inserted && e->lastSeenMs == 2000, "find");
        CHECK(LooseCache::AllowTake(*e, 3000), "first take");
        CHECK(!LooseCache::AllowTake(*e, 4499), "repeat < 1500 ms filtered");
        CHECK(LooseCache::AllowTake(*e, 4500), "repeat after 1500 ms");
        CHECK(cache.Find(1234, 4500 + kLooseExpireMs + 1) == nullptr, "expired 60 s after last seen");
        e = cache.Touch(1234, 4500 + kLooseExpireMs + 1, inserted);
        CHECK(inserted && e->taken == 0, "re-seen after expiry is new");
        // Overflow: ids hashing into one window evict the oldest.
        cache.Clear();
        std::vector<std::uint32_t> same;
        for (std::uint32_t id = 1; same.size() < 20; ++id)
            if (((id * 2654435761u) >> 22) == ((1u * 2654435761u) >> 22))
                same.push_back(id);
        for (std::size_t i = 0; i < same.size(); ++i)
            cache.Touch(same[i], static_cast<std::uint32_t>(1000 + i), inserted);
        CHECK(cache.evictions == same.size() - LooseCache::kProbes, "evictions %u", cache.evictions);
        CHECK(cache.Find(same[0], 2000) == nullptr && cache.Find(same.back(), 2000) != nullptr, "oldest evicted first");

        // Back-off for items that never reach hook N.
        cache.Clear();
        e = cache.Touch(77, 1000, inserted);
        std::uint32_t t = 1000;
        for (std::uint32_t i = 0; i < kMissedExtensions; ++i, t += 100)
        {
            CHECK(LooseCache::MayExtend(*e, t), "extension %u", i);
            LooseCache::NoteExtended(*e, t);
        }
        CHECK(!LooseCache::MayExtend(*e, t) && !LooseCache::MayExtend(*e, e->lastExtendMs + kMissedRetryMs - 1) &&
                LooseCache::MayExtend(*e, e->lastExtendMs + kMissedRetryMs),
            "after %u misses: once per second", kMissedExtensions);
        for (int i = 0; i < 300; ++i)
            LooseCache::NoteExtended(*e, t);
        CHECK(e->missed == 0xFF, "the miss counter saturates");
        e->missed = 0;
        CHECK(LooseCache::MayExtend(*e, t), "reaching hook N resets it");
        CHECK(LooseRow(kClassDrop, d) == 1 && LooseRow(kClassDrop, g) == 0 && LooseRow(kClassDrop, g | d) == 1 && LooseRow(kClassGround, g | d) == 0,
            "row of a loose item");
        CHECK(TickAge(1000, 990) == 10 && TickAge(1000, 1005) == 0 && TickAge(5, 0xFFFFFFF0u) == 21 && TickAge(0xFFFFFFF0u, 5) == 0 &&
                TickAge(5000, 7000) > 100000,
            "tick age: a slightly newer tick is age 0, also across the wrap");
    }

    // ---- loose items: results, quick retries and log lines without a game (9.13) ----

    void TestLooseOutcomes()
    {
        using namespace LootRuntime;
        // Every combination, against the table in 9.13.
        for (std::uint32_t stage : { 0u, 1u, 2u, 3u, 0x100u, 0xFFFFFFFFu })
            for (int source = kItemUnreadable; source <= kItemTemplate; ++source)
                for (std::uint32_t itemId : { 0u, 0x1234u })
                    for (std::uint16_t amount : { std::uint16_t{ 0 }, std::uint16_t{ 3 } })
                        for (int rights = -1; rights < 0x100; ++rights)
                            for (int more = 0; more < 4; ++more)
                            {
                                const bool rightsTest = (more & 1) != 0;
                                LooseTry t;
                                t.stage = stage;
                                t.source = static_cast<ItemSource>(source);
                                t.item.itemId = itemId;
                                t.item.amount = amount;
                                t.rights.known = rights >= 0;
                                t.rights.value = static_cast<std::uint8_t>(rights);
                                t.areaLoot = (more & 2) != 0;
                                LooseOutcome want = kStoppedUnknown;
                                const bool read = source == kItemLive || source == kItemTemplate;
                                if (stage == 0 && source == kItemMissing)
                                    want = kNoPickupData;
                                else if (stage == 0 && read && rightsTest && rights >= 0 && (rights & 0x0C) == 0x0C && !t.areaLoot)
                                    want = kSightBlocked;
                                else if (stage == 0 && read && rightsTest && rights >= 0 && (rights & 0x0C) == 0x08)
                                    want = kSightOrBaseRights;
                                else if (stage == 1)
                                    want = !read || (itemId != 0 && amount == 0) ? kCanTakeUnknown : itemId != 0 ? kInventoryRefused : kNoItemId;
                                else if (stage == 2)
                                    want = kHookNReached;
                                t.outcome = OutcomeOf(t, rightsTest);
                                REQUIRE(t.outcome == want, "stage %u source %d id %u amount %u rights %d more %d: %d, expected %d", stage, source,
                                    itemId, amount, rights, more, t.outcome, want);
                                REQUIRE(ConfirmedSightBlock(t) == (want == kSightBlocked && itemId != 0 && amount != 0), "quick retries");
                            }
        LooseTry none;
        CHECK(none.id == 0 && none.source == kItemUnreadable && !none.rights.known && !none.haveGuid && OutcomeOf(none, true) == kStoppedUnknown,
            "nothing known: unknown");
    }

    LootRuntime::LooseTry MakeTry(LootRuntime::LooseOutcome outcome, std::uint32_t now, float distance = 1.0f)
    {
        LootRuntime::LooseTry t;
        t.id = 77;
        t.tick = now;
        t.distance = distance;
        t.outcome = outcome;
        t.item.itemId = 5;
        t.item.amount = 1;
        return t;
    }

    // What the hooks do with one item per extended call. False = not extended.
    bool StepTry(LootRuntime::LooseCache::Entry& e, float distance, std::uint32_t now, const LootRuntime::LooseTry& result, int* quick = nullptr)
    {
        using namespace LootRuntime;
        LooseCache::Approach(e, distance, now);
        if (!(distance <= 8.0f) || !LooseCache::MayExtend(e, now))
            return false;
        const bool q = LooseCache::NoteExtended(e, now);
        if (quick != nullptr)
            *quick += q ? 1 : 0;
        if (result.outcome == kHookNReached)
            e.missed = 0;
        LooseTry t = result;
        t.tick = now;
        t.distance = distance;
        LooseCache::NoteOutcome(e, t);
        return true;
    }

    void TestQuickRetries()
    {
        using namespace LootRuntime;
        const LooseTry sight = MakeTry(kSightBlocked, 0);
        const float inf = std::numeric_limits<float>::infinity(), nan = std::nanf("");
        auto above = [&](float v) { return std::nextafter(v, inf); };
        // An item in the back-off at 7 m, after its first 5 tries.
        auto backedOff = [&](std::uint32_t& now) {
            LooseCache::Entry e{};
            e.id = 77;
            for (std::uint32_t i = 0; i < kMissedExtensions; ++i, now += 100)
                REQUIRE(StepTry(e, 7.0f, now, sight), "first tries");
            REQUIRE(!StepTry(e, 7.0f, now, sight), "back-off");
            return e;
        };
        // How many of the next 9 extended calls (900 ms) try it, at 10 Hz, at this distance.
        auto burst = [&](LooseCache::Entry& e, float distance, std::uint32_t& now, const LooseTry& result) {
            int tries = 0, quick = 0;
            for (int i = 0; i < 9; ++i, now += 100)
                tries += StepTry(e, distance, now, result, &quick) ? 1 : 0;
            CHECK(tries == quick, "only quick retries in the back-off (%d, %d)", tries, quick);
            return tries;
        };

        // The bands, exactly at their limits. At most 5 tries each, once per approach.
        for (std::uint32_t start : { 1000u, 0xFFFFFFFFu - 700u, 0xFFFFFFFFu - 1500u, 0xFFFFFFFFu })
        {
            std::uint32_t now = start;
            LooseCache::Entry e = backedOff(now);
            CHECK(!StepTry(e, above(3.5f), now, sight) && e.band == 0 && e.quick == 0, "just above 3.5 m: nothing");
            CHECK(burst(e, 3.5f, now, sight) == 5 && e.band == 1, "3.5 m: 5 quick retries");
            // now is 500 ms after the last one
            CHECK(!StepTry(e, above(2.0f), now, sight) && e.band == 1, "just above 2.0 m: nothing more");
            CHECK(burst(e, 2.0f, now, sight) == 5 && e.band == 2, "2.0 m: 5 more");
            CHECK(!StepTry(e, 0.0f, now, sight) && !StepTry(e, 3.5f, now, sight) && !StepTry(e, 2.0f, now, sight) && e.band == 2, "nothing more here");
            CHECK(!StepTry(e, 4.0f, now, sight) && e.band == 2 && !StepTry(e, 1.0f, now, sight), "4.0 m: the same approach");
            CHECK(!StepTry(e, above(4.0f), now, sight) && e.band == 0, "above 4.0 m: a new approach");
            CHECK(burst(e, 2.0f, now, sight) == 5 && e.band == 2, "straight to 2.0 m: only that band");
            CHECK(!StepTry(e, 3.0f, now, sight), "the first band doesn't follow");
        }
        // NaN enters no band and resets none.
        {
            std::uint32_t now = 1000;
            LooseCache::Entry e = backedOff(now);
            LooseCache::Approach(e, nan, now);
            CHECK(e.band == 0 && e.quick == 0, "NaN enters no band");
            LooseCache::Approach(e, 3.0f, now);
            LooseCache::Approach(e, nan, now);
            CHECK(e.band == 1 && e.quick == 5, "NaN resets no band");
            LooseCache::Approach(e, inf, now);
            CHECK(e.band == 0 && e.quick == 0, "leaving takes the quick retries away");
        }
        // Any other last result: none. So none after canTake refused it (it can send InventoryFull).
        for (int outcome = 0; outcome < kLooseOutcomes; ++outcome)
        {
            std::uint32_t now = 1000;
            LooseCache::Entry e = backedOff(now);
            LooseTry last = MakeTry(static_cast<LooseOutcome>(outcome), now);
            LooseCache::NoteOutcome(e, last);
            const int want = outcome == kSightBlocked ? 5 : 0;
            CHECK(burst(e, 3.0f, now, sight) == want, "last result %d", outcome);
            e = backedOff(now);
            now += 100;
            CHECK(StepTry(e, 3.0f, now, sight) && StepTry(e, 3.0f, now + 100, last), "two quick retries");
            now += 200;
            CHECK((e.quick != 0) == (outcome == kSightBlocked), "result %d ends them for good, quick %d", outcome, e.quick);
            e.missed = 10; // hook N resets it: without its own rule
            LooseCache::NoteOutcome(e, MakeTry(kSightBlocked, now));
            CHECK(burst(e, 3.0f, now, sight) == (outcome == kSightBlocked ? 3 : 0), "also after another sight block (result %d)", outcome);
        }
        for (bool noId : { true, false })
        {
            std::uint32_t now = 1000;
            LooseCache::Entry e = backedOff(now);
            LooseTry last = MakeTry(kSightBlocked, now);
            if (noId)
                last.item.itemId = 0;
            else
                last.item.amount = 0;
            LooseCache::NoteOutcome(e, last);
            CHECK(burst(e, 3.0f, now, sight) == 0, "%s: none", noId ? "no item id" : "amount 0");
        }
        // The last result must be at most 1500 ms old: when the band is entered, and before each retry.
        for (std::uint32_t start : { 100000u, 0xFFFFFFFFu - 600u })
            for (std::uint32_t age : { 0u, 1499u, 1500u, 1501u, 60000u, 0x80000000u })
            {
                LooseCache::Entry e{};
                e.missed = 5;
                e.sightBlocked = 1;
                e.lastSightMs = start;
                e.lastExtendMs = start + age - 100; // a try without a result (dropped)
                const std::uint32_t now = start + age;
                LooseCache::Approach(e, 3.0f, now);
                CHECK(e.band == 1 && e.quick == (age <= 1500 ? 5 : 0) && LooseCache::MayExtend(e, now) == (age <= 1500), "a result %u ms old", age);
                e.quick = 5;
                CHECK(LooseCache::MayExtend(e, now) == (age <= 1500), "a retry with a result %u ms old", age);
            }
        // The tries left from the first 5 count, so each band has at most 5 fast ones.
        for (std::uint32_t before = 1; before < 8; ++before)
        {
            LooseCache::Entry e{};
            std::uint32_t now = 1000;
            for (std::uint32_t i = 0; i < before; ++i, now += 100)
                StepTry(e, 3.6f, now, sight);
            int tries = 0;
            for (int i = 0; i < 9; ++i, now += 100)
                tries += StepTry(e, 3.5f, now, sight) ? 1 : 0;
            CHECK(tries == 5, "%u tries before the band, then %d", before, tries);
        }
        {
            LooseCache::Entry e{};
            std::uint32_t now = 1000;
            int tries = 0, quick = 0;
            for (int i = 0; i < 12; ++i, now += 100)
                tries += StepTry(e, 1.0f, now, sight, &quick) ? 1 : 0;
            CHECK(tries == 5 && quick == 0 && e.band == 2, "first seen at 1 m: the first 5 tries, no quick retries");
        }
        // A try that the 1 s back-off allows anyway uses up no quick retry.
        {
            std::uint32_t now = 1000;
            LooseCache::Entry e = backedOff(now);
            LooseCache::Approach(e, 3.0f, now);
            CHECK(e.quick == 5 && !LooseCache::NoteExtended(e, e.lastExtendMs + kMissedRetryMs) && e.quick == 5, "ordinary try");
            CHECK(LooseCache::NoteExtended(e, e.lastExtendMs + kMissedRetryMs - 1) && e.quick == 4, "quick retry");
            for (std::uint32_t wait : { 0u, 15u, 49u, 50u, 85u, 100u })
            {
                e.sightBlocked = 1;
                e.lastSightMs = e.lastExtendMs;
                CHECK(LooseCache::MayExtend(e, e.lastExtendMs + wait) == (wait >= 50), "a quick retry %u ms after the last try", wait);
            }
        }
        // Cache slots.
        {
            static struct
            {
                LooseCache cache, next;
            } two;
            LooseCache& cache = two.cache;
            two.next.evictions = 4711; // right behind the last slot, where an id would be
            bool inserted = false;
            LooseCache::Entry* e = cache.Touch(4711, 1000, inserted);
            const std::uint32_t slot = cache.SlotOf(*e);
            CHECK(cache.At(slot, 4711) == e && cache.At(slot, 4712) == nullptr && cache.At(slot + 1, 4711) == nullptr &&
                    cache.At(LooseCache::kSize, 4711) == nullptr && cache.At(0xFFFFFFFFu, 4711) == nullptr,
                "a slot and its id");
            cache.Clear();
            CHECK(cache.At(slot, 4711) == nullptr && cache.At(slot, 0) == nullptr, "an empty slot is nobody's");
            LooseCache::Entry many{};
            for (int i = 0; i < 300; ++i)
                LooseCache::AllowTake(many, i * 1500u);
            CHECK(many.taken == 0xFF, "the number of loot events saturates");
        }

        // Random walks against the rules. Without a confirmed sight block: exactly the old back-off.
        std::uint32_t seed = 12345;
        auto random = [&](std::uint32_t n) {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            return seed % n;
        };
        long long fastTries = 0, quickTries = 0;
        for (int run = 0; run < 400; ++run)
        {
            const bool noSight = run % 4 == 0;
            LooseCache::Entry e{};
            std::uint32_t now = run % 3 == 0 ? 0xFFFFFFFFu - random(60000) : 1000;
            std::uint32_t lastTry = 0, lastSight = 0, misses = 0, fast = 0, oldMissed = 0, oldLast = 0;
            bool tried = false, lastWasSight = false;
            int band = 0;
            float distance = 8.0f;
            for (int step = 0; step < 1500; ++step)
            {
                const std::uint32_t wait = random(40);
                now += wait == 0 ? 1400 + random(250) : wait == 1 ? 900 + random(200) : 100 + random(30);
                const std::uint32_t move = random(30);
                distance = move == 0 ? nan : move == 1 ? static_cast<float>(random(90)) * 0.1f : move == 2 ? 3.5f : move == 3 ? 2.0f : move == 4 ? 4.0f
                    : std::isnan(distance) ? 5.0f : (std::max)(0.0f, (std::min)(9.0f, distance + (static_cast<int>(random(13)) - 6) * 0.1f));
                // The rules, written down a second time.
                const int newBand = distance <= 2.0f ? 2 : distance <= 3.5f ? 1 : 0;
                if (distance > 4.0f)
                    band = 0;
                else if (newBand > band)
                {
                    band = newBand;
                    fast = 0;
                }
                const bool inReach = distance <= 8.0f;
                const bool oldWould = inReach && (oldMissed < 5 || now - oldLast >= 1000);
                const LooseOutcome outcome = random(noSight ? 1 : 12) != 0 ? kSightBlocked
                    : noSight ? (random(40) == 0 ? kHookNReached : kStoppedUnknown) : static_cast<LooseOutcome>(random(kLooseOutcomes));
                int quick = 0;
                const bool did = StepTry(e, distance, now, MakeTry(outcome, now), &quick);
                REQUIRE(!did || inReach, "out of reach");
                if (noSight)
                {
                    REQUIRE(did == oldWould && quick == 0, "run %d step %d: not the old back-off", run, step);
                    if (did)
                    {
                        oldMissed = outcome == kHookNReached ? 0 : oldMissed + 1;
                        oldLast = now;
                    }
                }
                const bool waited = !tried || now - lastTry >= 1000;
                REQUIRE(did || !inReach || !(waited || misses < 5), "run %d step %d: a try is missing", run, step);
                if (!did)
                    continue;
                if (!waited)
                {
                    ++fast;
                    ++fastTries;
                }
                if (quick != 0)
                {
                    ++quickTries;
                    REQUIRE(lastWasSight && now - lastSight <= 1500 && band > 0 && misses >= 5 && !waited,
                        "run %d step %d: a quick retry without a recent sight block, a band or the back-off", run, step);
                }
                REQUIRE((quick != 0) == (!waited && misses >= 5), "run %d step %d: every fast try is counted", run, step);
                REQUIRE(fast <= 5, "run %d step %d: %u fast tries in one band", run, step, fast);
                misses = outcome == kHookNReached ? 0 : misses + 1;
                if (outcome == kHookNReached)
                    fast = 0; // the first 5 tries start again, as before
                lastWasSight = outcome == kSightBlocked;
                lastSight = lastWasSight ? now : lastSight;
                lastTry = now;
                tried = true;
            }
        }
        CHECK(quickTries > 5000 && fastTries > quickTries, "the random walks reach the quick retries (%lld of %lld fast tries)", quickTries, fastTries);

        // How many more sight tests: one item that is always blocked (10 extended calls per second).
        auto count = [&](bool bands, auto distanceAt) {
            LooseCache::Entry e{};
            int tries = 0;
            for (std::uint32_t i = 0; i < 100; ++i)
            {
                LooseTry t = MakeTry(bands ? kSightBlocked : kStoppedUnknown, 0);
                tries += StepTry(e, distanceAt(i), 1000 + i * 100, t) ? 1 : 0;
            }
            return tries;
        };
        auto walk = [](std::uint32_t i) { return (std::max)(1.0f, 8.0f - 0.5f * static_cast<float>(i)); };                  // 5 m/s, then stays
        auto worst = [](std::uint32_t i) { return i % 11 == 0 ? 4.1f : i % 11 <= 5 ? 3.5f : 2.0f; }; // jumps to use up every retry
        std::printf("sight tests for one blocked item in 10 s (before -> now): one approach %d -> %d, most possible %d -> %d\n",
            count(false, walk), count(true, walk), count(false, worst), count(true, worst));
        CHECK(count(true, walk) - count(false, walk) <= 10, "at most 10 more per approach");
        CHECK(count(true, worst) < 100, "at most 10 per second");
    }

    void TestLooseLines()
    {
        using namespace LootRuntime;
        // When an item gets a line.
        LooseCache::Entry e{};
        auto note = [&](LooseOutcome outcome, float distance) { return LooseCache::NoteOutcome(e, MakeTry(outcome, 1000, distance)); };
        LooseCache::Noted n = note(kSightBlocked, 3.0f);
        CHECK(n.newItem && !n.log, "first refusal: counted");
        n = note(kSightBlocked, 3.6f);
        CHECK(!n.newItem && !n.log, "second one, but too far away");
        n = note(kSightBlocked, 3.5f);
        CHECK(!n.newItem && n.log, "in a row at 3.5 m: a line");
        n = note(kSightBlocked, 1.0f);
        CHECK(!n.newItem && !n.log, "only once");
        for (int outcome = 0; outcome < kHookNReached; ++outcome)
        {
            e = LooseCache::Entry{};
            const auto o = static_cast<LooseOutcome>(outcome), other = static_cast<LooseOutcome>((outcome + 1) % kHookNReached);
            CHECK(note(o, 1.0f).newItem && note(other, 1.0f).newItem && !note(o, 1.0f).log && note(o, 1.0f).log && !note(o, 1.0f).log,
                "refusal %d: not in a row, then in a row, then once", outcome);
            CHECK(!note(other, 1.0f).log && note(other, 1.0f).log && e.outcome == other, "another refusal gets its own line");
        }
        e = LooseCache::Entry{};
        CHECK(note(kHookNReached, 1.0f).newItem && !note(kHookNReached, 1.0f).log, "hook N: no line for an ordinary item");
        e.taken = 1;
        CHECK(!note(kHookNReached, 1.0f).log, "or after one loot event");
        e.taken = 2;
        CHECK(note(kHookNReached, 8.0f).log && !note(kHookNReached, 1.0f).log, "a second loot event: one line, at any distance");

        // The ring keeps 32 lines in order, and counts the others.
        static LooseRing ring;
        LooseTry line;
        CHECK(!ring.Pop(line), "empty");
        for (std::uint32_t round = 0; round < 3; ++round)
        {
            for (std::uint32_t i = 0; i < 40; ++i)
            {
                line = MakeTry(kSightBlocked, i);
                line.id = round * 100 + i;
                ring.Push(line);
            }
            CHECK(ring.Lost() == (round + 1) * (40 - LooseRing::kSize), "8 lost");
            for (std::uint32_t i = 0; i < LooseRing::kSize; ++i)
                CHECK(ring.Pop(line) && line.id == round * 100 + i && line.tick == i, "line %u", i);
            CHECK(!ring.Pop(line), "empty again");
        }
        // Each line once per world, item and result, and at most 200.
        static LooseLimit limit;
        for (std::uint32_t i = 0; i < 2; ++i)
        {
            line = MakeTry(kSightBlocked, i);
            line.world = 1;
            CHECK(limit.Allow(line) == (i == 0) && limit.repeated == i, "the same line");
        }
        line.world = 2;
        CHECK(limit.Allow(line), "another world");
        line.outcome = kNoItemId;
        CHECK(limit.Allow(line), "another result");
        line.reason = kReasonExcluded;
        CHECK(limit.Allow(line) && !limit.Allow(line), "another reason");
        line.laterTaken = true;
        CHECK(limit.Allow(line) && !limit.Allow(line), "taken later");
        limit.repeated = 1;
        for (std::uint32_t id = 1000; limit.count < LooseLimit::kMax; ++id)
        {
            line.id = id;
            CHECK(limit.Allow(line), "another item");
        }
        line.id = 9;
        CHECK(!limit.Allow(line) && limit.skipped == 1 && limit.count == 200, "the limit");
        line.id = 1000;
        CHECK(!limit.Allow(line) && limit.repeated == 2 && limit.skipped == 1, "a repeated line is not over the limit");

        // The texts.
        char text[700];
        line = MakeTry(kSightBlocked, 5, 1.754f);
        line.id = 4321;
        line.world = 2;
        line.stage = 0;
        line.player[0] = 1000.5f;
        line.player[2] = -300.0f;
        line.rights = Rights{ true, 0x3F };
        line.item = PickupItemData{ 0xC9B66BB7u, 1, 2, 3 };
        line.source = kItemLive;
        line.haveGuid = true;
        for (int i = 0; i < 16; ++i)
            line.guid[i] = static_cast<std::uint8_t>(i * 17);
        line.cls = kClassGround;
        line.height = 0.6f;
        line.rays = 3;
        line.reason = ReasonOf(line);
        CHECK(std::string(FormatLooseTry(line, text, sizeof(text))) ==
                "item name=- id=0xC9B66BB7 amount=3 class=ground dist=1.8 dh=0.6 reason=sight_blocked rays=3 later_taken=0 | sight_blocked "
                "entity=4321 guid=00112233445566778899aabbccddeeff world=2 player=1000.5/0.0/-300.0 | stage=0 events=0 | rights=0x3F | "
                "data=live area_loot=0",
            "'%s'", text);
        line.source = kItemTemplate;
        line.areaLoot = true;
        line.cls = kClassDrop;
        line.outcome = kHookNReached;
        line.stage = 2;
        line.events = 2;
        const std::string hookN = FormatLooseTry(line, text, sizeof(text));
        CHECK(hookN.find("item name=- id=0xC9B66BB7 amount=3 class=drop") == 0 && hookN.find("| hook_n_reached entity=") != std::string::npos &&
                hookN.find("stage=2 events=2") != std::string::npos && hookN.find("data=template area_loot=1") != std::string::npos,
            "'%s'", text);
        const char* names[kLooseOutcomes] = { "no_pickup_data", "sight_blocked", "sight_or_base_rights", "stopped_before_hook_b_unknown",
            "inventory_refused", "no_item_id", "can_take_refused_unknown", "hook_n_reached", "partial_refused" };
        const char* reasons[kLooseOutcomes] = { "item_unreadable", "sight_blocked", "unknown", "unknown", "inventory_full", "item_unreadable",
            "item_unreadable", "repeat_filter", "partial_stack" };
        for (int i = 0; i < kLooseOutcomes; ++i)
        {
            line.outcome = static_cast<LooseOutcome>(i);
            line.reason = ReasonOf(line);
            CHECK(std::string(FormatLooseTry(line, text, sizeof(text))).find(std::string(" | ") + names[i] + " entity=") != std::string::npos &&
                    std::strstr(text, (std::string(" reason=") + reasons[i] + " ").c_str()) != nullptr,
                "'%s'", text);
        }
        for (ItemSource source : { kItemUnreadable, kItemMissing })
        {
            LooseTry unknown = line;
            unknown.source = source;
            unknown.haveGuid = false;
            unknown.rights = Rights{};
            const std::string out = FormatLooseTry(unknown, text, sizeof(text));
            CHECK(out.find("guid=unreadable") != std::string::npos && out.find("rights=unknown") != std::string::npos &&
                    out.find(source == kItemMissing ? "data=missing area_loot=1" : "data=unreadable area_loot=unknown") != std::string::npos &&
                    out.find("item name=- id=- amount=- ") == 0,
                "'%s'", text);
        }
        std::memset(&line, 0xFF, sizeof(line));
        line.rights.known = line.areaLoot = line.haveGuid = true;
        line.source = kItemTemplate;
        line.distance = line.height = -99999.9f;
        line.reason = kReasonOtherPlayer;
        for (float& p : line.player)
            p = -99999.9f;
        for (int outcome = 0; outcome <= 0xFF; outcome += outcome < kLooseOutcomes ? 1 : 0xFF - kLooseOutcomes)
        {
            line.outcome = static_cast<LooseOutcome>(outcome);
            const std::string out = FormatLooseTry(line, text, sizeof(text));
            CHECK(out.size() < 480 && out.find("area_loot=1") == out.size() - 11, "outcome %d: %zu bytes", outcome, out.size());
        }
        std::uint32_t totals[kLooseTotals];
        for (int i = 0; i < kLooseTotals; ++i)
            totals[i] = 100 + i;
        CHECK(std::string(FormatLooseTotals(totals, text, sizeof(text))) ==
                "loose gates (tries/items) | before_hook_b=406: no_pickup_data=100/109 sight_blocked=101/110 sight_or_base_rights=102/111 "
                "unknown=103/112 | refused by can_take=423: inventory=104/113 partial=108/117 no_item_id=105/114 unknown=106/115 | "
                "hook_n_reached=107/116 takes=118 repeats=119 | quick_retries=120 | calls not extended: rights=121 accessor=122",
            "'%s'", text);
        for (std::uint32_t& t : totals)
            t = 0xFFFFFFFFu;
        // Logf has room for 767 characters, the end of the line included.
        const std::size_t length = std::strlen(FormatLooseTotals(totals, text, sizeof(text)));
        CHECK(length < 680 && std::strstr(text, "accessor=4294967295") != nullptr, "the longest totals: %zu bytes", length);
    }

    // ---- hook C side with fake game functions (ExtRangeA cap, NearDecision filter, wrapper) ----

    struct FakeLoose
    {
        std::uint8_t alo[4];             // [0] = exclude, 0xFF = no AreaLootOverride
        float velocity[3];
        std::uint8_t pad[0x18];
        const std::uint8_t* guid;        // +0x28 template GUID pointer (nullptr = no template)
        bool hasInventory, hasActor;
        std::uint8_t data[8];            // what Inventory and Actor point at
    };
    static_assert(offsetof(FakeLoose, guid) == LootRuntime::kEntityGuidOffset, "guid pointer at +0x28");
    FakeLoose g_fakeLoose[64];
    std::uint8_t g_fakeRecord[0x600];

    void** FakeGetComponent(void* out, void* entity, std::uint64_t accessor);
    bool FakeHas(void*, std::uint64_t) { return false; }

    void SetLooseOffsets()
    {
        LootRuntime::g_offsets.pickupItemStatic = 0x468;
        LootRuntime::g_offsets.pickupItemDynamic = 0x4D0;
        LootRuntime::g_offsets.areaLoot = 0x470;
        LootRuntime::g_offsets.areaLootOverride = 0x478;
        LootRuntime::g_offsets.currentTransform = 0x480;
        LootRuntime::g_offsets.velocity = 0x4E0;
        LootRuntime::g_offsets.actor = 0x4E8;
        LootRuntime::g_offsets.inventory = 0x510;
    }

    void** FakeGetComponent(void* out, void* entity, std::uint64_t accessor)
    {
        auto* result = static_cast<void**>(out);
        *result = nullptr;
        auto* e = static_cast<FakeLoose*>(entity);
        if (accessor == 0x478 && e->alo[0] != 0xFF)
            *result = e->alo;
        else if (accessor == 0x4E0 && (e->velocity[0] != 0 || e->velocity[1] != 0 || e->velocity[2] != 0))
            *result = e->velocity;
        else if ((accessor == 0x510 && e->hasInventory) || (accessor == 0x4E8 && e->hasActor))
            *result = e->data;
        return result;
    }

    // ---- magnet wrapper (2.0.1) with a fake trampoline ----

    struct TrampolineSeen
    {
        int calls = 0;
        std::uint8_t extActive = 0;
        float box = 0.0f;
        std::uint32_t thread = 0;
        void* record = nullptr;
        std::uintptr_t holdE = 0;
    };
    TrampolineSeen g_seen;
    std::uint32_t g_fakePlayer = 5;

    // The job's {frame*, index} pair and its frame (9.9). Several frames stand in for the server
    // world, the client's prediction and other worlds.
    struct FakeFrame
    {
        std::uint8_t bytes[0x200];
    };
    struct FakeCtx
    {
        FakeFrame* frame;
        std::uint64_t index;
    };

    void SetFrame(FakeFrame& frame, std::uint8_t role, std::uint32_t tick, std::uint64_t sim)
    {
        std::memset(&frame, 0, sizeof(frame));
        frame.bytes[0xA1] = role;
        std::memcpy(frame.bytes + 0x6C, &tick, 4);
        std::memcpy(frame.bytes + 0x30, &sim, 8);
    }

    void UseFrameLayout(bool worldTracking)
    {
        LootRuntime::g_frame.role = 0xA1;
        LootRuntime::g_frame.tick = 0x6C;
        LootRuntime::g_frame.sim = 0x30;
        LootRuntime::g_frame.worldTracking = worldTracking;
    }

    void FakeTrampoline(void* record, std::uintptr_t holdE)
    {
        ++g_seen.calls;
        g_seen.extActive = LootRuntime::g_data->extActive;
        g_seen.box = LootRuntime::g_data->boxSize;
        g_seen.thread = LootRuntime::g_data->extThread;
        g_seen.record = record;
        g_seen.holdE = holdE;
    }

    std::uint32_t* FakePlayerId(void*, void* out)
    {
        std::memcpy(out, &g_fakePlayer, 4);
        return static_cast<std::uint32_t*>(out);
    }

    bool RingHas(std::uint32_t id)
    {
        for (int i = 0; i < LootRuntime::PlayerRing::kSlots; ++i)
            if (LootRuntime::g_ring.id[i].load() == id)
                return true;
        return false;
    }

    // The game's rights function, for the wrapper and the pass.
    struct RightsModel
    {
        std::uint8_t value = 0x3F; // what a solo player or host has
        bool unknown = false;      // returns nothing
        bool fault = false;
        std::uint32_t player = 5;  // must be asked for this one
        int reads = 0;
    };
    RightsModel g_rights;
    std::uint8_t g_rightsInfos[16];

    std::uint8_t* FakeRights(std::uint8_t* out, std::uint32_t playerId, const void* infos)
    {
        REQUIRE(playerId == g_rights.player && infos == g_rightsInfos, "rights of player %u", playerId);
        ++g_rights.reads;
        if (g_rights.fault)
            *static_cast<volatile int*>(nullptr) = 1;
        *out = g_rights.value;
        return g_rights.unknown ? nullptr : out;
    }

    void SetRightsRecord(std::uint8_t* record, const void* infos)
    {
        LootRuntime::g_offsets.basicPlayerInfos = 0x3C8;
        std::memcpy(record + 0x3C8, &infos, 8);
    }

    // Is this player ours in the world of the last call?
    bool IsMe(std::uint32_t id)
    {
        LootCore::MagnetCall call;
        call.playerId = id;
        call.world = LootRuntime::g_worldGeneration.load();
        LootCore::PlayerPolicy policy;
        return LootIdentity::ClientPolicy(call, policy) != LootCore::kVanilla;
    }

    int g_passQueries = 0;
    void CountingQuery(void*, void*, std::uint64_t, const float*, std::uint32_t, std::uint8_t) { ++g_passQueries; }
    void IgnoreCleanup(void*, std::uint64_t, std::uint8_t) {}

    void TestWrapper()
    {
        using namespace LootRuntime;
        static LootPatch::StubData data;
        std::memset(&data, 0, sizeof(data));
        data.boxSize = 7.0f;
        static std::uint8_t record[0x600];
        static FakeFrame server, client, other;
        static FakeCtx ctx{ &server, 1 };
        static std::int64_t pos[3] = { 1, 2, 3 };
        SetFrame(server, kRoleServer, 1000, 0x1000);
        SetFrame(client, kRolePrediction, 1010, 0x2000);
        SetFrame(other, 2, 1000, 0x3000);
        UseFrameLayout(true);
        ctx.frame = &server;
        std::memset(record, 0, sizeof(record));
        void* ctxPtr = &ctx;
        std::memcpy(record, &ctxPtr, 8);
        std::int64_t* posPtr = pos;
        std::memcpy(record + 0x28, &posPtr, 8);
        GameFns f;
        f.playerId = &FakePlayerId;
        f.query = &CountingQuery;
        f.listCleanup = &IgnoreCleanup;
        f.rights = &FakeRights;
        SetGameFns(f);
        SetLooseOffsets();
        const std::uint32_t looseOffsets[] = { 0x470, 0x478, 0x480, 0x4E0, 0x4E8, 0x510 };
        for (std::uint32_t offset : looseOffsets)
            std::memcpy(record + offset, &offset, 4);
        g_rights = RightsModel{};
        SetRightsRecord(record, g_rightsInfos);
        SetInput(record);
        const std::uint32_t latched = g_passLatchedOff.exchange(0); // set by TestInteractPass; restored below
        g_data = &data;
        g_trampoline = &FakeTrampoline;
        g_playerPosOffset = 0x28;
        g_looseInstalled.store(1);
        g_passEnabled.store(0);
        g_uiOpen.store(0);
        g_effective.store(kRowDropsBit);
        g_dropsRadius.store(8.0f);
        g_groundRadius.store(8.0f);
        ResetHookState();
        Sleep(120);

        // First server call: world 1; nobody is identified yet, so no extension.
        const std::uintptr_t holdE = 0x1234567801ull;
        g_seen = TrampolineSeen{};
        std::uint32_t serverCalls = g_serverCalls.load(), clientCalls = g_clientCalls.load();
        LootMagnetWrapper(record, holdE);
        CHECK(g_seen.calls == 1 && g_seen.record == record && g_seen.holdE == holdE, "wrapper calls the trampoline with record and full rdx");
        CHECK(g_worldGeneration.load() == 1 && RingHas(5) && g_serverCalls.load() == serverCalls + 1 && g_clientCalls.load() == clientCalls &&
                g_seen.extActive == 0,
            "server call: world 1, player and call recorded, no rights yet");
        g_localIdentity.store(PackIdentity(1, 5));
        LootMagnetWrapper(record, holdE);
        CHECK(g_seen.extActive == 1 && g_seen.box == 9.0f && g_seen.thread == GetCurrentThreadId(), "extension active for the local player (box %g)", g_seen.box);
        CHECK(data.extActive == 0 && data.extThread == 0 && data.boxSize == 7.0f && g_passOwner == 0, "extension cleared after the call");
        LootMagnetWrapper(record, holdE);
        CHECK(g_seen.calls == 3 && g_seen.extActive == 0 && g_seen.box == 7.0f, "10 Hz: no extension 0 ms later");

        // Rights. Without EditWorld (8) the game would refuse every item, so the call isn't extended.
        // Unknown rights don't matter: the game still checks every item.
        {
            const auto call = [&](const char* what, bool extended, std::uint32_t seen) {
                Sleep(120);
                const std::uint32_t noRights = g_looseTotals[kTotalNoRights].load(), noAccessor = g_looseTotals[kTotalNoAccessor].load();
                g_rightsSeen.store(0);
                const int reads = g_rights.reads;
                LootMagnetWrapper(record, holdE);
                CHECK((g_seen.extActive == 1) == extended && g_seen.box == (extended ? 9.0f : 7.0f) && data.extActive == 0 &&
                        g_rightsSeen.load() == seen,
                    "%s: extended %d, box %g, rights seen 0x%X", what, g_seen.extActive, g_seen.box, g_rightsSeen.load());
                CHECK(g_looseTotals[kTotalNoRights].load() - noRights == (extended || seen == 0 ? 0u : 1u) &&
                        g_looseTotals[kTotalNoAccessor].load() - noAccessor == (seen == 0 ? 1u : 0u),
                    "%s: counted", what);
                const int readsNow = g_rights.reads;
                LootMagnetWrapper(record, holdE);
                CHECK(readsNow - reads <= 1 && g_rights.reads == readsNow && g_seen.extActive == 0, "%s: not asked again at once", what);
            };
            for (int value = 0; value < 256; value += value == 0 || value >= 0x10 ? 1 + value % 13 : 1)
            {
                g_rights.value = static_cast<std::uint8_t>(value);
                call("known rights", (value & 8) != 0, kRightsKnown | value);
            }
            g_rights.unknown = true;
            call("no answer", true, kRightsUnknown);
            g_rights = RightsModel{};
            SetRightsRecord(record, nullptr);
            call("no BasicPlayerInfos", true, kRightsUnknown);
            SetRightsRecord(record, g_rightsInfos);
            f.rights = nullptr;
            SetGameFns(f);
            call("function not proven", true, kRightsUnknown);
            f.rights = &FakeRights;
            SetGameFns(f);
            g_offsets.basicPlayerInfos = 0;
            call("offset unknown", true, kRightsUnknown);
            SetRightsRecord(record, g_rightsInfos);
            CHECK(!ReadRights(record, 0).known && !ReadRights(nullptr, 5).known && ReadRights(record, 5).known && ReadRights(record, 5).value == 0x3F,
                "no player or no record: unknown");
            // A fault turns the reader off for good, and nothing else.
            const std::uint32_t entryFaults = g_entryFaults.load(), looseFaults = g_looseFaults.load();
            g_rights.value = 0;
            g_rights.fault = true;
            call("fault", true, kRightsUnknown);
            g_rights.fault = false;
            const int reads = g_rights.reads;
            call("after the fault", true, kRightsUnknown);
            CHECK(g_rightsOff.load() == 1 && g_rights.reads == reads && g_entryFaults.load() == entryFaults &&
                    g_looseFaults.load() == looseFaults && g_passLatchedOff.load() == 0,
                "the fault turned off only the reader");
            g_rightsOff.store(0); // as after a restart
            g_rights = RightsModel{};
            call("restarted", true, kRightsKnown | 0x3F);

            // A missing accessor: the call isn't extended, whatever the rights are.
            for (std::uint32_t offset : looseOffsets)
            {
                const std::uint64_t accessor = offset, missing = 0;
                g_missingAccessors.store(0);
                std::memcpy(record + offset, &missing, 8);
                call("missing accessor", false, 0);
                CHECK(g_missingAccessors.load() != 0 && (g_missingAccessors.load() & (g_missingAccessors.load() - 1)) == 0, "one bit (0x%X)",
                    g_missingAccessors.load());
                std::memcpy(record + offset, &accessor, 8);
                call("accessor back", true, kRightsKnown | 0x3F);
            }
            for (std::uint32_t* offset : { &g_offsets.inventory, &g_offsets.actor, &g_offsets.areaLootOverride, &g_offsets.velocity,
                     &g_offsets.areaLoot, &g_offsets.currentTransform })
            {
                const std::uint32_t known = *offset;
                *offset = 0; // would read the job context as an accessor
                call("unknown offset", false, 0);
                *offset = known;
            }
            CHECK(g_missingAccessors.load() != 0, "kept for the log");
            g_missingAccessors.store(0);
            // For a guest, or with the rows off, nobody's rights are read.
            const int before = g_rights.reads;
            Sleep(120);
            g_localIdentity.store(PackIdentity(1, 6));
            LootMagnetWrapper(record, holdE);
            g_localIdentity.store(PackIdentity(1, 5));
            g_effective.store(0);
            LootMagnetWrapper(record, holdE);
            g_effective.store(kRowDropsBit);
            CHECK(g_rights.reads == before && g_seen.extActive == 0, "only our own rights, and only when they matter");
        }
        Sleep(120);
        g_localIdentity.store(PackIdentity(1, 6));
        LootMagnetWrapper(record, holdE);
        CHECK(g_seen.extActive == 0, "guest (not the local player): vanilla");
        Sleep(120);
        g_localIdentity.store(PackIdentity(2, 5));
        LootMagnetWrapper(record, holdE);
        CHECK(g_seen.extActive == 0, "right id, other world: no rights");
        g_localIdentity.store(PackIdentity(1, 5));

        // Client prediction: evidence apart, never the hooks, never the ring.
        ctx.frame = &client;
        g_fakePlayer = 9;
        serverCalls = g_serverCalls.load();
        clientCalls = g_clientCalls.load();
        Sleep(120);
        g_effective.store(0xF);
        g_passEnabled.store(1);
        ctx.frame = &server;
        g_fakePlayer = 5;
        g_passQueries = 0;
        LootMagnetWrapper(record, holdE);
        CHECK(g_passQueries == 3 && g_seen.extActive == 1, "control: the same call in the server world extends and runs the pass (%d queries)", g_passQueries);
        g_passQueries = 0;
        Sleep(120);
        LootMagnetWrapper(record, holdE);
        CHECK(g_passQueries == 0, "the same game tick: no second pass (%d queries)", g_passQueries);
        SetFrame(server, kRoleServer, 1001, 0x1000);
        Sleep(120);
        LootMagnetWrapper(record, holdE);
        CHECK(g_passQueries == 3 && g_worldGeneration.load() == 1, "the next game tick: a pass (%d queries)", g_passQueries);
        ctx.frame = &client;
        g_fakePlayer = 9;
        serverCalls = g_serverCalls.load();
        const std::uint32_t serverTick = g_lastServerTick.load();
        g_passQueries = 0;
        const std::uint32_t unknownBefore = g_unknownRoles.load();
        const int vanillaCalls = g_seen.calls;
        Sleep(120);
        LootMagnetWrapper(record, holdE);
        CHECK(g_seen.calls == vanillaCalls + 1 && g_unknownRoles.load() == unknownBefore, "client-world call: the game's magnet runs once, the role is known");
        CHECK(g_seen.extActive == 0 && !RingHas(9) && g_clientCalls.load() == clientCalls + 1 && g_serverCalls.load() == serverCalls &&
                g_lastServerTick.load() == serverTick && g_lastClientTick.load() != 0,
            "client-world call: counted as client only, vanilla, not in the ring");
        g_fakePlayer = 5; // even for the local id
        LootMagnetWrapper(record, holdE);
        CHECK(g_seen.extActive == 0 && g_passOwner == 0 && g_passQueries == 0, "client-world call of the local id: no loot logic, no pass");
        g_passEnabled.store(0);
        g_effective.store(kRowDropsBit);
        // Another role (never seen): vanilla, no evidence at all.
        ctx.frame = &other;
        g_fakePlayer = 9;
        const std::uint32_t unknown = g_unknownRoles.load();
        serverCalls = g_serverCalls.load();
        clientCalls = g_clientCalls.load();
        LootMagnetWrapper(record, holdE);
        CHECK(g_unknownRoles.load() == unknown + 1 && g_serverCalls.load() == serverCalls && g_clientCalls.load() == clientCalls &&
                !RingHas(9) && g_seen.extActive == 0,
            "unknown role: vanilla, no evidence");

        // With a menu or the world map open both kinds still count, but nothing is extended and
        // the pass does not run.
        g_uiOpen.store(1);
        ctx.frame = &server;
        g_fakePlayer = 5;
        Sleep(120);
        serverCalls = g_serverCalls.load();
        g_effective.store(0xF);
        g_passEnabled.store(1);
        g_passQueries = 0;
        const std::uint32_t lastTick = g_lastServerTick.load();
        LootMagnetWrapper(record, holdE);
        CHECK(g_serverCalls.load() == serverCalls + 1 && g_lastServerTick.load() != lastTick && g_seen.extActive == 0 && g_seen.box == 7.0f &&
                g_passOwner == 0 && g_passQueries == 0,
            "menu open: the server call is recorded, no extension, no pass");
        g_fakePlayer = 9;
        LootMagnetWrapper(record, holdE);
        CHECK(RingHas(9), "menu open: guests are recorded too");
        ctx.frame = &client;
        clientCalls = g_clientCalls.load();
        LootMagnetWrapper(record, holdE);
        CHECK(g_clientCalls.load() == clientCalls + 1, "menu open: the client call is counted");
        g_passEnabled.store(0);
        g_effective.store(kRowDropsBit);
        g_uiOpen.store(0);
        ctx.frame = &server;
        g_fakePlayer = 5;

        g_passOwner = 12345;
        Sleep(120);
        LootMagnetWrapper(record, holdE);
        CHECK(g_seen.extActive == 0 && g_passOwner == 12345, "owner held by another thread: vanilla");
        g_passOwner = 0;
        g_effective.store(kRowCorpsesBit);
        Sleep(120);
        LootMagnetWrapper(record, holdE);
        CHECK(g_seen.extActive == 0, "rows 1/2 off: no extension");
        g_effective.store(kRowDropsBit);

        // New worlds (9.9): the first call takes every right away and starts with an empty ring and
        // empty tables, before the worker runs.
        auto seed = [&] {
            bool inserted = false;
            ResetPassState();
            LootInteract::FindPlayer(5, PackIdentity(g_worldGeneration.load(), 5), GetTickCount());
            Me().loose.Touch(4711, GetTickCount(), inserted);
            Me().tracked.Touch(815, LootInteract::kKindChest, 0, GetTickCount());
            LootInteract::g_handled.ClaimBody(816, 0, true, 1, kMe);
            LootInteract::g_handled.ClaimChest(815, 0, pos, false);
        };
        auto tablesEmpty = [&] {
            return Me().loose.LiveCount(GetTickCount()) == 0 && Me().tracked.LiveCount(GetTickCount()) == 0 &&
                LootInteract::g_handled.BodyCount() == 0 && LootInteract::g_handled.ChestCount() == 0;
        };
        auto tablesFull = [&] {
            return Me().loose.LiveCount(GetTickCount()) == 1 && Me().tracked.LiveCount(GetTickCount()) == 1 &&
                LootInteract::g_handled.BodyCount() == 1 && LootInteract::g_handled.ChestCount() == 1;
        };
        SetFrame(server, kRoleServer, 2000, 0x1000);
        LootMagnetWrapper(record, holdE);
        seed();
        g_localIdentity.store(PackIdentity(1, 5));
        LootMagnetWrapper(record, holdE); // same tick (pause): same world
        SetFrame(server, kRoleServer, 2001, 0x1000);
        LootMagnetWrapper(record, holdE);
        CHECK(g_worldGeneration.load() == 1 && g_localIdentity.load() == PackIdentity(1, 5) && tablesFull(),
            "equal and higher ticks: the same world, the records stay");
        Sleep(120);
        SetFrame(server, kRoleServer, 900, 0x1000); // the address reused by a new world
        g_passOwner = 12345;                        // tables busy: vanilla, the tables wait
        LootMagnetWrapper(record, holdE);
        CHECK(g_worldGeneration.load() == 2 && !IsMe(5) && RingHas(5) && !RingHas(9) && !tablesEmpty() && g_seen.extActive == 0,
            "lower tick: world 2, no identity, old players gone");
        g_passOwner = 0;
        g_localIdentity.store(PackIdentity(1, 5)); // a late worker store for the old world
        LootMagnetWrapper(record, holdE);
        CHECK(g_seen.extActive == 0 && tablesEmpty(), "a stale (world, id) pair has no rights; the tables are reset first");
        g_localIdentity.store(PackIdentity(2, 5));
        Sleep(120);
        LootMagnetWrapper(record, holdE);
        CHECK(g_seen.extActive == 1 && g_rightsSeen.load() == (kRightsKnown | 0x3F), "identified in the new world: rights again");
        seed();
        SetFrame(server, kRoleServer, 5000, 0x9000); // another simulation, higher tick
        LootMagnetWrapper(record, holdE);
        CHECK(g_worldGeneration.load() == 3 && !IsMe(5) && tablesEmpty() && g_worldConflictTick.load() == 0, "other simulation: world 3");
        CHECK(g_rightsSeen.load() == 0, "the rights of the old world are not logged for the new one");
        SetFrame(server, kRoleServer, 5001, 0x1000);
        LootMagnetWrapper(record, holdE);
        CHECK(g_worldGeneration.load() == 4 && g_worldConflictTick.load() != 0 && WorldConflict(g_worldConflictTick.load(), GetTickCount()),
            "a third change within 10 s: conflict");

        // Cost of the wrapper around the (empty) magnet, per call: 60 calls per second and world.
        {
            ResetHookState();
            g_effective.store(0);
            struct Timing { const char* name; FakeFrame* frame; std::uint32_t ui; };
            const Timing timings[] = { { "server", &server, 0 }, { "server, menu open", &server, 1 }, { "client", &client, 0 } };
            for (const Timing& t : timings)
            {
                ctx.frame = t.frame;
                g_uiOpen.store(t.ui);
                constexpr int kCalls = 200000;
                const std::uint64_t start = QpcNow();
                for (int i = 0; i < kCalls; ++i)
                    LootMagnetWrapper(record, 0);
                LARGE_INTEGER frequency{};
                QueryPerformanceFrequency(&frequency);
                std::printf("wrapper cost: %s %.0f ns per call\n", t.name,
                    static_cast<double>(QpcNow() - start) * 1e9 / static_cast<double>(frequency.QuadPart) / kCalls);
            }
            g_uiOpen.store(0);
            g_effective.store(kRowDropsBit);
            ctx.frame = &server;
        }

        // Without the frame offsets there is one world and no reset.
        ResetHookState();
        UseFrameLayout(false);
        LootMagnetWrapper(record, holdE);
        SetFrame(server, kRoleServer, 1, 0x7777);
        LootMagnetWrapper(record, holdE);
        CHECK(g_worldGeneration.load() == 1, "no world tracking: one world for the process");
        UseFrameLayout(true);

        // A faulting frame: vanilla, no evidence, counted as an entry fault (all rows off).
        ResetHookState();
        ctx.frame = reinterpret_cast<FakeFrame*>(0x10);
        const std::uint32_t faults = g_entryFaults.load();
        serverCalls = g_serverCalls.load();
        const int calls = g_seen.calls;
        LootMagnetWrapper(record, holdE);
        CHECK(g_entryFaults.load() == faults + 1 && g_serverCalls.load() == serverCalls && g_seen.calls == calls + 1 && g_worldGeneration.load() == 0,
            "unreadable frame: vanilla, counted as a fault");
        g_entryFaults.store(faults);
        g_passLatchedOff.store(latched);
        g_effective.store(0);
        g_localIdentity.store(0);
        g_data = nullptr;
        g_trampoline = nullptr;
    }

    // What a test does inside the vanilla magnet of an extended call.
    std::function<void()> g_inCall;
    void InCallTrampoline(void*, std::uintptr_t)
    {
        CHECK(LootRuntime::g_data->extActive == 1, "an extended call");
        g_inCall();
    }

    void TestHookC(const LootPlan::Plan& plan)
    {
        using namespace LootRuntime;
        static LootPatch::StubData data;
        std::memset(&data, 0, sizeof(data));
        g_data = &data;
        g_offsets = plan.offsets;
        SetLooseOffsets(); // the same as the plan's, see TestPlan
        for (std::uint32_t off = 0; off + 8 <= sizeof(g_fakeRecord); off += 8)
            std::memcpy(g_fakeRecord + off, &off, 4);
        static FakeFrame frame;
        static FakeCtx ctx{ &frame, 1 };
        static std::int64_t pos[3] = {};
        SetFrame(frame, kRoleServer, 1000, 0x1000);
        UseFrameLayout(true);
        void* ctxPtr = &ctx;
        std::int64_t* posPtr = pos;
        std::memcpy(g_fakeRecord, &ctxPtr, 8);
        std::memcpy(g_fakeRecord + 0x28, &posPtr, 8);
        SetInput(g_fakeRecord);
        GameFns fns;
        fns.playerId = &FakePlayerId;
        fns.getComponent = &FakeGetComponent;
        fns.hasComponent = &FakeHas;
        SetGameFns(fns);
        g_effective.store(kRowDropsBit);
        g_dropsRadius.store(8.0f);
        g_groundRadius.store(8.0f);
        ResetHookState();
        g_playerPosOffset = 0x28;
        g_looseInstalled.store(1);
        g_passEnabled.store(0);
        g_uiOpen.store(0);
        g_fakePlayer = 5;
        g_trampoline = [](void*, std::uintptr_t) {};
        LootMagnetWrapper(g_fakeRecord, 0); // world 1
        g_trampoline = &InCallTrampoline;
        g_localIdentity.store(kMe);
        const auto inCall = [&](std::function<void()> what) {
            g_inCall = std::move(what);
            Me().lastExtTick = GetTickCount() - 1000; // no wait for the 10 Hz
            LootMagnetWrapper(g_fakeRecord, 0);
        };
        for (int i = 0; i < 64; ++i)
        {
            std::memset(&g_fakeLoose[i], 0, sizeof(g_fakeLoose[i]));
            g_fakeLoose[i].alo[0] = 0xFF; // marker: no ALO
        }
        // Entity 0..29: mined drops (ALO exclude 0); 30: Pick plant (exclude 1); 31: resting ground item.
        for (int i = 0; i < 30; ++i)
            g_fakeLoose[i].alo[0] = 0;
        g_fakeLoose[30].alo[0] = 1;

        // Other thread: no extension at all.
        data.extThread = GetCurrentThreadId() + 1;
        CHECK(LootExtRangeA(g_fakeRecord, &g_fakeLoose[0], 1000, 1.0f) == 0.0f, "ExtRangeA: other thread -> 0");
        CHECK(LootNearDecision(1000) == 2, "NearDecision: other thread -> vanilla");

        data.extThread = 0;
        inCall([] {
            CHECK(LootExtRangeA(g_fakeRecord, &g_fakeLoose[30], 2030, 1.0f) == 0.0f, "Pick plant never extended");
            CHECK(LootExtRangeA(g_fakeRecord, &g_fakeLoose[31], 2031, 1.0f) == 0.0f, "ground item with only row 2 -> 0");
        });

        // Put down by a player or alive: never extended, whatever the rows say and however it moves.
        // 40-43: moving, 44-47: resting, 48-51: with AreaLootOverride{0} (looks like a mined drop).
        g_effective.store(kRowGroundBit | kRowDropsBit);
        const std::uint32_t vanillaBefore = g_counters.clsVanillaOnly.load();
        static const std::uint8_t otherGuid[16] = { 0x54, 0x00, 0x0B, 0x27 };
        for (int i = 0; i < 12; ++i)
        {
            FakeLoose& e = g_fakeLoose[40 + i];
            const int what = i % 4;      // 0 own Inventory (torch, stack), 1 living (fish), 2 bait, 3 a plain drop
            e.velocity[0] = i < 4 ? 5.0f : 0.0f;
            e.alo[0] = i >= 8 ? 0 : 0xFF;
            e.guid = what == 2 ? LootTables::kThrownBaits[i % LootTables::kThrownBaitCount] : i == 7 ? nullptr : otherGuid;
            e.hasInventory = what == 0;
            e.hasActor = what == 1;
            float range = -1.0f;
            inCall([&] { range = LootExtRangeA(g_fakeRecord, &e, 4000u + i, 1.0f); });
            CHECK(range == (what == 3 ? 8.0f : 0.0f), "entity %d (%s): range %g", 40 + i,
                what == 0 ? "own Inventory" : what == 1 ? "living" : what == 2 ? "bait" : "plain", range);
        }
        CHECK(g_counters.clsVanillaOnly.load() - vanillaBefore == 9, "nine left to the game");
        for (const auto& bait : LootTables::kThrownBaits)
        {
            g_fakeLoose[52].guid = bait;
            g_fakeLoose[52].velocity[0] = 5.0f;
            Me().loose.Clear();
            inCall([] { CHECK(LootExtRangeA(g_fakeRecord, &g_fakeLoose[52], 4100, 1.0f) == 0.0f, "every bait template"); });
        }
        // A type that this world doesn't know: an item could have it, so nothing is extended. (Here it
        // goes missing during the call; before it, the call isn't extended, see TestWrapper.) The
        // record slots hold their own offset as accessor, so one test entity shows every case.
        for (std::uint32_t offset : { 0x470u, 0x478u, 0x480u, 0x4E0u, 0x4E8u, 0x510u })
        {
            const std::uint64_t accessor = offset, missing = 0;
            g_missingAccessors.store(0);
            Me().loose.Clear();
            inCall([&] {
                std::memcpy(g_fakeRecord + offset, &missing, 8);
                for (std::uint32_t i = 0; i < 12; ++i)
                    CHECK(LootExtRangeA(g_fakeRecord, &g_fakeLoose[40 + i], 4200 + i, 1.0f) == 0.0f, "no accessor at +0x%X: item %u isn't extended",
                        offset, i);
            });
            const std::uint32_t bit = offset == 0x470 ? kAccAreaLoot : offset == 0x478 ? kAccAreaLootOverride
                : offset == 0x480 ? kAccTransform : offset == 0x4E0 ? kAccVelocity : offset == 0x4E8 ? kAccActor : kAccInventory;
            CHECK(g_missingAccessors.load() == bit, "kept for the log (0x%X)", g_missingAccessors.load());
            std::memcpy(g_fakeRecord + offset, &accessor, 8);
            Me().loose.Clear();
            inCall([] { CHECK(LootExtRangeA(g_fakeRecord, &g_fakeLoose[43], 4300, 1.0f) == 8.0f, "with the accessor, the plain drop is extended"); });
        }
        g_missingAccessors.store(0);
        g_effective.store(kRowDropsBit);

        // Only items within the extended radius count: the others take no candidate slot (the cap
        // below still lets 24 through in the same call), no back-off and are not `found`.
        Me().loose.Clear();
        const std::uint32_t found = g_rowTotals[1].found.load(), capped = g_counters.capped.load();
        inCall([&] {
            for (int pass = 0; pass < 10; ++pass)
                for (int i = 0; i < 30; ++i)
                    CHECK(LootExtRangeA(g_fakeRecord, &g_fakeLoose[i], 3000u + i, i == 0 ? std::nanf("") : 8.01f) == 0.0f, "8.01 m (or NaN) with 8 m");
            CHECK(g_rowTotals[1].found.load() == found && g_counters.capped.load() == capped && data.scratchId == 0 && data.scratchRange == 0.0f,
                "out of reach: not found, not capped, no scratch entry");
            const LooseCache::Entry* e = Me().loose.Find(3005, GetTickCount());
            CHECK(e != nullptr && e->missed == 0 && e->extended == 0 && e->cls == kClassDrop, "out of reach: classified, no back-off");

            // The 24-candidate cap (per magnet call).
            int extended = 0;
            for (int i = 0; i < 30; ++i)
                extended += LootExtRangeA(g_fakeRecord, &g_fakeLoose[i], 1000 + i, 8.0f) > 0.0f ? 1 : 0;
            CHECK(extended == static_cast<int>(kCandidateCap), "at most 24 extended candidates per call (%d)", extended);
            CHECK(data.scratchId == 0 && data.scratchRange == 0.0f, "the items after the 24th don't keep the slot of the last one");
            CHECK(g_rowTotals[1].found.load() - found == kCandidateCap, "in reach: found");
        });
        g_dropsRadius.store(2.0f);
        inCall([&] {
            CHECK(LootExtRangeA(g_fakeRecord, &g_fakeLoose[1], 3001, 2.5f) == 0.0f && data.scratchId == 0,
                "a radius below the vanilla range: beyond it only the game decides");
        });
        g_dropsRadius.store(8.0f);

        inCall([&] {
            CHECK(LootExtRangeA(g_fakeRecord, &g_fakeLoose[5], 5005, 8.0f) == 8.0f && data.scratchId == 5005, "in the slot");
            CHECK(LootNearDecision(5005) == 1, "first take");
            CHECK(LootNearDecision(5005) == 0, "repeat within 1500 ms skipped");
            CHECK(LootNearDecision(5006) == 2, "id != scratch -> vanilla");
        });
        g_localIdentity.store(0);
        g_trampoline = nullptr;
        g_data = nullptr;
        g_effective.store(0);
    }

    // ---- the collect gate (9.9): 60 Hz calls, 10 Hz extension, one item ----

    // The magnet as far as hooks A, B and N and its own gate see it (0x2F4F1B..0x2F52EC and
    // 0x2C2540). gateArgument is what the caller computes before the call.
    struct GateModel
    {
        float distance = 6.0f;
        bool option = false;       // AutoCollectLooseLoot
        bool bit80 = false;        // PlayerState bit, as the previous call left it
        bool gateArgument = false;
        bool asBuilt = false;      // hook B of 8c64405 returned to the gate
        int taken = 0;
        int extendedCalls = 0;
        int takenAtExtendedCall = 0;
    };
    GateModel g_gate;

    void GateTrampoline(void* record, std::uintptr_t)
    {
        constexpr std::uint32_t kItem = 9001;
        LootPatch::StubData* data = LootRuntime::g_data;
        const bool ext = data->extActive != 0;
        g_gate.extendedCalls += ext ? 1 : 0;
        g_gate.gateArgument = g_gate.bit80 && g_gate.option;
        bool seen = false;
        // Hook A: in range (3.5 m or the extended range), in sight: sets the bit.
        const float range = ext ? LootExtRangeA(record, &g_fakeLoose[0], kItem, g_gate.distance) : 0.0f;
        if (g_gate.distance <= (std::max)(3.5f, range))
        {
            seen = true;
            const bool matched = ext && data->extThread == GetCurrentThreadId() && data->scratchId == kItem && data->scratchRange > 0.0f;
            const float scratch = data->scratchRange;
            const float limit = matched ? (std::max)(1.75f, scratch) : (g_gate.option ? 1.75f : 3.5f);
            const bool pastGate = matched && !g_gate.asBuilt;
            if (g_gate.distance <= limit && (pastGate || g_gate.gateArgument) && matched && LootNearDecision(kItem) == 1)
            {
                ++g_gate.taken;
                g_gate.takenAtExtendedCall = g_gate.extendedCalls;
            }
        }
        g_gate.bit80 = seen;
    }

    void TestCollectGate()
    {
        using namespace LootRuntime;
        const FakeTicks clock;
        static LootPatch::StubData data;
        std::memset(&data, 0, sizeof(data));
        data.boxSize = 7.0f;
        static std::uint8_t record[0x600];
        for (std::uint32_t off = 0; off + 8 <= sizeof(record); off += 8)
            std::memcpy(record + off, &off, 4);
        static FakeFrame server;
        static FakeCtx ctx{ &server, 1 };
        static std::int64_t pos[3] = {};
        UseFrameLayout(true);
        void* ctxPtr = &ctx;
        std::memcpy(record, &ctxPtr, 8);
        std::int64_t* posPtr = pos;
        std::memcpy(record + 0x28, &posPtr, 8);
        std::memset(&g_fakeLoose[0], 0, sizeof(g_fakeLoose[0])); // AreaLootOverride, exclude 0: a drop
        GameFns f;
        f.playerId = &FakePlayerId;
        f.getComponent = &FakeGetComponent;
        f.hasComponent = &FakeHas;
        SetGameFns(f); // no rights function: unknown rights don't stop the loose items
        SetLooseOffsets();
        SetInput(record);
        g_data = &data;
        g_trampoline = &GateTrampoline;
        g_looseInstalled.store(1);
        g_passEnabled.store(0);
        g_uiOpen.store(0);
        g_effective.store(kRowDropsBit);
        g_dropsRadius.store(8.0f);
        g_fakePlayer = 5;
        std::uint32_t tick = 1;
        auto callFor = [&](std::uint32_t ms) {
            const std::uint32_t until = GetTickCount() + ms;
            while (static_cast<std::int32_t>(GetTickCount() - until) < 0)
            {
                SetFrame(server, kRoleServer, ++tick, 0x1000);
                LootMagnetWrapper(record, 0);
                FakeTicks::now += 10; // at least 60 calls per second
            }
        };
        auto play = [&](float distance, bool option, bool asBuilt) {
            ResetHookState();
            g_gate = GateModel{};
            g_gate.distance = distance;
            g_gate.option = option;
            g_gate.asBuilt = asBuilt;
            SetFrame(server, kRoleServer, ++tick, 0x1000);
            LootMagnetWrapper(record, 0);
            g_localIdentity.store(PackIdentity(g_worldGeneration.load(), 5));
            callFor(700);
            return g_gate.taken;
        };
        CHECK(play(6.0f, false, false) == 1 && g_gate.extendedCalls >= 3, "6 m, option off, no key: taken (extended calls %d)", g_gate.extendedCalls);
        CHECK(play(6.0f, true, false) == 1, "6 m, option on: taken");
        CHECK(play(1.0f, false, false) == 1, "1 m, option off: taken");
        CHECK(play(9.0f, false, false) == 0, "9 m: beyond the radius, not taken");
        CHECK(play(6.0f, false, true) == 0 && play(6.0f, true, true) == 0, "with the old return to the gate nothing at 6 m was ever taken");

        // An item that waits in the corner of the box (8.5 m) for longer than the back-off needs,
        // then comes into reach: taken by the very next extended call, and found only then.
        {
            const std::uint32_t found = g_rowTotals[1].found.load(), sent = g_rowTotals[1].sent.load();
            CHECK(play(8.5f, false, false) == 0, "8.5 m: not taken");
            callFor(500);
            const int calls = g_gate.extendedCalls;
            CHECK(calls >= 2 * static_cast<int>(kMissedExtensions) - 2, "more extended calls than the back-off allows misses (%d)", calls);
            CHECK(g_rowTotals[1].found.load() == found && g_rowTotals[1].sent.load() == sent, "never in reach: found and sent stay");
            g_gate.distance = 7.0f;
            callFor(400);
            CHECK(g_gate.taken == 1 && g_gate.takenAtExtendedCall == calls + 1, "in reach: taken by the next extended call (%d after %d)",
                g_gate.takenAtExtendedCall, calls);
            CHECK(g_rowTotals[1].found.load() == found + 1 && g_rowTotals[1].sent.load() == sent + 1, "found and sent once");
        }

        // Put down or alive (2.1): not taken at 6 m or 1 m, with the option off or on, in any row.
        g_effective.store(kRowGroundBit | kRowDropsBit);
        for (int what = 0; what < 3; ++what)
        {
            std::memset(&g_fakeLoose[0], 0, sizeof(g_fakeLoose[0]));
            g_fakeLoose[0].alo[0] = 0xFF;
            g_fakeLoose[0].velocity[1] = 4.0f; // just thrown
            g_fakeLoose[0].hasInventory = what == 0;
            g_fakeLoose[0].hasActor = what == 1;
            g_fakeLoose[0].guid = what == 2 ? LootTables::kThrownBaits[3] : nullptr;
            CHECK(play(6.0f, false, false) == 0 && play(6.0f, true, false) == 0 && play(1.0f, false, false) == 0,
                "%s: left to the game", what == 0 ? "own Inventory" : what == 1 ? "living" : "bait");
        }
        g_fakeLoose[0].guid = nullptr;
        CHECK(play(6.0f, false, false) == 1, "the same item without these marks is taken");
        g_effective.store(0);
        g_localIdentity.store(0);
        g_data = nullptr;
        g_trampoline = nullptr;
    }

    // ---- interact pass with a fake world (2.2.2-2.4, 9.10) ----

    // An entity with the game's own loot rules (9.10), as far as the pass can trigger them.
    struct FakeEntity
    {
        std::uint8_t pad[0x28];
        const std::uint8_t* guid;        // +0x28 template GUID pointer
        std::uint32_t id;
        std::int64_t transform[3];
        bool noTransform;                // its place can't be read
        bool inInventory, inDol, inDead, inSetup; // which queries return it
        bool hasOffer;
        std::uint8_t offer[0x40];
        bool hasLock;                    // the component bit; lockNoData: without data
        bool lockNoData;
        std::uint8_t lock[0xB0];
        bool hasDyn;
        std::uint8_t dyn[8];
        // Components.
        bool hasInventory, hasPickup, hasLivePickup, hasSetup, hasActor, dead, hasRollLock;
        std::uint8_t setup[0x54];
        LootInteract::Slot slots[8];
        // The game's side.
        bool random;          // RandomLootContainer: an accept rolls (once, when there is no lock)
        bool rollFails;
        bool destroyOnLoot;   // active DestroyOnLoot
        bool givesPickup;     // a second handler of the loot event gives its pickup item (70000 + id) and removes it
        int setupTicks;       // > 0: gets its Inventory and default items after this many ticks
        int removeTicks;      // from the start of the removal to the end
        int removeIn;         // 0 = not being removed
        std::uint32_t defaults; // count of its default item (id 100 + entity id); random item: id 50000 + entity id, count 1
        int defaultFills, rolls;
    };
    static_assert(offsetof(FakeEntity, guid) == 0x28, "guid pointer at +0x28");

    // Never queried: a chest found only through it has no Inventory (2.4).
    constexpr std::uint32_t kHashInventorySetup = LootPlan::Fnv1a32("keen::ecs::InventorySetup");
    static_assert(kHashInventorySetup == 0xC24DF82A, "InventorySetup hash");

    struct LootSeen
    {
        std::uint32_t target, acceptedId;
        std::uint32_t tick;
        std::uint32_t now;
    };

    struct FakeWorld
    {
        std::vector<FakeEntity*> entities;
        int queries = 0, cleanups = 0, cleanupMismatch = 0;
        std::vector<void*> openLists;
        std::vector<std::uint8_t*> acceptEvents, lootEvents; // not yet processed by the game
        std::vector<std::uint32_t> acceptedNow;              // accepted: rolled in the next tick
        std::vector<std::vector<std::uint8_t>> storage;
        std::uint32_t lastHash = 0, lastSize = 0, lastHandle = 0;
        int knowledgeCalls = 0;
        std::uint64_t lastKnowledgeAccessor = 0;
        std::uint32_t faultOnHash = 0;   // the query with this hash faults
        std::uint64_t otherLocks = 0;    // more entities with a RandomLootLock in the box
        bool failAccept = false, failLoot = false;
        bool hasFault = false;           // hasComponent faults
        bool ignoreAccepts = false;      // the game declines every accept
        bool lookupAll = false;          // lookup finds every id (template 0 for unknown ones)
        bool knowledgeSpills = false;    // the game writes past its list, into +0x78
        std::vector<std::uint32_t> queried;
        // What the mod sent so far, and what the player got.
        int accepts = 0, loots = 0, bypasses = 0, acceptsOf[8000] = {}, lootsOf[8000] = {};
        std::vector<LootSeen> seen, seenAccepts;
        std::map<std::uint32_t, std::uint32_t> bag; // item id -> count
        std::uint32_t bagRoom = 0xFFFFFFFF;         // how many single items still fit
        std::uint32_t now = 0, lastPass = 0, tick = 1000;
        int passes = 0; // with the area queries
        int ticks = 0;
        std::vector<std::uint32_t> acceptTimes;
        int transformReads = 0;
    };
    FakeWorld g_world;

    FakeEntity* EntityById(std::uint32_t id)
    {
        for (FakeEntity* e : g_world.entities)
            if (e->id == id)
                return e;
        return nullptr;
    }

    void FakeQuery(void* world, void* list, std::uint64_t grid, const float* aabb, std::uint32_t hash, std::uint8_t flag)
    {
        (void)world;
        REQUIRE(grid == 0x408 && flag == 0 && aabb[0] < aabb[4], "query grid accessor / box / flag");
        ++g_world.queries;
        g_world.openLists.push_back(list);
        g_world.queried.push_back(hash);
        if (g_world.faultOnHash == hash)
            *static_cast<volatile int*>(nullptr) = 1;
        auto* l = static_cast<std::uint8_t*>(list);
        std::uint8_t* data = nullptr;
        std::uint64_t count = 0, cap = 0;
        std::memcpy(&data, l, 8);
        std::memcpy(&count, l + 8, 8);
        std::memcpy(&cap, l + 0x10, 8);
        REQUIRE(data == l + 0x28 && count == 0 && cap == 0x20, "list constructed like the magnet's");
        // The list grows beyond its inline storage. Each open list has its own (the RandomLootLock
        // query runs while the results of another one are read).
        static std::uint8_t grown[4][16 * 2100];
        REQUIRE(g_world.openLists.size() <= 4, "open lists");
        data = grown[(g_world.openLists.size() - 1) % 4];
        std::memset(data, 0, sizeof(grown[0]));
        const auto add = [&](std::uint32_t id) {
            if (count < 2100)
                std::memcpy(data + 16 * count++, &id, 4);
        };
        for (std::uint64_t i = 0; i < g_world.otherLocks && hash == LootPlan::kHashRandomLootLock; ++i)
            add(0x70000000u + static_cast<std::uint32_t>(i));
        for (FakeEntity* e : g_world.entities)
        {
            bool match = (hash == LootPlan::kHashInventory && e->inInventory) || (hash == LootPlan::kHashDestroyOnLoot && e->inDol) ||
                (hash == LootPlan::kHashDisableColliderModeChanges && e->inDead) || (hash == kHashInventorySetup && e->inSetup) ||
                (hash == LootPlan::kHashRandomLootLock && e->hasRollLock);
            for (int k = 0; k < 3; ++k)
            {
                const float p = static_cast<float>(static_cast<double>(e->transform[k]) / 4294967296.0);
                match = match && p >= aabb[k] && p <= aabb[4 + k];
            }
            if (match)
                add(e->id);
        }
        std::memcpy(l, &data, 8);
        std::memcpy(l + 8, &count, 8);
    }

    void FakeCleanup(void* list, std::uint64_t capacity, std::uint8_t flag)
    {
        ++g_world.cleanups;
        if (g_world.openLists.empty() || list != g_world.openLists.back() || capacity != 0 || flag != 0)
            ++g_world.cleanupMismatch;
        else
            g_world.openLists.pop_back();
    }

    void* FakeLookup(void*, std::uint32_t id)
    {
        static FakeEntity any{};
        any.guid = LootTables::kTemplates[0].guid;
        FakeEntity* e = EntityById(id);
        return e != nullptr || !g_world.lookupAll ? e : &any;
    }

    // Accessors: the record offset, plus this for static components. They have other data, so the
    // game's functions must never get the wrong kind. A null accessor reads as "not there".
    constexpr std::uint64_t kStaticAccessor = 0x10000;

    void** FakeEntityGet(void* out, void* entity, std::uint64_t accessor)
    {
        auto* result = static_cast<void**>(out);
        *result = nullptr;
        auto* e = static_cast<FakeEntity*>(entity);
        if (accessor == 0x480)
        {
            ++g_world.transformReads;
            *result = e->noTransform ? nullptr : e->transform;
        }
        else if (accessor == 0x4A0 && e->hasOffer)
            *result = e->offer;
        else if (accessor == 0x498 && e->hasDyn)
            *result = e->dyn;
        else if (accessor == 0x510 && e->hasInventory)
            *result = e->slots;
        else if (accessor == 0x520 && e->hasSetup)
            *result = e->setup;
        else if (accessor == 0x4E8 && e->hasActor)
            *result = e;
        else
            REQUIRE(accessor == 0x4A0 || accessor == 0x498 || accessor == 0x510 || accessor == 0x520 || accessor == 0x4E8 || accessor == 0,
                "unexpected component accessor 0x%llX", accessor);
        return result;
    }

    // Tests the entity's component bit. The real one reads through the accessor without a check.
    bool FakeEntityHas(void* entity, std::uint64_t accessor)
    {
        const auto* e = static_cast<const FakeEntity*>(entity);
        REQUIRE(accessor == kStaticAccessor + 0x458 || accessor == kStaticAccessor + 0x468 || accessor == 0x4D0,
            "hasComponent with accessor 0x%llX", accessor);
        if (g_world.hasFault)
            *static_cast<volatile int*>(nullptr) = 1;
        return accessor == 0x4D0 ? e->hasLivePickup : accessor == kStaticAccessor + 0x468 ? e->hasPickup : e->hasLock;
    }

    bool FakeActorState(const void* actor, std::uint8_t state)
    {
        REQUIRE(state == 7, "asks for Dead (%u)", state);
        return static_cast<const FakeEntity*>(actor)->dead;
    }

    void* FakeStatic(void* entity, std::uint64_t accessor)
    {
        auto* e = static_cast<FakeEntity*>(entity);
        REQUIRE(accessor == kStaticAccessor + 0x458 || accessor == 0, "staticComponent with accessor 0x%llX", accessor);
        return accessor != 0 && e->hasLock && !e->lockNoData ? e->lock : nullptr;
    }

    std::uint64_t g_fakeTime = 0x1122334455667788ull;
    std::uint64_t* FakeTime(void*, void*) { return &g_fakeTime; }

    void* FakeAcceptAlloc(std::uint64_t queue)
    {
        REQUIRE(queue == 0x550, "accept queue accessor 0x%llX", queue);
        if (g_world.failAccept)
            return nullptr;
        g_world.storage.emplace_back(std::size_t{ 0x18 }, static_cast<std::uint8_t>(0xCD));
        g_world.acceptTimes.push_back(g_world.now);
        g_world.acceptEvents.push_back(g_world.storage.back().data());
        return g_world.storage.back().data();
    }

    std::uint16_t FakeHandle(std::uint64_t queue)
    {
        REQUIRE(queue == 0x568, "loot queue accessor");
        return 7;
    }

    void* FakeStorage(std::uint64_t queue)
    {
        REQUIRE(queue == 0x568, "loot queue accessor");
        return &g_world;
    }

    void* FakeEventAlloc(void* storage, std::uint32_t hash, std::uint32_t size, std::uint32_t handle)
    {
        REQUIRE(storage == &g_world, "event storage");
        g_world.lastHash = hash;
        g_world.lastSize = size;
        g_world.lastHandle = handle;
        if (g_world.failLoot)
            return nullptr;
        g_world.storage.emplace_back(std::size_t{ 0x80 }, static_cast<std::uint8_t>(0xCD));
        g_world.lootEvents.push_back(g_world.storage.back().data());
        return g_world.storage.back().data();
    }

    void FakeKnowledge(void* list, void*, std::uint64_t accessor, std::uint32_t)
    {
        ++g_world.knowledgeCalls;
        g_world.lastKnowledgeAccessor = accessor;
        struct K { std::uint8_t* buffer; std::uint64_t cap; };
        const K* k = static_cast<const K*>(list);
        REQUIRE(k->cap == 8, "knowledge list capacity 8");
        std::memset(k->buffer, 0xEE, g_world.knowledgeSpills ? 0x68 : 0x60); // 8 entries of 12 bytes
    }

    void SetOffer(FakeEntity& e, std::uint32_t current, std::uint8_t active2D, std::uint8_t state2E)
    {
        e.hasOffer = true;
        std::memset(e.offer, 0, sizeof(e.offer));
        std::memcpy(e.offer + 0x28, &current, 4);
        e.offer[0x2D] = active2D;
        e.offer[0x2E] = state2E;
    }

    void FillDefaults(FakeEntity& e)
    {
        ++e.defaultFills;
        e.slots[0] = LootInteract::Slot{ 100 + e.id, e.defaults, 0 };
    }

    void GiveItem(LootInteract::Slot& slot)
    {
        const std::uint32_t n = (std::min)(slot.count, g_world.bagRoom);
        g_world.bag[slot.id] += n;
        g_world.bagRoom -= n;
        slot.count -= n;
        if (slot.count == 0)
            slot = LootInteract::Slot{};
    }

    // interaction_attempt: accepts if offered and the id matches. player = who the event names.
    void ProcessAccepts(std::uint32_t player)
    {
        for (std::uint8_t* ev : g_world.acceptEvents)
        {
            std::uint32_t p = 0, target = 0, offerId = 0;
            std::memcpy(&p, ev + 8, 4);
            std::memcpy(&target, ev + 0xC, 4);
            std::memcpy(&offerId, ev + 0x10, 4);
            REQUIRE(p == player && (target < 8000 || (target & kSceneBit) != 0), "accept event of the local player");
            ++g_world.accepts;
            ++g_world.acceptsOf[target % 8000];
            g_world.seenAccepts.push_back(LootSeen{ target, offerId, g_world.tick, g_world.now });
            FakeEntity* e = EntityById(target);
            if (e == nullptr || !e->hasOffer || e->offer[0x2D] == 0 || g_world.ignoreAccepts)
                continue;
            std::uint32_t current = 0;
            std::memcpy(&current, e->offer + 0x28, 4);
            if (current != offerId)
                continue;
            std::memcpy(e->offer + 0x18, &player, 4);
            std::memcpy(e->offer + 0x24, &current, 4);
            ++current;
            std::memcpy(e->offer + 0x28, &current, 4);
            g_world.acceptedNow.push_back(target);
        }
        g_world.acceptEvents.clear();
    }

    // random_loot_on_interaction (0x40F3F0), with keepOnRandomLoot = 1: clears, refills the default
    // items, adds the random item, and only then adds the lock.
    void ProcessRolls()
    {
        for (std::uint32_t id : g_world.acceptedNow)
        {
            FakeEntity* e = EntityById(id);
            if (e == nullptr || !e->random || !e->hasSetup || e->hasRollLock || (e->hasActor && !e->dead) || e->rollFails)
                continue;
            ++e->rolls;
            std::memset(e->slots, 0, sizeof(e->slots));
            FillDefaults(*e);
            e->slots[1] = LootInteract::Slot{ 50000 + e->id, 1, 0 };
            e->hasRollLock = true;
        }
        g_world.acceptedNow.clear();
    }

    // immediate_loot_action (0x4090E0): branch B moves what is in the slots, branch A (no Inventory)
    // gives the default items every time until the entity is gone.
    void ProcessLoots(std::uint32_t player)
    {
        for (std::uint8_t* ev : g_world.lootEvents)
        {
            std::uint32_t p = 0, target = 0, acceptedId = 0, owner = 0, accepted = 0;
            std::memcpy(&p, ev + 8, 4);
            std::memcpy(&target, ev + 0xC, 4);
            std::memcpy(&acceptedId, ev + 0x10, 4);
            REQUIRE(p == player && ev[0x14] == 1 && (target < 8000 || (target & kSceneBit) != 0), "loot event player / lootAll");
            REQUIRE(ev[0x78] == 0, "never the bypass");
            ++g_world.loots;
            ++g_world.lootsOf[target % 8000];
            g_world.bypasses += ev[0x78] != 0 ? 1 : 0;
            g_world.seen.push_back(LootSeen{ target, acceptedId, g_world.tick, g_world.now });
            FakeEntity* e = EntityById(target);
            if (e == nullptr || !e->hasOffer)
                continue;
            std::memcpy(&owner, e->offer + 0x18, 4);
            std::memcpy(&accepted, e->offer + 0x24, 4);
            if (ev[0x78] == 0 && (owner != p || accepted != acceptedId))
                continue;
            bool empty = true;
            if (e->hasInventory)
            {
                if (!e->hasSetup)
                    continue;
                for (LootInteract::Slot& slot : e->slots)
                {
                    if (slot.id != 0)
                        GiveItem(slot);
                    empty = empty && slot.Empty();
                }
            }
            else if (e->defaults != 0 && g_world.bagRoom >= e->defaults)
            {
                LootInteract::Slot all{ 100 + e->id, e->defaults, 0 };
                GiveItem(all);
            }
            else
                empty = false;
            if (e->givesPickup && e->removeIn == 0)
            {
                LootInteract::Slot item{ 70000 + e->id, 1, 0 };
                GiveItem(item);
            }
            if (empty && e->destroyOnLoot && e->removeIn == 0)
                e->removeIn = e->removeTicks;
        }
        g_world.lootEvents.clear();
    }

    std::uint8_t g_passRecord[0x600];
    const std::int64_t kMetre = 1ll << 32;
    std::int64_t g_playerAt[3] = { 1000 * kMetre, 50 * kMetre, -300 * kMetre };
    constexpr std::uint32_t kPlayer = 7;

    // One call of the magnet for our player, as the wrapper hands it to the pass.
    LootCore::MagnetCall PassCall(std::uint32_t now, std::uint32_t tick, std::uint32_t player = kPlayer)
    {
        LootCore::MagnetCall call;
        call.record = g_passRecord;
        call.context = &g_world;
        call.playerId = player;
        call.world = LootRuntime::g_worldGeneration.load();
        call.gameTick = tick;
        call.nowMs = now;
        std::memcpy(call.position, g_playerAt, sizeof(call.position));
        if (LootRuntime::InputKnown())
            LootRuntime::ReadInput(g_passRecord, call);
        else
            call.interactHeld = true;
        return call;
    }
    std::uint64_t g_fakeClockUs = 0;
    // One pass with the area queries. due: the one that the wrapper would run in this call.
    void RunPass(std::uint32_t now, std::uint32_t tick, bool due = false)
    {
        const LootCore::MagnetCall call = PassCall(now, tick);
        LootCore::PlayerPolicy policy;
        g_localIdentity.store(PackIdentity(call.world, kPlayer));
        if (LootIdentity::ClientPolicy(call, policy) != LootCore::kCollect)
            return;
        g_fakeClockUs = now * 1000ull;
        LootInteract::g_clockUs = [] { return g_fakeClockUs; };
        LootInteract::PlayerState& player = *LootInteract::FindPlayer(kPlayer, policy.sessionKey, now);
        due ? LootInteract::RunPasses(call, policy, player) : LootInteract::InteractPass(call, policy, player);
    }
    void RunCheck(std::uint32_t now, std::uint32_t tick) { LootInteract::CheckResults(PassCall(now, tick), Me()); }

    double DistanceTo(const FakeEntity& e)
    {
        double sum = 0;
        for (int k = 0; k < 3; ++k)
        {
            const double d = static_cast<double>(e.transform[k] - g_playerAt[k]) / static_cast<double>(kMetre);
            sum += d * d;
        }
        return std::sqrt(sum);
    }

    // The pass of version 1.0.0 instead of ours, for the simulation: bodies only, all within the radius.
    CorpseRulesV1::Player* g_oldRules = nullptr;
    void OldPass()
    {
        std::vector<CorpseRulesV1::Body> bodies;
        const auto add = [&](FakeEntity* e) {
            const double distance = DistanceTo(*e);
            if (!(distance <= g_corpseRadius.load()) ||
                std::any_of(bodies.begin(), bodies.end(), [e](const CorpseRulesV1::Body& b) { return b.id == e->id; }))
                return;
            CorpseRulesV1::Body body{ e->id, {} };
            CorpseRulesV1::Observation& o = body.seen;
            o.offerPresent = e->hasOffer;
            o.active2D = e->offer[0x2D];
            o.state2E = e->offer[0x2E];
            std::memcpy(&o.owner, e->offer + 0x18, 4);
            std::memcpy(&o.acceptedId, e->offer + 0x24, 4);
            std::memcpy(&o.currentId, e->offer + 0x28, 4);
            o.foreignOwner = o.owner != 0 && o.owner != kPlayer;
            o.inventory = e->hasInventory;
            o.pickupKnown = true;
            o.pickupItem = e->hasPickup;
            o.setupDone = e->hasSetup;
            o.dead = !e->hasActor || e->dead;
            bodies.push_back(body);
        };
        for (bool FakeEntity::*query : { &FakeEntity::inInventory, &FakeEntity::inDol, &FakeEntity::inDead })
            for (FakeEntity* e : g_world.entities)
                if (e->*query)
                    add(e);
        for (const CorpseRulesV1::Event& event : g_oldRules->Pass(g_world.now, bodies))
        {
            g_world.storage.emplace_back(std::size_t{ 0x80 }, std::uint8_t{ 0 });
            std::uint8_t* ev = g_world.storage.back().data();
            const std::uint32_t words[3] = { kPlayer, event.body, event.offerId };
            std::memcpy(ev + 8, words, sizeof(words));
            ev[0x14] = 1;
            (event.type == CorpseRulesV1::kActAccept ? g_world.acceptEvents : g_world.lootEvents).push_back(ev);
        }
    }

    // One server tick of 1/60 s, in the game's order: loot events, rolls, our pass, accepts.
    void GameTick()
    {
        if (++g_world.tick > 1000000) // more than 4 hours: a test waits for something that never comes
        {
            std::printf("FAIL tests: the fake game hangs (%d accepts, %d loot events)\n", g_world.accepts, g_world.loots);
            std::exit(1);
        }
        ++g_world.ticks;
        g_world.now += g_world.tick % 3 == 0 ? 16 : 17;
        for (std::size_t i = 0; i < g_world.entities.size();)
        {
            FakeEntity* e = g_world.entities[i];
            if (e->setupTicks > 0 && --e->setupTicks == 0)
            {
                e->hasInventory = e->hasSetup = true;
                e->setup[0x53] = 1;
                FillDefaults(*e);
            }
            if (e->removeIn > 0 && --e->removeIn == 0)
                g_world.entities.erase(g_world.entities.begin() + i);
            else
                ++i;
        }
        ProcessLoots(kPlayer);
        ProcessRolls();
        const bool area = g_world.now - g_world.lastPass >= LootInteract::kPassIntervalMs;
        if (area)
        {
            g_world.lastPass = g_world.now;
            ++g_world.passes;
        }
        {
            const std::size_t before = g_world.acceptEvents.size() + g_world.lootEvents.size();
            if (g_oldRules != nullptr)
            {
                if (area)
                    OldPass();
            }
            else if (g_uiOpen.load() == 0) // the wrapper's own check
                RunPass(g_world.now, g_world.tick, true);
            REQUIRE(g_world.acceptEvents.size() + g_world.lootEvents.size() - before <= LootInteract::kEventsPerPass,
                "at most 2 events per pass");
        }
        if (g_uiOpen.load() == 0 && g_oldRules == nullptr)
            RunCheck(g_world.now, g_world.tick);
        ProcessAccepts(kPlayer);
    }

    void Play(std::uint32_t ms)
    {
        const std::uint32_t end = g_world.now + ms;
        while (static_cast<std::int32_t>(g_world.now - end) < 0)
            GameTick();
    }

    void Pause(std::uint32_t ms) { g_world.now += ms; } // the solo world stands still

    void StartWorld(std::vector<FakeEntity*> entities)
    {
        ResetPassState();
        const std::uint32_t now = g_world.now + 100000;
        g_world = FakeWorld{};
        g_world.now = now;
        g_world.entities = std::move(entities);
        LootInteract::AttemptLine line;
        while (LootInteract::g_attempts.Pop(line))
        {
        }
    }

    FakeEntity Entity(const char* name, std::uint32_t id, double dx)
    {
        FakeEntity e{};
        for (const auto& t : LootTables::kTemplates)
            if (std::strcmp(t.name, name) == 0)
                e.guid = t.guid;
        REQUIRE(e.guid != nullptr, "template %s", name);
        e.id = id;
        e.transform[0] = g_playerAt[0] + static_cast<std::int64_t>(dx * static_cast<double>(kMetre));
        e.transform[1] = g_playerAt[1];
        e.transform[2] = g_playerAt[2];
        e.defaults = 5;
        e.removeTicks = 4;
        SetOffer(e, 1, 1, 0);
        return e;
    }

    // Own Inventory, set up, filled with its default items.
    FakeEntity Container(const char* name, std::uint32_t id, double dx)
    {
        FakeEntity e = Entity(name, id, dx);
        e.inInventory = e.hasInventory = e.hasSetup = true;
        e.setup[0x53] = 1;
        FillDefaults(e);
        return e;
    }

    // A dead creature right after transform_to_loot: everything but its Inventory.
    FakeEntity Creature(const char* name, std::uint32_t id, double dx)
    {
        FakeEntity e = Entity(name, id, dx);
        e.inDead = e.inDol = e.hasActor = e.dead = e.random = e.destroyOnLoot = true;
        e.inInventory = true; // the query finds it once it has one; the pass must check itself
        e.setupTicks = 4;
        e.removeTicks = 90; // it fades for 1.5 s
        return e;
    }

    const char* kCorpseName = "LootContainer_Enemy_Scavenger_Melee03";
    const char* kCreatureName = "Enemy_Scavenger_ColdHeights_Melee07";
    const char* kFishName = "Animal_Wildlife_Fish_Big01_GreenYellow";
    const char* kPlantName = "Scatter_Loot_Grassland_Cattails_01_c";
    const char* kRandomChestName = "LootChest_Random_HollowHall_Sarcophagus_gold_Armor_Warrior_T6";
    const char* kFixedChestName = "LootContainer_Prop_Cupboard01_Scraps";

    std::uint32_t Bag(std::uint32_t item)
    {
        const auto it = g_world.bag.find(item);
        return it != g_world.bag.end() ? it->second : 0;
    }

    std::uint32_t ResultSum(int row)
    {
        std::uint32_t sum = 0;
        for (const auto& r : LootRuntime::g_rowTotals[row].results)
            sum += r.load();
        return sum;
    }

    std::vector<LootInteract::AttemptLine> TakeLines()
    {
        std::vector<LootInteract::AttemptLine> lines;
        LootInteract::AttemptLine line;
        while (LootInteract::g_attempts.Pop(line))
            lines.push_back(line);
        return lines;
    }

    void SetAccessor(std::uint32_t offset, std::uint64_t accessor)
    {
        std::memcpy(g_passRecord + offset, &accessor, 8);
    }

    void SetUpPass()
    {
        using namespace LootRuntime;
        for (std::uint32_t off = 0; off + 8 <= sizeof(g_passRecord); off += 8)
            std::memcpy(g_passRecord + off, &off, 4);
        LootPlan::RecordOffsets o; // as TestPlan expects them
        o.entityGrid = 0x408;
        o.interactionLock = 0x458;
        o.pickupItemStatic = 0x468;
        o.currentTransform = 0x480;
        o.dynInteractionLock = 0x498;
        o.offer = 0x4A0;
        o.knowledgeTrigger = 0x4B0;
        o.pickupItemDynamic = 0x4D0;
        o.actor = 0x4E8;
        o.inventory = 0x510;
        o.inventorySetup = 0x520;
        o.acceptEvent = 0x550;
        o.lootEvent = 0x568;
        g_offsets = o;
        for (std::uint32_t offset : { o.interactionLock, o.pickupItemStatic })
            SetAccessor(offset, kStaticAccessor + offset);
        SetRightsRecord(g_passRecord, g_rightsInfos);
        g_rights = RightsModel{};
        g_rights.player = kPlayer;
        LootPlan::ListLayout l;
        l.dataOffset = 0;
        l.countOffset = 8;
        l.capacityOffset = 0x10;
        l.allocFnOffset = 0x18;
        l.zeroOffset = 0x20;
        l.inlineOffset = 0x28;
        l.inlineCapacity = 0x20;
        g_list = l;
        GameFns f;
        f.query = &FakeQuery;
        f.listCleanup = &FakeCleanup;
        f.listAllocFn = 0x12345678;
        f.lookup = &FakeLookup;
        f.getComponent = &FakeEntityGet;
        f.staticComponent = &FakeStatic;
        f.hasComponent = &FakeEntityHas;
        f.rights = &FakeRights;
        f.time = &FakeTime;
        f.acceptAlloc = &FakeAcceptAlloc;
        f.queueHandle = &FakeHandle;
        f.queueStorage = &FakeStorage;
        f.eventAlloc = &FakeEventAlloc;
        f.knowledge = &FakeKnowledge;
        f.actorState = &FakeActorState;
        SetGameFns(f);
        g_passChecks = PassChecks{ true, true, true, true };
        g_frame.worldTracking = true;
        g_worldGeneration.store(1);
        g_plantsAllowed.store(1);
        g_groundRadius.store(8.0f);
        g_corpseRadius.store(6.0f);
        g_chestRadius.store(4.0f);
        g_corpseDelayMs.store(1000);
        g_uiOpen.store(0);
        g_effective.store(0xF);
    }

    // Ripe crops (2.2.3): only while the player holds E, and each one once.
    void TestHeldKeyCrops()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        static std::vector<FakeEntity> crops;
        static FakeEntity plant, corpse;
        static const std::uint8_t seedlingGuid[16] = { 0x5E, 0xED, 1 }; // no seedling is in the tables
        constexpr const char* kBerries = "T2_Plant_Growth_BerryBush_3_harvest";
        constexpr const char* kMushroom = "T1_Plant_Growth_Mushroom_2_harvest";
        LootFilter::ItemFilter list;
        const auto ripe = [](const char* name, std::uint32_t id, double dx) {
            FakeEntity e = Entity(name, id, dx);
            e.inDol = e.destroyOnLoot = true;
            return e;
        };
        // Starts a world with these crops, 200 ms before the key goes down (or not).
        const auto start = [&](std::vector<FakeEntity> now, bool held, std::vector<FakeEntity*> more = {}) {
            SetUpPass();
            SetInput(g_passRecord);
            g_input = FakeInput{};
            crops = std::move(now);
            for (FakeEntity& e : crops)
                more.push_back(&e);
            StartWorld(more);
            g_effective.store(0xF);
            Play(200);
            CHECK(g_world.accepts == 0, "no crop before the key goes down");
            g_input.held = held;
        };
        const auto once = [&](std::uint32_t id) { return g_world.lootsOf[id] == 1 && Bag(100 + id) == 5 && EntityById(id) == nullptr; };

        // All 25, the berry bush and the mushrooms among them.
        std::vector<FakeEntity> all;
        for (const LootTables::TemplateEntry& t : LootTables::kTemplates)
            if (IsCrop(&t))
                all.push_back(ripe(t.name, 1000 + static_cast<std::uint32_t>(all.size()), -7.5 + 0.6 * static_cast<double>(all.size())));
        CHECK(all.size() == 25 && std::any_of(all.begin(), all.end(), [&](const FakeEntity& e) { return e.guid == Entity(kBerries, 1, 1).guid; }),
            "25 crops, with the berry bush");
        all.push_back(ripe(kBerries, 1100, 8.6));
        plant = Entity(kPlantName, 1101, 2);
        plant.inDol = plant.destroyOnLoot = true;
        start(all, false);
        const std::uint32_t refusedBefore = g_counters.cropRefused.load(), sentBefore = g_counters.cropSent.load();
        Play(20000);
        CHECK(g_world.accepts == 0 && g_world.loots == 0 && g_counters.cropRefused.load() > refusedBefore, "without the key: no crop, only counted");
        g_input.held = true;
        Play(300);
        CHECK(g_world.accepts == 0, "300 ms are not held");
        Play(8000);
        for (std::uint32_t id = 1000; id < 1025; ++id)
            CHECK(once(id), "%s: once, everything (%d loot events, %u items)", all[id - 1000].guid != nullptr ? FindTemplate(all[id - 1000].guid)->name : "?",
                g_world.lootsOf[id], Bag(100 + id));
        CHECK(g_world.lootsOf[1100] == 0 && g_world.acceptsOf[1100] == 0 && EntityById(1100) != nullptr, "8.6 m away: too far");
        CHECK(g_counters.cropSent.load() - sentBefore == 25 && g_world.bypasses == 0, "counted");

        // A wild plant needs no key, as before.
        start({ ripe(kBerries, 1000, 2) }, false, {});
        g_world.entities.push_back(&plant);
        Play(3000);
        CHECK(g_world.lootsOf[1101] == 1 && g_world.lootsOf[1000] == 0, "wild plants without the key, crops not");

        // Short presses, again and again.
        start({ ripe(kMushroom, 1000, 2) }, false);
        for (int i = 0; i < 40; ++i)
        {
            g_input.held = true;
            Play(300);
            g_input.held = false;
            Play(50);
        }
        CHECK(g_world.accepts == 0, "short presses harvest nothing");

        // Nobody knows whether the key is held: the calls then count as held, but nothing is harvested.
        for (int unknown = 0; unknown < 2; ++unknown)
        {
            start({ ripe(kMushroom, 1000, 2) }, true);
            if (unknown == 0)
                g_fns.keyHeld = nullptr;
            else
                g_input.fault = true;
            Play(5000);
            CHECK(g_world.accepts == 0, "key unknown (%d): no crop", unknown);
            g_inputOff.store(0);
        }

        // Released right after the accepts: those are finished, no other is started.
        start(all, true);
        for (int i = 0; i < 100 && g_world.accepts < 3; ++i)
            GameTick();
        g_input.held = false;
        const int accepted = g_world.accepts;
        Play(20000);
        CHECK(accepted >= 3 && g_world.accepts - accepted <= 1 && g_world.loots == g_world.accepts, "released: %d accepts, then %d, %d loot events", accepted,
            g_world.accepts, g_world.loots);

        // Menu open, row 1 off, no rights: nothing.
        for (int stop = 0; stop < 3; ++stop)
        {
            start({ ripe(kBerries, 1000, 2) }, true);
            if (stop == 0)
                g_uiOpen.store(1);
            else if (stop == 1)
                g_effective.store(0xE);
            else
                g_rights.value = 0x3F & ~LootPlan::kRightEditBase;
            Play(5000);
            CHECK(g_world.accepts == 0 && g_world.loots == 0, "case %d: nothing is harvested", stop);
            g_uiOpen.store(0);
        }

        // A big field: seedlings first in every answer of the game, then 300 ripe crops, more than the
        // table of the pass holds. Also a corpse
        // that must not wait for the end of the harvest.
        {
            std::vector<FakeEntity> field;
            for (std::uint32_t i = 0; i < 200; ++i)
            {
                field.push_back(ripe(kBerries, 2000 + i, -7.5 + 0.07 * i));
                field.back().guid = seedlingGuid;
            }
            for (std::uint32_t i = 0; i < 300; ++i)
                field.push_back(ripe(i % 2 == 0 ? kBerries : kMushroom, 3000 + i, -7.5 + 0.05 * i));
            start(field, true);
            Play(5000);
            corpse = Container(kCorpseName, 1200, 3);
            g_world.entities.push_back(&corpse);
            Play(4000);
            CHECK(g_world.lootsOf[1200] == 1, "the corpse at the field is looted meanwhile");
            std::uint32_t most = 0;
            for (int i = 0; i < 3000; ++i)
            {
                GameTick();
                most = Me().cropsOpen > most ? Me().cropsOpen : most;
            }
            CHECK(most > kEventsPerPass && most <= TrackedTable::kSize / 4, "%u crops at once: the table keeps room for bodies and chests", most);
            int harvested = 0, seedlings = 0;
            for (std::uint32_t i = 0; i < 300; ++i)
                harvested += once(3000 + i) ? 1 : 0;
            for (std::uint32_t i = 0; i < 200; ++i)
                seedlings += g_world.acceptsOf[2000 + i] + g_world.lootsOf[2000 + i];
            CHECK(harvested == 300, "the whole field once: %d of 300", harvested);
            CHECK(seedlings == 0, "no event for a seedling");
        }

        // The player's own E on the same crop: his accept stays valid until his loot event.
        {
            const auto ownAccept = [&](FakeEntity& e) {
                std::uint32_t current = 0;
                std::memcpy(&current, e.offer + 0x28, 4);
                std::memcpy(e.offer + 0x18, &kPlayer, 4);
                std::memcpy(e.offer + 0x24, &current, 4);
                ++current;
                std::memcpy(e.offer + 0x28, &current, 4);
            };
            start({ ripe(kBerries, 1000, 1) }, true);
            Play(300);
            ownAccept(crops[0]);
            Play(700);
            CHECK(g_world.accepts == 0, "his own accept is left alone");
            ownAccept(crops[0]); // another press
            Play(700);
            CHECK(g_world.accepts == 0, "the next one too");
            Play(3000);
            CHECK(once(1000), "it led to nothing: the mod harvests it, once");
        }

        // The exclusion list: the berries stay, the mushrooms go.
        start({ ripe(kBerries, 1000, 2), ripe(kMushroom, 1001, 3) }, true);
        list = ListOf(0xDCF8790D);
        g_itemList = &list;
        Play(5000);
        CHECK(g_world.accepts == 1 && g_world.lootsOf[1000] == 0 && once(1001), "berries on the list: only the mushrooms");
        g_itemList = &g_emptyList;

        // The bag is full: one event, and the crop keeps what it has.
        start({ ripe(kBerries, 1000, 2) }, true);
        g_world.bagRoom = 0;
        Play(30000);
        CHECK(g_world.lootsOf[1000] == 1 && Bag(1100) == 0 && EntityById(1000) != nullptr, "full bag: %d events, still there", g_world.lootsOf[1000]);

        // Other targets at a field where crops stay: a creature, a chest and a wild plant that come later.
        static FakeEntity creature, chest;
        const auto others = [&]() {
            creature = Creature(kCreatureName, 1200, 3);
            chest = Container(kRandomChestName, 1201, 3.9);
            chest.random = true;
            plant = Entity(kPlantName, 1202, 2);
            plant.inDol = plant.destroyOnLoot = true;
            g_world.entities.insert(g_world.entities.begin(), &plant);
            g_world.entities.push_back(&creature);
            g_world.entities.push_back(&chest);
        };
        const auto othersDone = [&]() { return g_world.lootsOf[1200] == 1 && g_world.lootsOf[1201] == 1 && g_world.lootsOf[1202] == 1; };
        const auto field = [&](std::uint32_t n, const char* a, const char* b) {
            std::vector<FakeEntity> f; // the nearest first in every answer
            for (std::uint32_t i = 0; i < n; ++i)
                f.push_back(ripe(i % 2 == 0 ? a : b, 3000 + i, (i % 2 == 0 ? 1.0 : -1.0) * (0.3 + 7.0 / n * i)));
            return f;
        };
        const auto gone = [&](std::uint32_t n) {
            int count = 0;
            for (std::uint32_t i = 0; i < n; ++i)
                count += once(3000 + i) ? 1 : 0;
            return count;
        };

        // All of them on the list, but for a few at the end.
        {
            std::vector<FakeEntity> f = field(300, kBerries, kBerries);
            for (std::uint32_t i = 0; i < 10; ++i)
                f.push_back(ripe(kMushroom, 3300 + i, 7.5));
            start(f, true);
            list = ListOf(0xDCF8790D);
            g_itemList = &list;
            Play(3000);
            others();
            Play(3000);
            int mushrooms = 0;
            for (std::uint32_t i = 0; i < 10; ++i)
                mushrooms += once(3300 + i) ? 1 : 0;
            CHECK(othersDone() && mushrooms == 10 && gone(300) == 0, "300 crops on the list: %d mushrooms, others %d/%d/%d", mushrooms, g_world.lootsOf[1200],
                g_world.lootsOf[1201], g_world.lootsOf[1202]);
            g_itemList = &g_emptyList;
        }

        // Full bag, and later there is room again: each crop had one event at most, the rest is harvested.
        start(field(400, kBerries, kMushroom), true);
        g_world.bagRoom = 0;
        Play(30000);
        {
            const int before = g_world.loots;
            CHECK(before > 256, "more events than the table has places (%d)", before);
            g_world.bagRoom = 0xFFFFFFFF;
            others();
            Play(3000);
            CHECK(othersDone(), "full bag, then room: the others go on (%d/%d/%d)", g_world.lootsOf[1200], g_world.lootsOf[1201], g_world.lootsOf[1202]);
            Play(20000);
            CHECK(before + gone(400) == 400 && g_world.loots == 400 + 3, "%d without room, then %d of 400", before, gone(400));
        }

        // The key again and again: what was only planned is forgotten.
        start(field(500, kBerries, kMushroom), false);
        {
            std::uint32_t most = 0;
            for (int i = 0; i < 20; ++i)
            {
                g_input.held = true;
                Play(500);
                g_input.held = false;
                Play(150);
                const std::uint32_t live = Me().crops.LiveCount(Me().PassClock());
                most = live > most ? live : most;
            }
            CHECK(g_world.accepts > 0 && most <= 2 * kCropsAtOnce, "at most %u crops in the table", most);
        }

        // The others come first, also without a game tick, where only the pass itself counts events (1),
        // and with one event per tick (2).
        for (int tick = 0; tick < 3; ++tick)
        {
            start(field(450, kBerries, kMushroom), true);
            g_frame.worldTracking = tick != 1;
            g_eventsPerTick = tick == 2 ? 1 : 2;
            Play(2000);
            others();
            Play(4000);
            CHECK(othersDone(), "tick %d, field of 450: the others within 4 s (%d/%d/%d)", tick, g_world.lootsOf[1200], g_world.lootsOf[1201], g_world.lootsOf[1202]);
            CHECK(gone(450) > 10, "and the harvest goes on");
            g_frame.worldTracking = true;
            g_eventsPerTick = 2;
        }

        // Far more that stays than ripe ones: seedlings, and crops in the box but out of reach.
        for (int beyond = 0; beyond < 2; ++beyond)
        {
            std::vector<FakeEntity> f;
            for (std::uint32_t i = 0; i < 2000; ++i)
            {
                f.push_back(ripe(kBerries, 4000 + i, beyond != 0 ? 8.2 + 0.0008 * i : -7.5 + 0.007 * i));
                if (beyond == 0)
                    f.back().guid = seedlingGuid;
            }
            for (std::uint32_t i = 0; i < 50; ++i)
                f.push_back(ripe(kMushroom, 3000 + i, -3.0 + 0.1 * i));
            start(f, true);
            Play(8000);
            CHECK(gone(50) == 50 && g_world.accepts == 50, "case %d, 2000 others first: %d of 50", beyond, gone(50));
        }

        // The player's own accept takes ours back and leads to nothing.
        start({ ripe(kBerries, 1000, 1) }, true);
        for (int i = 0; i < 200 && g_world.accepts < 1; ++i)
            GameTick();
        GameTick();
        {
            std::uint32_t current = 0;
            std::memcpy(&current, crops[0].offer + 0x28, 4);
            std::memcpy(crops[0].offer + 0x24, &current, 4);
            ++current;
            std::memcpy(crops[0].offer + 0x28, &current, 4);
            Play(10000);
            CHECK(once(1000) && g_world.accepts == 2, "his E after ours: harvested in the end (%d accepts, %d loot events)", g_world.accepts, g_world.loots);
        }
        // The game declines every accept: that ends.
        start({ ripe(kBerries, 1000, 1) }, true);
        g_world.ignoreAccepts = true;
        Play(60000);
        CHECK(g_world.accepts == kCropMaxAccepts && g_world.loots == 0, "declined: %d accepts", g_world.accepts);

        // Another world.
        start(field(100, kBerries, kMushroom), true);
        Play(2000);
        CHECK(Me().cropsOpen != 0 && Me().keyHeldMs != 0, "harvesting");
        ResetPlayers();
        CHECK(Me().cropsOpen == 0 && Me().keyHeldMs == 0 && Me().crops.LiveCount(Me().PassClock()) == 0, "another world: nothing is left");

        // How the time of the key is counted.
        {
            static PlayerState p;
            std::uint32_t now = 5000, calls = 0;
            while (!HoldsKey(p, true, true, now) && calls < 100)
                now += 300, ++calls;
            CHECK(calls == 4, "slow server: one call counts for 100 ms at most (%u calls)", calls);
            CHECK(HoldsKey(p, true, true, now += 300) && !HoldsKey(p, true, true, now += kKeyGapMs), "after a gap it starts again");
            for (int i = 0; i < 10; ++i)
                HoldsKey(p, true, true, now += 100);
            CHECK(HoldsKey(p, true, true, now += 16) && !HoldsKey(p, true, false, now += 16) && !HoldsKey(p, true, true, now += 16),
                "unknown = not held");
        }
        g_input = FakeInput{};
        g_world.entities.clear();
        SetUpPass();
    }

    // Allow-list, event fields, plants, lists, pass rules.
    void TestInteractPass()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        SetUpPass();
        g_world.now = 500000;
        const auto* cropT = FirstOf(LootTables::kKindPlant, LootTables::kFlagCrop, LootTables::kFlagCrop);
        static const std::uint8_t storageGuid[16] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x01 };
        static FakeEntity corpse, creature, plant, crop, chest, lockedChest, storage, farCorpse, living;
        corpse = Container(kCorpseName, 101, 3);
        corpse.inDol = corpse.inDead = true; // found by several queries
        creature = Creature(kCreatureName, 102, 2);
        living = creature;
        living.id = 109;
        living.inDead = false;
        plant = Entity(kPlantName, 103, 7);
        plant.inDol = plant.destroyOnLoot = true;
        crop = Container(cropT->name, 104, 1);
        chest = Container(kRandomChestName, 105, 3.5);
        chest.random = true;
        lockedChest = chest;
        lockedChest.id = 106;
        lockedChest.hasLock = true;
        {
            std::uint32_t key = 99;
            std::memcpy(lockedChest.lock + 0x10, &key, 4);
        }
        storage = Container(kFixedChestName, 107, 1);
        storage.guid = storageGuid;
        farCorpse = corpse;
        farCorpse.id = 108;
        farCorpse.transform[0] = g_playerAt[0] + 13 * kMetre / 2;

        // Rows 3 and 4: one accept and one loot event each for the corpse, the creature and the
        // chest, nothing for anything else, for 5 minutes.
        StartWorld({ &corpse, &creature, &living, &plant, &crop, &chest, &lockedChest, &storage, &farCorpse });
        g_effective.store(kRowCorpsesBit | kRowChestsBit);
        std::uint32_t sumBefore[4], sentBefore[4];
        for (int r = 0; r < 4; ++r)
        {
            sumBefore[r] = ResultSum(r);
            sentBefore[r] = g_rowTotals[r].sent.load();
        }
        Play(300000);
        for (std::uint32_t id : { 101u, 102u, 105u })
            CHECK(g_world.acceptsOf[id] == 1 && g_world.lootsOf[id] == 1, "entity %u: one accept, one loot event (%d/%d)", id,
                g_world.acceptsOf[id], g_world.lootsOf[id]);
        CHECK(g_world.accepts == 3 && g_world.loots == 3 && g_world.bypasses == 0, "nothing else (%d accepts, %d loot events)",
            g_world.accepts, g_world.loots);
        CHECK(Bag(201) == 5 && Bag(202) == 5 && Bag(50102) == 1 && Bag(205) == 5 && Bag(50105) == 1 && g_world.bag.size() == 5,
            "everything once: default items and the random ones");
        CHECK(creature.rolls == 1 && chest.rolls == 1 && chest.defaultFills == 2, "one roll each");
        CHECK(g_world.cleanups == g_world.queries && g_world.cleanupMismatch == 0, "every query list released (q %d c %d bad %d)",
            g_world.queries, g_world.cleanups, g_world.cleanupMismatch);
        CHECK(g_world.lastHash == LootPlan::kHashLootInteractionEvent && g_world.lastSize == 0x80 && g_world.lastHandle == 7, "loot event alloc");
        CHECK(g_world.lastKnowledgeAccessor == 0x4B0 && g_world.knowledgeCalls == 3, "knowledge list per loot event");
        CHECK(g_rowTotals[2].sent.load() - sentBefore[2] == 2 && ResultSum(2) - sumBefore[2] == 2 &&
                g_rowTotals[3].sent.load() - sentBefore[3] == 1 && ResultSum(3) - sumBefore[3] == 1,
            "each loot event has exactly one result");
        CHECK(std::find(g_world.queried.begin(), g_world.queried.end(), kHashInventorySetup) == g_world.queried.end(), "never InventorySetup");
        {
            const auto lockQueries = std::count(g_world.queried.begin(), g_world.queried.end(), LootPlan::kHashRandomLootLock);
            CHECK(lockQueries > 0 && lockQueries <= 90 && g_world.queries == 3 * g_world.passes + lockQueries,
                "the lock query only runs between the accept and the loot event (%d in 300 s, %d passes)", static_cast<int>(lockQueries), g_world.passes);
        }

        // Accept events carry time, player, target, offer id; a plant is accepted in the first pass.
        plant = Entity(kPlantName, 103, 7);
        plant.inDol = plant.destroyOnLoot = true;
        SetOffer(plant, 60, 1, 0);
        StartWorld({ &plant });
        g_effective.store(kRowGroundBit);
        RunPass(g_world.now, 1);
        CHECK(g_world.acceptEvents.size() == 1, "plant accept emitted");
        if (g_world.acceptEvents.size() == 1)
        {
            const std::uint8_t* ev = g_world.acceptEvents[0];
            std::uint64_t t = 0;
            std::uint32_t p = 0, target = 0, offer = 0;
            std::memcpy(&t, ev, 8);
            std::memcpy(&p, ev + 8, 4);
            std::memcpy(&target, ev + 0xC, 4);
            std::memcpy(&offer, ev + 0x10, 4);
            CHECK(t == g_fakeTime && p == kPlayer && target == 103 && offer == 60 && ev[0x14] == 0, "accept event fields");
        }
        Play(1000);
        CHECK(g_world.accepts == 1 && g_world.loots == 1 && Bag(203) == 5 && EntityById(103) == nullptr, "plant looted and gone");
        CHECK(std::find(g_world.queried.begin(), g_world.queried.end(), LootPlan::kHashRandomLootLock) == g_world.queried.end() &&
                TakeLines().empty(),
            "row 1 alone: no lock query, no attempt lines");
        plant = Entity(kPlantName, 103, 7);
        plant.inDol = true;
        StartWorld({ &plant });
        g_plantsAllowed.store(0);
        Play(3000);
        CHECK(g_world.accepts == 0 && g_world.queries == 0, "plants off (kill switch / plants unavailable)");
        g_plantsAllowed.store(1);

        // The same game tick twice is one pass; time alone does not move anything on.
        {
            StartWorld({});
            static FakeEntity body;
            body = Container(kCorpseName, 120, 2);
            body.inDol = true; // two queries of one pass count once
            g_world.entities = { &body };
            g_effective.store(kRowCorpsesBit);
            g_corpseDelayMs.store(0);
            for (int i = 0; i < 50; ++i)
                RunPass(g_world.now += 200, 5000);
            CHECK(g_world.queries == 3 && g_world.acceptEvents.empty(), "50 calls in one game tick: one pass, no event");
            RunPass(g_world.now, 5001);
            CHECK(g_world.acceptEvents.empty(), "two ticks, two queries each: not enough");
            RunPass(g_world.now, 5002);
            CHECK(g_world.acceptEvents.size() == 1, "accept in the third tick");
            g_frame.worldTracking = false;
            const int queries = g_world.queries;
            RunPass(g_world.now, 0);
            RunPass(g_world.now, 0);
            CHECK(g_world.queries == queries + 8, "without a game tick every call is a pass, here with the question for the lock");
            g_frame.worldTracking = true;
            g_corpseDelayMs.store(1000);
        }

        // The bypass byte stays 0 even if the game writes past its knowledge list.
        {
            static FakeEntity body;
            body = Container(kCorpseName, 121, 2);
            StartWorld({ &body });
            g_world.knowledgeSpills = true;
            Play(5000);
            CHECK(g_world.loots == 1 && g_world.bypasses == 0, "the bypass byte is cleared last");
        }

        // Cost of a pass with 30 handled entities around the player (the usual case).
        {
            static FakeEntity many[30];
            std::vector<FakeEntity*> list;
            for (int i = 0; i < 30; ++i)
            {
                many[i] = Container(kCorpseName, 200 + i, 0.1 * i);
                list.push_back(&many[i]);
            }
            StartWorld(list);
            g_effective.store(0xF);
            Play(20000);
            CHECK(g_world.loots == 30, "30 bodies at once: one loot event each (%d)", g_world.loots);
            LARGE_INTEGER frequency{};
            QueryPerformanceFrequency(&frequency);
            const int checks = g_checks;
            const std::uint64_t start = QpcNow();
            for (std::uint32_t i = 0; i < 2000; ++i)
                RunPass(g_world.now += 100, 900000 + i);
            std::printf("pass cost with 30 handled bodies (fake game calls included): %.1f us\n",
                static_cast<double>(QpcNow() - start) * 1e6 / static_cast<double>(frequency.QuadPart) / 2000);
            // The same with 30 chests of which none is handled, and a record full of others of their
            // kind: the longest searches. Then with 200 others.
            const std::uint16_t tmpl = static_cast<std::uint16_t>(FindTemplate(chest.guid) - LootTables::kTemplates);
            for (int others : { HandledRecord::kChests, 200 })
            {
                for (int i = 0; i < 30; ++i)
                {
                    many[i] = Container(kRandomChestName, 200 + i, 4.5);
                    many[i].transform[2] += (i - 15) * kMetre / 4;
                }
                StartWorld(list);
                for (int i = 0; i < others; ++i)
                {
                    const std::int64_t place[3] = { i * 2 * kMetre, 0, 0 };
                    CHECK(g_handled.ClaimChest(100000u + i, tmpl, place, false) == kClaimOk, "fill");
                }
                g_world.lookupAll = true;
                const int checksNow = g_checks;
                const std::uint64_t begin = QpcNow();
                for (std::uint32_t i = 0; i < 2000; ++i)
                    RunPass(g_world.now += 100, 900000 + i);
                std::printf("pass cost with 30 other chests nearby and %d in the record: %.1f us\n", others,
                    static_cast<double>(QpcNow() - begin) * 1e6 / static_cast<double>(frequency.QuadPart) / 2000);
                g_checks = checksNow;
                CHECK(g_world.accepts == 0 && g_handled.ChestCount() == others, "out of reach");
            }
            g_checks = checks;
        }
    }

    // Row 3 (9.10): which bodies get events, and at most one loot event each.
    void TestBodies()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        SetUpPass();
        g_effective.store(kRowCorpsesBit);
        const auto expect = [](const char* what, int accepts, int loots) {
            CHECK(g_world.accepts == accepts && g_world.loots == loots && g_world.bypasses == 0, "%s: %d accepts, %d loot events, want %d/%d",
                what, g_world.accepts, g_world.loots, accepts, loots);
        };
        static FakeEntity e, f;

        // Every corpse container and creature of the tables. With an Inventory of its own each one
        // is looted once within 3 s; the two bones pickups have none and are left to the player.
        {
            int looted = 0, refused = 0, pets = 0;
            for (const auto& t : LootTables::kTemplates)
            {
                if (t.kind == LootTables::kKindCorpse)
                {
                    const bool bones = std::strcmp(t.name, "LootPickup_Material_Skeleton_Weakling_Bones") == 0 ||
                        std::strcmp(t.name, "LootPickup_Material_Skeleton_Hound_Bones") == 0;
                    if (bones)
                        e = Entity(t.name, 300, 2);
                    else if (std::strcmp(t.name, "LootPickup_Enemy_Boss_GiantLizard") == 0)
                    {
                        e = Entity(t.name, 300, 2); // gets its Inventory when it is set up
                        e.setupTicks = 6;
                        e.hasSetup = e.inInventory = true;
                    }
                    else
                        e = Container(t.name, 300, 2);
                    e.inDol = e.destroyOnLoot = true;
                    (bones ? refused : looted) += 1;
                    f = e;
                    StartWorld({ &e });
                    Play(3000);
                    CHECK(g_world.accepts == (bones ? 0 : 1) && g_world.loots == (bones ? 0 : 1) && Bag(400) == (bones ? 0u : 5u),
                        "%s: %d accepts, %d loot events, %u items", t.name, g_world.accepts, g_world.loots, Bag(400));
                    f.id = SceneId(3, 2, 300); // the same for one that is placed in the world
                    StartWorld({ &f });
                    Play(3000);
                    // Bag(400): its default items were filled in under the first id.
                    CHECK(g_world.accepts == (bones ? 0 : 1) && g_world.loots == (bones ? 0 : 1) && Bag(100 + f.id) + Bag(400) == (bones ? 0u : 5u),
                        "%s, placed: %d accepts, %d loot events", t.name, g_world.accepts, g_world.loots);
                }
                else if (t.kind == LootTables::kKindCreature)
                {
                    const bool pet = (t.flags & LootTables::kFlagPet) != 0;
                    pets += pet ? 1 : 0;
                    e = Creature(t.name, 300, 2);
                    StartWorld({ &e });
                    Play(3000);
                    CHECK(g_world.accepts == (pet ? 0 : 1) && g_world.loots == (pet ? 0 : 1), "%s: %d accepts, %d loot events", t.name,
                        g_world.accepts, g_world.loots);
                }
            }
            CHECK(looted == 93 && refused == 2 && pets == 27, "92 corpse containers and the Giant Lizard, 2 bones pickups, 27 pets");
        }

        // Both bones pickups at the player's feet for 10 minutes, with pauses: nothing.
        e = Entity("LootPickup_Material_Skeleton_Weakling_Bones", 301, 1);
        f = Entity("LootPickup_Material_Skeleton_Hound_Bones", 302, 1.5);
        e.inDol = e.destroyOnLoot = f.inDol = f.destroyOnLoot = true;
        StartWorld({ &e, &f });
        for (int i = 0; i < 20; ++i)
        {
            Play(29000);
            Pause(i * 1000);
        }
        expect("bones pickups", 0, 0);
        {
            int lines = 0;
            for (const AttemptLine& line : TakeLines())
                lines += line.accepts == 0 && line.info.end == kEndTimeout && (line.info.seen & kSeenInventory) == 0 ? 1 : 0;
            CHECK(lines >= 2, "their lines say that they have no Inventory (%d)", lines);
        }

        // The _Dungeon versions have an Inventory.
        e = Container("LootPickup_Material_Skeleton_Weakling_Bones_Dungeon", 303, 1);
        f = Container("LootPickup_Material_Skeleton_Hound_Bones_Dungeon", 304, 1.5);
        StartWorld({ &e, &f });
        Play(5000);
        expect("dungeon bones", 2, 2);

        // A fish (with either pickup component or both), a body without an offer, one that is never
        // set up, one that is not dead.
        for (int kind = -2; kind < 4; ++kind)
        {
            e = Creature(kind <= 0 ? kFishName : kCreatureName, 305, 2);
            e.hasPickup = kind == 0 || kind == -2;
            e.hasLivePickup = kind == -1 || kind == -2;
            e.hasOffer = kind != 1;
            e.setupTicks = kind == 2 ? 0 : 4;
            e.dead = kind != 3;
            StartWorld({ &e });
            Play(120000);
            expect(kind <= 0 ? "fish" : kind == 1 ? "no offer" : kind == 2 ? "never set up" : "not dead", 0, 0);
            CHECK(g_world.bag.empty(), "nothing taken");
        }
        // Setup not finished although the Inventory is there, then finished.
        e = Creature(kCreatureName, 306, 2);
        e.setupTicks = 0;
        e.hasInventory = e.hasSetup = true;
        FillDefaults(e);
        StartWorld({ &e });
        Play(10000);
        expect("setup without isInitialized", 0, 0);
        e.setup[0x53] = 1;
        Play(2000);
        expect("isInitialized", 1, 1);
        CHECK(Bag(406) == 5 && Bag(50306) == 1, "default and random items, once");

        // Any time of setup, also with delay 0 and one tick after the transformation.
        for (std::uint32_t delay : { 0u, 1000u, 5000u })
        {
            g_corpseDelayMs.store(delay);
            for (int ticks : { 1, 2, 5, 7, 20, 100, 600 })
            {
                e = Creature(kCreatureName, 307, 2);
                e.setupTicks = ticks;
                StartWorld({ &e });
                Play(delay + static_cast<std::uint32_t>(ticks) * 17 + 2500);
                expect("setup", 1, 1);
                CHECK(Bag(407) == 5 && Bag(50307) == 1 && e.rolls == 1 && e.defaultFills == 2, "delay %u, setup after %d ticks: all items once",
                    delay, ticks);
            }
        }
        // The rights are gone for a moment, before or while the extra delay runs: it neither ends early nor starts again.
        g_corpseDelayMs.store(3000);
        for (int gone : { 0, 30, 90, 150 })
            for (int back : { 3, 20, 400 })
            {
                e = Creature(kCreatureName, 307, 2);
                e.setupTicks = 60;
                StartWorld({ &e });
                const std::uint32_t begin = g_world.tick;
                while (g_world.accepts == 0 && g_world.tick - begin < 1000)
                {
                    const int t = static_cast<int>(g_world.tick - begin);
                    g_rights.value = t >= gone && t < gone + back ? 0 : 0x3F;
                    GameTick();
                }
                g_rights.value = 0x3F;
                // The first ready look with the rights starts the delay; then 3 looks in a row, too.
                const int ready = gone < 60 && gone + back > 60 ? gone + back : 60;
                const int due = (std::max)(ready + 3000 * 3 / 50, gone < 240 && gone + back > 240 ? gone + back : 0);
                const int accept = static_cast<int>(g_world.tick - begin);
                CHECK(accept >= due - 2 && accept <= due + 5, "rights gone at tick %d for %d: accept in tick %d, want %d", gone, back, accept, due);
                Play(2000);
                const std::vector<AttemptLine> lines = TakeLines();
                CHECK(lines.size() == 1 && lines[0].info.at[kAtAccept] - lines[0].info.at[kAtReady] >= 3000 && lines[0].info.at[kAtAccept] < 20000,
                    "rights gone at tick %d for %d: the times in the line are in order", gone, back);
            }
        g_corpseDelayMs.store(1000);

        // A component changes between the accept and the loot event.
        for (int change = 0; change < 6; ++change)
        {
            e = Creature(kCreatureName, 308, 2);
            StartWorld({ &e });
            while (g_world.accepts == 0 && g_world.passes < 100)
                GameTick();
            expect("accepted", 1, 0);
            bool& flag = change == 0 ? e.hasInventory : change == 1 ? e.hasSetup : change == 2 ? e.hasPickup
                : change == 3 ? e.dead : change == 4 ? e.hasOffer : e.hasLivePickup;
            flag = change == 2 || change == 5;
            Play(60000);
            expect("component changed after the accept", 1, 0);
        }

        // A pause of any length at any moment: one accept, one loot event, after 3 passes each.
        for (std::uint32_t delay : { 0u, 1000u })
        {
            g_corpseDelayMs.store(delay);
            for (std::uint32_t pause : { 1000u, 6000u, 60000u })
            {
                for (int at = 0; at < 130; at += 3)
                {
                    e = Creature(kCreatureName, 309, 2);
                    StartWorld({ &e });
                    std::uint32_t acceptTick = 0;
                    for (int tick = 0; tick < 260; ++tick)
                    {
                        if (tick == at || tick == at + 2 || tick == at + 9)
                            Pause(pause);
                        GameTick();
                        if (acceptTick == 0 && g_world.accepts != 0)
                            acceptTick = g_world.tick;
                    }
                    const std::uint32_t lootTick = g_world.seen.empty() ? 0 : g_world.seen[0].tick;
                    CHECK(g_world.accepts == 1 && g_world.loots == 1 && e.rolls == 1 && Bag(409) == 5 && Bag(50309) == 1,
                        "delay %u, pauses of %u ms at tick %d: %d accepts, %d loot events, %u + %u items", delay, pause, at,
                        g_world.accepts, g_world.loots, Bag(409), Bag(50309));
                    CHECK(lootTick >= acceptTick + 3, "at least 3 ticks between accept and loot event (%u, %u)", acceptTick, lootTick);
                    // Each pause counts as 200 ms at most, so it is still the same attempt, and the
                    // delay can't be over right after the pauses.
                    CHECK(delay == 0 || at > 10 || acceptTick >= 1000 + (1000 - 600) / 17, "the delay takes game time (tick %u)", acceptTick);
                    Play(3000);
                    const auto lines = TakeLines();
                    CHECK(lines.size() == 1 && lines[0].info.end == kEndLootSent, "one attempt, no matter how long the pauses are (%d lines)",
                        static_cast<int>(lines.size()));
                }
            }
        }
        g_corpseDelayMs.store(1000);

        // An emptied body that stays (DestroyOnLoot off, +0x2E stays 0): away for 10-60 s, menus, row
        // off and on, another query source. Never a second event.
        for (int kind = 0; kind < 2; ++kind)
        {
            e = kind == 0 ? Creature(kCreatureName, 310, 2) : Container(kCorpseName, 310, 2);
            e.destroyOnLoot = false;
            StartWorld({ &e });
            const std::uint32_t found = g_rowTotals[2].found.load();
            Play(5000);
            expect("body that stays", 1, 1);
            for (std::uint32_t away : { 9000u, 11000u, 30000u, 60000u })
            {
                e.transform[0] += 100 * kMetre;
                Play(away);
                e.transform[0] -= 100 * kMetre;
                if (kind == 1)
                {
                    e.inInventory = !e.inInventory; // a container: found by the other query
                    e.inDol = !e.inInventory;
                }
                Play(3000);
                Pause(away);
                Play(3000);
                g_uiOpen.store(1);
                Play(away);
                g_uiOpen.store(0);
                Play(3000);
                g_effective.store(0);
                Play(away);
                g_effective.store(kRowCorpsesBit);
                Play(3000);
            }
            expect("body that stays, later", 1, 1);
            CHECK(g_rowTotals[2].found.load() == found + 1, "found once");
            const std::uint8_t* guid = e.guid; // unreadable for a while: no proof that the body is gone
            e.guid = nullptr;
            Play(20000);
            e.guid = guid;
            Play(5000);
            expect("body without a GUID for a while", 1, 1);
            e.slots[3] = Slot{ 777, 4, 0 }; // even when something is put into it
            e.transform[0] += 100 * kMetre;
            Play(20000);
            e.transform[0] -= 100 * kMetre;
            Play(60000);
            expect("refilled body", 1, 1);
            CHECK(Bag(777) == 0 && EntityById(310) != nullptr && g_handled.BodyCount() == 1, "left to the player");
        }

        // Away for more than 10 s between the accept and the loot event, once or several times: back
        // again, the same attempt goes on. No second accept, one loot event, every item once.
        for (int visits = 1; visits <= 4; ++visits)
        {
            for (std::uint32_t away : { 11000u, 40000u, 600000u })
            {
                e = Creature(kCreatureName, 311, 2);
                StartWorld({ &e });
                const std::uint32_t found = g_rowTotals[2].found.load();
                while (g_world.accepts == 0)
                    GameTick();
                for (int i = 0; i < visits; ++i)
                {
                    e.transform[0] += 100 * kMetre;
                    Play(away);
                    Pause(away);
                    e.transform[0] -= 100 * kMetre;
                    Play(i + 1 < visits ? 250 : 0); // too short for the loot event
                }
                expect("left after the accept", 1, 0);
                Play(60000);
                expect("back again", 1, 1);
                CHECK(Bag(411) == 5 && Bag(50311) == 1 && e.rolls == 1 && g_rowTotals[2].found.load() == found + 1,
                    "%d visits: every item once, found once", visits);
                const auto lines = TakeLines();
                CHECK(static_cast<int>(lines.size()) == visits + 1 && lines[0].accepts == 1 && lines[0].loots == 0 &&
                        lines[0].info.end == kEndUnseen && lines.back().accepts == 1 && lines.back().loots == 1 &&
                        lines.back().info.end == kEndLootSent,
                    "%d visits: one line for each time it was left, one with the loot event (%d lines)", visits,
                    static_cast<int>(lines.size()));
            }
        }
        // The waits start again: 500 ms and 3 passes.
        e = Creature(kCreatureName, 311, 2);
        StartWorld({ &e });
        while (g_world.accepts == 0)
            GameTick();
        e.transform[0] += 100 * kMetre;
        Play(15000);
        e.transform[0] -= 100 * kMetre;
        Play(450);
        expect("just back", 1, 0);
        Play(350);
        expect("back for 0.8 s", 1, 1);

        // Unless something else ended it, then or in between: it stays with the player for good.
        for (int how = 0; how < 8; ++how)
        {
            e = Creature(kCreatureName, 311, 2);
            StartWorld({ &e });
            g_ring.Clear();
            g_world.failAccept = how == 5;
            g_world.failLoot = how == 6;
            while (g_handled.BodyCount() == 0)
                GameTick();
            if (how == 3 || how == 4) // ends while we are there, and later looks like ours again
            {
                if (how == 3)
                    SetOffer(e, 9, 1, 0);
                else
                    e.hasOffer = false;
                Play(3000);
                SetOffer(e, 2, 1, 0);
                const std::uint32_t player = kPlayer, accepted = 1;
                std::memcpy(e.offer + 0x18, &player, 4);
                std::memcpy(e.offer + 0x24, &accepted, 4);
            }
            e.transform[0] += 100 * kMetre;
            Play(12000);
            std::uint32_t current = 0;
            std::memcpy(&current, e.offer + 0x28, 4);
            if (how == 0 || how == 1) // the player's own E, or another player's
            {
                const std::uint32_t player = how == 0 ? kPlayer : 9u;
                if (how == 1)
                    g_ring.Record(player, 1, nullptr);
                std::memcpy(e.offer + 0x18, &player, 4);
                std::memcpy(e.offer + 0x24, &current, 4);
                ++current;
                std::memcpy(e.offer + 0x28, &current, 4);
            }
            else if (how == 2)
                SetOffer(e, current + 1, 1, 0); // offered again, without our accept
            e.hasPickup = how == 7; // not ready for 30 s
            e.transform[0] -= 100 * kMetre;
            Play(40000);
            e.hasPickup = g_world.failAccept = g_world.failLoot = false;
            g_ring.Clear();
            for (int i = 0; i < 2; ++i)
            {
                e.transform[0] += 100 * kMetre;
                Play(12000);
                e.transform[0] -= 100 * kMetre;
                Play(40000);
            }
            if (how == 7) // nothing had happened to it, it was only given up: the next visit tries again
            {
                CHECK(g_world.accepts == 2 && g_world.loots == 1 && Bag(411) == 5, "given up, then looted once (%d accepts, %d loot events)",
                    g_world.accepts, g_world.loots);
                CHECK(TakeLines().size() == 3, "one line per visit that ended");
                continue;
            }
            CHECK(g_world.accepts == (how == 5 ? 0 : 1) && g_world.loots == 0 && Bag(411) == 0,
                "left to the player, case %d: %d accepts, %d loot events", how, g_world.accepts, g_world.loots);
            const std::size_t lines = TakeLines().size();
            CHECK(lines == (how >= 3 && how <= 5 ? 1u : 2u), "case %d: no lines after the end (%d)", how, static_cast<int>(lines));
        }

        // Accepts that are never confirmed: at most 3 in a row, over short visits too. Then only another
        // visit brings more. They are always 3 s apart, and in the end there is one loot event.
        for (std::uint32_t stay : { 250u, 3500u, 7000u })
        {
            e = Creature(kCreatureName, 311, 2);
            StartWorld({ &e });
            g_world.ignoreAccepts = true;
            while (g_handled.BodyCount() == 0)
                GameTick();
            for (int visit = 0; visit < 6; ++visit)
            {
                Play(stay);
                e.transform[0] += 100 * kMetre;
                Play(12000);
                e.transform[0] -= 100 * kMetre;
            }
            CHECK(g_world.accepts <= (stay == 250 ? 1 : 6 * (static_cast<int>(stay) / 3000 + 1)), "visits of %u ms: %d accepts", stay, g_world.accepts);
            Play(40000);
            const int given = g_world.accepts;
            Play(60000);
            CHECK(g_world.accepts == given, "nothing more while he stays");
            const auto lines = TakeLines();
            CHECK(!lines.empty() && lines.back().info.end == kEndNotAccepted && lines.back().accepts == 3 && lines.back().loots == 0,
                "visits of %u ms: the last line counts the accepts of all visits", stay);
            for (const AttemptLine& line : lines)
                CHECK(line.accepts <= 3 && line.loots == 0, "never more than 3 in one attempt (%u)", line.accepts);
            for (std::size_t i = 1; i < g_world.acceptTimes.size(); ++i)
                CHECK(g_world.acceptTimes[i] - g_world.acceptTimes[i - 1] >= kCorpseAcceptGapMs, "3 s between two accepts");
            g_world.ignoreAccepts = false;
            e.transform[0] += 100 * kMetre;
            Play(12000);
            e.transform[0] -= 100 * kMetre;
            Play(40000);
            expect("declined, then another visit", given + 1, 1);
        }
        // Declined once, accepted after coming back.
        e = Creature(kCreatureName, 311, 2);
        StartWorld({ &e });
        g_world.ignoreAccepts = true;
        while (g_world.accepts == 0)
            GameTick();
        e.transform[0] += 100 * kMetre;
        Play(12000);
        g_world.ignoreAccepts = false;
        e.transform[0] -= 100 * kMetre;
        Play(10000);
        expect("declined, then accepted", 2, 1);
        CHECK(Bag(411) == 5 && Bag(50311) == 1, "every item once");

        // A full bag: what does not fit stays, without another event, also with room later.
        e = Creature(kCreatureName, 312, 2);
        StartWorld({ &e });
        g_world.bagRoom = 2;
        Play(20000);
        g_world.bagRoom = 1000;
        Play(60000);
        expect("full bag", 1, 1);
        CHECK(Bag(412) == 2 && e.slots[0].count == 3 && e.slots[1].count == 1 && EntityById(312) != nullptr, "the rest is still in the body");

        // Nothing fits and the offer is disabled: +0x2E is no sign of success. Then it is emptied by
        // hand, which nobody counts.
        e = Creature(kCreatureName, 319, 2);
        StartWorld({ &e });
        g_world.bagRoom = 0;
        const std::uint32_t same = g_rowTotals[2].results[kResSame].load(), empty = g_rowTotals[2].results[kResEmpty].load();
        while (g_world.loots == 0)
            GameTick();
        e.offer[0x2E] = 1;
        Play(3000);
        std::memset(e.slots, 0, sizeof(e.slots));
        Play(20000);
        expect("disabled full body", 1, 1);
        CHECK(g_rowTotals[2].results[kResSame].load() == same + 1 && g_rowTotals[2].results[kResEmpty].load() == empty, "its result: unchanged");

        // Another template under the id before the result: the body is gone. The slots of the other
        // one do not count. Without the plan's slot check, nothing is read.
        for (int kind = 0; kind < 2; ++kind)
        {
            e = Container(kCorpseName, 323, 2);
            f = Container("LootContainer_Enemy_Fogger_Ranger", 323, 100);
            StartWorld({ &e });
            g_world.bagRoom = 0;
            g_passChecks.slots = kind == 0;
            while (g_world.loots == 0)
                GameTick();
            if (kind == 0)
                g_world.entities = { &f };
            Play(5000);
            const auto lines = TakeLines();
            CHECK(lines.size() == 1 && lines[0].result == (kind == 0 ? kResGone : kResUnknown) && lines[0].haveBefore == (kind == 0 ? 1 : 0) &&
                    lines[0].haveAfter == 0,
                "case %d: %s", kind, kind == 0 ? "gone" : "unknown");
            g_passChecks.slots = true;
        }

        // An event that could not be sent is not tried again.
        for (int which = 0; which < 2; ++which)
        {
            e = Creature(kCreatureName, 313, 2);
            StartWorld({ &e });
            (which == 0 ? g_world.failAccept : g_world.failLoot) = true;
            Play(5000);
            g_world.failAccept = g_world.failLoot = false;
            Play(30000);
            e.transform[0] += 100 * kMetre;
            Play(15000);
            e.transform[0] -= 100 * kMetre;
            Play(30000);
            expect("sending failed", which, 0);
            const auto lines = TakeLines();
            CHECK(lines.size() == 1 && lines[0].info.end == kEndSendFailed && lines[0].accepts == which && lines[0].loots == 0,
                "one line for the failed event");
        }

        // Ids: a body that is gone makes room for the next one under its id, with the same or
        // another template. Without the game's word it does not.
        e = Creature(kCreatureName, 314, 2);
        StartWorld({ &e });
        Play(5000);
        CHECK(g_world.loots == 1 && EntityById(314) == nullptr && g_handled.BodyCount() == 0, "looted, removed, forgotten");
        f = Creature(kCreatureName, 314, 2);
        g_world.entities = { &f };
        Play(5000);
        CHECK(g_world.loots == 2, "a new body under the same id is looted");
        e = Container(kCorpseName, 315, 2);
        StartWorld({ &e });
        Play(5000);
        f = Container("LootContainer_Enemy_Fogger_Ranger", 315, 2);
        g_world.entities = { &f };
        Play(5000);
        CHECK(g_world.loots == 2 && Bag(415) == 10 && g_handled.BodyCount() == 1, "another template under the same id at once: another body");
        f = Container("LootContainer_Enemy_Fogger_Ranger", 315, 2);
        Play(30000);
        CHECK(g_world.loots == 2, "the same id and template without a gap: counts as the same body");

        // Another world starts over; a full record refuses new bodies only.
        ResetPassState();
        Play(5000);
        CHECK(g_world.loots == 3, "another world");
        f = Container(kCorpseName, 316, 2);
        StartWorld({});
        g_recordsFull.store(0);
        for (int i = 0; i < HandledRecord::kBodies; ++i)
            CHECK(g_handled.ClaimBody(100000u + i, 0, true, 1, kMe) == kClaimOk, "fill");
        g_world.lookupAll = true;
        g_world.entities = { &f };
        Play(20000);
        expect("full record", 0, 0);
        CHECK(g_recordsFull.load() == 1u && g_handledBodies.load() == static_cast<std::uint32_t>(HandledRecord::kBodies),
            "the worker is told once that the record is full");
        {
            const auto lines = TakeLines();
            CHECK(lines.size() == 1 && lines[0].info.end == kEndRecordFull && lines[0].accepts == 0, "and the line says why");
        }
        g_world.lookupAll = false;
        f.id = 317;
        Play(20000);
        expect("record with room again", 1, 1);
        g_recordsFull.store(0);

        // The record finds out that the old body is gone at any time during the attempt at the new
        // one: with 51 entries it looks at each one every 26 passes.
        for (int wait = 0; wait < 26; ++wait)
        {
            e = Container(kCorpseName, 315, 2);
            StartWorld({ &e });
            g_world.lookupAll = true;
            for (std::uint32_t i = 0; i < 50; ++i)
                CHECK(g_handled.ClaimBody(100000u + i, 0, true, 1, kMe) == kClaimOk, "fill");
            Play(5000u + static_cast<std::uint32_t>(wait) * 100);
            const std::uint32_t found = g_rowTotals[2].found.load();
            f = Container("LootContainer_Enemy_Fogger_Ranger", 315, 2);
            g_world.entities = { &f };
            Play(5000);
            CHECK(g_world.accepts == 2 && g_world.loots == 2 && g_rowTotals[2].found.load() == found + 1,
                "wait %d: %d accepts, %d loot events, found %u", wait, g_world.accepts, g_world.loots, g_rowTotals[2].found.load() - found);
        }

        // A menu that opens between the wrapper's check and the event, at every step.
        for (int wait = 0; wait < 2; ++wait)
        {
            e = Creature(kCreatureName, 318, 2);
            StartWorld({ &e });
            while (g_world.accepts < wait)
                GameTick();
            g_uiOpen.store(1);
            for (int i = 0; i < 100; ++i)
            {
                g_world.now += 100;
                RunPass(g_world.now, ++g_world.tick);
                ProcessLoots(kPlayer);
                ProcessRolls();
                ProcessAccepts(kPlayer);
            }
            expect("menu open", wait, 0);
            g_uiOpen.store(0);
            Play(5000);
            expect("menu closed", 1, 1);
        }

        // Without the plan's checks row 3 does nothing, rows 1 and 4 go on.
        {
            static FakeEntity chest, plant;
            e = Container(kCorpseName, 320, 2);
            chest = Container(kFixedChestName, 321, 2);
            plant = Entity(kPlantName, 322, 2);
            plant.inDol = plant.destroyOnLoot = true;
            StartWorld({ &e, &chest, &plant });
            g_passChecks.bodies = false;
            g_effective.store(0xF);
            Play(10000);
            CHECK(g_world.acceptsOf[320] == 0 && g_world.lootsOf[320] == 0 && g_world.lootsOf[321] == 1 && g_world.lootsOf[322] == 1,
                "body checks missing: only row 3 is off");
            g_passChecks.bodies = true;
            g_effective.store(kRowCorpsesBit);
        }
        CHECK(g_passLatchedOff.load() == 0 && g_lockQueryOff.load() == 0, "no faults");
        g_effective.store(0);
    }

    // Build 27054636 (9.11): two pickup components, missing accessors, rights and locks.
    // How the traces of the simulation went, in ms.
    struct TraceResult
    {
        std::vector<std::uint32_t> accept, loot; // since the body was ready and in reach, only counting time in reach
        int bodies = 0, missed = 0, twice = 0;
        static std::uint32_t At(std::vector<std::uint32_t> v, double part)
        {
            if (v.empty())
                return 0;
            std::sort(v.begin(), v.end());
            return v[static_cast<std::size_t>(std::ceil(part * static_cast<double>(v.size() - 1)))];
        }
    };

    // The same traces with the rules of 1.0.0 and with the current ones.
    void TestCorpseTraces()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        SetUpPass();
        g_missingAccessors.store(0);
        g_corpseDelayMs.store(0); // extra_corpse_delay_s, default
        static FakeEntity bodies[30];
        const auto place = [](int i, double metres) { bodies[i].transform[0] = g_playerAt[0] + static_cast<std::int64_t>(metres * static_cast<double>(kMetre)); };

        enum Trace { kFresh, kOld, kTen, kThirty, kBlocked, kReturning, kLostConfirmation, kRunPast, kTraces };
        static const char* const names[kTraces] = { "fresh kill", "old corpse", "10 at once", "30 at once", "1 blocked, 5 free", "leaves and returns",
            "confirmation lost", "run past 10" };
        std::printf("corpse simulation (ms in reach; median/p95/max)\n  %-20s %-7s %-18s %-18s %5s %6s\n", "trace", "rules", "to accept",
            "to loot event", "n", "failed");
        for (int trace = 0; trace < kTraces; ++trace)
        {
            TraceResult results[3]; // 1.0.0, now, now with fast_second_phase
            for (int rules = 0; rules < 3; ++rules)
            {
                TraceResult& result = results[rules];
                g_fastSecondPhase.store(rules == 2 ? 1u : 0u);
                const int count = trace == kThirty ? 30 : trace == kTen || trace == kRunPast ? 10 : trace == kBlocked ? 6 : 1;
                for (int run = 0; run < 36; ++run)
                {
                    const bool creature = trace == kFresh || run % 2 != 0;
                    std::vector<FakeEntity*> entities;
                    std::vector<double> at;
                    for (int i = 0; i < count; ++i)
                    {
                        bodies[i] = creature ? Creature(kCreatureName, 500 + i, 100) : Container(kCorpseName, 500 + i, 100);
                        if (trace != kFresh && creature) // it has been lying there for a while
                        {
                            bodies[i].setupTicks = 0;
                            bodies[i].hasInventory = bodies[i].hasSetup = true;
                            bodies[i].setup[0x53] = 1;
                            FillDefaults(bodies[i]);
                        }
                        bodies[i].hasPickup = trace == kBlocked && i == 0; // never ready, and the nearest
                        at.push_back(trace == kRunPast ? 8.0 + 1.5 * i : 1.0 + 4.5 * ((i * 7) % count) / count);
                        entities.push_back(&bodies[i]);
                    }
                    StartWorld(entities);
                    CorpseRulesV1::Player old(kPlayer);
                    g_oldRules = rules == 0 ? &old : nullptr;
                    for (int i = 0; i < 20 + run; ++i) // any place in the time between two passes
                        GameTick();
                    std::vector<std::uint32_t> inReach(count, 0), acceptAt(count, 0), lootAt(count, 0);
                    std::vector<int> removed(count, 0);
                    const std::uint32_t start = g_world.now;
                    for (std::uint32_t last = start; last - start < 60000;)
                    {
                        const std::uint32_t ms = g_world.now - start;
                        g_world.ignoreAccepts = trace == kLostConfirmation && g_world.accepts == 0;
                        for (int i = 0; i < count; ++i)
                        {
                            // Away for 2 s after 200 ms, or passed at 6 m/s.
                            const double metres = trace == kReturning && ms >= 200 && ms < 2200 ? 100.0
                                : trace == kRunPast ? std::abs(at[i] - ms * 0.006) : at[i];
                            place(i, metres);
                        }
                        const std::size_t accepts = g_world.seenAccepts.size(), loots = g_world.seen.size();
                        GameTick();
                        for (int i = 0; i < count; ++i)
                            if (bodies[i].hasSetup && DistanceTo(bodies[i]) <= g_corpseRadius.load())
                                inReach[i] += g_world.now - last;
                        for (std::size_t k = accepts; k < g_world.seenAccepts.size(); ++k)
                            if (std::uint32_t& t = acceptAt[g_world.seenAccepts[k].target - 500]; t == 0)
                                t = inReach[g_world.seenAccepts[k].target - 500];
                        for (std::size_t k = loots; k < g_world.seen.size(); ++k)
                            if (std::uint32_t& t = lootAt[g_world.seen[k].target - 500]; t == 0)
                                t = inReach[g_world.seen[k].target - 500];
                        last = g_world.now;
                    }
                    g_oldRules = nullptr;
                    for (int i = trace == kBlocked ? 1 : 0; i < count; ++i)
                    {
                        const std::uint32_t id = 500 + i;
                        ++result.bodies;
                        const int loots = g_world.lootsOf[id];
                        result.twice += loots > 1 || Bag(100 + id) > 5 || Bag(50000 + id) > 1 ? 1 : 0;
                        result.missed += loots == 0 || Bag(100 + id) != 5 ? 1 : 0;
                        if (acceptAt[i] != 0)
                            result.accept.push_back(acceptAt[i]);
                        if (lootAt[i] != 0)
                            result.loot.push_back(lootAt[i]);
                    }
                    if (trace == kBlocked)
                        CHECK(g_world.acceptsOf[500] == 0 && g_world.lootsOf[500] == 0, "the blocked one gets no event");
                }
                char accept[32], loot[32];
                std::snprintf(accept, sizeof(accept), "%u/%u/%u", TraceResult::At(result.accept, 0.5), TraceResult::At(result.accept, 0.95),
                    TraceResult::At(result.accept, 1));
                std::snprintf(loot, sizeof(loot), "%u/%u/%u", TraceResult::At(result.loot, 0.5), TraceResult::At(result.loot, 0.95),
                    TraceResult::At(result.loot, 1));
                std::printf("  %-20s %-7s %-18s %-18s %5d %6d\n", names[trace], rules == 0 ? "1.0.0" : rules == 1 ? "2.0.0" : "+fast", accept, loot,
                    result.bodies, result.missed);
                CHECK(result.twice == 0, "%s, rules %d: no body gives twice", names[trace], rules);
            }
            const TraceResult &old = results[0], &now = results[1], &fast = results[2];
            CHECK(now.missed <= old.missed && fast.missed <= now.missed && (trace == kRunPast || now.missed == 0), "%s: %d, %d, %d bodies missed",
                names[trace], old.missed, now.missed, fast.missed);
            for (double part : { 0.5, 0.95, 1.0 })
                CHECK(TraceResult::At(now.accept, part) < TraceResult::At(old.accept, part) &&
                        (trace == kRunPast || TraceResult::At(now.loot, part) < TraceResult::At(old.loot, part)) &&
                        TraceResult::At(fast.loot, part) <= TraceResult::At(now.loot, part), "%s: faster than 1.0.0 (%.2f)", names[trace], part);
            if (trace == kOld)
                CHECK(TraceResult::At(now.accept, 1) <= 150 && TraceResult::At(old.accept, 0) >= 1000,
                    "an old corpse is accepted within 150 ms, at least 1,000 before");
        }
        g_fastSecondPhase.store(0);
        g_corpseDelayMs.store(1000);
    }

    // The exclusion list for corpses, creatures, chests and plants (CONTRACTS.md 9).
    void TestSourceFilter()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        SetUpPass();
        g_missingAccessors.store(0);
        g_corpseDelayMs.store(0);
        LootRuntime::g_seen = &NoteSeenBy;
        static FakeEntity e;
        static LootFilter::ItemFilter list;
        // 0 corpse, 1 creature, 2 chest with a roll, 3 chest without one
        const auto fresh = [&](int kind, std::uint32_t listed) {
            e = kind == 1 ? Creature(kCreatureName, 700, 2) : Container(kind == 0 ? kCorpseName : kind == 2 ? kRandomChestName : kFixedChestName, 700, 2);
            e.random = kind != 3; // an enemy's container rolls, too
            StartWorld({ &e });
            g_effective.store(kRowGroundBit | kRowCorpsesBit | kRowChestsBit);
            list = ListOf(listed);
            g_itemList = &list;
        };
        const auto untouched = [&](bool rolled) {
            return g_world.bag.empty() && g_world.loots == 0 && e.slots[0].count == 5 && (!rolled || e.slots[1].count == 1) && EntityById(700) != nullptr;
        };
        static constexpr std::uint32_t kDefaultItem = 800, kRolledItem = 50700, kOther = 4711;
        for (int kind = 0; kind < 4; ++kind)
        {
            const bool rolls = kind != 3;
            // A listed item that is there from the start: not even an accept, so nothing is rolled.
            fresh(kind, kDefaultItem);
            const std::uint32_t skipped = g_skippedSources.load();
            Play(20000);
            CHECK(g_world.accepts == 0 && untouched(false) && e.rolls == 0 && g_skippedSources.load() == skipped + 1, "kind %d, known item: left alone", kind);
            std::vector<AttemptLine> lines = TakeLines();
            CHECK(lines.size() == 1 && lines[0].info.end == kEndExcluded, "kind %d: one line, excluded", kind);
            list = LootFilter::ItemFilter{};
            Play(20000);
            CHECK(g_world.accepts == 0 && untouched(false), "kind %d: a list that changes later opens nothing again", kind);
            // It comes with the roll: the accept is out, the loot event is not.
            if (rolls)
            {
                fresh(kind, kRolledItem);
                Play(20000);
                CHECK(g_world.accepts == 1 && untouched(true) && e.rolls == 1, "kind %d, rolled item: everything stays in it", kind);
                e.transform[0] += 100 * kMetre;
                Play(12000);
                e.transform[0] -= 100 * kMetre;
                list = LootFilter::ItemFilter{};
                Play(20000);
                CHECK(g_world.accepts == 1 && untouched(true), "kind %d: not on the next visit either", kind);
                // The roll can't be proven: nobody knows what is in it.
                fresh(kind, kOther);
                e.rollFails = true;
                Play(20000);
                lines = TakeLines();
                CHECK(g_world.accepts == 1 && untouched(false) && lines.size() == 1 && lines[0].info.end == kEndNotRolled, "kind %d, no proof of the roll: left", kind);
                // The list gets its first item in the middle of the pass that sends the loot event.
                static int asked;
                fresh(kind, kOther);
                e.rollFails = true;
                LootIdentity::g_filter.store([] { return asked++ == 0 ? &g_emptyList : &list; });
                for (int tick = 0; tick < 300; ++tick)
                {
                    asked = 0;
                    GameTick();
                }
                LootIdentity::g_filter.store([] { return g_itemList; });
                CHECK(g_world.accepts == 1 && untouched(false), "kind %d, first item on the list during the pass: no loot event without the proof", kind);
                TakeLines();
            }
            // Something else is on the list.
            fresh(kind, kOther);
            Play(20000);
            CHECK(g_world.accepts == 1 && g_world.loots == 1 && Bag(kDefaultItem) == 5 && Bag(kRolledItem) == (rolls ? 1u : 0u), "kind %d, another item: everything", kind);
            // On the list since a moment, between the accept and the loot event.
            fresh(kind, kOther);
            while (g_world.accepts == 0)
                GameTick();
            list = ListOf(kDefaultItem);
            Play(20000);
            CHECK(g_world.accepts == 1 && untouched(rolls), "kind %d, listed after the accept: no loot event", kind);
            // Slots that can't be read could hold a listed item. With an empty list that doesn't matter.
            for (int items = 0; items < 2; ++items)
            {
                fresh(kind, kOther);
                if (items == 0)
                    list = LootFilter::ItemFilter{};
                g_passChecks.slots = false;
                Play(20000);
                g_passChecks.slots = true;
                CHECK(items == 0 ? g_world.loots == 1 && Bag(kDefaultItem) == 5 : g_world.accepts == 0 && untouched(false),
                    "kind %d, unreadable slots, %d items on the list", kind, items);
            }
            // Paused: nothing now, everything when the list is usable again.
            fresh(kind, kOther);
            list.state = LootFilter::kPaused;
            Play(20000);
            CHECK(g_world.accepts == 0 && untouched(false), "kind %d, list paused: nothing", kind);
            list = ListOf(kOther);
            Play(20000);
            CHECK(g_world.loots == 1 && Bag(kDefaultItem) == 5, "kind %d, usable again: collected", kind);
            // A menu is open: no event at all.
            fresh(kind, kOther);
            g_uiOpen.store(1);
            Play(5000);
            CHECK(g_world.accepts == 0 && untouched(false), "kind %d, menu open", kind);
            g_uiOpen.store(0);
            // Seen items get to the menu, also while the list is still empty.
            fresh(kind, kOther);
            list = LootFilter::ItemFilter{};
            g_seenBy.clear();
            Play(20000);
            CHECK(std::any_of(g_seenBy.begin(), g_seenBy.end(), [](const auto& s) { return s.item == kDefaultItem && s.verdict == LootFilter::kAllow; }),
                "kind %d: seen, with an empty list", kind);
        }
        // Plants have no slots: the generated table says what they can give.
        std::size_t known = 0;
        for (std::size_t i = 0; i < LootTables::kTemplateCount; ++i)
        {
            const LootTables::TemplateEntry& t = LootTables::kTemplates[i];
            const std::uint32_t* items = PlantItems(static_cast<std::uint16_t>(i));
            CHECK(items == nullptr || (t.kind == LootTables::kKindPlant && items[0] != 0), "%s: only plants", t.name);
            known += items != nullptr ? 1 : 0;
        }
        CHECK(known == 272 && LootTables::kPlantItemsCount == 272 && PlantItems(0xFFFF) == nullptr, "the two bones pickups have more than one source of items");
        constexpr std::uint32_t kFibre = 0x3D29ABCA; // what the cattails give
        for (std::uint32_t listed : { 0u, kFibre, kOther })
        {
            e = Entity(kPlantName, 700, 2);
            e.inDol = e.destroyOnLoot = true;
            StartWorld({ &e });
            list = listed != 0 ? ListOf(listed) : LootFilter::ItemFilter{};
            Play(5000);
            CHECK(g_world.accepts == (listed == kFibre ? 0 : 1) && g_world.loots == g_world.accepts, "plant, 0x%X on the list: %d accepts", listed, g_world.accepts);
        }
        const LootTables::TemplateEntry& bones = *std::find_if(std::begin(LootTables::kTemplates), std::end(LootTables::kTemplates),
            [](const LootTables::TemplateEntry& t) { return std::strcmp(t.name, "LootPickup_Material_Skeleton_Weakling_Bones") == 0; });
        CHECK(PlantItems(static_cast<std::uint16_t>(&bones - LootTables::kTemplates)) == nullptr, "not in the table");
        g_itemList = &g_emptyList;
        LootRuntime::g_seen = nullptr;
        g_seenBy.clear();
        g_corpseDelayMs.store(1000);
        g_world.entities.clear();
    }

    // Something else happens to the body in any of the first 60 game ticks. Never a second loot event.
    void TestNoSecondLoot()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        SetUpPass();
        g_missingAccessors.store(0);
        g_corpseDelayMs.store(0);
        static FakeEntity e;
        enum Case { kOwnE, kOtherPlayer, kReusedId, kNewWorld, kCases };
        for (std::uint32_t fast = 0; fast < 2; ++fast)
            for (int what = 0; what < kCases; ++what)
                for (int creature = 0; creature < 2; ++creature)
                    for (int at = 0; at < 60; ++at)
                    {
                        g_fastSecondPhase.store(fast);
                        e = creature != 0 ? Creature(kCreatureName, 600, 2) : Container(kCorpseName, 600, 2);
                        StartWorld({ &e });
                        g_worldGeneration.store(1);
                        for (int i = 0; i < at; ++i)
                            GameTick();
                        const int accepts = g_world.accepts, loots = g_world.loots;
                        const std::uint32_t bag = Bag(700);
                        // Everything that the game has already been sent gets there first.
                        const bool pending = !g_world.lootEvents.empty();
                        std::uint32_t current = 0;
                        std::memcpy(&current, e.offer + 0x28, 4);
                        if (what == kOwnE || what == kOtherPlayer) // the key: accept, and that player takes it all
                        {
                            const std::uint32_t player = what == kOwnE ? kPlayer : 9u, next = current + 1;
                            if (what == kOtherPlayer)
                                g_ring.Record(player, g_world.now, g_playerAt);
                            std::memcpy(e.offer + 0x18, &player, 4);
                            std::memcpy(e.offer + 0x24, &current, 4);
                            std::memcpy(e.offer + 0x28, &next, 4);
                        }
                        else if (what == kReusedId) // gone, and the id belongs to something else
                            e = creature != 0 ? Container(kCorpseName, 600, 2) : Creature(kCreatureName, 600, 2);
                        else
                        {
                            g_worldGeneration.store(2);
                            g_world.lootEvents.clear(); // the old world takes them along
                            e = creature != 0 ? Creature(kCreatureName, 600, 2) : Container(kCorpseName, 600, 2);
                        }
                        Play(40000);
                        const int after = g_world.loots - loots;
                        if (what == kOwnE || what == kOtherPlayer)
                        {
                            CHECK(g_world.loots <= 1 && Bag(700) <= 5, "case %d at tick %d: %d loot events", what, at, g_world.loots);
                            if (accepts != 0 && loots == 0 && !pending)
                                CHECK(after == 0, "case %d at tick %d: the accept is not ours any more, no loot event", what, at);
                            if (what == kOtherPlayer)
                                CHECK(g_world.accepts == accepts, "tick %d: no accept while another player has it open", at);
                        }
                        else
                            CHECK(after <= (pending && what == kReusedId ? 2 : 1) && g_world.accepts - accepts <= 1 && Bag(700) - bag <= 5 &&
                                    (after == 0 || g_world.accepts > accepts || pending),
                                "case %d at tick %d: %d accepts, %d loot events for the new one", what, at, g_world.accepts - accepts, after);
                    }
        g_worldGeneration.store(1);
        g_fastSecondPhase.store(0);
        g_corpseDelayMs.store(1000);
        g_ring.Clear();
    }

    void TestPassRules()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        SetUpPass();
        g_missingAccessors.store(0);
        static FakeEntity e, f;
        const auto expect = [](const char* what, int accepts, int loots) {
            CHECK(g_world.accepts == accepts && g_world.loots == loots && g_world.bypasses == 0, "%s: %d accepts, %d loot events, want %d/%d",
                what, g_world.accepts, g_world.loots, accepts, loots);
        };
        // A creature, a spawned and a placed container.
        const auto body = [](int kind) {
            return kind == 0 ? Creature(kCreatureName, 330, 2) : Container(kCorpseName, kind == 1 ? 330u : SceneId(4, 1, 330), 2);
        };

        // Only "both accessors known and neither component there" gets events. The item id in the
        // component means nothing: hasComponent doesn't read it, and getComponent is never asked.
        g_effective.store(kRowCorpsesBit);
        for (int kind = 0; kind < 3; ++kind)
            for (int has = 0; has < 4; ++has)
                for (int missing = 0; missing < 4; ++missing)
                {
                    e = body(kind);
                    e.hasPickup = (has & 1) != 0;
                    e.hasLivePickup = (has & 2) != 0;
                    SetAccessor(0x468, (missing & 1) != 0 ? 0 : kStaticAccessor + 0x468);
                    SetAccessor(0x4D0, (missing & 2) != 0 ? 0 : 0x4D0);
                    StartWorld({ &e });
                    Play(31000);
                    e.transform[0] += 100 * kMetre;
                    Play(11000);
                    const int events = has == 0 && missing == 0 ? 1 : 0;
                    expect("pickup components", events, events);
                    const auto lines = TakeLines();
                    CHECK(lines.size() == 1 && ((lines[0].info.seen & kSeenPickupKnown) != 0) == (missing == 0) &&
                            ((lines[0].info.seen & kSeenPickupItem) != 0) == (missing == 0 && has != 0) &&
                            g_missingAccessors.load() == ((missing & 1) != 0 ? kAccPickupStatic : 0u) + ((missing & 2) != 0 ? kAccPickupDynamic : 0u),
                        "kind %d, components %d, missing %d: the line and the log bits 0x%X", kind, has, missing, g_missingAccessors.load());
                    g_missingAccessors.store(0);
                }
        SetAccessor(0x468, kStaticAccessor + 0x468);
        SetAccessor(0x4D0, 0x4D0);
        for (std::uint32_t* offset : { &g_offsets.pickupItemStatic, &g_offsets.pickupItemDynamic })
        {
            const std::uint32_t known = *offset;
            *offset = 0; // slot 0 of the record is the job context, not an accessor
            e = body(1);
            StartWorld({ &e });
            Play(31000);
            expect("unknown offset", 0, 0);
            *offset = known;
        }

        // After the accept: a component appears, or an accessor is gone. No loot event while that
        // lasts, and never a second one.
        for (int kind = 0; kind < 3; ++kind)
            for (int change = 0; change < 5; ++change)
            {
                e = body(kind);
                StartWorld({ &e });
                while (g_world.accepts == 0)
                    GameTick();
                e.hasPickup = change == 0;
                e.hasLivePickup = change == 1;
                SetAccessor(0x468, change == 2 ? 0 : kStaticAccessor + 0x468);
                SetAccessor(0x4D0, change == 3 ? 0 : 0x4D0);
                SetAccessor(0x4E8, change == 4 ? 0 : 0x4E8);
                Play(15000);
                expect("changed after the accept", 1, 0);
                e.hasPickup = e.hasLivePickup = false;
                SetAccessor(0x468, kStaticAccessor + 0x468);
                SetAccessor(0x4D0, 0x4D0);
                SetAccessor(0x4E8, 0x4E8);
                Play(40000);
                expect("as before again", 1, 1);
            }
        g_missingAccessors.store(0);

        // "No Actor" only counts with a known accessor.
        for (int kind = 0; kind < 3; ++kind)
            for (int known = 0; known < 2; ++known)
            {
                e = body(kind);
                SetAccessor(0x4E8, known != 0 ? 0x4E8 : 0);
                StartWorld({ &e });
                Play(5000);
                expect(known != 0 ? "Actor accessor" : "no Actor accessor", known, known);
                CHECK(g_missingAccessors.load() == (known != 0 ? 0u : kAccActor), "kept for the log (0x%X)", g_missingAccessors.load());
                g_missingAccessors.store(0);
            }

        // ---- rights ----

        static FakeEntity all[6];
        const auto everything = [&]() {
            all[0] = Entity(kPlantName, 341, 2);
            all[0].inDol = all[0].destroyOnLoot = true;
            all[1] = Creature(kCreatureName, 342, 2);
            all[2] = Container(kCorpseName, 343, 2);
            all[3] = Container(kCorpseName, SceneId(4, 1, 344), 2);
            all[4] = Container(kFixedChestName, 345, 2);
            all[5] = Container(kRandomChestName, 346, 2);
            all[5].random = true;
            all[5].transform[2] += 2 * kMetre;
            StartWorld({ &all[0], &all[1], &all[2], &all[3], &all[4], &all[5] });
            g_effective.store(0xF);
        };
        // -3: the function gives nothing. -2: no BasicPlayerInfos. -1: no function.
        const int rightsCases[] = { -3, -2, -1, 0, 0x02, 0x04, 0x08, 0x06, 0x0A, 0x0C, 0xF1, 0xFD, 0xFB, 0xF7, 0x0E, 0x0F, 0x2E, 0x3F, 0xFF };
        for (int rights : rightsCases)
        {
            const bool enough = rights >= 0 && (rights & 0x0E) == 0x0E;
            everything();
            g_rights.unknown = rights == -3;
            SetRightsRecord(g_passRecord, rights == -2 ? nullptr : g_rightsInfos);
            g_fns.rights = rights == -1 ? nullptr : &FakeRights;
            g_rights.value = rights >= 0 ? static_cast<std::uint8_t>(rights) : 0xFF;
            const std::uint32_t blocked = g_counters.rightsBlocked.load(), clock = Me().PassClock();
            const std::uint32_t hits = g_counters.corpseHit.load();
            const int reads = g_rights.reads;
            Play(40000);
            expect("rights", enough ? 6 : 0, enough ? 6 : 0);
            CHECK(g_rightsSeen.load() == (rights < 0 ? kRightsUnknown : kRightsKnown | rights) && g_rights.reads - reads <= g_world.ticks,
                "rights %d: read at most once per game tick, seen 0x%X", rights, g_rightsSeen.load());
            if (!enough)
            {
                CHECK(g_world.queries == 3 * g_world.passes && Me().PassClock() - clock >= 39000 && g_handled.BodyCount() == 0 &&
                        g_handled.ChestCount() == 0 && g_counters.corpseHit.load() > hits && TakeLines().empty(),
                    "rights %d: the passes go on, nothing is recorded or used up", rights);
                CHECK(g_counters.rightsBlocked.load() - blocked >= static_cast<std::uint32_t>(g_world.passes) - 2 &&
                        g_counters.rightsBlocked.load() - blocked <= static_cast<std::uint32_t>(g_world.passes),
                    "rights %d: each blocked pass counts once", rights);
                g_rights.unknown = false;
                SetRightsRecord(g_passRecord, g_rightsInfos);
                g_fns.rights = &FakeRights;
                g_rights.value = 0x0E;
                Play(5000);
                expect("the rights came late", 6, 6);
            }
            CHECK(Bag(441) == 5 && Bag(442) == 5 && Bag(50342) == 1 && Bag(443) == 5 && Bag(100 + SceneId(4, 1, 344)) == 5 && Bag(445) == 5 &&
                    Bag(446) == 5 && Bag(50346) == 1 && g_world.bag.size() == 8,
                "rights %d: everything once", rights);
        }
        CHECK(MayLoot(Rights{ true, 0x3F }) && !MayLoot(Rights{ true, 0x01 }), "solo and host have 3F, in an adventure everybody has 01");

        // Bodies and chests, rights missing in every third pass: never 3 passes in a row, so
        // neither the accept nor (with accepted) the loot event is sent.
        for (int kind = 1; kind < 6; ++kind)
            for (int accepted = 0; accepted < 2; ++accepted)
            {
                everything();
                g_world.entities = { &all[kind] };
                g_rights.value = 0x0E;
                while (accepted != 0 && g_world.accepts == 0)
                    GameTick();
                // Bodies are looked at in every game tick, chests in the passes with the queries.
                for (const std::uint32_t end = g_world.now + 10000; g_world.now < end; GameTick())
                    g_rights.value = (kind < 4 ? g_world.ticks : g_world.passes) % 3 == 2 ? 0 : 0x0E;
                expect("no rights in every third pass", accepted, 0);
            }

        // Lost between the accept and the loot event, for a short or a long time: no loot event then.
        // Later at most the one, and never a second accept.
        for (int kind = 0; kind < 6; ++kind)
            for (int lost : { 0, 0x0C, 0x0A, 0x06, 0xF1, -1 })
                for (std::uint32_t ms : { 1000u, 45000u })
                {
                    everything();
                    g_world.entities = { &all[kind] };
                    g_rights.value = 0x0E;
                    while (g_world.accepts == 0)
                        GameTick();
                    g_rights.unknown = lost < 0;
                    g_rights.value = lost < 0 ? std::uint8_t{ 0xFF } : static_cast<std::uint8_t>(lost);
                    Play(ms);
                    expect("rights lost after the accept", 1, 0);
                    CHECK(kind == 0 || g_handled.BodyCount() + g_handled.ChestCount() == 1, "the record stays");
                    g_rights.unknown = false;
                    g_rights.value = 0x0E;
                    Play(5000);
                    CHECK(g_world.accepts == 1 && g_world.loots == 1 - (ms > 30000 && kind >= 1 && kind <= 3 ? 1 : 0),
                        "kind %d, %u ms: %d accepts, %d loot events", kind, ms, g_world.accepts, g_world.loots);
                    all[kind].transform[0] += 100 * kMetre;
                    Play(12000);
                    all[kind].transform[0] -= 100 * kMetre;
                    Play(40000);
                    // Given up without the rights: the next visit tries again, and then it gets its one loot event.
                    const bool again = ms > 30000 && kind >= 1 && kind <= 3;
                    CHECK(g_world.accepts == (again ? 2 : 1) && g_world.loots == 1 && g_world.lootsOf[all[kind].id % 8000] == g_world.loots,
                        "kind %d, %u ms, next visit: %d accepts, %d loot events", kind, ms, g_world.accepts, g_world.loots);
                }

        // Without rights, the records still notice everything that happens meanwhile.
        g_effective.store(kRowCorpsesBit);
        for (int way = 0; way < 3; ++way)
        {
            e = Container(kCorpseName, SceneId(5, 1, 350), 2);
            StartWorld({ &e });
            while (g_world.accepts == 0)
                GameTick();
            g_rights.value = 0;
            if (way == 0) // unloaded and loaded again 4 times: only Sweep sees it
            {
                g_world.entities.clear();
                Play(1000);
                g_world.entities = { &e };
                SetOffer(e, 2, 1, 0);
                const std::uint32_t player = kPlayer, accepted = 1;
                std::memcpy(e.offer + 0x18, &player, 4);
                std::memcpy(e.offer + 0x24, &accepted, 4);
            }
            else if (way == 1) // loaded again with another load count
                e.id = SceneId(5, 2, 350);
            else // 10 s without a pass: only EndPlaced knows
            {
                g_uiOpen.store(1);
                Play(11000);
                g_uiOpen.store(0);
            }
            Play(1000);
            g_rights.value = 0x0E;
            Play(40000);
            CHECK(g_world.accepts == 1 && g_world.loots == 0 && g_handled.BodyCount() == 1, "placed corpse, case %d: %d accepts, %d loot events", way,
                g_world.accepts, g_world.loots);
        }
        e = Creature(kCreatureName, 351, 2);
        e.destroyOnLoot = false;
        StartWorld({ &e });
        Play(5000);
        g_rights.value = 0;
        g_world.entities.clear();
        Play(1000);
        CHECK(g_world.loots == 1 && g_handled.BodyCount() == 0, "a body that is gone leaves the record");
        g_effective.store(kRowChestsBit);
        g_rights.value = 0x0E;
        e = Container(kRandomChestName, 352, 2);
        e.random = true;
        StartWorld({ &e });
        Play(5000);
        expect("chest", 1, 1);
        g_rights.value = 0;
        for (int i = 0; i < 20; ++i)
        {
            e.transform[2] += kMetre / 10;
            Play(200);
        }
        e.id = 353;
        Play(1000);
        g_rights.value = 0x0E;
        e.hasRollLock = false;
        Play(20000);
        expect("a looted chest that slid meanwhile", 1, 1);

        // A fault while reading them: nothing more until a restart, and only this reader is off.
        everything();
        const std::uint32_t passFaults = g_passFaults.load();
        g_rights.fault = true;
        Play(2000);
        g_rights.fault = false;
        const int reads = g_rights.reads;
        Play(10000);
        expect("fault", 0, 0);
        CHECK(g_rightsOff.load() == 1 && g_rights.reads == reads && g_passLatchedOff.load() == 0 && g_passFaults.load() == passFaults &&
                g_world.queries == 3 * g_world.passes && g_rightsSeen.load() == kRightsUnknown,
            "the fault turned off only the reader; the passes go on");
        g_rightsOff.store(0); // as after a restart
        Play(5000);
        expect("restarted", 6, 6);

        // ---- locks of chests ----

        g_effective.store(kRowChestsBit);
        struct LockCase
        {
            const char* what;
            int accessors;        // bit 0 = InteractionLock missing, bit 1 = DynamicInteractionLock
            int present;          // 0 = no lock, 1 = lock, 2 = the bit is set, but there is no data
            std::uint32_t item;
            int used;             // -1 = no DynamicInteractionLock, else itemUsed
            std::uint32_t offset; // this byte of the lock is 1
            std::uint8_t required, rights;
            bool looted;
        };
        const LockCase lockCases[] = {
            { "no lock", 0, 0, 0, -1, 0, 0, 0x0E, true },
            { "no InteractionLock accessor", 1, 0, 0, -1, 0, 0, 0x3F, false },
            { "no DynamicInteractionLock accessor", 2, 0, 0, -1, 0, 0, 0x3F, false },
            { "no accessor, lock", 3, 1, 0, 1, 0, 0, 0x3F, false },
            { "lock without data", 0, 2, 0, 1, 0, 0, 0x3F, false },
            { "lock that asks for nothing", 0, 1, 0, -1, 0, 0, 0x0E, true },
            { "key, not dynamic", 0, 1, 77, -1, 0, 0, 0x3F, false },
            { "key, not used", 0, 1, 77, 0, 0, 0, 0x3F, false },
            { "key, used", 0, 1, 77, 1, 0, 0, 0x0E, true },
            { "water lock", 0, 1, 0, 1, 0x19, 0, 0x3F, false },
            { "toggle lock", 0, 1, 0, 1, 0x3C, 0, 0x3F, false },
            { "buff lock", 0, 1, 0, 1, 0x64, 0, 0x3F, false },
            { "daytime lock", 0, 1, 0, 1, 0xA0, 0, 0x3F, false },
            { "lock that needs 0C, like 87 of 108", 0, 1, 0, -1, 0, 0x0C, 0x0E, true },
            { "lock that needs 10", 0, 1, 0, -1, 0, 0x10, 0x0E, false },
            { "lock that needs 10, with it", 0, 1, 0, -1, 0, 0x10, 0x1E, true },
            { "lock that needs 8E", 0, 1, 0, -1, 0, 0x8E, 0x7F, false },
            { "lock that needs 0C, without 4", 0, 1, 0, -1, 0, 0x0C, 0x3B, false },
        };
        for (const LockCase& c : lockCases)
            for (int random = 0; random < 2; ++random)
            {
                e = Container(random != 0 ? kRandomChestName : kFixedChestName, 360, 2);
                e.random = random != 0;
                e.hasLock = c.present != 0;
                e.lockNoData = c.present == 2;
                std::memcpy(e.lock + 0x10, &c.item, 4);
                e.lock[0x14] = c.required;
                if (c.offset != 0)
                    e.lock[c.offset] = 1;
                e.hasDyn = c.used >= 0;
                e.dyn[1] = c.used > 0 ? 1 : 0;
                g_rights.value = c.rights;
                SetAccessor(0x458, (c.accessors & 1) != 0 ? 0 : kStaticAccessor + 0x458);
                SetAccessor(0x498, (c.accessors & 2) != 0 ? 0 : 0x498);
                StartWorld({ &e });
                Play(10000);
                expect(c.what, c.looted ? 1 : 0, c.looted ? 1 : 0);
                CHECK(g_missingAccessors.load() == ((c.accessors & 1) != 0 ? kAccLock : 0u) + ((c.accessors & 2) != 0 ? kAccDynamicLock : 0u),
                    "%s: log bits 0x%X", c.what, g_missingAccessors.load());
                g_missingAccessors.store(0);
                SetAccessor(0x458, kStaticAccessor + 0x458);
                SetAccessor(0x498, 0x498);
                // It is locked between the accept and the loot event: no loot event.
                const FakeEntity before = e;
                if (c.looted && c.item == 0)
                    for (int change = 0; change < 4; ++change)
                    {
                        e = Container(random != 0 ? kRandomChestName : kFixedChestName, 361, 2);
                        e.random = before.random;
                        e.hasLock = before.hasLock;
                        std::memcpy(e.lock, before.lock, sizeof(e.lock));
                        StartWorld({ &e });
                        while (g_world.accepts == 0)
                            GameTick();
                        e.hasLock = true;
                        e.lock[0x19] = change == 0 ? 1 : 0;
                        e.lock[0x14] = change == 1 ? 0x40 : e.lock[0x14];
                        e.lockNoData = change == 2;
                        SetAccessor(0x458, change == 3 ? 0 : kStaticAccessor + 0x458);
                        g_rights.value = c.rights;
                        Play(20000);
                        expect("locked after the accept", 1, 0);
                        SetAccessor(0x458, kStaticAccessor + 0x458);
                        g_missingAccessors.store(0);
                    }
            }
        g_rights.value = 0x3F;

        // Pick plants: 29 of the 41 give their default items and their pickup item, from two handlers
        // of the same event (with E as well). All wild ones as if they did: one event, each item once.
        g_effective.store(kRowGroundBit);
        int picked = 0;
        for (const auto& t : LootTables::kTemplates)
        {
            if (t.kind != LootTables::kKindPlant || (t.flags & (LootTables::kFlagPick | LootTables::kFlagCrop)) != LootTables::kFlagPick)
                continue;
            ++picked;
            for (int removeTicks : { 4, 600 })
            {
                e = Entity(t.name, 370, 2);
                e.inDol = e.destroyOnLoot = e.hasPickup = e.hasLivePickup = e.givesPickup = true;
                e.removeTicks = removeTicks;
                StartWorld({ &e });
                Play(3000);
                Pause(11000);
                e.transform[0] += 100 * kMetre;
                Play(12000);
                e.transform[0] -= 100 * kMetre;
                Play(5000);
                CHECK(g_world.accepts == 1 && g_world.loots == 1 && Bag(470) == 5 && Bag(70370) == 1, "%s: %d accepts, %d loot events, %u + %u items",
                    t.name, g_world.accepts, g_world.loots, Bag(470), Bag(70370));
            }
        }
        CHECK(picked == static_cast<int>(LootTables::kWildPickPlantCount), "%d pick plants", picked);
        CHECK(g_passLatchedOff.load() == 0 && g_rightsOff.load() == 0, "no faults");
        g_effective.store(0);
    }

    // Corpse containers placed in the world (9.10): at most one loot event in a server world, however
    // often they are unloaded and loaded again. Only the load count in their id changes.
    void TestPlacedCorpses()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        SetUpPass();
        g_effective.store(kRowCorpsesBit);
        const auto expect = [](const char* what, int accepts, int loots) {
            CHECK(g_world.accepts == accepts && g_world.loots == loots && g_world.bypasses == 0, "%s: %d accepts, %d loot events, want %d/%d",
                what, g_world.accepts, g_world.loots, accepts, loots);
        };
        const auto items = []() {
            std::uint32_t sum = 0;
            for (const auto& item : g_world.bag)
                sum += item.second;
            return sum;
        };
        const char* name = "LootContainer_Enemy_Corpse_Scavenger_01_a";
        const auto corpse = [&](std::uint32_t id) { // 5 items, and one more from the roll
            FakeEntity c = Container(name, id, 2);
            c.inDol = c.random = c.destroyOnLoot = true;
            return c;
        };
        static FakeEntity e, f;
        // Loaded again: what is in it, its lock and its offer are kept, or it starts from scratch.
        const auto unload = [](std::uint32_t ms) {
            g_world.entities.clear();
            Play(ms);
        };
        const auto load = [&](std::uint32_t id, bool kept) {
            if (kept)
                e.id = id;
            else
                e = corpse(id);
            g_world.entities = { &e };
        };

        // The bag is nearly full, or the body is emptied and stays. The record looks at the old id
        // before it is loaded again, or it doesn't.
        for (int emptied = 0; emptied < 2; ++emptied)
        {
            for (int kept = 0; kept < 2; ++kept)
            {
                for (std::uint32_t away : { 0u, 110u, 15000u })
                {
                    for (std::uint32_t first = 0; first < 4; ++first)
                    {
                        e = corpse(SceneId(7, first, 33));
                        e.destroyOnLoot = false;
                        StartWorld({ &e });
                        const std::uint32_t found = g_rowTotals[2].found.load();
                        g_world.bagRoom = emptied != 0 ? 1000 : 3;
                        Play(4000);
                        expect("placed corpse, first visit", 1, 1);
                        CHECK(items() == (emptied != 0 ? 6u : 3u), "%u items", items());
                        for (std::uint32_t loads = 1; loads <= 9; ++loads)
                        {
                            unload(away);
                            load(SceneId(7, first + loads, 33), kept != 0);
                            if (kept != 0)
                                e.slots[5] = Slot{ 777, 4, 0 }; // the player put this in
                            g_world.bagRoom = emptied != 0 ? 1000 : 3;
                            Play(3000);
                        }
                        CHECK(g_world.accepts == 1 && g_world.loots == 1 && items() == (emptied != 0 ? 6u : 3u) && Bag(777) == 0 &&
                                g_handled.BodyCount() == 1 && g_rowTotals[2].found.load() == found + 1,
                            "emptied %d, kept %d, away %u ms, first load count %u, loaded 9 more times: %d accepts, %d loot events, %u items",
                            emptied, kept, away, first, g_world.accepts, g_world.loots, items());
                        CHECK(TakeLines().size() == 1, "one line");
                    }
                }
            }
        }
        // The same in the next server world: there it is new.
        load(SceneId(7, 2, 33), false);
        ResetPassState();
        Play(4000);
        expect("another world", 2, 2);

        // Unloaded between the accept and the loot event: nothing more is sent, also with the same id
        // after 4 loads, also if the accept still looks like ours, and also if another template had
        // the id in between.
        for (std::uint32_t loads : { 1u, 2u, 3u, 4u, 8u })
        {
            for (int kept = 0; kept < 2; ++kept)
            {
                for (int how = 0; how < 4; ++how)
                {
                    if (how == 0 && loads % 4 == 0)
                        continue; // the same id without a pass in between: nobody can know
                    for (std::uint32_t wait : { 0u, 300u, 450u })
                    {
                        e = corpse(SceneId(7, 1, 33));
                        StartWorld({ &e });
                        while (g_world.accepts == 0)
                            GameTick();
                        Play(wait);
                        expect("accepted", 1, 0);
                        if (how == 3)
                        {
                            f = Container("LootContainer_Enemy_Fogger_Ranger", e.id, 100);
                            g_world.entities = { &f };
                            Play(110);
                        }
                        unload(how == 0 ? 0 : how == 1 ? 110 : how == 2 ? 15000 : 0);
                        load(SceneId(7, 1 + loads, 33), kept != 0);
                        Play(12000);
                        unload(2000);
                        load(SceneId(7, 1 + 2 * loads, 33), kept != 0);
                        Play(12000);
                        CHECK(g_world.accepts == 1 && g_world.loots == 0 && items() == 0 && g_handled.BodyCount() == 1,
                            "unloaded after the accept (+%u ms), %u loads, kept %d, case %d: %d accepts, %d loot events", wait, loads, kept, how,
                            g_world.accepts, g_world.loots);
                        const auto lines = TakeLines();
                        CHECK(lines.size() == 1 && lines[0].accepts == 1 && lines[0].loots == 0 &&
                                (lines[0].info.end == kEndGone || lines[0].info.end == kEndUnseen),
                            "one line, with the accept only");
                    }
                }
            }
        }
        // The same if the game had declined the accept: there is no second one.
        for (std::uint32_t loads : { 1u, 4u })
        {
            e = corpse(SceneId(7, 1, 33));
            StartWorld({ &e });
            g_world.ignoreAccepts = true;
            while (g_world.accepts == 0)
                GameTick();
            g_world.ignoreAccepts = false;
            unload(110);
            load(SceneId(7, 1 + loads, 33), true);
            Play(40000);
            expect("declined, then unloaded", 1, 0);
        }
        // Only left, and still loaded: the same attempt goes on, as for other bodies.
        for (std::uint32_t away : { 2000u, 12000u, 600000u })
        {
            e = corpse(SceneId(7, 1, 33));
            StartWorld({ &e });
            while (g_world.accepts == 0)
                GameTick();
            e.transform[0] += 100 * kMetre;
            Play(away);
            expect("left after the accept", 1, 0);
            e.transform[0] -= 100 * kMetre;
            Play(5000);
            expect("back again", 1, 1);
            CHECK(items() == 6 && g_world.entities.empty() && g_handled.BodyCount() == 1, "every item once, and the entry stays");
        }
        // No pass at all while it is loaded 4 or 8 times, with the menu open or all pass rows off.
        // After 10 s, its id no longer counts as proof. Also if the game had declined the accept.
        for (int rowsOff = 0; rowsOff < 2; ++rowsOff)
        {
            for (std::uint32_t loads : { 4u, 8u })
            {
                for (int how = 0; how < 3; ++how) // reset, kept, kept and declined
                {
                    for (std::uint32_t wait : { 0u, 300u, 450u })
                    {
                        e = corpse(SceneId(7, 1, 33));
                        StartWorld({ &e });
                        g_world.ignoreAccepts = how == 2;
                        while (g_world.accepts == 0)
                            GameTick();
                        g_world.ignoreAccepts = false;
                        Play(wait);
                        g_uiOpen.store(rowsOff == 0 ? 1u : 0u);
                        g_effective.store(rowsOff == 0 ? kRowCorpsesBit : 0u);
                        unload(10000);
                        load(SceneId(7, 1 + loads, 33), how != 0);
                        Play(100);
                        g_uiOpen.store(0);
                        g_effective.store(kRowCorpsesBit);
                        Play(40000);
                        CHECK(g_world.accepts == 1 && g_world.loots == 0 && items() == 0 && g_handled.BodyCount() == 1,
                            "10 s without a pass (rows off %d, +%u ms), %u loads, case %d: %d accepts, %d loot events", rowsOff, wait, loads, how,
                            g_world.accepts, g_world.loots);
                        const auto lines = TakeLines();
                        CHECK(lines.size() == 1 && lines[0].accepts == 1 && lines[0].loots == 0 && lines[0].info.end == kEndUnseen,
                            "one line, which says that nobody saw it");
                    }
                }
            }
        }
        // A shorter pause changes nothing, and neither does any pause before the accept, after the loot
        // event or for another body.
        for (std::uint32_t away : { 1000u, 9800u, 10000u, 60000u })
        {
            for (int kind = 0; kind < 3; ++kind) // placed corpse, spawned corpse, placed enemy
            {
                const bool ends = kind == 0 && away >= 10000;
                e = kind == 2 ? Creature(kCreatureName, SceneId(7, 1, 40), 2) : corpse(kind == 0 ? SceneId(7, 1, 33) : 33u);
                StartWorld({ &e });
                GameTick(); // seen, not accepted yet
                Pause(away);
                while (g_world.accepts == 0)
                    GameTick();
                Pause(away);
                Play(5000);
                CHECK(g_world.accepts == 1 && g_world.loots == (ends ? 0 : 1) && g_world.bypasses == 0 && items() == (ends ? 0u : 6u),
                    "pauses of %u ms, kind %d: %d accepts, %d loot events, %u items", away, kind, g_world.accepts, g_world.loots, items());
                Pause(away);
                Play(5000);
                const auto lines = TakeLines();
                CHECK(g_world.accepts == 1 && lines.size() == 1 && lines[0].info.end == (ends ? kEndUnseen : kEndLootSent) &&
                        lines[0].loots == (ends ? 0 : 1),
                    "pauses of %u ms, kind %d: %d lines, end %d", away, kind, static_cast<int>(lines.size()), lines.empty() ? 0 : lines[0].info.end);
            }
        }
        // The clock wraps around, or a call's time is a little older than the last pass: no pause.
        for (std::uint32_t before : { 1000u, 1300u, 1500u })
        {
            e = corpse(SceneId(7, 1, 33));
            StartWorld({ &e });
            g_world.now = 0u - before;
            g_world.lastPass = g_world.now;
            while (g_world.accepts == 0)
                GameTick();
            Play(5000);
            CHECK(g_world.now < 10000 && g_world.accepts == 1 && g_world.loots == 1, "wrap: %d accepts, %d loot events", g_world.accepts, g_world.loots);
            e = corpse(SceneId(7, 1, 33));
            StartWorld({ &e });
            while (g_world.accepts == 0)
                GameTick();
            g_world.now = g_world.lastPass - before / 10;
            GameTick();
            CHECK(g_world.lastPass == g_world.now, "a pass with an older time");
            Play(5000);
            expect("a little older", 1, 1);
        }
        TakeLines();
        // Between a full record's other bodies, one pass without it is enough.
        e = corpse(SceneId(7, 1, 33));
        StartWorld({ &e });
        for (int i = 0; i < 4000; ++i)
            CHECK(g_handled.ClaimBody(100000u + i, 0, true, 1, kMe) == kClaimOk, "fill");
        g_world.lookupAll = true; // with another template for its id, too
        while (g_world.accepts == 0)
            GameTick();
        unload(110);
        load(SceneId(7, 5, 33), true);
        Play(12000);
        expect("unloaded for one pass", 1, 0);

        // Everything else is looted as before. Another template under its key, which doesn't erase
        // its entry.
        for (std::uint32_t loads : { 0u, 1u, 4u })
        {
            for (std::uint32_t away : { 0u, 2000u })
            {
                e = corpse(SceneId(7, 1, 33));
                e.destroyOnLoot = false;
                StartWorld({ &e });
                g_world.bagRoom = 3;
                Play(4000);
                g_world.bagRoom = 1000;
                unload(away);
                f = Container("LootContainer_Enemy_Fogger_Ranger", SceneId(7, 1 + loads, 33), 2);
                g_world.entities = { &f };
                Play(4000);
                expect("another template", 2, 2);
                for (std::uint32_t again = 1; again <= 5; ++again)
                {
                    unload(away);
                    load(SceneId(7, 1 + loads + again, 33), true);
                    Play(4000);
                    unload(away);
                    f.id = SceneId(7, 2 + loads + again, 33);
                    g_world.entities = { &f };
                    Play(4000);
                }
                CHECK(g_world.accepts == 2 && g_world.loots == 2 && items() == 8 && g_handled.BodyCount() == 2,
                    "each of the two once (%u loads, away %u ms): %d accepts, %d loot events", loads, away, g_world.accepts, g_world.loots);
            }
        }
        // Another index or part, and a spawned corpse with the same other bits. The spawned one makes
        // room for the next one when it is gone.
        e = corpse(SceneId(0, 0, 33));
        e.destroyOnLoot = false;
        StartWorld({ &e });
        g_world.bagRoom = 3;
        Play(4000);
        g_world.bagRoom = 1000;
        int events = 1;
        for (std::uint32_t id : { SceneId(0, 0, 34), SceneId(1, 0, 33), SceneId(0, 0, 33 + (1 << 17)), 33u, 33u })
        {
            unload(2000);
            f = corpse(id);
            f.destroyOnLoot = false;
            g_world.entities = { &f };
            Play(4000);
            ++events;
            CHECK(g_world.accepts == events && g_world.loots == events, "id 0x%X: %d accepts, %d loot events, want %d", id, g_world.accepts,
                g_world.loots, events);
        }
        unload(2000);
        CHECK(g_handled.BodyCount() == 4, "the placed ones stay, the spawned ones don't (%d)", g_handled.BodyCount());
        // Enemies that the game spawns again under the same key: emptied, or with leftovers.
        for (int full = 0; full < 2; ++full)
        {
            std::uint32_t loads = 1;
            e = Creature(kCreatureName, SceneId(7, loads, 40), 2);
            StartWorld({ &e });
            for (int enemy = 1; enemy <= 10; ++enemy)
            {
                g_world.bagRoom = full != 0 ? 3 : 1000;
                Play(5000);
                CHECK(g_world.accepts == enemy && g_world.loots == enemy, "enemy %d, full bag %d: %d accepts, %d loot events", enemy, full,
                    g_world.accepts, g_world.loots);
                // Another load count at once, or the same id after the game said that it is gone.
                unload(enemy % 2 != 0 ? 0 : 1000);
                loads += enemy % 2 != 0 ? 1 : 4;
                e = Creature(kCreatureName, SceneId(7, loads, 40), 2);
                g_world.entities = { &e };
            }
            unload(2000);
            CHECK(g_handled.BodyCount() == 0, "gone, forgotten");
        }
        // A plant that is loaded again is a new one, also under the same id.
        g_effective.store(kRowGroundBit);
        for (std::uint32_t loads : { 1u, 4u })
        {
            e = Entity(kPlantName, SceneId(7, 1, 50), 2);
            e.inDol = e.destroyOnLoot = true;
            f = e;
            StartWorld({ &e });
            g_world.bagRoom = 2;
            Play(5000);
            g_world.bagRoom = 1000;
            unload(1000);
            f.id = SceneId(7, 1 + loads, 50);
            g_world.entities = { &f };
            Play(5000);
            CHECK(g_world.accepts == 2 && g_world.loots == 2 && Bag(100 + f.id) == 5 && g_handled.BodyCount() == 0, "plant: %d accepts, %d loot events",
                g_world.accepts, g_world.loots);
        }
        g_effective.store(kRowCorpsesBit);

        // A full list: a new one gets nothing, and the known ones still don't either.
        e = corpse(SceneId(7, 1, 4200));
        StartWorld({ &e });
        g_recordsFull.store(0);
        const auto tmpl = static_cast<std::uint16_t>(FindTemplate(e.guid) - LootTables::kTemplates);
        for (int i = 0; i < HandledRecord::kBodies; ++i)
            CHECK(g_handled.ClaimBody(SceneId(7, 0, i), tmpl, (i & 1) != 0, 1, kMe) == kClaimOk, "fill");
        Play(20000);
        expect("full", 0, 0);
        CHECK(g_recordsFull.load() == 1u && g_handled.BodyCount() == HandledRecord::kBodies, "the worker is told, and nothing is dropped");
        {
            const auto lines = TakeLines();
            CHECK(lines.size() == 1 && lines[0].info.end == kEndRecordFull && lines[0].accepts == 0, "and the line says why");
        }
        for (std::uint32_t index : { 8u, 9u, 4095u })
        {
            unload(1000);
            load(SceneId(7, 0, index), false);
            Play(12000);
        }
        expect("full, known ones", 0, 0);
        g_recordsFull.store(0);

        // If the plan can't confirm how the ids are made: placed corpses get nothing. All others do.
        {
            static FakeEntity spawned, creature, chest, plant;
            e = corpse(SceneId(7, 1, 60));
            f = Container("LootContainer_Enemy_Scavenger_Melee06", SceneId(7, 1, 61), 2);
            spawned = corpse(820);
            creature = Creature(kCreatureName, SceneId(7, 1, 821), 2);
            chest = Container(kFixedChestName, SceneId(7, 1, 822), 2);
            plant = Entity(kPlantName, SceneId(7, 1, 823), 2);
            plant.inDol = plant.destroyOnLoot = true;
            StartWorld({ &e, &f, &spawned, &creature, &chest, &plant });
            g_passChecks.sceneIds = false;
            g_effective.store(0xF);
            Play(40000);
            CHECK(Bag(100 + e.id) == 0 && Bag(100 + f.id) == 0 && Bag(920) == 5 && Bag(100 + creature.id) == 5 && Bag(100 + chest.id) == 5 &&
                    Bag(100 + plant.id) == 5 && g_world.accepts == 4 && g_world.loots == 4,
                "ids not confirmed: only placed corpses are left alone (%d accepts, %d loot events)", g_world.accepts, g_world.loots);
            for (const AttemptLine& line : TakeLines())
                CHECK(line.id != e.id && line.id != f.id, "and they have no line");
            g_passChecks.sceneIds = true;
            Play(5000);
            CHECK(Bag(100 + e.id) == 5 && Bag(100 + f.id) == 5 && g_world.loots == 6, "confirmed: these two as well");
        }
        CHECK(g_passLatchedOff.load() == 0, "no faults");
        g_effective.store(0);
    }

    // Row 4 (9.10): one accept and one loot event per physical chest and world, random ones only
    // with a proven roll.
    void TestChests()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        SetUpPass();
        g_effective.store(kRowChestsBit);
        static FakeEntity e, f;
        const auto randomChest = [](std::uint32_t id) {
            FakeEntity c = Container(kRandomChestName, id, 2);
            c.random = true;
            return c;
        };
        const auto expect = [](const char* what, int accepts, int loots) {
            CHECK(g_world.accepts == accepts && g_world.loots == loots && g_world.bypasses == 0, "%s: %d accepts, %d loot events, want %d/%d",
                what, g_world.accepts, g_world.loots, accepts, loots);
        };

        // All 108 templates, as random or fixed as the data says: each is looted once, with all its items.
        int fixedCount = 0;
        for (const auto& t : LootTables::kTemplates)
        {
            if (t.kind != LootTables::kKindChest)
                continue;
            e = Container(t.name, 500, 2);
            e.random = !IsFixedLoot(&t);
            fixedCount += e.random ? 0 : 1;
            StartWorld({ &e });
            Play(3000);
            CHECK(g_world.accepts == 1 && g_world.loots == 1 && Bag(600) == 5 && Bag(50500) == (e.random ? 1u : 0u),
                "%s: %d accepts, %d loot events", t.name, g_world.accepts, g_world.loots);
            // The same chest, if the roll fails or never comes: a random one is never touched.
            e = Container(t.name, 500, 2);
            e.random = !IsFixedLoot(&t);
            e.rollFails = true;
            StartWorld({ &e });
            Play(60000);
            CHECK(g_world.accepts == 1 && g_world.loots == (e.random ? 0 : 1) && Bag(600) == (e.random ? 0u : 5u),
                "%s without a roll: %d loot events", t.name, g_world.loots);
        }
        CHECK(fixedCount == 21, "21 fixed chests");

        // A pause of any length at any moment: one accept, one loot event.
        for (std::uint32_t pause : { 1000u, 6000u, 60000u })
        {
            for (int at = 0; at < 60; at += 2)
            {
                e = randomChest(501);
                StartWorld({ &e });
                for (int tick = 0; tick < 200; ++tick)
                {
                    if (tick == at || tick == at + 2 || tick == at + 9)
                        Pause(pause);
                    GameTick();
                }
                Play(5000);
                const auto lines = TakeLines();
                CHECK(g_world.accepts == 1 && g_world.loots == 1 && lines.size() == 1 && lines[0].info.end == kEndLootSent && Bag(601) == 5 &&
                        Bag(50501) == 1,
                    "chest, pauses of %u ms at tick %d: %d accepts, %d loot events", pause, at, g_world.accepts, g_world.loots);
            }
        }

        // A failed roll, then the player's E rolls: nothing was taken before, so nothing is there twice.
        e = randomChest(501);
        e.rollFails = true;
        StartWorld({ &e });
        Play(10000);
        e.slots[4] = Slot{ 888, 1, 0 }; // a change of the contents is no proof of a roll
        Play(10000);
        e.rollFails = false;
        g_world.acceptedNow.push_back(501); // the player's own E
        Play(60000);
        expect("failed roll", 1, 0);
        CHECK(e.hasRollLock && e.slots[0].count == 5 && Bag(601) == 0, "everything is left to the player");
        {
            const auto lines = TakeLines();
            CHECK(lines.size() == 1 && lines[0].accepts == 1 && lines[0].loots == 0 && lines[0].info.end == kEndNotRolled &&
                    lines[0].info.lock == kLockNo,
                "one line: no RandomLootLock");
        }

        // Emptied, +0x2E stays 0, still offered: one event for ever. Away, pauses, menus, row off and
        // on, loaded again under new ids, slightly moved, moved while loaded.
        e = randomChest(502);
        StartWorld({ &e });
        Play(5000);
        expect("random chest", 1, 1);
        CHECK(e.offer[0x2E] == 0 && e.offer[0x2D] == 1, "it stays offered");
        {
            const auto lines = TakeLines();
            CHECK(lines.size() == 1 && lines[0].result == kResEmpty && lines[0].info.state2E == 0 && lines[0].info.lock == kLockYes &&
                    lines[0].info.seen == (kSeenOffer | kSeenInventory | kSeenDead | kSeenLockOk) && lines[0].info.world == g_worldGeneration.load() &&
                    lines[0].sentId == 1 && lines[0].info.acceptedId == 1 && lines[0].info.offerId == 2 &&
                    std::fabs(lines[0].info.pos[0] - 1002.0f) < 0.01f,
                "seen empty with +0x2E = 0, with everything the line needs");
        }
        std::uint32_t id = 503;
        for (std::uint32_t away : { 11000u, 30000u, 60000u })
        {
            e.transform[0] += 100 * kMetre;
            Play(away);
            e.transform[0] -= 100 * kMetre;
            Play(3000);
            Pause(away);
            Play(3000);
            g_uiOpen.store(1);
            Play(away);
            g_uiOpen.store(0);
            g_effective.store(0);
            Play(away);
            g_effective.store(kRowChestsBit);
            Play(3000);
            g_world.entities.clear(); // unloaded ...
            Play(500);
            f = randomChest(id++);    // ... and loaded again: new id, full again
            f.transform[1] += kMetre / 4;
            g_world.entities = { &f };
            Play(20000);
            f.transform[2] += 2 * kMetre; // slides while loaded
            Play(1000);
            f.transform[0] += 100 * kMetre;
            Play(20000);
            f.transform[0] -= 100 * kMetre;
            Play(20000);
            g_world.entities = { &e };
            SetOffer(e, 1, 1, 0);
            Play(20000);
        }
        expect("the same chest", 1, 1);
        CHECK(g_handled.ChestCount() == 5, "one physical chest: one more entry for a second id at once, and one for each of 3 other places (%d)",
            g_handled.ChestCount());
        f = randomChest(560);
        f.transform[2] -= 3 * kMetre / 2;
        g_world.entities.push_back(&f);
        Play(5000);
        expect("another chest of the same kind beside it", 2, 2);
        f = Container(kFixedChestName, 561, 2);
        g_world.entities.push_back(&f);
        Play(5000);
        expect("another kind at the same place", 3, 3);
        g_world.entities.clear();
        Play(500);
        f = randomChest(560); // an old id, another place
        f.transform[2] -= 3 * kMetre;
        g_world.entities = { &f };
        Play(5000);
        expect("a reused id at another place", 4, 4);
        ResetPassState();
        f = randomChest(561);
        Play(5000);
        expect("another world", 5, 5);

        // Loaded again before the record knows that the old id is gone (or while the old entity is
        // still there). Then both ids are known, also after they move.
        for (int both = 0; both < 2; ++both)
        {
            e = randomChest(562);
            f = randomChest(563);
            StartWorld({ &e });
            Play(5000);
            g_world.entities = { &f };
            if (both != 0)
                g_world.entities.push_back(&e);
            Play(3000);
            f.transform[2] += 2 * kMetre;
            e.transform[0] += 2 * kMetre;
            Play(1000);
            f.transform[1] += 100 * kMetre;
            e.transform[1] += 100 * kMetre;
            Play(20000);
            f.transform[1] -= 100 * kMetre;
            e.transform[1] -= 100 * kMetre;
            Play(20000);
            expect(both != 0 ? "two entities of one chest, moved" : "another id at once, then moved", 1, 1);
        }

        // A lock of another container nearby proves nothing.
        e = randomChest(562);
        e.rollFails = true;
        f = Container(kRandomChestName, 563, 3);
        f.random = f.hasRollLock = true;
        StartWorld({ &e, &f });
        g_world.otherLocks = 5;
        Play(20000);
        CHECK(g_world.lootsOf[562] == 0 && g_world.lootsOf[563] == 1, "only the chest that was rolled");

        // Two entities of one kind at the same place count as one chest, also before the first accept.
        e = randomChest(564);
        f = randomChest(565);
        StartWorld({ &e, &f });
        Play(20000);
        expect("two entities at one place", 1, 1);
        CHECK(TakeLines().size() == 1, "and one line");

        // Declined, not sent, offer changed after the accept, partly emptied: no second attempt.
        for (int kind = 0; kind < 5; ++kind)
        {
            e = randomChest(570);
            StartWorld({ &e });
            g_world.failAccept = kind == 1;
            g_world.failLoot = kind == 2;
            g_world.ignoreAccepts = kind == 0;
            g_world.bagRoom = kind == 4 ? 2 : 1000;
            while (g_handled.ChestCount() == 0)
                GameTick();
            if (kind == 3)
                SetOffer(e, 9, 1, 0); // offered again
            Play(8000);
            g_world.failAccept = g_world.failLoot = g_world.ignoreAccepts = false;
            g_world.bagRoom = 1000;
            e.transform[0] += 100 * kMetre;
            Play(15000);
            e.transform[0] -= 100 * kMetre;
            Play(60000);
            CHECK(g_world.acceptsOf[570] <= 1 && g_world.loots == (kind == 4 ? 1 : 0) && Bag(670) == (kind == 4 ? 2u : 0u),
                "case %d: %d accepts, %d loot events", kind, g_world.acceptsOf[570], g_world.loots);
            CHECK(TakeLines().size() == 1, "case %d: one line", kind);
        }

        // Never an accept: disabled, not offered, locked, without an Inventory, only found by another query.
        for (int kind = 0; kind < 7; ++kind)
        {
            e = randomChest(571);
            e.hasRollLock = true;
            e.offer[0x2E] = kind == 0 ? 1 : 0;
            e.offer[0x2D] = kind == 1 ? 0 : 1;
            e.hasLock = kind == 2;
            e.lock[0x3C] = 1;
            e.hasInventory = kind != 3;
            e.inInventory = kind < 4;
            e.inDol = kind == 4;
            e.inDead = kind == 5;
            e.inSetup = kind == 6;
            StartWorld({ &e });
            g_effective.store(0xF);
            Play(60000);
            expect("no accept", 0, 0);
            CHECK(g_handled.ChestCount() == 0, "case %d: not used up", kind);
        }
        // Without an Inventory after the accept: no loot event.
        for (int how = 0; how < 2; ++how)
        {
            e = randomChest(572);
            StartWorld({ &e });
            while (g_world.accepts == 0)
                GameTick();
            (how == 0 ? e.hasInventory : e.inInventory) = false;
            Play(30000);
            expect("Inventory gone after the accept", 1, 0);
        }
        g_effective.store(kRowChestsBit);

        // The lock query has to be complete: up to 64 locks, this chest's included.
        for (std::uint64_t others : { 0ull, 31ull, 63ull, 64ull, 65ull, 200ull })
        {
            e = randomChest(573);
            e.hasRollLock = true; // as if opened before
            StartWorld({ &e });
            g_world.otherLocks = others;
            Play(20000);
            const int want = others <= 63 ? 1 : 0;
            expect(want != 0 ? "complete lock list" : "too many locks", want, want);
            g_world.otherLocks = 0;
            Play(5000);
            expect("complete again", 1, 1);
        }
        // Too many only after the accept.
        e = randomChest(574);
        StartWorld({ &e });
        while (g_world.accepts == 0)
            GameTick();
        g_world.otherLocks = 64;
        Play(20000);
        g_world.otherLocks = 0;
        Play(60000);
        expect("too many locks after the accept", 1, 0);

        // Without the plan's lock check, or after a fault in this query, only row 4 is off.
        {
            static FakeEntity body, plant;
            for (int how = 0; how < 3; ++how)
            {
                e = how == 2 ? Container(kFixedChestName, 575, 2) : randomChest(575);
                body = Container(kCorpseName, 576, 2);
                plant = Entity(kPlantName, 577, 2);
                plant.inDol = plant.destroyOnLoot = true;
                StartWorld({ &e, &body, &plant });
                g_effective.store(0xF);
                g_passChecks.lockQuery = how != 0;
                g_world.faultOnHash = how != 0 ? LootPlan::kHashRandomLootLock : 0;
                Play(10000);
                CHECK(g_world.acceptsOf[575] == 0 && g_world.lootsOf[575] == 0 && g_world.lootsOf[576] == 1 && g_world.lootsOf[577] == 1,
                    "case %d: no chest event, rows 1 and 3 go on (%d, %d, %d)", how, g_world.acceptsOf[575], g_world.lootsOf[576],
                    g_world.lootsOf[577]);
                CHECK(g_lockQueryOff.load() == (how != 0 ? 1u : 0u) && g_passLatchedOff.load() == 0 &&
                        std::count(g_world.queried.begin(), g_world.queried.end(), LootPlan::kHashRandomLootLock) == (how != 0 ? 1 : 0) &&
                        g_world.cleanups == g_world.queries && g_world.cleanupMismatch == 0,
                    "case %d: asked at most once, every list released", how);
                g_world.faultOnHash = 0;
                g_passChecks.lockQuery = true;
                Play(5000);
                CHECK(g_world.acceptsOf[575] == (how == 0 ? 1 : 0), "a fault is final");
                g_lockQueryOff.store(0);
            }
            g_effective.store(kRowChestsBit);
        }

        // That fault ends the pass: no other event and no other query in it.
        {
            static FakeEntity plant;
            e = randomChest(579);
            plant = Entity(kPlantName, 580, 2);
            plant.inInventory = plant.inDol = true; // right after the chest, in the same query
            StartWorld({ &e, &plant });
            g_effective.store(0xF);
            g_world.faultOnHash = LootPlan::kHashRandomLootLock;
            RunPass(g_world.now, 1);
            CHECK(g_world.acceptEvents.empty() && g_world.queries == 2 && g_lockQueryOff.load() == 1, "nothing more in this pass (%d queries)",
                g_world.queries);
            RunPass(g_world.now + 100, 2);
            CHECK(g_world.acceptEvents.size() == 1 && g_world.queries == 5 && g_passLatchedOff.load() == 0, "the next one goes on");
            g_lockQueryOff.store(0);
            g_effective.store(kRowChestsBit);
        }

        // A full record: no event for a new chest.
        e = randomChest(578);
        StartWorld({ &e });
        for (int i = 0; i < HandledRecord::kChests; ++i)
        {
            const std::int64_t place[3] = { i * 2 * kMetre, 0, 0 };
            CHECK(g_handled.ClaimChest(100000u + i, 0, place, false) == kClaimOk, "fill");
        }
        Play(20000);
        expect("full record", 0, 0);
        CHECK(g_recordsFull.load() == 2u, "the worker is told");
        g_recordsFull.store(0);
        g_effective.store(0);
    }

    // Row 4 (9.10): 86 of the 87 random chests fall when the ground below them is gone, and can
    // slide. However the game loads such a chest again: one accept and one loot event.
    void TestMovedChests()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        SetUpPass();
        g_effective.store(kRowChestsBit);
        static FakeEntity e, f, g;
        const std::int64_t home[3] = { g_playerAt[0], g_playerAt[1], g_playerAt[2] };
        const auto leave = [&](std::uint32_t ms) {
            g_playerAt[0] += 300 * kMetre;
            Play(ms);
            g_playerAt[0] = home[0];
        };
        const auto move = [](FakeEntity& c, const std::int64_t* by, int steps) {
            for (int i = 0; i < steps; ++i)
            {
                for (int k = 0; k < 3; ++k)
                    c.transform[k] += by[k] / steps;
                if (steps > 1)
                    Play(100);
            }
        };
        struct Way
        {
            const char* name;
            int when;  // when it moves, see below
            int steps;
        };
        const Way ways[] = {
            { "moves slowly in reach, loaded again there", 0, 15 },
            { "moves at once in reach, loaded again there", 0, 1 },
            { "moves outside the radius, loaded again there", 1, 15 },
            { "moves at once outside the radius, loaded again there", 1, 1 },
            { "moves far from the player, loaded again there", 2, 1 },
            { "moved, loaded at its old place, moves again before it is in reach", 3, 1 },
            { "loaded at its old place, then moves outside the radius", 4, 1 },
            { "loaded at its old place, then moves far from the player", 5, 1 },
            { "moves between the accept and the loot event", 6, 5 },
            { "moves before the accept, loaded at its old place", 7, 1 },
            { "moves with nobody looking", 8, 1 },
        };
        for (const Way& way : ways)
        {
            // Straight down, or 1.2 m to the side as well.
            for (int slides = 0; slides < 2; ++slides)
            {
                // Another id, or the same one with another load count (entities placed in the world).
                for (int scene = 0; scene < 2; ++scene)
                {
                    if (way.when == 8 && slides != 0 && scene == 0)
                        continue; // documented: nobody saw the new place, and the id says nothing
                    // Its items and lock are kept, or everything starts again.
                    for (int kept = 0; kept < 2; ++kept)
                    {
                        const std::int64_t by[3] = { 0, -3 * kMetre / 2, slides != 0 ? 6 * kMetre / 5 : 0 };
                        std::uint32_t loads = 2;
                        const auto nextId = [&]() { return scene != 0 ? SceneId(17, loads++, 4242) : 600 + loads++; };
                        e = Container(kRandomChestName, nextId(), 2);
                        e.random = true;
                        const std::uint32_t firstItem = 100 + e.id;
                        const std::int64_t old[3] = { e.transform[0], e.transform[1], e.transform[2] };
                        StartWorld({ &e });
                        if (way.when == 7)
                        {
                            Play(100);
                            CHECK(g_world.accepts == 0, "not accepted yet");
                            move(e, by, way.steps);
                        }
                        else if (way.when == 6)
                        {
                            while (g_world.accepts == 0)
                                GameTick();
                            move(e, by, way.steps);
                        }
                        Play(5000);
                        CHECK(g_world.accepts == 1 && g_world.loots == 1 && Bag(firstItem) == 5, "%s: first visit %d/%d", way.name,
                            g_world.accepts, g_world.loots);
                        const int fills = e.defaultFills + e.rolls;
                        // As loaded again: a new entity with the same id rules.
                        const auto again = [&](FakeEntity& c, const std::int64_t* at) {
                            const FakeEntity before = c;
                            c = Container(kRandomChestName, nextId(), 0);
                            c.random = true;
                            std::memcpy(c.transform, at, sizeof(c.transform));
                            if (kept != 0)
                            {
                                std::memcpy(c.slots, before.slots, sizeof(c.slots));
                                c.slots[2] = Slot{ 777, 3, 0 }; // the player put this in
                                c.hasRollLock = before.hasRollLock;
                                c.defaultFills = before.defaultFills;
                            }
                        };
                        if (way.when == 0 || way.when == 3)
                        {
                            move(e, by, way.steps);
                            Play(300);
                        }
                        else if (way.when == 1)
                        {
                            g_playerAt[0] -= 3 * kMetre; // 5 m away, still in the box of the pass
                            move(e, by, way.steps);
                            Play(300);
                        }
                        else if (way.when == 2)
                        {
                            g_playerAt[0] += 50 * kMetre;
                            move(e, by, way.steps);
                            Play(300);
                        }
                        std::int64_t now[3] = { e.transform[0], e.transform[1], e.transform[2] };
                        g_world.entities.clear();
                        leave(15000);
                        if (way.when == 8)
                            for (int k = 0; k < 3; ++k)
                                now[k] += by[k];
                        if (way.when >= 3 && way.when <= 5)
                        {
                            again(e, old);
                            g_playerAt[0] -= 3 * kMetre;
                            g_world.entities = { &e };
                            Play(way.when == 3 ? 20 : 300);
                            if (way.when == 5)
                                g_playerAt[0] += 50 * kMetre;
                            move(e, by, way.steps);
                            Play(way.when == 3 ? 20 : 300);
                            std::memcpy(now, e.transform, sizeof(now));
                            if (way.when != 3)
                            {
                                g_world.entities.clear();
                                leave(15000);
                                again(e, now);
                            }
                            g_playerAt[0] = home[0];
                        }
                        else
                            again(e, way.when == 7 ? old : now);
                        g_world.entities = { &e };
                        Play(20000);
                        leave(15000);
                        Play(20000);
                        std::uint32_t items = 0;
                        for (const auto& entry : g_world.bag)
                            items += entry.second;
                        CHECK(g_world.accepts == 1 && g_world.loots == 1 && items == 6 && Bag(777) == 0 && fills == 3,
                            "%s, %s, %s, items %s: %d accepts, %d loot events, %u items", way.name, slides != 0 ? "slides" : "falls",
                            scene != 0 ? "scene id" : "new id", kept != 0 ? "kept" : "reset", g_world.accepts, g_world.loots, items);
                        CHECK(g_handled.ChestCount() <= 7, "%s: %d entries", way.name, g_handled.ChestCount()); // 1.9 m in steps
                    }
                }
            }
        }

        // It leaves the radius between the accept and the loot event, and is loaded again: nothing more.
        e = Container(kRandomChestName, 620, 3.9);
        e.random = true;
        StartWorld({ &e });
        while (g_world.accepts == 0)
            GameTick();
        e.transform[1] -= 2 * kMetre;
        Play(300);
        const std::int64_t below = e.transform[1];
        g_world.entities.clear();
        leave(15000);
        e = Container(kRandomChestName, 621, 3.9);
        e.random = true;
        e.transform[1] = below;
        g_world.entities = { &e };
        g_playerAt[0] += 2 * kMetre; // 2.8 m away
        Play(20000);
        g_playerAt[0] = home[0];
        CHECK(g_world.accepts == 1 && g_world.loots == 0, "out of reach after the accept, then loaded again: %d/%d", g_world.accepts,
            g_world.loots);

        // Many chests, also far away ones that are loaded. Each one near the player is looked at in
        // at most 3 passes (4 per pass), long before the record gets to it.
        {
            static FakeEntity close[12], distant[40];
            std::vector<FakeEntity*> all;
            StartWorld({});
            for (int i = 0; i < 40; ++i)
            {
                distant[i] = Container(kRandomChestName, 1000 + i, 100 + 3 * i);
                distant[i].random = true;
                all.push_back(&distant[i]);
                const std::uint16_t tmpl = static_cast<std::uint16_t>(FindTemplate(distant[i].guid) - LootTables::kTemplates);
                CHECK(g_handled.ClaimChest(distant[i].id, tmpl, distant[i].transform, false) == kClaimOk, "fill");
            }
            for (int i = 0; i < 12; ++i)
            {
                close[i] = Container(kRandomChestName, 700 + i, 0);
                close[i].random = true;
                close[i].transform[0] += (i % 4 - 2) * kMetre;
                close[i].transform[2] += (i / 4 - 1) * 5 * kMetre / 2;
                all.push_back(&close[i]);
            }
            g_world.entities = all;
            Play(20000);
            int looted = g_world.loots;
            CHECK(looted == g_world.accepts && looted >= 10, "%d of 12 looted", looted); // the others are out of the 4 m
            for (FakeEntity& c : close)
                c.transform[2] += 6 * kMetre / 5;
            const int passes = g_world.passes;
            while (g_world.passes < passes + 3)
                GameTick();
            for (FakeEntity& c : close)
            {
                c.id += 100;
                SetOffer(c, 1, 1, 0);
            }
            Play(20000);
            for (int i = 0; i < 12; ++i)
                CHECK(g_world.acceptsOf[700 + i] + g_world.acceptsOf[800 + i] <= 1, "chest %d: %d + %d accepts", i, g_world.acceptsOf[700 + i],
                    g_world.acceptsOf[800 + i]);
        }

        // Row 4 off while another row runs: the places are still kept. Only the pass can see this
        // one, the record has 40 others to look at.
        {
            static FakeEntity distant[40];
            std::vector<FakeEntity*> all;
            e = Container(kRandomChestName, 630, 2);
            e.random = true;
            StartWorld({ &e });
            Play(5000);
            g_effective.store(kRowCorpsesBit);
            for (int i = 0; i < 40; ++i)
            {
                distant[i] = Container(kRandomChestName, 1000 + i, 100 + 3 * i);
                const std::uint16_t tmpl = static_cast<std::uint16_t>(FindTemplate(distant[i].guid) - LootTables::kTemplates);
                CHECK(g_handled.ClaimChest(distant[i].id, tmpl, distant[i].transform, false) == kClaimOk, "fill");
                all.push_back(&distant[i]);
            }
            all.push_back(&e);
            g_world.entities = all;
            e.transform[2] += 6 * kMetre / 5;
            const int passes = g_world.passes;
            while (g_world.passes < passes + 2)
                GameTick();
            e.id = 631;
            SetOffer(e, 1, 1, 0);
            e.hasRollLock = false;
            g_effective.store(kRowChestsBit);
            Play(20000);
            CHECK(g_world.accepts == 1 && g_world.loots == 1, "moved while row 4 was off: %d/%d", g_world.accepts, g_world.loots);
        }

        // However many chests are nearby, only 4 per pass are read for this, in turn. Without a
        // handled chest, none is.
        {
            static FakeEntity nearby[20];
            for (int handled = 0; handled < 2; ++handled)
            {
                std::vector<FakeEntity*> all;
                for (int i = 0; i < 20; ++i)
                {
                    nearby[i] = Container(kRandomChestName, 700 + i, 0.1 * i);
                    all.push_back(&nearby[i]);
                }
                StartWorld(all);
                g_effective.store(kRowCorpsesBit);
                if (handled != 0)
                {
                    const std::int64_t place[3] = { 0, 0, 0 };
                    CHECK(g_handled.ClaimChest(1, 0, place, false) == kClaimOk, "one handled chest");
                }
                for (int round = 1; round <= 10; ++round)
                {
                    const int passes = g_world.passes;
                    while (g_world.passes == passes)
                        GameTick();
                    CHECK(g_world.transformReads == (handled != 0 ? 4 * round : 0), "pass %d: %d reads", round, g_world.transformReads);
                }
            }
            g_effective.store(kRowChestsBit);
        }

        // Its place can't be read for a while: the known ones stay, and the chest stays loaded.
        for (int moves = 0; moves < 2; ++moves)
        {
            e = Container(kRandomChestName, 640, 2);
            e.random = true;
            StartWorld({ &e });
            Play(5000);
            e.transform[2] += 6 * kMetre / 5;
            Play(1000);
            e.noTransform = true;
            Play(5000);
            g_world.entities.clear();
            leave(15000);
            f = Container(kRandomChestName, 641, 2);
            f.random = true;
            f.transform[2] = e.transform[2] - moves * 6 * kMetre / 5; // at the second or the first place
            g_world.entities = { &f };
            Play(20000);
            CHECK(g_world.accepts == 1 && g_world.loots == 1, "place unreadable for a while: %d/%d", g_world.accepts, g_world.loots);
        }

        // An id of a chest that has moved goes to another chest of its kind before the record sees
        // that it is gone. The places of the first one are not forgotten.
        e = Container(kRandomChestName, 650, 2);
        e.random = true;
        StartWorld({ &e });
        Play(5000);
        e.transform[2] += 6 * kMetre / 5;
        Play(1000);
        f = Container(kRandomChestName, 650, 40);
        f.random = true;
        g_world.entities = { &f };
        Play(5000);
        g = Container(kRandomChestName, 651, 2);
        g.random = true;
        g.transform[2] = e.transform[2];
        g_world.entities.push_back(&g);
        Play(20000);
        CHECK(g_world.accepts == 1 && g_world.loots == 1, "a reused id does not replace the places: %d/%d", g_world.accepts, g_world.loots);

        // Different chests: placed in the world with another index or part, above each other; chests
        // with fixed loot above each other; a new id to the side.
        for (int how = 0; how < 4; ++how)
        {
            const char* name = how == 2 ? kFixedChestName : kRandomChestName;
            e = Container(name, how < 2 ? SceneId(3, 1, 10) : 660, 2);
            f = Container(name, how == 0 ? SceneId(3, 1, 11) : how == 1 ? SceneId(4, 1, 10) : 661, 2);
            e.random = f.random = how != 2;
            f.transform[how == 3 ? 2 : 1] += 3 * kMetre / 2;
            StartWorld({ &e, &f });
            Play(10000);
            CHECK(g_world.accepts == 2 && g_world.loots == 2, "two chests, case %d: %d/%d", how, g_world.accepts, g_world.loots);
        }
        g_playerAt[0] = home[0];
        g_effective.store(0);
    }

    // Row 1 (9.10): a wild plant without an Inventory gives its items for every loot event until it
    // is gone. It gets at most one.
    void TestPlants()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        SetUpPass();
        g_effective.store(kRowGroundBit);
        static FakeEntity e;
        const auto plant = [](int removeTicks) {
            FakeEntity p = Entity(kPlantName, 700, 2);
            p.inDol = p.destroyOnLoot = true;
            p.removeTicks = removeTicks;
            return p;
        };
        e = plant(4);
        StartWorld({ &e });
        Play(3000);
        CHECK(g_world.accepts == 1 && g_world.loots == 1 && Bag(800) == 5 && g_handled.BodyCount() == 0, "control: one event, gone, forgotten");

        // A pause of any length at any moment before: one accept, one loot event.
        for (std::uint32_t pause : { 1000u, 6000u, 60000u })
        {
            for (int at = 0; at < 40; at += 2)
            {
                e = plant(4);
                StartWorld({ &e });
                for (int tick = 0; tick < 100; ++tick)
                {
                    if (tick == at || tick == at + 2 || tick == at + 9)
                        Pause(pause);
                    GameTick();
                }
                CHECK(g_world.accepts == 1 && g_world.loots == 1 && Bag(800) == 5, "plant, pauses of %u ms at tick %d: %d accepts, %d loot events",
                    pause, at, g_world.accepts, g_world.loots);
            }
        }

        // Pauses right after the loot event, however slow the removal: never the items twice.
        for (int removeTicks : { 4, 10, 60, 3600 })
        {
            for (std::uint32_t pause : { 600u, 11000u, 60000u })
            {
                for (int step = 1; step <= 7; step += 2)
                {
                    e = plant(removeTicks);
                    StartWorld({ &e });
                    while (g_world.loots == 0 && g_world.lootEvents.empty())
                        GameTick();
                    for (int i = 0; i < 40; ++i)
                    {
                        Pause(pause);
                        for (int k = 0; k < step; ++k)
                            GameTick();
                    }
                    // Away for more than 10 s, a menu, back again.
                    e.transform[0] += 100 * kMetre;
                    Play(12000);
                    e.transform[0] -= 100 * kMetre;
                    g_uiOpen.store(1);
                    Play(12000);
                    g_uiOpen.store(0);
                    Play(5000);
                    CHECK(g_world.accepts == 1 && g_world.loots == 1 && Bag(800) == 5, "removal %d ticks, pauses %u ms: %d loot events, %u items",
                        removeTicks, pause, g_world.loots, Bag(800));
                }
            }
        }
        // A declined plant is tried again at the next visit, as before: it got no loot event.
        e = plant(4);
        StartWorld({ &e });
        g_world.ignoreAccepts = true;
        Play(5000);
        g_world.ignoreAccepts = false;
        CHECK(g_world.accepts == 1 && g_world.loots == 0 && TakeLines().empty(), "no loot event without the accept, and no line");
        e.transform[0] += 100 * kMetre;
        Play(12000);
        e.transform[0] -= 100 * kMetre;
        Play(5000);
        CHECK(g_world.accepts == 2 && g_world.loots == 1 && Bag(800) == 5, "looted at the second visit");
        // A full bag: the plant stays, and gets no second event while it exists.
        e = plant(4);
        StartWorld({ &e });
        g_world.bagRoom = 2;
        Play(5000);
        g_world.bagRoom = 1000;
        e.transform[0] += 100 * kMetre;
        Play(12000);
        e.transform[0] -= 100 * kMetre;
        Play(20000);
        CHECK(g_world.loots == 1 && Bag(800) == 0 && EntityById(700) != nullptr, "left to the player");
        g_world.entities.clear();
        Play(1000);
        e = plant(4);
        g_world.entities = { &e };
        Play(5000);
        CHECK(g_world.loots == 2 && Bag(800) == 5, "once the game says it is gone, a new plant is a new plant");
        g_effective.store(0);
    }

    // The two logged situations of build d2c751a, and hours of play.
    void TestReplays()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        SetUpPass();
        g_effective.store(kRowCorpsesBit);
        const auto totals = [](int row, std::uint32_t* out) {
            out[0] = g_rowTotals[row].found.load();
            out[1] = g_rowTotals[row].accepts.load();
            out[2] = g_rowTotals[row].sent.load();
            out[3] = ResultSum(row);
            out[4] = g_rowTotals[row].results[kResEmpty].load();
        };
        std::uint32_t a[5], b[5];

        // 17:17:53Z to 17:19:23Z: corpses found 9 -> 13, accepts 7 -> 11, sent 10 -> 24 or so, 7 of
        // them without a result. One body without an offer and emptied bodies that stay fit that: the
        // first got up to 10 bypass events, the others up to 10 repeats each.
        {
            static FakeEntity bodies[5];
            bodies[0] = Creature(kCreatureName, 801, 1);
            bodies[0].hasOffer = false;
            bodies[0].setupTicks = 0;
            for (int i = 1; i < 5; ++i)
            {
                bodies[i] = Creature(kCreatureName, 801 + i, 1.0 + i);
                bodies[i].destroyOnLoot = i < 3; // two go, two stay without +0x2E
            }
            totals(2, a);
            StartWorld({ &bodies[0], &bodies[1], &bodies[2], &bodies[3], &bodies[4] });
            Play(90000);
            totals(2, b);
            CHECK(b[0] - a[0] == 5 && b[1] - a[1] == 4 && b[2] - a[2] == 4 && b[3] - a[3] == 4 && b[4] - a[4] == 4,
                "corpses: found %u, accepts %u, sent %u, results %u, all empty %u", b[0] - a[0], b[1] - a[1], b[2] - a[2], b[3] - a[3],
                b[4] - a[4]);
            CHECK(g_world.lootsOf[801] == 0 && g_world.bypasses == 0, "the body without an offer gets nothing");
            for (std::uint32_t id = 802; id <= 805; ++id)
                CHECK(g_world.lootsOf[id] == 1 && Bag(100 + id) == 5 && Bag(50000 + id) == 1, "body %u: one event, all items once", id);
            int lines = 0;
            for (const AttemptLine& line : TakeLines())
                lines += line.result == kResEmpty && line.loots == 1 && line.info.bypassByte == 0 && line.info.lock == kLockYes &&
                        line.before[0] == 5 && line.before[1] == 1 && line.after[0] == 0 && line.resultTick > line.info.lootTick &&
                        line.info.lootTick >= line.info.acceptTick + 3 ? 1 : 0;
            CHECK(lines == 4, "four attempt lines, each with its result (%d)", lines);
        }

        // Up to 17:14:01Z: chests found 3, accepts 4, sent 4; one check was lost when the backpack
        // opened. The player stays near, so the old cooldown of 10 s ended.
        {
            static FakeEntity chests[3];
            for (int i = 0; i < 3; ++i)
            {
                chests[i] = Container(kRandomChestName, 811 + i, 1.0 + i);
                chests[i].random = true;
            }
            g_effective.store(kRowChestsBit);
            totals(3, a);
            const std::uint32_t dropped = g_rowTotals[3].results[kResDropped].load();
            StartWorld({ &chests[0], &chests[1], &chests[2] });
            while (g_world.loots < 3)
                GameTick();
            chests[2].slots[0] = Slot{ 999, 1, 0 }; // not all gone at once
            g_uiOpen.store(1); // the backpack
            Play(5000);
            g_uiOpen.store(0);
            Play(120000);
            totals(3, b);
            CHECK(b[0] - a[0] == 3 && b[1] - a[1] == 3 && b[2] - a[2] == 3 && b[3] - a[3] == 3, "chests: found %u, accepts %u, sent %u, results %u",
                b[0] - a[0], b[1] - a[1], b[2] - a[2], b[3] - a[3]);
            CHECK(g_rowTotals[3].results[kResDropped].load() > dropped, "the lost check is counted");
            for (std::uint32_t id = 811; id <= 813; ++id)
                CHECK(g_world.acceptsOf[id] == 1 && g_world.lootsOf[id] == 1 && Bag(100 + id) == 5 && Bag(50000 + id) == 1, "chest %u: once", id);
            CHECK(Bag(999) == 0 && TakeLines().size() == 3, "nothing is tried again; one line each");
        }

        // Hours of play: 3,000 bodies and 1,500 chests, a few at a time, with pauses and menus. Every
        // one is looted exactly once; nothing fills up.
        {
            g_effective.store(kRowCorpsesBit | kRowChestsBit);
            StartWorld({});
            g_recordsFull.store(0);
            static FakeEntity place[3];
            int most = 0;
            std::uint32_t next = 0;
            bool once = true;
            const std::int64_t startX = g_playerAt[0];
            for (int round = 0; round < 1500; ++round)
            {
                g_playerAt[0] += 2 * kMetre;
                for (int i = 0; i < 3; ++i)
                {
                    const std::uint32_t id = 1000 + next++ % 60; // ids are used again after a minute
                    place[i] = i == 2 ? Container(kRandomChestName, id, 2) : Creature(kCreatureName, id, 1.0 + i);
                    place[i].random = true;
                    place[i].destroyOnLoot = i == 1; // the first body stays
                }
                g_world.entities = { &place[0], &place[1], &place[2] };
                const int before = g_world.loots;
                if (round % 100 == 50)
                    Pause(30000);
                if (round % 100 == 70)
                {
                    g_uiOpen.store(1);
                    Play(2000);
                    g_uiOpen.store(0);
                }
                Play(3000);
                once = once && g_world.loots == before + 3;
                most = (std::max)(most, g_handled.BodyCount());
            }
            g_playerAt[0] = startX;
            std::uint32_t items = 0;
            for (const auto& entry : g_world.bag)
                items += entry.second;
            CHECK(once && g_world.loots == 4500 && g_world.accepts == 4500 && items == 4500 * 6, "%d accepts, %d loot events, %u items",
                g_world.accepts, g_world.loots, items);
            CHECK(most <= 20 && g_handled.ChestCount() == 1500 && g_recordsFull.load() == 0, "at most %d bodies in the record, %d chests", most,
                g_handled.ChestCount());
            std::printf("long session: %d passes, %d loot events, at most %d bodies and %d chests in the record\n", g_world.passes,
                g_world.loots, most, g_handled.ChestCount());
        }
        g_effective.store(0);
    }

    void TestPassFault()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        SetUpPass();
        static FakeEntity e;
        // A fault in one of the other queries switches the whole pass off and still releases the list.
        e = Container(kCorpseName, 900, 2);
        StartWorld({ &e });
        g_world.faultOnHash = LootPlan::kHashInventory;
        g_effective.store(kRowCorpsesBit);
        g_passEnabled.store(1);
        const std::uint32_t faults = g_passFaults.load();
        RunPass(g_world.now, 1);
        CHECK(g_passEnabled.load() == 0 && g_passFaults.load() == faults + 1 && g_world.cleanups == 1, "fault -> pass off, list released");
        CHECK(g_passLatchedOff.load() == 1 && g_lockQueryOff.load() == 0, "R2-3: a pass fault latches the pass off");
        // So does one in hasComponent, for a body or a chest. No event comes from it.
        for (const char* name : { kCorpseName, kFixedChestName })
        {
            e = Container(name, 901, 2);
            StartWorld({ &e });
            g_world.hasFault = true;
            g_effective.store(kRowCorpsesBit | kRowChestsBit);
            g_passLatchedOff.store(0);
            const std::uint32_t before = g_passFaults.load();
            RunPass(g_world.now, 1);
            CHECK(g_passFaults.load() == before + 1 && g_passLatchedOff.load() == 1 && g_world.acceptEvents.empty() && g_world.queries == 1 &&
                    g_world.cleanups == 1 && g_rightsOff.load() == 0,
                "%s: hasComponent faults", name);
        }
        StartWorld({});
        g_effective.store(0);
        g_passChecks = PassChecks{};
    }

    // ---- local player rule (2.5) ----

    void TestLocalPlayer()
    {
        using namespace LootRuntime;
        static PlayerRing ring;
        ring.Clear();
        const std::int64_t M = 1ll << 32;
        const std::int64_t a[3] = { 10 * M, 0, 0 }, b[3] = { 50 * M, 0, 0 }, mini[3] = { 11 * M, 0, 0 };
        const std::int64_t distant[3] = { 100 * M, 0, 0 };
        // Evidence of one verified minimap sample (id 0: none). World 1, world changes detected.
        auto sample = [](std::uint32_t id, const std::int64_t* pos, bool fresh = true) {
            LocalEvidence e;
            e.id = id;
            e.pos = pos;
            e.fresh = fresh;
            e.world = 1;
            e.worldTracked = true;
            return e;
        };
        LocalHistory h;
        LocalResult r = IdentifyLocalPlayer(ring, 1000, sample(5, mini), h);
        CHECK(r.mode == kLocalUnknown && r.localId == 0 && !r.notIdentified, "no player yet");

        // Solo, normal start.
        ring.Record(5, 1000, a);
        r = IdentifyLocalPlayer(ring, 1500, sample(0, nullptr, false), h);
        CHECK(r.mode == kLocalSolo && r.localId == 0 && r.notIdentified, "one player, no sample yet: solo, but nobody is taken");
        r = IdentifyLocalPlayer(ring, 1500, sample(5, mini), h);
        CHECK(r.mode == kLocalSolo && r.localId == 5 && r.proof == kProofId && h.posProven && h.idProven && std::fabs(r.matchDistance - 1.0) < 1e-9,
            "solo: our id -> identified; the 3 m match confirms the scale and the id numbering");
        ring.Record(5, 4000, a);
        r = IdentifyLocalPlayer(ring, 4100, sample(5, mini, false), h);
        CHECK(r.localId == 5 && r.proof == kProofHeld && !r.notIdentified, "solo: kept in this world while the feed has a gap");
        ring.Record(5, 600000, a);
        r = IdentifyLocalPlayer(ring, 600100, sample(5, mini, false), h);
        CHECK(r.localId == 5, "... of any length (pause, cut scene)");
        LocalEvidence untracked = sample(5, mini, false);
        untracked.worldTracked = false;
        r = IdentifyLocalPlayer(ring, 600100, untracked, h);
        CHECK(r.localId == 0 && r.notIdentified, "world changes not detected: not kept longer than 10 s");
        h.identifiedTick = 600100 - kUntrackedHoldMs + 100;
        r = IdentifyLocalPlayer(ring, 600100, untracked, h);
        CHECK(r.localId == 5, "... but for 10 s");
        const std::int64_t lag[3] = { 25 * M, 0, 0 };
        r = IdentifyLocalPlayer(ring, 600200, sample(5, lag), h);
        CHECK(r.localId == 5, "solo: 15 m of camera lag does not pause");
        r = IdentifyLocalPlayer(ring, 600300, sample(5, distant), h);
        CHECK(r.mode == kLocalSolo && r.localId == 0 && r.notIdentified, "our id 90 m away from our sample: nobody");
        {
            LocalHistory unproven;
            r = IdentifyLocalPlayer(ring, 600300, sample(5, distant), unproven);
            CHECK(r.localId == 5 && !unproven.posProven, "an unproven position scale never pauses solo (O5)");
        }

        // R2-1: whatever the host does, a guest alone is never taken.
        ring.Clear();
        ring.Record(6, 700000, b);
        struct Case { LocalEvidence e; const char* what; };
        const std::int64_t nearB[3] = { 51 * M, 0, 0 };
        const Case guestCases[] = {
            { sample(0, nullptr, false), "no sample at all (minimap absent)" },
            { sample(5, mini, false), "the host's old sample (loading screen)" },
            { sample(5, nearB, false), "an old sample right next to the guest" },
            { sample(5, mini), "a fresh sample elsewhere" },
            { sample(5, nearB), "a fresh sample of the host 1 m from the guest" },
            { sample(0, nearB), "a fresh position without a verified id, 1 m from the guest" },
        };
        for (const Case& c : guestCases)
        {
            for (int known = 0; known < 3; ++known) // 0: first player of the process, 1: new world, 2: after the host was identified
            {
                LocalHistory hist;
                if (known != 0)
                {
                    hist.posProven = hist.idProven = true;
                    hist.world = known == 1 ? 7 : 1;
                    hist.localId = known == 1 ? 6 : 5; // known 1: the guest's id was the host's in the old world
                    hist.identifiedTick = 699990;
                }
                r = IdentifyLocalPlayer(ring, 700100, c.e, hist);
                CHECK(r.localId == 0 && r.notIdentified && hist.localId != 6, "guest alone, %s (case %d): nobody (got %u)", c.what, known, r.localId);
            }
        }
        h = LocalHistory{};
        h.world = 1;
        h.localId = 5;
        h.identifiedTick = 600000;
        r = IdentifyLocalPlayer(ring, 700100, sample(0, nullptr, false), h);
        CHECK(r.refusedSwitch, "another player than the identified one: reported as a refused switch");
        ring.Record(6, 750000, b);
        r = IdentifyLocalPlayer(ring, 750100, sample(6, b), h);
        CHECK(r.localId == 6 && !r.notIdentified, "only our own new id switches the identity");
        LocalEvidence contradiction = sample(9, b);
        r = IdentifyLocalPlayer(ring, 750200, contradiction, h);
        CHECK(r.localId == 0 && r.notIdentified, "a fresh sample naming another player beats a kept identity at once (no grace)");

        // New world (local -> local): the identity goes, the proofs about the minimap data stay.
        h = LocalHistory{};
        ring.Clear();
        ring.Record(5, 800000, a);
        r = IdentifyLocalPlayer(ring, 800010, sample(5, mini), h);
        CHECK(r.localId == 5, "world 1: id 5");
        LocalEvidence world2 = sample(5, mini, false);
        world2.world = 2;
        ring.Record(5, 820000, a);
        r = IdentifyLocalPlayer(ring, 820010, world2, h);
        CHECK(r.localId == 0 && r.notIdentified && h.localId == 0 && h.idProven && h.posProven,
            "world 2, same id, no fresh sample: not carried over");
        world2 = sample(1, mini);
        world2.world = 2;
        ring.Clear();
        ring.Record(1, 821000, a);
        r = IdentifyLocalPlayer(ring, 821010, world2, h);
        CHECK(r.localId == 1 && r.proof == kProofId, "world 2: the new id is proven with one sample");

        // Host with guests.
        ring.Clear();
        h = LocalHistory{};
        ring.Record(5, 30000, a);
        ring.Record(6, 30000, b);
        r = IdentifyLocalPlayer(ring, 30050, sample(5, distant), h);
        CHECK(r.mode == kLocalHost && r.localId == 0 && r.notIdentified && r.playersSeen == 2, "host: our id alone is not enough before it was confirmed once");
        r = IdentifyLocalPlayer(ring, 30100, sample(5, mini), h);
        CHECK(r.localId == 5 && h.idProven, "host: our id within 3 m of our sample -> confirmed and identified");
        const std::int64_t guestNear[3] = { 12 * M, 0, 0 };
        ring.Record(6, 30200, guestNear);
        r = IdentifyLocalPlayer(ring, 30250, sample(5, mini), h);
        CHECK(r.localId == 5, "host: a guest next to us changes nothing");
        r = IdentifyLocalPlayer(ring, 30300, sample(0, nullptr, false), h);
        CHECK(r.localId == 5 && r.grace, "host: 1 s of grace without a sample");
        r = IdentifyLocalPlayer(ring, 31400, sample(0, nullptr, false), h);
        CHECK(r.localId == 0 && r.notIdentified, "host: then nobody (a guest's world goes on)");
        r = IdentifyLocalPlayer(ring, 31400, sample(5, mini), h);
        CHECK(r.localId == 5, "host: back with the next sample");
        ring.Record(6, 34000, b);
        r = IdentifyLocalPlayer(ring, 34100, sample(0, nullptr, false), h);
        CHECK(r.mode == kLocalHost && r.localId == 0 && r.notIdentified && r.playersSeen == 1, "F2: host on a loading screen, only the guest runs: nobody");
        ring.Clear();
        ring.Record(5, 36000 + kMultiWindowMs, a);
        r = IdentifyLocalPlayer(ring, 36100 + kMultiWindowMs, sample(5, mini), h);
        CHECK(r.mode == kLocalSolo && r.localId == 5, "10 min after the guest left: solo");
        LocalEvidence conflict = sample(5, mini);
        conflict.worldConflict = true;
        r = IdentifyLocalPlayer(ring, 36150 + kMultiWindowMs, conflict, h);
        CHECK(r.worldConflict && r.localId == 0 && r.notIdentified, "world conflict: nobody, even with our id");
        // The worker's clock may be a little behind the hook's.
        ring.Clear();
        ring.Record(5, 50010, a);
        r = IdentifyLocalPlayer(ring, 50000, sample(5, mini), h);
        CHECK(r.playersSeen == 1 && r.localId == 5, "a ring entry 10 ms newer than the worker's clock is current");

        // R2-4: the ring.
        CHECK(std::fabs(FixedDistance(a, mini) - 1.0) < 1e-9, "fixed-point distance");
        ring.Clear();
        static_assert(PlayerRing::kSlots >= 16, "ring holds a full 16-player server");
        for (std::uint32_t id = 1; id <= 16; ++id)
            ring.Record(id, 2000 + id, a);
        int live = 0;
        for (int i = 0; i < PlayerRing::kSlots; ++i)
            live += ring.id[i].load() != 0 ? 1 : 0;
        CHECK(live == 16 && ring.evictions.load() == 0 && !ring.Overflowed(2100), "16 players: no eviction");
        bool allKept = true;
        for (std::uint32_t id = 1; id <= 16; ++id)
            allKept = allKept && [&] { for (int i = 0; i < PlayerRing::kSlots; ++i) if (ring.id[i].load() == id) return true; return false; }();
        CHECK(allKept, "every one of 16 players stays known (IsOtherPlayer)");
        // R2-4: a 17th id 3 s later evicts a player seen 3 s ago: fail closed.
        ring.Record(17, 5000, a);
        CHECK(ring.evictions.load() == 1 && ring.Overflowed(5000) && ring.Overflowed(5000 + kMultiWindowMs - 1) &&
                !ring.Overflowed(5000 + kMultiWindowMs) && ring.Overflowed(4995),
            "fresh eviction latches the overflow for 10 min (also for a clock 5 ms behind)");
        {
            LocalHistory hist;
            r = IdentifyLocalPlayer(ring, 5100, sample(3, a), hist);
            CHECK(r.ringOverflow && r.notIdentified && r.localId == 0 && r.mode == kLocalHost, "ring overflow: nobody identified, even with our id");
        }
        ring.StartWorld();
        live = 0;
        for (int i = 0; i < PlayerRing::kSlots; ++i)
            live += ring.id[i].load() != 0 || ring.tick[i].load() != 0 ? 1 : 0;
        CHECK(live == 0 && ring.Overflowed(5100) && ring.evictions.load() == 1, "a new world empties the ring but keeps the overflow latch");
        ring.Clear();
        CHECK(!ring.Overflowed(5100) && ring.evictions.load() == 0, "Clear resets the overflow");
        for (std::uint32_t id = 1; id <= 16; ++id)
            ring.Record(id, 2000, a);
        ring.Record(17, 2000 + kRingFreshEvictMs + 1, a);
        CHECK(ring.evictions.load() == 1 && !ring.Overflowed(2000 + kRingFreshEvictMs + 1), "evicting a player unseen for > 10 s is no overflow");

        // Mined drops with other players around: only their distance to the item counts.
        {
            const std::int64_t others[2][3] = { { 16 * M, 0, 0 }, { -40 * M, 0, 0 } };
            const std::int64_t near_[3] = { M, 0, 0 }, limit[3] = { 0, 0, 0 }, beyond[3] = { M - 1, 0, 0 }, second[3] = { -30 * M, 5 * M, 0 };
            CHECK(OtherPlayerNear(near_, others, 2), "15 m from the other player: left to the game");
            CHECK(!OtherPlayerNear(limit, others, 2) && !OtherPlayerNear(beyond, others, 2), "farther than 15 m from both: extended");
            CHECK(OtherPlayerNear(second, others, 2) && !OtherPlayerNear(second, others, 1), "each of them counts");
            CHECK(!OtherPlayerNear(near_, others, 0), "solo: no other players");
        }
    }

    // ---- mode machine (9.9): replays through the worker's own code ----

    // A game session on a fake clock, sampled like the worker (50 ms steps): the calls of both
    // worlds as they reach the wrapper, the ring and the minimap's evidence.
    struct Session
    {
        LootRuntime::ModeMachine machine;
        LootRuntime::PlayerRing ring;
        LootRuntime::ModeInputs in;
        LootRuntime::ModeDecision d;
        std::int64_t pos[3] = { 100ll << 32, 0, 0 };
        std::int64_t guestPos[3] = { 140ll << 32, 0, 0 };
        std::uint32_t hostId = 1, guestId = 0; // 0 = no guest
        bool sampleFeed = false;               // the minimap has our player
        int clientSteps = 0, soloSteps = 0, hostSteps = 0, unknownSteps = 0, changes = 0;
        std::uint32_t lastClientAt = 0;        // first step (ms) of the current client run
        LONG lastMode = 0;

        explicit Session(std::uint32_t start)
        {
            in.now = start;
            in.local.world = 0;
            in.local.worldTracked = true;
            Step();
            ResetStats();
        }

        void ResetStats()
        {
            clientSteps = soloSteps = hostSteps = unknownSteps = changes = 0;
            lastMode = d.mode;
        }

        void Step()
        {
            in.local.id = sampleFeed ? hostId : 0;
            in.local.pos = sampleFeed ? pos : nullptr;
            in.local.fresh = sampleFeed;
            d = machine.Step(in, ring);
            clientSteps += d.mode == EmbervaleLoot::kModeClient ? 1 : 0;
            soloSteps += d.mode == EmbervaleLoot::kModeSolo ? 1 : 0;
            hostSteps += d.mode == EmbervaleLoot::kModeHost ? 1 : 0;
            unknownSteps += d.mode == EmbervaleLoot::kModeUnknown ? 1 : 0;
            changes += d.mode != lastMode ? 1 : 0;
            lastMode = d.mode;
        }

        void Server(std::uint32_t calls = 3)
        {
            in.serverCalls += calls;
            if (hostId != 0)
                ring.Record(hostId, in.now, pos);
            if (guestId != 0)
                ring.Record(guestId, in.now, guestPos);
        }

        // ms of play in 50 ms steps.
        void Run(std::uint32_t ms, bool server, bool client, std::uint32_t step = 50)
        {
            for (std::uint32_t t = 0; t < ms; t += step)
            {
                in.now += step;
                if (server)
                    Server();
                if (client)
                    in.clientCalls += 3;
                Step();
            }
        }

        void NewServerWorld()
        {
            ++in.local.world;
            ring.StartWorld();
        }
    };

    void TestModeMachine()
    {
        using namespace LootRuntime;
        using namespace EmbervaleLoot;
        std::printf("mode machine\n");

        // Evidence 3 and 4: local world, both kinds of calls, then the offline pause (System Menu)
        // for more than two minutes; the minimap keeps its heartbeat and, for a while, a position.
        {
            Session s(0xFFFF0000u); // the clock wraps during the session
            CHECK(s.d.mode == kModeUnknown && s.d.waiting, "nothing seen yet: unknown, the menu shows the hint");
            s.in.now += 31000;      // loading: minimap position first, no calls (11:59:46, rule 2 said client)
            s.sampleFeed = true;
            s.Step();
            CHECK(s.d.mode == kModeUnknown, "a minimap position without any call says nothing");
            s.NewServerWorld();
            s.Run(60, true, true);
            CHECK(s.d.mode == kModeSolo && s.d.localId == 1 && !s.d.unidentified && !s.d.waiting, "first calls: solo and identified at once");
            s.ResetStats();
            s.Run(17000, true, true);
            CHECK(s.soloSteps == 340 && s.changes == 0, "both worlds call at 60 Hz: solo, never anything else");
            // Both stop together. The feed goes stale too.
            s.Run(1000, false, false);
            CHECK(!s.d.waiting, "a 1 s gap is no pause");
            s.sampleFeed = false;
            s.Run(150000, false, false);
            CHECK(s.clientSteps == 0 && s.unknownSteps == 0 && s.changes == 0 && s.d.mode == kModeSolo && s.d.waiting && !s.d.unidentified,
                "150 s offline pause: still solo, only the hint changes");
            s.Run(50, true, true);
            CHECK(s.d.mode == kModeSolo && s.d.localId == 1 && s.d.who.proof == kProofHeld && !s.d.waiting, "unpaused: working in the first step (50 ms)");
            s.sampleFeed = true;
            s.Run(50, true, true);
            CHECK(s.d.localId == 1 && s.d.who.proof == kProofId, "... and proven again with the next sample");
        }

        // An hour of pause with the client's calls resuming first (3578 ms ages were measured with
        // the menu already closed; both worlds then resumed together).
        {
            Session s(1000);
            s.NewServerWorld();
            s.sampleFeed = true;
            s.Run(60000, true, true);
            for (int pause = 0; pause < 30; ++pause)
            {
                s.Run(200, false, true);       // the client's last calls before each pause
                s.in.now += pause == 0 ? 3600000 : 5000;
                s.Step();
                s.Run(1500, false, true);      // the server's first call 1.5 s late
                s.Run(2000, true, true);
            }
            CHECK(s.clientSteps == 0 && s.unknownSteps == 0 && s.changes == 1, "pauses of any length and count: never client (changes %d)", s.changes);
            // The worker itself stalls: many calls of both kinds in one step.
            s.in.now += 30000;
            s.Server(1800);
            s.in.clientCalls += 1800;
            s.Step();
            CHECK(s.d.mode == kModeSolo && s.d.localId == 1, "30 s worker stall: the server calls win");
            // A server stall with the client still predicting, without any quiet gap.
            s.Run(20000, false, true);
            CHECK(s.d.mode == kModeSolo, "20 s server stall without a gap: still solo");
            s.Run(50, true, false);
            CHECK(s.d.mode == kModeSolo && s.machine.ClientOnlyMs() == 0, "one server call clears the client-only time");
        }

        // Ten minutes of solo play with the world map and menus opened (evidence is recorded with
        // them open, so the steps look the same), and the client world calling first at world start.
        {
            Session s(5000);
            s.Run(4000, false, true);
            CHECK(s.d.mode == kModeUnknown && s.clientSteps == 0, "client world first, 4 s: still unknown");
            s.NewServerWorld();
            s.sampleFeed = true;
            s.Run(50, true, true);
            CHECK(s.d.mode == kModeSolo && s.d.localId == 1, "then the server's first call: solo within 50 ms");
            s.ResetStats();
            s.Run(600000, true, true);
            CHECK(s.soloSteps == 12000 && s.changes == 0, "10 min of both at 60 Hz: solo all the time");
            Session wrap(5000);
            wrap.in.serverCalls = 0xFFFFFFF0u;
            wrap.in.clientCalls = 0xFFFFFFF8u;
            wrap.Step();
            wrap.NewServerWorld();
            wrap.sampleFeed = true;
            wrap.Run(3000, true, true);
            wrap.ResetStats();
            wrap.Run(3000, true, true);
            CHECK(wrap.changes == 0 && wrap.d.mode == kModeSolo && wrap.in.serverCalls < 1000, "both counters wrap: no change");
        }

        // Hosting: guests keep the server running while the host loads.
        {
            Session s(1000);
            s.NewServerWorld();
            s.sampleFeed = true;
            s.guestId = 2;
            s.Run(5000, true, true);
            CHECK(s.d.mode == kModeHost && s.d.localId == 1 && s.d.who.playersSeen == 2, "host with a guest: host, we are player 1");
            s.ResetStats();
            s.guestPos[0] = s.pos[0] + (1ll << 32); // 1 m from us
            s.Run(5000, true, true);
            CHECK(s.hostSteps == 100 && s.d.localId == 1, "a guest 1 m away changes nothing");
            // Loading screen of the host: only the guest's server calls, no client calls, the sample old.
            s.hostId = 0;
            s.sampleFeed = false;
            s.Run(30000, true, false);
            CHECK(s.hostSteps == 700 && s.changes == 0 && s.d.mode == kModeHost && s.d.localId == 0 && s.d.unidentified,
                "host loading for 30 s: still host, the guest is never taken");
            s.hostId = 1;
            s.sampleFeed = true;
            s.Run(50, true, true);
            CHECK(s.d.localId == 1 && !s.d.unidentified, "host back: identified in one step");
            CHECK(s.clientSteps == 0, "never client");
        }

        // Remote server: client after 5 s of play, and then nothing moves it, whatever the gaps.
        {
            Session s(1000);
            s.sampleFeed = true; // the minimap works there too
            s.Run(4000, false, true);
            CHECK(s.d.mode == kModeUnknown, "4 s of client calls: not decided yet");
            s.Run(1500, false, true);
            CHECK(s.d.mode == kModeClient && !s.d.unidentified && s.d.localId == 0, "then client, and nobody is identified");
            s.ResetStats();
            // Evidence 6: calls with gaps of seconds to a minute, for 10 minutes.
            const std::uint32_t gaps[] = { 3100, 400, 12000, 5000, 60000, 250, 9000, 3500, 20000, 800 };
            std::uint32_t played = 0;
            for (int i = 0; played < 600000; ++i)
            {
                const std::uint32_t gap = gaps[i % 10];
                s.Run(gap, false, false);
                s.Run(150, false, true);
                played += gap + 150;
            }
            CHECK(s.unknownSteps == 0 && s.changes == 0 && s.d.mode == kModeClient && s.d.localId == 0,
                "10 min of sporadic calls: client all the time (%d changes)", s.changes);
        }
        {
            // Sporadic from the start: decided in bounded time, no flapping.
            Session s(1000);
            std::uint32_t decided = 0;
            for (std::uint32_t t = 0; t < 600000; t += 4050)
            {
                s.Run(4000, false, false);
                s.Run(50, false, true);
                if (decided == 0 && s.d.mode == kModeClient)
                    decided = t;
            }
            CHECK(decided != 0 && decided <= 30000 && s.changes == 1, "one call every 4 s: client after %u ms, one change", decided);
        }

        // Evidence 1: remote server -> local world -> remote server -> local world, one process.
        {
            Session s(1000);
            s.sampleFeed = true;
            s.hostId = 3; // our id on that server
            s.Run(60000, false, true);
            CHECK(s.d.mode == kModeClient, "remote server: client");
            s.sampleFeed = false;
            s.Run(40000, false, false); // lobby and loading
            CHECK(s.d.mode == kModeClient, "lobby: kept");
            s.hostId = 1;
            s.NewServerWorld();
            s.Run(50, true, false);
            CHECK(s.d.mode == kModeSolo && s.d.localId == 0 && s.d.unidentified, "local world, first server call: no longer client (50 ms), nobody taken yet");
            s.sampleFeed = true;
            s.Run(50, true, true);
            CHECK(s.d.mode == kModeSolo && s.d.localId == 1 && !s.d.unidentified, "... and identified with the first sample");
            s.ResetStats();
            s.Run(120000, true, true);
            CHECK(s.changes == 0, "local world: stable");
            s.sampleFeed = false;
            s.Run(40000, false, false);
            s.sampleFeed = true;
            s.hostId = 3;
            s.ResetStats();
            s.Run(9000, false, true);
            CHECK(s.d.mode == kModeSolo, "remote again, 9 s: not decided yet (the hooks have no server call to act in)");
            s.Run(2000, false, true);
            CHECK(s.d.mode == kModeClient && s.changes == 1, "remote again: client after about 10 s of play, one change");
            s.sampleFeed = false;
            s.Run(40000, false, false);
            s.hostId = 1;
            s.guestId = 0;
            s.NewServerWorld();
            s.sampleFeed = true;
            s.Run(100, true, true);
            CHECK(s.d.mode == kModeSolo && s.d.localId == 1, "local world again");

            // Local -> local with another id, and a new world while nobody is seen.
            s.sampleFeed = false;
            s.Run(30000, false, false);
            s.NewServerWorld();
            s.Step();
            CHECK(s.d.mode == kModeUnknown && s.d.localId == 0, "a new world before its first identification: unknown");
            s.hostId = 2;
            s.Run(50, true, true);
            CHECK(s.d.mode == kModeSolo && s.d.unidentified, "new world, no sample: solo, nobody taken");
            s.sampleFeed = true;
            s.Run(50, true, true);
            CHECK(s.d.localId == 2, "... our new id with the first sample");
        }

        // Without any gap after a server world (no known case): client only after a minute.
        {
            Session s(1000);
            s.NewServerWorld();
            s.sampleFeed = true;
            s.Run(5000, true, true);
            s.Run(58000, false, true);
            CHECK(s.d.mode == kModeSolo, "58 s without a gap: kept");
            s.Run(3000, false, true);
            CHECK(s.d.mode == kModeClient && s.machine.History().localId == 0, "after 60 s: client, the identity is gone");
            s.sampleFeed = false;
            s.Run(50, true, true);
            CHECK(s.d.mode == kModeSolo && s.d.localId == 0 && s.d.unidentified, "server again: the same world needs a new proof");
        }

        // Worker restart (Unload/Load): old counts are no evidence, the identity is gone.
        {
            Session s(1000);
            s.NewServerWorld();
            s.sampleFeed = true;
            s.Run(5000, true, true);
            s.machine.Restart();
            s.in.serverCalls += 100;
            s.Step();
            CHECK(s.d.mode == kModeUnknown && s.machine.History().localId == 0 && s.machine.History().idProven,
                "restart: unknown, no identity, the id numbering stays confirmed");
            s.Run(50, true, true);
            CHECK(s.d.mode == kModeSolo && s.d.localId == 1, "restart: solo again with the next call");
        }
    }

    void TestWorldTracker()
    {
        using namespace LootRuntime;
        CHECK(!IsNewServerWorld(0x1000, 500, 0x1000, 501) && !IsNewServerWorld(0x1000, 500, 0x1000, 500) &&
                IsNewServerWorld(0x1000, 500, 0x1000, 499) && IsNewServerWorld(0x1000, 500, 0x2000, 501),
            "new world: lower tick or another simulation; a pause (equal tick) is not");
        CHECK(!IsNewServerWorld(0x1000, 500, 0x1000, 900), "known gap: a reused address with a higher tick is not noticed");
        WorldTracker t;
        CHECK(t.Update(0x1000, 100, 1000) && t.generation == 1 && t.changeCount == 0, "first world: generation 1, not a change");
        CHECK(!t.Update(0x1000, 101, 1016) && t.generation == 1, "same world");
        CHECK(t.Update(0x1000, 5, 60000) && t.generation == 2 && t.conflictTick == 0, "second world");
        CHECK(t.Update(0x2000, 5, 120000) && t.Update(0x1000, 3, 180000) && t.conflictTick == 0, "changes a minute apart are normal");
        CHECK(t.Update(0x2000, 3, 180500) && t.conflictTick == 0, "two changes within 10 s are still accepted");
        CHECK(t.Update(0x1000, 2, 181000) && t.conflictTick == 181000, "the third within 10 s is a conflict");
        CHECK(WorldConflict(t.conflictTick, 181000 + kWorldConflictMs - 1) && !WorldConflict(t.conflictTick, 181000 + kWorldConflictMs) &&
                WorldConflict(t.conflictTick, 180995) && !WorldConflict(0, 5000),
            "a conflict lasts 10 min (also for a clock 5 ms behind)");
        WorldTracker wrap;
        wrap.Update(0x1000, 1, 1);
        wrap.generation = 0xFFFFFFFFu;
        CHECK(wrap.Update(0x2000, 1, 500000) && wrap.generation == 1, "the generation never becomes 0");
        CHECK(PackIdentity(0, 5) == 0 && PackIdentity(5, 0) == 0 && PackIdentity(1, 5) != PackIdentity(5, 1) && PackIdentity(1, 5) == 0x100000005ull,
            "identity pair: no world or no id is nobody");
    }

    // ---- result check (log only) ----

    int g_probes = 0;
    LootInteract::Probe g_probe;       // what every id looks like ...
    std::uint32_t g_probeGone = 0;     // ... except this one
    void FakeProbe(void*, std::uint32_t id, std::uint16_t tmpl, bool slots, LootInteract::Probe& out)
    {
        ++g_probes;
        out.gone = id == g_probeGone;
        if (out.gone || !slots)
            return;
        CHECK(tmpl == 12, "the template of the entity");
        out = g_probe;
    }

    void TestResultTable()
    {
        using namespace LootInteract;
        static ResultTable table;
        std::uint32_t last[4][kResCount];
        const auto snapshot = [&] {
            for (int r = 0; r < 4; ++r)
                for (int k = 0; k < kResCount; ++k)
                    last[r][k] = LootRuntime::g_rowTotals[r].results[k].load();
        };
        // Exactly these results since the last call: row, result, count ...
        const auto only = [&](std::initializer_list<int> expected) {
            std::uint32_t want[4][kResCount] = {};
            for (auto it = expected.begin(); it != expected.end(); it += 3)
                want[it[0]][it[1]] = static_cast<std::uint32_t>(it[2]);
            bool ok = true;
            for (int r = 0; r < 4; ++r)
                for (int k = 0; k < kResCount; ++k)
                    ok = ok && LootRuntime::g_rowTotals[r].results[k].load() - last[r][k] == want[r][k];
            snapshot();
            return ok;
        };
        snapshot();
        TakeLines();
        table.Clear();
        g_probeGone = 0;
        for (auto& row : LootRuntime::g_rowTotals)
            row.firstMs.store(0);

        // Loose items and plants: gone, or still there after 2 s. Neither has a line.
        table.Add(11, 1, 0, nullptr, nullptr, 1000, 0);
        table.Add(22, 0, 12, nullptr, nullptr, 1000, 0);
        table.Add(0, 1, 0, nullptr, nullptr, 1000, 0);
        table.Add(33, 4, 0, nullptr, nullptr, 1000, 0);
        CHECK(table.Pending() == 2 && only({}), "pending: no id 0, no row 5");
        table.Add(11, 1, 0, nullptr, nullptr, 1500, 0);
        CHECK(table.Pending() == 2 && only({ 1, kResDropped, 1 }), "the repeat keeps the first time and counts as dropped");
        table.Check(1050, 0, &FakeProbe, nullptr);
        CHECK(g_probes == 0, "checked at 10 Hz only");
        table.Check(1100, 0, &FakeProbe, nullptr);
        CHECK(g_probes == 2 && table.Pending() == 2 && only({}), "both still there");
        g_probeGone = 11;
        table.Check(1200, 0, &FakeProbe, nullptr);
        CHECK(table.Pending() == 1 && only({ 1, kResGone, 1 }) && LootRuntime::g_rowTotals[1].firstMs.load() == 201, "gone after 200 ms");
        for (std::uint32_t t = 1300; t < 3000; t += 100)
            table.Check(t, 0, &FakeProbe, nullptr);
        CHECK(table.Pending() == 1 && only({}), "not before 2 s");
        table.Check(3000, 0, &FakeProbe, nullptr);
        CHECK(table.Pending() == 0 && only({ 0, kResThere, 1 }) && LootRuntime::g_rowTotals[0].firstMs.load() == 0, "still there after 2 s");
        CHECK(TakeLines().empty(), "no lines for them");

        // Slots.
        Slot full[8] = { { 5, 10, 0 }, { 6, 1, 77 }, {}, {}, {}, {}, {}, {} };
        Slot none[8] = {};
        Slot count0[8] = { { 5, 0, 0 } }; // the game may keep the id of an emptied slot
        Slot less[8] = { { 5, 4, 0 }, { 6, 1, 77 } };
        Slot swapped[8] = { { 5, 10, 0 }, { 6, 1, 78 } };
        CHECK(CompareSlots(full, none) == kResEmpty && CompareSlots(full, count0) == kResEmpty, "all empty");
        CHECK(CompareSlots(full, less) == kResSome && CompareSlots(full, swapped) == kResSome && CompareSlots(none, less) == kResSome, "changed");
        CHECK(CompareSlots(full, full) == kResSame, "unchanged");
        for (int i = 0; i < 8; ++i)
        {
            Slot one[8] = {};
            one[i] = { 9, 1, 0 };
            CHECK(CompareSlots(full, one) == kResSome && CompareSlots(one, one) == kResSame, "slot %d counts", i);
        }
        AttemptLine line{};
        line.id = 44;
        line.tmpl = 12;
        line.kind = kKindCorpse;
        line.accepts = line.loots = 1;
        const auto run = [&](std::uint8_t row, const Slot* before, const Slot* after, bool readable, std::uint32_t tick) {
            table.Add(44, row, 12, &line, before, 10000, 500);
            g_probe = Probe{};
            g_probe.slotsRead = readable;
            if (after != nullptr)
                std::memcpy(g_probe.slots, after, sizeof(g_probe.slots));
            for (std::uint32_t t = 10100; t <= 12000 && table.Pending() != 0; t += 100)
                table.Check(t, tick, &FakeProbe, nullptr);
            const auto lines = TakeLines();
            CHECK(table.Pending() == 0 && lines.size() == 1 && lines[0].id == 44 && lines[0].resultTick == tick, "one line per loot event");
            return lines.empty() ? AttemptLine{} : lines[0];
        };
        g_probeGone = 0;
        // Emptied and still there (+0x2E plays no part): seen at once, as soon as the tick has moved on.
        AttemptLine got = run(2, full, none, true, 501);
        CHECK(only({ 2, kResEmpty, 1 }) && got.result == kResEmpty && got.resultMs == 100 && got.haveBefore == 1 && got.haveAfter == 1 &&
                got.before[0] == 10 && got.before[1] == 1 && got.after[0] == 0 && LootRuntime::g_rowTotals[2].firstMs.load() == 101,
            "all empty after 100 ms");
        got = run(2, full, less, true, 501);
        CHECK(only({ 2, kResSome, 1 }) && got.result == kResSome && got.resultMs == 2000 && got.after[0] == 4, "some moved, after 2 s");
        got = run(3, full, full, true, 501);
        CHECK(only({ 3, kResSame, 1 }) && got.result == kResSame && LootRuntime::g_rowTotals[3].firstMs.load() == 0, "a full chest, disabled or not: unchanged");
        got = run(3, none, none, true, 501);
        CHECK(only({ 3, kResEmpty, 1 }) && got.before[0] == 0 && LootRuntime::g_rowTotals[3].firstMs.load() == 0,
            "empty before and after: no first result");
        got = run(2, full, none, true, 500);
        CHECK(only({ 2, kResUnknown, 1 }) && got.haveAfter == 0, "the same game tick: unknown");
        got = run(2, full, nullptr, false, 501);
        CHECK(only({ 2, kResUnknown, 1 }) && got.haveAfter == 0, "unreadable slots: unknown");
        got = run(2, nullptr, none, true, 501);
        CHECK(only({ 2, kResUnknown, 1 }) && got.haveBefore == 0, "no slots from before: unknown, also when they are empty now");
        g_probeGone = 44;
        got = run(3, full, none, true, 501);
        CHECK(only({ 3, kResGone, 1 }) && got.result == kResGone && got.haveAfter == 0, "gone is its own result, never an empty chest");
        g_probeGone = 0;

        // A fading body: empty first, gone later, counted once.
        run(2, full, none, true, 501);
        g_probeGone = 44;
        table.Check(12100, 600, &FakeProbe, nullptr);
        CHECK(only({ 2, kResEmpty, 1 }) && TakeLines().empty(), "counted once");
        g_probeGone = 0;

        // A gap (pause, other world) proves nothing: pending checks are dropped and counted as that.
        g_probe = Probe{};
        table.Add(44, 3, 12, &line, full, 20000, 500);
        table.Add(55, 1, 0, nullptr, nullptr, 20000, 0);
        table.Check(20100, 501, &FakeProbe, nullptr);
        g_probes = 0;
        g_probeGone = 44;
        table.Check(21100, 600, &FakeProbe, nullptr);
        CHECK(g_probes == 0 && table.Pending() == 0 && only({ 3, kResDropped, 1, 1, kResDropped, 1 }), "after a gap: dropped");
        table.Check(21200, 601, &FakeProbe, nullptr);
        auto lines = TakeLines();
        CHECK(only({}) && lines.size() == 1 && lines[0].result == kResDropped, "never counted again");
        table.Add(44, 3, 12, &line, full, 30000, 500);
        table.Clear();
        lines = TakeLines();
        CHECK(table.Pending() == 0 && only({ 3, kResDropped, 1 }) && lines.size() == 1 && lines[0].result == kResDropped, "another world: dropped");
        g_probeGone = 0;

        // No room: dropped, with a line.
        for (std::uint32_t id = 100; id < 200; ++id)
            table.Add(id, 1, 0, nullptr, nullptr, 40000, 0);
        CHECK(table.Pending() == ResultTable::kSize && only({ 1, kResDropped, 100 - ResultTable::kSize }), "bounded");
        table.Add(44, 2, 12, &line, full, 40000, 500);
        lines = TakeLines();
        CHECK(only({ 2, kResDropped, 1 }) && lines.size() == 1 && lines[0].result == kResDropped && lines[0].before[0] == 10, "no room: dropped");
        table.Clear();
        for (auto& row : LootRuntime::g_rowTotals)
            row.firstMs.store(0);
        CHECK(RowOf(kKindPlant) == 0 && RowOf(kKindCorpse) == 2 && RowOf(kKindCreature) == 2 && RowOf(kKindChest) == 3, "row of an entity kind");

        // The ring: in order, bounded, counts what is lost, and goes on after that.
        {
            static AttemptRing ring;
            for (std::uint32_t round = 0; round < 3; ++round)
            {
                const std::uint32_t lost = ring.Lost();
                for (std::uint32_t i = 0; i < AttemptRing::kSize + 5; ++i)
                {
                    line.id = i;
                    ring.Push(line);
                }
                CHECK(ring.Lost() == lost + 5, "5 lines lost");
                AttemptLine out{};
                for (std::uint32_t i = 0; i < AttemptRing::kSize; ++i)
                    CHECK(ring.Pop(out) && out.id == i, "line %u", i);
                CHECK(!ring.Pop(out), "empty");
            }
        }
        // At most 400 attempts, and 60 chests and 60 bodies without an event, each counted apart.
        {
            AttemptLimit limit;
            AttemptLine l{};
            int logged = 0;
            l.kind = kKindChest;
            for (std::uint32_t i = 0; i < 100; ++i)
            {
                l.id = 1000 + i;
                logged += limit.Allow(l) ? 1 : 0;
            }
            CHECK(logged == 60 && limit.skipped == 40, "60 chests without an event (%d)", logged);
            for (std::uint32_t i = 0; i < 100; ++i)
            {
                l.kind = (i & 1) != 0 ? kKindCorpse : kKindCreature;
                l.id = 1000 + i;
                logged += limit.Allow(l) ? 1 : 0;
            }
            CHECK(logged == 120 && limit.skipped == 80 && limit.noEvent[0] == 60 && limit.noEvent[1] == 60,
                "then still 60 bodies without an event (%d)", logged);
            for (int i = 0; i < 500; ++i)
            {
                l.accepts = i & 1;
                l.loots = 1 - l.accepts;
                logged += limit.Allow(l) ? 1 : 0;
            }
            CHECK(logged == 520 && limit.skipped == 180 && limit.attempts == 400 && limit.repeated == 0, "400 attempts");
        }
        // A body or chest without an event is written once for each reason, not once for each visit.
        {
            AttemptLimit limit;
            AttemptLine l{};
            l.id = 5;
            l.tmpl = 6;
            l.kind = kKindChest;
            l.info.world = 2;
            l.info.end = kEndUnseen;
            CHECK(limit.Allow(l), "first visit");
            for (int i = 0; i < 100; ++i)
                CHECK(!limit.Allow(l), "visit %d", i + 2);
            CHECK(limit.noEvent[1] == 1 && limit.repeated == 100 && limit.skipped == 0, "one line, the others are counted");
            for (int what = 0; what < 5; ++what)
            {
                AttemptLine other = l;
                if (what == 0)
                    other.id = 7;
                else if (what == 1)
                    other.tmpl = 7;
                else if (what == 2)
                    other.info.world = 3;
                else if (what == 3)
                    other.info.end = kEndTimeout;
                else
                    other.kind = kKindCorpse;
                CHECK(limit.Allow(other) && !limit.Allow(other), "another one, case %d", what);
            }
            l.accepts = 1;
            CHECK(limit.Allow(l) && limit.Allow(l) && limit.attempts == 2, "attempts are always written");
        }
        // The text.
        {
            AttemptLine l{};
            for (std::uint16_t i = 0; i < LootTables::kTemplateCount; ++i)
                if (std::strcmp(LootTables::kTemplates[i].name, kRandomChestName) == 0)
                    l.tmpl = i;
            l.id = 1234;
            l.sentId = 5;
            l.kind = kKindChest;
            l.accepts = l.loots = 1;
            l.result = kResSome;
            l.haveBefore = l.haveAfter = 1;
            l.before[0] = 12;
            l.before[7] = 3;
            l.after[7] = 1;
            l.resultTick = 138;
            l.resultMs = 2000;
            l.info.world = 2;
            l.info.acceptTick = 100;
            l.info.lootTick = 131;
            l.info.acceptedId = 5;
            l.info.offerId = 6;
            l.info.pos[0] = 1000.5f;
            l.info.pos[2] = -300.0f;
            l.info.source = kFromInventory;
            l.info.active2D = 1;
            l.info.seen = kSeenOffer | kSeenInventory | kSeenPickupKnown | kSeenDead | kSeenLockOk;
            l.info.lock = kLockYes;
            l.info.end = kEndLootSent;
            l.info.player = 1;
            l.info.firstReady = 1;
            l.info.at[kAtReady] = 1;
            l.info.at[kAtAccept] = 49;
            l.info.at[kAtConfirm] = 65;
            l.info.at[kAtRoll] = 113;
            l.info.at[kAtLoot] = 565;
            l.info.queueMs = 33;
            char text[1000];
            const std::string want = std::string("attempt kind=chest tmpl=") + kRandomChestName +
                " id=0x000004D2 player=1 enter=0 ready=0 accept=48 confirm=64 roll=112 loot=564 result=2564 first_ready=1 queue=33 budget=0 "
                "slots=2/1 end=looted_partly | world=2 pos=1000.5/0.0/-300.0 via=inventory | end=loot_sent accepts=1 loots=1 | offer sent=5 accepted=5 now=6 "
                "2D=1 2E=0 present=1 | inventory=1 pickup_known=1 pickup_item=0 setup=0 dead=1 unlocked=1 random_loot_lock=yes | bypass=0 "
                "ticks=100/131/138 | result=some_moved ms=2000 slots=12,0,0,0,0,0,0,3 -> 0,0,0,0,0,0,0,1";
            CHECK(want == FormatAttempt(l, text, sizeof(text)), "'%s'", text);
            // The longest line fits, whatever is in it.
            std::memset(&l, 0xFF, sizeof(l));
            for (float& p : l.info.pos)
                p = -99999.9f;
            l.info.end = kEndNotRolled;
            for (std::uint16_t i = 0; i < LootTables::kTemplateCount; ++i)
            {
                l.tmpl = i;
                FormatAttempt(l, text, sizeof(text));
                const std::string out = text;
                if (out.find(LootTables::kTemplates[i].name) == std::string::npos || out.size() > 990 || out.find(" -> 4294967295,") == std::string::npos)
                    CHECK(false, "line for %s: %zu bytes", LootTables::kTemplates[i].name, out.size());
            }
            l.tmpl = 0xFFFF;
            l.kind = l.result = l.info.source = l.info.lock = l.info.end = 0xFF;
            FormatAttempt(l, text, sizeof(text));
            CHECK(std::strncmp(text, "attempt kind=corpse tmpl=? id=0xFFFFFFFF", 40) == 0, "unknown values are safe");
            // What the end of the line says, for each result of a loot event and for the others.
            const char* const ends[kResCount] = { "loot_sent", "looted", "looted", "looted_partly", "not_taken", "loot_sent", "loot_sent", "loot_sent" };
            l = AttemptLine{};
            l.kind = kKindCreature;
            const auto endOf = [&] {
                const std::string out = FormatAttempt(l, text, sizeof(text));
                const std::size_t at = out.find(" slots=-/- end=") + 15;
                return out.substr(at, out.find(' ', at) - at);
            };
            for (int r = 0; r < kResCount; ++r)
            {
                l.result = static_cast<std::uint8_t>(r);
                l.info.end = kEndLootSent;
                CHECK(endOf() == ends[r], "result %d: '%s'", r, text);
            }
            l.result = kResNone;
            for (int r : { kEndTimeout, kEndNotAccepted, kEndExcluded, kEndNotRolled })
            {
                l.info.end = static_cast<std::uint8_t>(r);
                CHECK(endOf() == (r == kEndExcluded ? "excluded" : r == kEndNotRolled ? "no_random_loot_lock" : "gave_up"), "end %d: '%s'", r, text);
            }
            CHECK(std::strstr(text, "enter=0 ready=- accept=- confirm=- roll=- loot=- result=- first_ready=0") != nullptr, "unknown times");
        }
    }

    // ---- settings, toggles, rows (1.2, 1.4) ----

    // The settings page of the launcher (packaging/esl.settings.json) offers the defaults and limits of the mod.
    void TestSettingsPage()
    {
        using namespace LootSettings;
        std::ifstream file("packaging/esl.settings.json", std::ios::binary);
        const std::string page((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        CHECK(!page.empty(), "packaging/esl.settings.json: run the test from the repository root");
        const auto textOf = [](const Values& v) {
            char text[4096];
            return std::string(text, Serialize(v, text, sizeof(text)));
        };
        const std::string defaults = textOf(Values{});
        const auto part = [](const std::string& block, const char* name) {
            std::smatch m;
            return std::regex_search(block, m, std::regex("\"" + std::string(name) + "\": \"?([\\w.]+)")) ? m[1].str() : std::string();
        };
        std::size_t offered = 0;
        for (std::size_t at = page.find("\"file\""), next; at != std::string::npos; at = next)
        {
            next = page.find("\"file\"", at + 1);
            const std::string block = page.substr(at, next - at), name = part(block, "key"), number = part(block, "default");
            if (part(block, "file") != "loot_settings.json")
                continue;
            ++offered;
            const std::string key = "\"" + name + "\": ";
            CHECK(defaults.find(key + number) != std::string::npos, "%s: default %s", name.c_str(), number.c_str());
            CHECK(part(block, "min").empty() == (number.find('.') == std::string::npos), "%s: numbers have limits", name.c_str());
            for (const char* side : { "min", "max" })
            {
                const std::string limit = part(block, side);
                if (limit.empty())
                    continue;
                Values v;
                const std::string beyond = "{ " + key + std::to_string(std::stod(limit) + (side[1] == 'i' ? -1 : 1)) + " }";
                CHECK(!Parse(beyond.c_str(), beyond.size(), v).malformed && textOf(v).find(key + limit) != std::string::npos, "%s: %s %s", name.c_str(),
                    side, limit.c_str());
            }
        }
        CHECK(offered == 15, "every key but version and corpse_delay_s, which only 1.0.0 uses (%zu)", offered);
    }

    void TestSettings()
    {
        using namespace LootSettings;
        Values defaults;
        CHECK(defaults.EnabledMask() == 0x6, "defaults: rows 2 and 3 on");
        char text[1024];
        const std::size_t n = Serialize(defaults, text, sizeof(text));
        CHECK(n > 0 && std::strstr(text, "\"mined_drops\": true") != nullptr && std::strstr(text, "\"ground_radius_m\": 8.0") != nullptr &&
                std::strstr(text, "\"corpse_delay_s\": 1.0") != nullptr,
            "serialize defaults:\n%s", text);
        Values back;
        back.SetEnabledMask(0);
        ParseResult r = Parse(text, n, back);
        CHECK(!r.malformed && back == defaults && r.unknownKeys == 0 && r.knownKeys == 17, "round trip (known %d)", r.knownKeys);

        Values v;
        // A key of a later version may have any value. It is skipped, and a save keeps it.
        for (const char* value : { "[1]", "{}", "[]", "[ ]", "{ \"a\": [1, 2.5e1, { \"b\": null }], \"mined_drops\": true }", "[\"]\", \"}\", \"a\\\"]\"]",
                 "[[[[[[[[[[[[[[[[1]]]]]]]]]]]]]]]]" })
        {
            const std::string nested = std::string("{ \"mined_drops\": false, \"future_key\": ") + value + ", \"enemy_corpses\": false }";
            Values off;
            r = Parse(nested.c_str(), nested.size(), off);
            CHECK(!r.malformed && r.unknownKeys == 1 && r.knownKeys == 2 && off.EnabledMask() == 0, "future_key %s: the rest counts (rows 0x%X)", value,
                off.EnabledMask());
            off.rows[3] = true;
            const std::string merged = Merge(nested.data(), nested.size(), off);
            Values again;
            r = Parse(merged.data(), merged.size(), again);
            CHECK(merged.find(std::string("\"future_key\": ") + value + ",") != std::string::npos && !r.malformed && again == off, "kept:\n%s", merged.c_str());
        }
        // One of ours with such a value: ignored, as with any wrong type.
        const char* wrong = "{ \"mined_drops\": [false], \"debug_logging\": true }";
        r = Parse(wrong, std::strlen(wrong), v);
        CHECK(!r.malformed && v.rows[1] && v.debug && r.noteCount == 1, "mined_drops has the wrong type");
        v = Values{};
        const char* edited2 = "{ \"ground_pickables\": true, \"corpse_radius_m\": 40, \"chest_radius_m\": 0.5, \"corpse_delay_s\": 2.25,"
                              " \"future_key\": \"x\", \"debug_logging\": true, \"mined_drops\": 3 }";
        r = Parse(edited2, std::strlen(edited2), v);
        CHECK(!r.malformed && v.rows[0] && v.corpseRadius == 12.0f && v.chestRadius == 2.0f && v.corpseDelay == 2.25f && v.debug &&
                r.unknownKeys == 1 && v.rows[1],
            "clamp + unknown + wrong type kept (radius %g chest %g)", v.corpseRadius, v.chestRadius);
        bool clampNote = false;
        for (std::size_t i = 0; i < r.noteCount; ++i)
            clampNote = clampNote || std::strstr(r.notes[i], "corpse_radius_m 40") != nullptr;
        CHECK(clampNote && r.noteCount == 3, "clamp notes (%zu)", r.noteCount);

        Values keep = v;
        const char* bad[] = { "", "{", "{ \"a\": }", "{ \"ground_pickables\": true, }", "[1,2]", "{ \"x\": tru }", "{} junk",
            "{ \"x\": [1 }", "{ \"x\": [1,] }", "{ \"x\": {1:2} }", "{ \"x\": { \"a\" 1 } }", "{ \"x\": { \"a\": 1, } }", "{ \"x\": [", "{ \"x\": {\"a\":",
            "{ \"x\": [\"a] }", "{ \"x\": [[[[[[[[[[[[[[[[[1]]]]]]]]]]]]]]]]] }" };
        for (const char* b : bad)
        {
            Values w = keep;
            r = Parse(b, std::strlen(b), w);
            CHECK(r.malformed && w == keep, "malformed '%s' keeps the last good values", b);
        }
        const char bom[] = "\xEF\xBB\xBF{ \"world_chests\": true }";
        Values w = keep;
        r = Parse(bom, sizeof(bom) - 1, w);
        CHECK(!r.malformed && w.rows[3], "UTF-8 BOM accepted");
        Values clamp;
        clamp.groundRadius = std::nanf("");
        clamp.dropsRadius = 99;
        Clamp(clamp, nullptr);
        CHECK(clamp.groundRadius == 2.0f && clamp.dropsRadius == 15.0f, "NaN/large clamped");

        // File round trip in %TEMP%.
        wchar_t temp[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, temp);
        wchar_t path[MAX_PATH] = {};
        swprintf_s(path, L"%sloot_core_test_settings_%lu.json", temp, GetCurrentProcessId());
        SettingsFile file;
        file.SetPath(path);
        DeleteFileW(path);
        CHECK(!file.Exists(), "temp settings absent");
        Values saved;
        saved.rows[3] = true;
        saved.chestRadius = 6.5f;
        CHECK(file.Save(saved) && file.Exists(), "atomic save");
        CHECK(!file.ChangedOnDisk(), "own write is not a reload trigger");
        Values loaded;
        CHECK(file.Load(loaded, r) && !r.malformed && loaded == saved, "load what was saved");
        DeleteFileW(path);
    }

    std::string ReadText(const wchar_t* path)
    {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }
    void WriteText(const wchar_t* path, const std::string& text)
    {
        std::ofstream(path, std::ios::binary) << text;
    }

    // 1.0.0 may read the file again after a way back, and nobody's own keys get lost.
    void TestSettingsVersions()
    {
        using namespace LootSettings;
        const auto same = [](const LootSettingsV1::Values& old, const Values& v) {
            return old.EnabledMask() == v.EnabledMask() && old.version == v.version && old.groundRadius == v.groundRadius &&
                old.dropsRadius == v.dropsRadius && old.corpseRadius == v.corpseRadius && old.chestRadius == v.chestRadius &&
                old.corpseDelay == v.corpseDelay && old.hidePrompt == v.hidePrompt && old.debug == v.debug;
        };
        // What 1.0.0 reads, starting from values that are all wrong.
        const auto readOld = [](const std::string& text, LootSettingsV1::ParseResult& result) {
            LootSettingsV1::Values old;
            old.SetEnabledMask(~old.EnabledMask());
            old.groundRadius = old.dropsRadius = old.corpseRadius = old.chestRadius = 3.25f;
            old.corpseDelay = 4.75f;
            old.hidePrompt = !old.hidePrompt;
            old.debug = !old.debug;
            result = LootSettingsV1::Parse(text.data(), text.size(), old);
            return old;
        };
        char text[1024];
        LootSettingsV1::ParseResult oldResult;
        for (std::uint32_t mask = 0; mask < 16; ++mask)
        {
            Values v;
            v.SetEnabledMask(mask);
            v.groundRadius = 2.0f + mask * 0.5f;
            v.dropsRadius = 15.0f - mask * 0.5f;
            v.corpseRadius = 2.0f + mask * 0.25f;
            v.chestRadius = 8.0f - mask * 0.25f;
            v.corpseDelay = mask * 0.25f;
            v.extraCorpseDelay = 5.0f - mask * 0.25f;
            v.hidePrompt = (mask & 1) != 0;
            v.debug = (mask & 2) != 0;
            v.filterGamePickup = (mask & 4) != 0;
            v.shelfRays = (mask & 8) != 0;
            const std::size_t n = Serialize(v, text, sizeof(text));
            const LootSettingsV1::Values old = readOld(std::string(text, n), oldResult);
            CHECK(!oldResult.malformed && oldResult.knownKeys == 12 && oldResult.unknownKeys == 5 && oldResult.noteCount == 0 && same(old, v),
                "1.0.0 reads the file of 2.0.0 (rows 0x%X)", mask);
            Values back;
            const ParseResult r = Parse(text, n, back);
            CHECK(!r.malformed && back == v, "and so do we (rows 0x%X)", mask);
        }

        // The wait for corpses of a 1.0.0 file: its default of 1 s was no wish.
        const struct { const char* text; float extra; } waits[] = { { "{}", 0.0f }, { "{ \"corpse_delay_s\": 1.0 }", 0.0f },
            { "{ \"corpse_delay_s\": 0.5 }", 0.0f }, { "{ \"corpse_delay_s\": 2.5 }", 2.5f },
            { "{ \"corpse_delay_s\": 2.5, \"extra_corpse_delay_s\": 0.5 }", 0.5f }, { "{ \"extra_corpse_delay_s\": 9 }", 5.0f } };
        for (const auto& wait : waits)
        {
            Values v;
            Parse(wait.text, std::strlen(wait.text), v);
            CHECK(v.extraCorpseDelay == wait.extra, "%s: extra wait %g", wait.text, v.extraCorpseDelay);
        }

        wchar_t temp[MAX_PATH] = {}, path[MAX_PATH] = {}, bad[MAX_PATH] = {}, tmp[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, temp);
        swprintf_s(path, L"%sloot_core_test_versions_%lu.json", temp, GetCurrentProcessId());
        swprintf_s(bad, L"%s.bad", path);
        swprintf_s(tmp, L"%s.tmp", path);
        DeleteFileW(path);
        DeleteFileW(bad);
        SettingsFile file;
        file.SetPath(path);
        // A file with keys of somebody else, its own order and spacing, and without the new keys.
        const std::string before = "\xEF\xBB\xBF{\r\n\t\"note\" : \"a } \\\" b\",\r\n  \"mined_drops\":true, \"corpse_delay_s\": 3,\r\n  \"x_level\": -1.5e3,"
            "\r\n  \"world_chests\" :false,\"nothing\": null\r\n}\r\n";
        WriteText(path, before);
        Values v;
        ParseResult r;
        CHECK(file.Load(v, r) && !r.malformed && r.unknownKeys == 3 && v.extraCorpseDelay == 3.0f, "the user's file");
        v.rows[3] = true;
        v.rows[1] = false;
        CHECK(file.Save(v) && !file.ChangedOnDisk() && !std::ifstream(tmp) && !std::ifstream(bad), "a toggle is saved");
        const std::string after = ReadText(path);
        const std::string start = "{\r\n\t\"note\" : \"a } \\\" b\",\r\n  \"mined_drops\":false, \"corpse_delay_s\": 3.0,\r\n  \"x_level\": -1.5e3,"
            "\r\n  \"world_chests\" :true,\"nothing\": null,\n  \"version\": 1,";
        CHECK(after.compare(0, start.size(), start) == 0 && after.compare(after.size() - 5, 5, "\r\n}\r\n") == 0,
            "unknown keys, order and spacing stay:\n%s", after.c_str());
        Values again;
        CHECK(file.Load(again, r) && !r.malformed && again == v && r.unknownKeys == 3 && r.knownKeys == 17 && r.noteCount == 0,
            "everything is there, the new keys too");
        CHECK(same(readOld(after, oldResult), v) && !oldResult.malformed, "1.0.0 reads the merged file");
        CHECK(file.Save(v) && ReadText(path) == after, "a second save changes nothing");
        // Edge cases of the merge.
        CHECK(Merge("{}", 2, v).size() > 100 && Merge("{ } x", 5, v).empty() && Merge("", 0, v).empty() && Merge("{ \"a\": [1 }", 11, v).empty(),
            "an empty object is filled, a malformed one is not touched");
        const std::string filled = Merge("{}", 2, v);
        CHECK(!(Parse(filled.data(), filled.size(), again)).malformed && again == v, "from an empty object:\n%s", filled.c_str());

        // A damaged file: copied once, then replaced.
        const std::string damaged = "{ \"mined_drops\": true, \"mine\": 7";
        WriteText(path, damaged);
        CHECK(file.Save(v) && ReadText(bad) == damaged && file.Load(again, r) && !r.malformed && again == v, "a damaged file is kept as .bad");
        WriteText(path, "other damage");
        CHECK(file.Save(v) && ReadText(bad) == damaged, "the first copy stays");
        // No way to write: the old file stays.
        SetFileAttributesW(path, FILE_ATTRIBUTE_READONLY);
        const std::string kept = ReadText(path);
        v.rows[0] = !v.rows[0];
        CHECK(!file.Save(v) && ReadText(path) == kept && !std::ifstream(tmp), "a failed save leaves the old file and no .tmp");
        SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(path);
        DeleteFileW(bad);
    }

    void TestToggles()
    {
        using namespace LootSettings;
        LONG requests[4] = { 0, 1, 2, 17 };
        LONG acked[4] = { 0, 0, 0, 0 };
        ToggleOutcome out = ApplyToggleRequests(0x6, 0xF, requests, acked);
        CHECK(out.enabled == (0x6 ^ 0x2), "delta 1 flips, 2 keeps, 17 is garbage (0x%X)", out.enabled);
        CHECK(out.flipped == 0x2 && out.garbage == 0x8 && out.anyAck, "flipped 0x%X garbage 0x%X", out.flipped, out.garbage);
        CHECK(acked[0] == 0 && acked[1] == 1 && acked[2] == 2 && acked[3] == 17, "acked = requests");
        out = ApplyToggleRequests(out.enabled, 0xF, requests, acked);
        CHECK(!out.anyAck && out.flipped == 0, "delta 0: nothing");
        LONG r2[4] = { 3, 1, 2, 17 };
        out = ApplyToggleRequests(0x4, 0xE, r2, acked);
        CHECK(out.enabled == 0x4 && out.ignored == 0x1 && acked[0] == 3, "locked row acked without effect");
        LONG wrap[4] = { static_cast<LONG>(0x80000000u), 0, 0, 0 };
        LONG wrapAck[4] = { static_cast<LONG>(0x7FFFFFFFu), 0, 0, 0 };
        out = ApplyToggleRequests(0, 0xF, wrap, wrapAck);
        CHECK(out.enabled == 1, "unsigned 32-bit delta across the sign boundary");

        RowInputs in;
        RowState s = ComputeRows(in);
        CHECK(s.available == 0 && EmbervaleLoot::RowReason(s.reasons, 0) == EmbervaleLoot::kReasonStarting, "not armed -> starting");
        in.needsRestart = true;
        s = ComputeRows(in);
        CHECK(s.available == 0 && s.reasons == static_cast<LONG>(0x8888) && EditableMask(s.reasons) == 0xF,
            "not armed, a world was already loaded: only a game restart helps, every choice can still change");
        for (int hard = 0; hard < 4; ++hard)
        {
            RowInputs failed = in;
            failed.conflict = hard == 0;
            failed.armFailed = hard == 1;
            failed.dedicatedServer = hard == 2;
            failed.inactive = hard == 3;
            const LONG want = hard == 0 ? 0x3333 : hard == 1 ? 0x2222 : hard == 2 ? 0x5555 : 0x4444;
            CHECK(ComputeRows(failed).reasons == want, "the restart hint never hides a hard failure (%d)", hard);
        }
        in.armed = true;
        in.looseOk = in.passOk = in.lockOk = in.bodyOk = in.rollOk = true;
        s = ComputeRows(in);
        CHECK(s.available == 0xF && s.reasons == 0, "all ok; once armed, a loaded world is normal");
        in.bodyOk = false;
        s = ComputeRows(in);
        CHECK(s.available == 0xB && s.reasons == 0x0200, "body checks missing: only row 3 is off");
        in.bodyOk = true;
        in.rollOk = false;
        s = ComputeRows(in);
        CHECK(s.available == 0x7 && s.reasons == 0x2000, "RandomLootLock query missing or faulted: only row 4 is off");
        in.rollOk = true;
        in.needsRestart = false;
        in.client = true;
        s = ComputeRows(in);
        CHECK(s.available == 0 && s.reasons == 0x1111 && EditableMask(s.reasons) == 0xF, "client: nothing runs, every choice can still change");
        in.client = false;
        in.waiting = true;
        s = ComputeRows(in);
        CHECK(s.available == 0xF && s.reasons == 0x7777 && EditableMask(s.reasons) == 0xF, "waiting (pause): a hint only, the rows stay available");
        in.localUnidentified = true;
        s = ComputeRows(in);
        CHECK(s.available == 0 && s.reasons == 0x6666, "not identified wins over waiting");
        in.localUnidentified = false;
        in.listPaused = true;
        s = ComputeRows(in);
        CHECK(s.available == 0 && s.reasons == 0x9999 && EditableMask(s.reasons) == 0xF, "no usable list: nothing runs, every choice can still change");
        in.listPaused = false;
        in.waiting = false;
        in.lockOk = false;
        in.client = true;
        s = ComputeRows(in);
        CHECK(s.reasons == 0x2111 && EditableMask(s.reasons) == 0x7, "a hard failure is not hidden by a temporary reason");
        in.client = false;
        in.lockOk = true;
        in.localUnidentified = true;
        s = ComputeRows(in);
        CHECK(s.available == 0 && EmbervaleLoot::RowReason(s.reasons, 2) == EmbervaleLoot::kReasonNoLocalPlayer, "reason 6");
        in.localUnidentified = false;
        in.looseOk = false;
        s = ComputeRows(in);
        CHECK(s.available == 0xD && EmbervaleLoot::RowReason(s.reasons, 1) == EmbervaleLoot::kReasonSiteFailed, "loose failed: row 2 off, row 1 plants only");
        in.inputOk = false;
        s = ComputeRows(in);
        CHECK(s.available == 0xC && s.reasons == 0x0022, "key not readable, so the list doesn't hold for the game's own pickup: row 1 says it");
        in.inputOk = true;
        in.passOk = false;
        s = ComputeRows(in);
        CHECK(s.available == 0 && EmbervaleLoot::RowReason(s.reasons, 0) == EmbervaleLoot::kReasonSiteFailed, "loose + pass failed");
        in.looseOk = in.passOk = true;
        in.chestsAllowed = false;
        s = ComputeRows(in);
        CHECK(s.available == 0x7 && EmbervaleLoot::RowReason(s.reasons, 3) == EmbervaleLoot::kReasonUnsafe, "chest kill switch -> reason 5");
        in.chestsAllowed = true;
        in.lockOk = false;
        s = ComputeRows(in);
        CHECK(s.available == 0x7 && EmbervaleLoot::RowReason(s.reasons, 3) == EmbervaleLoot::kReasonSiteFailed, "lock offsets missing -> row 4 reason 2");
        in.conflict = true;
        s = ComputeRows(in);
        CHECK(s.available == 0 && EmbervaleLoot::RowReason(s.reasons, 0) == EmbervaleLoot::kReasonConflict &&
                EmbervaleLoot::RowReason(s.reasons, 3) == EmbervaleLoot::kReasonConflict,
            "conflict -> reason 3 on all rows");
        in.conflict = false;
        in.dedicatedServer = true;
        s = ComputeRows(in);
        CHECK(s.available == 0 && EmbervaleLoot::RowReason(s.reasons, 1) == EmbervaleLoot::kReasonUnsafe, "dedicated server -> reason 5");
        in.dedicatedServer = false;
        in.inactive = true;
        s = ComputeRows(in);
        CHECK(s.available == 0 && EmbervaleLoot::RowReason(s.reasons, 2) == EmbervaleLoot::kReasonStarting, "mod deactivated -> no row available");

        // G4: every reason, the same rule as in the menu. The saved choice changes; effective never
        // does (enabled & available).
        const struct { LONG reason; bool edit; } rules[] = { { EmbervaleLoot::kReasonOk, true }, { EmbervaleLoot::kReasonClient, true },
            { EmbervaleLoot::kReasonSiteFailed, false }, { EmbervaleLoot::kReasonConflict, false }, { EmbervaleLoot::kReasonStarting, true },
            { EmbervaleLoot::kReasonUnsafe, false }, { EmbervaleLoot::kReasonNoLocalPlayer, true }, { EmbervaleLoot::kReasonWaiting, true },
            { EmbervaleLoot::kReasonRestart, true }, { EmbervaleLoot::kReasonListPaused, true } };
        static_assert(sizeof(rules) / sizeof(rules[0]) == EmbervaleLoot::kReasonLast + 1, "every reason is listed");
        for (const auto& rule : rules)
        {
            CHECK(EmbervaleLoot::ReasonAllowsEdit(static_cast<EmbervaleLoot::Reason>(rule.reason)) == rule.edit &&
                    EditableMask(rule.reason * 0x1111) == (rule.edit ? 0xFu : 0u),
                "reason %ld editable=%d", rule.reason, rule.edit ? 1 : 0);
            LONG req[4] = { 1, 1, 1, 1 };
            LONG ack[4] = { 0, 0, 0, 0 };
            const ToggleOutcome t = ApplyToggleRequests(0x6, EditableMask(rule.reason * 0x1111), req, ack);
            CHECK(t.enabled == (rule.edit ? 0x9u : 0x6u) && t.ignored == (rule.edit ? 0u : 0xFu) && t.anyAck && ack[3] == 1,
                "reason %ld: presses are %s, always acked", rule.reason, rule.edit ? "saved" : "ignored");
        }
        // Until 1.0.0 an unknown reason locked a row, because the two DLLs could be of different
        // versions. Now both sides are in one DLL, and menu_state.h locks only the hard failures.
        for (LONG reason = 0; reason < 16; ++reason)
            CHECK(EmbervaleLoot::ReasonAllowsEdit(static_cast<EmbervaleLoot::Reason>(reason)) == ((EditableMask(reason) & 1u) != 0),
                "reason %ld: the menu and the engine agree", reason);

        // F-ack-before-enabled: one publish writes masks and acks, then bumps stateSeq once.
        EmbervaleLoot::MenuState sh{};
        sh.ackedRequests[2] = 4;
        PublishedState ps;
        ps.enabled = 0x2;
        ps.available = 0xF;
        ps.effective = 0x2;
        ps.reasons = 0;
        ps.mode = EmbervaleLoot::kModeSolo;
        const LONG acks[4] = { 1, 0, 4, 0 };
        CHECK(PublishState(sh, ps, acks) && sh.stateSeq == 1 && sh.enabledMask == 0x2 && sh.ackedRequests[0] == 1 &&
                sh.availableMask == 0xF && sh.mode == EmbervaleLoot::kModeSolo,
            "publish: masks and acks, stateSeq +1");
        CHECK(!PublishState(sh, ps, acks) && sh.stateSeq == 1, "unchanged publish: stateSeq kept");
        ps.enabled = 0x3;
        CHECK(PublishState(sh, ps, nullptr) && sh.stateSeq == 2 && sh.ackedRequests[0] == 1, "no acks: ack counters untouched");

        // R2-2: arming only before the first world of the process (the freeze makes the write safe).
        CHECK(ArmGateFor(true, false, 999999) == kArmNow, "the identity site is silent: no world, arm");
        CHECK(ArmGateFor(true, true, 1000) == kArmWaitWorld, "our player was seen: wait, even at startup");
        CHECK(ArmGateFor(false, false, kBlindArmWindowMs - 1) == kArmNow, "no proof: startup window -> arm");
        CHECK(ArmGateFor(false, false, kBlindArmWindowMs) == kArmWaitNoSource, "no proof, late (hot load / reload): wait");
        CHECK(ArmGateFor(false, true, 0) == kArmWaitWorld, "a world seen earlier (stale position, loading screen): wait");
        CHECK(ArmGateFor(true, true, 999999) == kArmWaitWorld, "loading screen (no match for a while, world seen): wait");
    }

    // ---- ThreadFreeze (docs/loot-menu.md 9.8) ----

    LONG WaitCounter(volatile LONG* counter, LONG atLeast)
    {
        for (int i = 0; i < 2000 && *counter < atLeast; ++i)
            Sleep(1);
        return *counter;
    }

    void TestThreadFreeze()
    {
        // Thread A: lock inc [counterA]; jmp $   -> parks at +7, inside a 9-byte "site" at +0.
        // Thread B: lock inc [counterB]; jmp back -> keeps counting (is it really suspended?).
        auto* page = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
        if (page == nullptr)
        {
            CHECK(false, "freeze: no page");
            return;
        }
        auto emitInc = [&](std::size_t at, std::size_t counter) {
            const std::int32_t disp = static_cast<std::int32_t>(counter - (at + 7));
            page[at] = 0xF0;
            page[at + 1] = 0xFF;
            page[at + 2] = 0x05;
            std::memcpy(page + at + 3, &disp, 4);
        };
        emitInc(0x00, 0x800);
        page[0x07] = 0xEB;
        page[0x08] = 0xFE;
        emitInc(0x40, 0x804);
        page[0x47] = 0xEB;
        page[0x48] = 0xF7;
        FlushInstructionCache(GetCurrentProcess(), page, 0x100);
        auto* counterA = reinterpret_cast<volatile LONG*>(page + 0x800);
        auto* counterB = reinterpret_cast<volatile LONG*>(page + 0x804);
        DWORD tidA = 0, tidB = 0;
        HANDLE a = CreateThread(nullptr, 0x10000, reinterpret_cast<LPTHREAD_START_ROUTINE>(page), nullptr, 0, &tidA);
        HANDLE b = CreateThread(nullptr, 0x10000, reinterpret_cast<LPTHREAD_START_ROUTINE>(page + 0x40), nullptr, 0, &tidB);
        CHECK(a != nullptr && b != nullptr, "freeze: test threads");
        CHECK(WaitCounter(counterA, 1) == 1 && WaitCounter(counterB, 1000) >= 1000, "freeze: test threads running");
        const std::uint64_t base = reinterpret_cast<std::uint64_t>(page);

        static LootPatch::ThreadFreeze freeze;
        LootPatch::CodeRange site{ base, 9 };
        CHECK(freeze.Freeze(&site, 1) == LootPatch::kFreezeBusy && freeze.busyThread == tidA && freeze.busyIp == base + 7 && !freeze.Frozen(),
            "a thread between the two instructions of a site: busy, all resumed (tid %lu ip +0x%llX)", freeze.busyThread,
            static_cast<unsigned long long>(freeze.busyIp - base));
        LONG b1 = *counterB;
        Sleep(30);
        CHECK(*counterB != b1, "busy: the threads run again");

        LootPatch::CodeRange atStart{ base + 7, 2 };
        CHECK(freeze.Freeze(&atStart, 1) == LootPatch::kFreezeOk && freeze.Frozen(), "a thread at the first byte of a site is not inside it");
        CHECK(freeze.Contains(tidA) && freeze.Contains(tidB) && !freeze.Contains(GetCurrentThreadId()) && freeze.Count() >= 2 && freeze.rounds >= 2,
            "freeze: both test threads suspended, the caller not (%d threads, %d rounds)", freeze.Count(), freeze.rounds);
        b1 = *counterB;
        Sleep(50);
        const LONG b2 = *counterB;
        // While frozen: heap-free writes over thread B's loop (WriteCode without a message), restored
        // before thawing.
        const std::uint8_t jump[5] = { 0xE9, 0x00, 0x00, 0x00, 0x00 };
        std::uint8_t loopB[5];
        std::memcpy(loopB, page + 0x40, 5);
        const bool wrote = LootPatch::WriteCode(base + 0x40, jump, 5, loopB, nullptr, 0);
        const bool refused = !LootPatch::WriteCode(base + 0x40, jump, 5, loopB, nullptr, 0);
        const bool restored = LootPatch::WriteCode(base + 0x40, loopB, 5, jump, nullptr, 0);
        freeze.Thaw();
        CHECK(b1 == b2, "frozen: thread B made no progress (%ld -> %ld)", b1, b2);
        CHECK(wrote && refused && restored, "WriteCode without a message while frozen (write, refuse, restore)");
        CHECK(!freeze.Frozen() && WaitCounter(counterB, b2 + 1000) >= b2 + 1000, "thawed: thread B counts again");

        // Every length of a site, with thread A at each of its bytes and right behind it.
        for (std::uint32_t length : { 4u, 8u, 9u, 10u })
            for (std::uint32_t at = 0; at <= length; ++at)
            {
                const LootPatch::CodeRange range{ base + 7 - at, length };
                const LootPatch::FreezeStatus status = freeze.Freeze(&range, 1);
                freeze.Thaw();
                CHECK(status == (at != 0 && at < length ? LootPatch::kFreezeBusy : LootPatch::kFreezeOk), "a thread at byte %u of %u: %d", at,
                    length, static_cast<int>(status));
            }

        LootPatch::CodeRange elsewhere[2] = { { base + 0x200, 10 }, { base + 0x300, 9 } };
        CHECK(freeze.Freeze(elsewhere, 2) == LootPatch::kFreezeOk, "no thread inside the ranges: ok");
        freeze.Thaw();
        CHECK(freeze.Freeze(nullptr, 0) == LootPatch::kFreezeOk && freeze.Count() >= 2, "no ranges: ok");
        freeze.Thaw();

        // A thread started after the first list: suspended as well.
        DWORD tidC = 0;
        HANDLE c = CreateThread(nullptr, 0x10000, reinterpret_cast<LPTHREAD_START_ROUTINE>(page + 0x40), nullptr, 0, &tidC);
        CHECK(c != nullptr && freeze.Freeze(&site, 0) == LootPatch::kFreezeOk && freeze.Contains(tidC), "a new thread is suspended too");
        freeze.Thaw();

        for (HANDLE t : { a, b, c })
        {
            if (t != nullptr)
            {
                TerminateThread(t, 0);
                WaitForSingleObject(t, 5000);
                CloseHandle(t);
            }
        }
        // Exited threads are not in the list (not a failure).
        CHECK(freeze.Freeze(&site, 1) == LootPatch::kFreezeOk && !freeze.Contains(tidA) && !freeze.Contains(tidB), "exited threads: ok");
        freeze.Thaw();
        VirtualFree(page, 0, MEM_RELEASE);
    }

    // ---- perf-drop-attribution-before-cap and R2-3 through the wrapper ----

    struct FakeDrop
    {
        std::uint8_t alo[8];
        std::int64_t transform[3];
        std::uint8_t pad[8];
        const std::uint8_t* guid;        // +0x28
    };
    static_assert(offsetof(FakeDrop, guid) == LootRuntime::kEntityGuidOffset, "guid pointer at +0x28");
    FakeDrop g_drops[30];
    int g_transformReads = 0;
    int g_dropsExtended = 0;
    float g_dropDistance = 1.0f;
    std::uint8_t g_dropRecord[0x600];

    void** FakeDropComponent(void* out, void* entity, std::uint64_t accessor)
    {
        auto* result = static_cast<void**>(out);
        *result = nullptr;
        auto* e = static_cast<FakeDrop*>(entity);
        if (accessor == 0x478)
            *result = e->alo;
        else if (accessor == 0x480)
        {
            ++g_transformReads;
            *result = e->transform;
        }
        return result;
    }

    // The vanilla magnet as far as hook A sees it: one call per candidate item.
    void FakeTrampolineDrops(void* record, std::uintptr_t)
    {
        for (int i = 0; i < 30; ++i)
            g_dropsExtended += LootExtRangeA(record, &g_drops[i], 5000u + static_cast<std::uint32_t>(i), g_dropDistance) > 0.0f ? 1 : 0;
    }

    void TestDropCapOrder()
    {
        using namespace LootRuntime;
        static LootPatch::StubData data;
        std::memset(&data, 0, sizeof(data));
        data.boxSize = 7.0f;
        static FakeFrame serverFrame;
        static FakeCtx ctx{ &serverFrame, 1 };
        SetFrame(serverFrame, kRoleServer, 500, 0x1000);
        UseFrameLayout(true);
        static std::int64_t hostPos[3] = { 0, 0, 0 };
        for (std::uint32_t off = 0; off + 8 <= sizeof(g_dropRecord); off += 8)
            std::memcpy(g_dropRecord + off, &off, 4);
        void* worldPtr = &ctx;
        std::memcpy(g_dropRecord, &worldPtr, 8);
        std::int64_t* posPtr = hostPos;
        std::memcpy(g_dropRecord + 0x28, &posPtr, 8);
        GameFns f;
        f.playerId = &FakePlayerId;
        f.getComponent = &FakeDropComponent;
        f.hasComponent = &FakeHas;
        f.query = &FakeQuery;
        f.listCleanup = &FakeCleanup;
        SetGameFns(f);
        SetLooseOffsets();
        g_data = &data;
        SetInput(g_dropRecord);
        g_trampoline = &FakeTrampolineDrops;
        g_playerPosOffset = 0x28;
        g_looseInstalled.store(1);
        g_uiOpen.store(0);
        g_effective.store(kRowDropsBit | kRowCorpsesBit);
        g_dropsRadius.store(8.0f);
        g_fakePlayer = 5;
        ResetHookState();
        g_trampoline = &FakeTrampoline;             // first call: opens world 1 and records player 5
        LootMagnetWrapper(g_dropRecord, 1);
        g_trampoline = &FakeTrampolineDrops;
        g_localIdentity.store(PackIdentity(g_worldGeneration.load(), 5));
        Sleep(120);
        for (FakeDrop& d : g_drops)
        {
            std::memset(&d, 0, sizeof(d));          // ALO exclude 0: a mined drop at the host's feet
        }
        // Hosting: a guest 40 m away was seen just now.
        const std::int64_t M = 1ll << 32;
        const std::int64_t guest[3] = { 40 * M, 0, 0 };
        g_ring.Record(6, GetTickCount(), guest);

        // A latched pass fault (TestInteractPass) keeps the pass off even with g_passEnabled = 1.
        g_passEnabled.store(1);
        g_world = FakeWorld{};
        g_transformReads = 0;
        g_dropsExtended = 0;
        const std::uint32_t capped = g_counters.capped.load();
        LootMagnetWrapper(g_dropRecord, 1);
        CHECK(g_dropsExtended == static_cast<int>(kCandidateCap), "hosting: 24 of 30 drops extended (%d)", g_dropsExtended);
        CHECK(g_transformReads == static_cast<int>(kCandidateCap),
            "drop attribution runs only below the cap: %d position reads for 30 drops", g_transformReads);
        CHECK(g_counters.capped.load() - capped == 30 - kCandidateCap, "6 capped");
        CHECK(g_passLatchedOff.load() == 1 && g_world.queries == 0, "R2-3: a latched pass fault keeps the wrapper from running the pass");

        // The guest stands on the drops: all yielded, none extended, each read once (cap not reached).
        for (FakeDrop& d : g_drops)
            d.transform[0] = 26 * M; // 14 m from the guest
        Me().loose.Clear();
        Sleep(120);
        g_transformReads = 0;
        g_dropsExtended = 0;
        g_ring.Record(6, GetTickCount(), guest);
        LootMagnetWrapper(g_dropRecord, 1);
        CHECK(g_dropsExtended == 0 && g_transformReads == 30, "drops within 15 m of the guest are left to the game");
        CHECK(g_drops[0].transform[0] == 26 * M && [] {
            LooseTry t;
            int lines = 0;
            for (; g_looseRing.Pop(t); ++lines)
                if (t.reason != kReasonOtherPlayer || t.outcome != kStoppedUnknown)
                    return false;
            return lines == 30;
        }(), "one line each: other_player_near");

        // Out of reach: no position read, no attribution, not counted as left to the guest.
        Sleep(120);
        g_transformReads = 0;
        g_dropDistance = 8.5f;
        g_ring.Record(6, GetTickCount(), guest);
        const std::uint32_t yielded = g_counters.dropsYielded.load(), cappedOut = g_counters.capped.load();
        LootMagnetWrapper(g_dropRecord, 1);
        CHECK(g_dropsExtended == 0 && g_transformReads == 0 && g_counters.dropsYielded.load() == yielded && g_counters.capped.load() == cappedOut,
            "drops out of reach cost nothing (%d position reads)", g_transformReads);
        g_dropDistance = 1.0f;
        g_passEnabled.store(0);
        g_effective.store(0);
        g_data = nullptr;
        g_trampoline = nullptr;
    }

    // ---- loose items: the magnet's checks in its order, with the real stubs and hooks (9.13) ----

    struct GateItem
    {
        std::uint8_t pad[LootRuntime::kEntityGuidOffset];
        const std::uint8_t* guid;                // +0x28
        std::uint32_t id;
        float distance;
        bool ground, inventory;                  // no AreaLootOverride; put down
        bool blocked, areaLoot;                  // with AreaLoot, the game skips the sight test
        bool areaLootWrong;                      // only our own read says so
        bool inBase, fits, hasLive, hasTemplate;
        LootRuntime::PickupItemData live, fromTemplate;
        int fault;                               // which of our own reads faults, see below
        float openAt[2];                         // blocked, but not for a ray with these two heights
    };
    static_assert(offsetof(GateItem, guid) == LootRuntime::kEntityGuidOffset, "guid pointer at +0x28");
    enum GateFault : int { kFaultNone, kFaultLive, kFaultLiveData, kFaultStatic, kFaultStaticData, kFaultAreaLoot, kFaultGuid };
    enum GateCause : int { kCauseRange, kCauseSight, kCauseData, kCauseRights, kCauseBase, kCauseCanTake, kCauseLeft, kCauseTaken };

    struct GateStep
    {
        std::uint32_t id;
        bool extended;
        GateCause cause;
        std::uint32_t scratchId, stage; // after hook A
        float rays[2];                  // the heights the game's sight ray would use
        bool pulled;                    // hook N: too far to take, so the game pulls it to the player
    };
    struct GateGame
    {
        StubRig* rig = nullptr;
        std::vector<GateItem*> items;
        std::vector<GateStep> steps;       // of the last magnet call
        std::function<void(GateItem&)> between; // after hook A, for each item that got past it
        int itemReads = 0;                 // of the live component
        bool gate = false;                 // the magnet's second argument, for items of its own reach
        int room = -1;                     // of the bag, as it was before the call; -1 = GateItem::fits decides
        int calls = 0, extendedCalls = 0;
    };
    GateGame g_gates;
    const std::uint8_t kGateGuid[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };

    void** GateGetComponent(void* out, void* entity, std::uint64_t accessor)
    {
        static std::uint8_t zero[8] = {};
        auto* item = static_cast<GateItem*>(entity);
        auto* result = static_cast<void**>(out);
        *result = nullptr;
        REQUIRE(accessor != 0x468, "a static accessor never goes to getComponent");
        if (accessor == 0x478 && !item->ground)
            *result = zero;
        else if (accessor == 0x510 && item->inventory)
            *result = zero;
        else if (accessor == 0x4D0)
        {
            ++g_gates.itemReads;
            if (item->fault == kFaultLive)
                *static_cast<volatile int*>(nullptr) = 1;
            if (item->hasLive)
                *result = item->fault == kFaultLiveData ? reinterpret_cast<void*>(0x10) : &item->live;
        }
        return result;
    }

    void* GateStatic(void* entity, std::uint64_t accessor)
    {
        auto* item = static_cast<GateItem*>(entity);
        REQUIRE(accessor == 0x468, "only the static accessor goes to staticComponent");
        if (item->fault == kFaultStatic)
            *static_cast<volatile int*>(nullptr) = 1;
        return !item->hasTemplate ? nullptr : item->fault == kFaultStaticData ? reinterpret_cast<void*>(0x10) : &item->fromTemplate;
    }

    bool GateHas(void* entity, std::uint64_t accessor)
    {
        auto* item = static_cast<GateItem*>(entity);
        if (accessor != 0x470)
            return false;
        if (item->fault == kFaultAreaLoot)
            *static_cast<volatile int*>(nullptr) = 1;
        return item->areaLoot || item->areaLootWrong;
    }

    // One item, from hook A on (0x2F4F1B). The stubs run as machine code.
    GateCause RunGateItem(void* record, GateItem& item, GateStep& step)
    {
        StubRig& rig = *g_gates.rig;
        const auto run = reinterpret_cast<HarnessFn>(rig.harness);
        static HarnessCtx c;
        auto prepare = [&](std::uint32_t stub) {
            PrepareCtx(c, reinterpret_cast<std::uint64_t>(rig.code + stub));
            c.inRbx = reinterpret_cast<std::uint64_t>(record);
            c.inRdi = item.id;
            c.entity = reinterpret_cast<std::uint64_t>(&item);
            SetXmm(c, 7, item.distance);
        };
        prepare(LootPatch::kCodeStubA);
        SetXmm(c, 0, item.distance);
        SetXmm(c, 6, 0.0f);
        c.inXmm[11][0] = 0.0f;
        SetXmm(c, 13, 3.5f);
        run(&c);
        step.scratchId = rig.data->scratchId;
        step.stage = rig.data->stage;
        step.extended = rig.data->extActive != 0 && step.scratchId == item.id && rig.data->scratchRange > 0.0f;
        if (c.exitCode != kExitContA)
            return kCauseRange;
        if (g_gates.between)
            g_gates.between(item);
        step.rays[0] = rig.data->rayPlayer;
        step.rays[1] = rig.data->rayItem;
        const bool open = item.openAt[0] != 0.0f && item.openAt[0] == step.rays[0] && item.openAt[1] == step.rays[1];
        if (item.blocked && !open && !item.areaLoot)
            return kCauseSight;
        if (!item.hasLive)
            return kCauseData;
        if ((g_rights.value & 8) == 0)
            return kCauseRights;
        if ((g_rights.value & 4) == 0 && item.inBase)
            return kCauseBase;
        prepare(LootPatch::kCodeStubB);
        SetXmm(c, 0, 1.75f);
        run(&c);
        if (c.exitCode == kExitSkip)
            return kCauseRange;
        if (c.exitCode != kExitAfterGate && !g_gates.gate)
            return kCauseLeft; // the collect gate is closed
        const LootRuntime::PickupItemData& data = item.live.itemId != 0 ? item.live : item.fromTemplate;
        if (data.itemId == 0 || data.amount == 0 || !item.fits)
            return kCauseCanTake;
        const std::uint32_t rest = g_gates.room < 0 || data.amount <= g_gates.room ? 0 : data.amount - g_gates.room;
        if (RunCanTake(rig, reinterpret_cast<std::uint64_t>(rig.code + LootPatch::kCodeStubPartial), rest,
                static_cast<std::uint16_t>(data.amount), c))
            return kCauseCanTake;
        prepare(LootPatch::kCodeStubN);
        SetXmm(c, 12, 0.5f);
        run(&c);
        step.pulled = c.exitCode == kExitPull;
        return c.exitCode == kExitTake ? kCauseTaken : kCauseLeft;
    }

    void* GateLookup(void*, std::uint32_t id)
    {
        for (GateItem* item : g_gates.items)
            if (item->id == id)
                return item;
        return nullptr;
    }

    void GateMagnet(void* record, std::uintptr_t gate)
    {
        ++g_gates.calls;
        g_gates.gate = gate != 0;
        g_gates.extendedCalls += LootRuntime::g_data->extActive;
        g_gates.steps.clear();
        const std::vector<GateItem*> items = g_gates.items;
        for (GateItem* item : items)
        {
            GateStep step = { item->id, false, kCauseRange, 0, 0, {}, false };
            step.cause = RunGateItem(record, *item, step);
            g_gates.steps.push_back(step);
        }
    }

    void OneItemMagnet(void* record, std::uintptr_t)
    {
        GateStep step = {};
        RunGateItem(record, *g_gates.items[0], step);
        RaiseException(0xE0424242, 0, 0, nullptr); // the magnet faults after its first item
    }

    bool CallHandlesFault(void* record)
    {
        __try
        {
            LootMagnetWrapper(record, 0);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return true;
        }
        return false;
    }

    struct LooseCounts
    {
        std::uint32_t t[LootRuntime::kLooseTotals];
        LooseCounts()
        {
            for (int i = 0; i < LootRuntime::kLooseTotals; ++i)
                t[i] = LootRuntime::g_looseTotals[i].load();
        }
        std::uint32_t Since(const LooseCounts& before, int i) const { return t[i] - before.t[i]; }
        std::uint32_t Tries(const LooseCounts& before) const
        {
            std::uint32_t sum = 0;
            for (int i = 0; i < LootRuntime::kLooseOutcomes; ++i)
                sum += Since(before, LootRuntime::kTotalTries + i);
            return sum;
        }
    };

    std::uint8_t g_gateRecord[0x600];
    FakeFrame g_gateFrame;
    void SetUpGates(StubRig& rig)
    {
        using namespace LootRuntime;
        const std::uint64_t hooks[2] = { reinterpret_cast<std::uint64_t>(&LootExtRangeA), reinterpret_cast<std::uint64_t>(&LootHookN) };
        std::memcpy(rig.code + LootPatch::kCodePointers, hooks, sizeof(hooks));
        g_gates = GateGame{};
        g_gates.rig = &rig;

        std::uint8_t* const record = g_gateRecord;
        static FakeCtx ctx{ &g_gateFrame, 1 };
        static std::int64_t pos[3] = { 7ll << 32, -(3ll << 32), 1ll << 31 };
        for (std::uint32_t off = 0; off + 8 <= sizeof(g_gateRecord); off += 8)
            std::memcpy(record + off, &off, 4);
        void* ctxPtr = &ctx;
        std::memcpy(record, &ctxPtr, 8);
        std::int64_t* posPtr = pos;
        std::memcpy(record + 0x28, &posPtr, 8);
        UseFrameLayout(true);
        GameFns f;
        f.playerId = &FakePlayerId;
        f.getComponent = &GateGetComponent;
        f.staticComponent = &GateStatic;
        f.hasComponent = &GateHas;
        f.rights = &FakeRights;
        f.lookup = &GateLookup;
        SetGameFns(f);
        SetLooseOffsets();
        SetRightsRecord(record, g_rightsInfos);
        SetInput(record);
        g_rights = RightsModel{};
        g_data = rig.data;
        g_trampoline = &GateMagnet;
        g_playerPosOffset = 0x28;
        g_looseInstalled.store(1);
        g_passEnabled.store(0);
        g_uiOpen.store(0);
        g_effective.store(kRowDropsBit | kRowGroundBit);
        g_dropsRadius.store(8.0f);
        g_groundRadius.store(8.0f);
        g_fakePlayer = 5;
        g_passChecks.rightsTest = true;
        g_missingAccessors.store(0);
        // These tests take several items in one call. With the rule on: TestStacks.
        g_protectStacks.store(0);
        LooseTry line;
        while (g_looseRing.Pop(line))
        {
        }
    }

    void TestLooseTries(const LootPlan::Plan& plan)
    {
        using namespace LootRuntime;
        StubRig& rig = BuildRig(plan);
        CHECK(rig.ok, "stub rig");
        if (!rig.ok)
            return;
        std::uint8_t* const record = g_gateRecord;
        FakeFrame& server = g_gateFrame;
        SetUpGates(rig);
        LooseTry line;
        std::uint64_t sim = 0x1000;
        // A new world without items; the next call is an extended one.
        auto newWorld = [&] {
            ResetHookState();
            g_localIdentity.store(0); // as the worker does when it starts
            SetFrame(server, kRoleServer, 1000, ++sim);
            const std::vector<GateItem*> items = g_gates.items;
            g_gates.items.clear();
            LootMagnetWrapper(record, 0);
            g_gates.items = items;
            g_localIdentity.store(PackIdentity(g_worldGeneration.load(), 5));
        };
        auto idle = [&] {
            return rig.data->extActive == 0 && rig.data->extThread == 0 && rig.data->scratchId == 0 && rig.data->scratchRange == 0.0f &&
                rig.data->stage == 0 && rig.data->boxSize == 7.0f;
        };
        auto call = [&] {
            const int before = g_gates.extendedCalls;
            LootMagnetWrapper(record, 0);
            CHECK(idle(), "nothing of the call is left");
            return g_gates.extendedCalls != before;
        };
        std::uint32_t nextId = 100;
        auto make = [&](float distance) {
            GateItem item = {};
            item.guid = kGateGuid;
            item.id = nextId++;
            item.distance = distance;
            item.fits = item.hasLive = item.hasTemplate = true;
            item.live = PickupItemData{ 0xAABBCCDDu, 1, 2, 4 };
            item.fromTemplate = PickupItemData{ 0x11223344u, 5, 6, 9 };
            return item;
        };

        // ---- each result once, in one call ----
        {
            enum { kOk, kBlocked, kNoData, kFull, kTemplateFull, kNoId, kNoTemplate, kNoAmount, kNoIdBlocked, kArea, kAreaWrong, kBase, kCount };
            static GateItem items[kCount];
            auto expect = [&](const char* what, std::uint8_t rights, bool unknown, bool rightsTest, const int (&want)[kCount]) {
                for (GateItem& item : items)
                    item = make(3.0f);
                items[kBlocked].blocked = true;
                items[kNoData].hasLive = false;
                items[kFull].fits = false;
                items[kTemplateFull].live.itemId = 0;
                items[kTemplateFull].fits = false;
                items[kNoId].live.itemId = items[kNoId].fromTemplate.itemId = 0;
                items[kNoTemplate].live.itemId = items[kNoTemplate].fromTemplate.itemId = 0;
                items[kNoTemplate].hasTemplate = false;
                items[kNoAmount].live.amount = 0;
                items[kNoIdBlocked].live.itemId = items[kNoIdBlocked].fromTemplate.itemId = 0;
                items[kNoIdBlocked].blocked = true;
                items[kArea].blocked = items[kArea].areaLoot = true;
                items[kAreaWrong].blocked = items[kAreaWrong].areaLootWrong = true;
                items[kBase].inBase = true;
                g_gates.items.clear();
                for (GateItem& item : items)
                    g_gates.items.push_back(&item);
                g_rights.value = rights;
                g_rights.unknown = unknown;
                g_passChecks.rightsTest = rightsTest;
                newWorld();
                const LooseCounts before;
                CHECK(call() && g_gates.steps.size() == kCount, "%s", what);
                const LooseCounts after;
                std::uint32_t sum[kLooseOutcomes] = {};
                bool inserted = false;
                for (int i = 0; i < kCount; ++i)
                {
                    ++sum[want[i]];
                    const LooseCache::Entry* e = Me().loose.Touch(items[i].id, GetTickCount(), inserted);
                    CHECK(g_gates.steps[i].extended && !inserted && e->outcome == want[i] && e->outcomes == 1u << want[i], "%s, item %d: %d, expected %d",
                        what, i, e->outcome, want[i]);
                    CHECK((e->sightBlocked != 0) == (want[i] == kSightBlocked && i != kNoIdBlocked), "%s, item %d: quick retries", what, i);
                }
                for (int o = 0; o < kLooseOutcomes; ++o)
                    CHECK(after.Since(before, kTotalTries + o) == sum[o] && after.Since(before, kTotalItems + o) == sum[o], "%s: result %d", what, o);
            };
            const int all[kCount] = { kHookNReached, kSightBlocked, kNoPickupData, kInventoryRefused, kInventoryRefused, kNoItemId, kCanTakeUnknown,
                kCanTakeUnknown, kSightBlocked, kHookNReached, kStoppedUnknown, kHookNReached };
            expect("all rights", 0x3F, false, true, all);
            expect("exactly both rights", 0x0C, false, true, all);
            const int unsure[kCount] = { kHookNReached, kStoppedUnknown, kNoPickupData, kInventoryRefused, kInventoryRefused, kNoItemId,
                kCanTakeUnknown, kCanTakeUnknown, kStoppedUnknown, kHookNReached, kStoppedUnknown, kHookNReached };
            expect("rights test unknown", 0x3F, false, false, unsure);
            expect("rights unknown", 0x3F, true, true, unsure);
            // In the template case, the live id is 0: all of its data comes from the template.
            const int noBase[kCount] = { kHookNReached, kSightOrBaseRights, kNoPickupData, kInventoryRefused, kInventoryRefused, kNoItemId,
                kCanTakeUnknown, kCanTakeUnknown, kSightOrBaseRights, kHookNReached, kSightOrBaseRights, kSightOrBaseRights };
            expect("no EditBase", 0x0A, false, true, noBase);
            // Without EditWorld, the call isn't extended, so there are no tries.
            g_rights = RightsModel{};
            g_rights.value = 0x06;
            g_passChecks.rightsTest = true;
            newWorld();
            const LooseCounts before;
            CHECK(!call(), "no EditWorld: not extended");
            const LooseCounts after;
            CHECK(after.Tries(before) == 0 && after.Since(before, kTotalNoRights) == 1 && after.Since(before, kTotalNoAccessor) == 0,
                "counted apart, not as a try");
            g_rights = RightsModel{};
        }

        // ---- random items: one result each, never more than is true, and the same decisions without the item data ----
        {
            std::uint32_t seed = 99;
            auto random = [&](std::uint32_t n) {
                seed = seed * 1664525u + 1013904223u;
                return (seed >> 8) % n;
            };
            int tries = 0, sure[kLooseOutcomes] = {};
            for (int round = 0; round < 600; ++round)
            {
                std::vector<GateItem> items;
                for (std::uint32_t i = random(30); i > 0; --i)
                {
                    GateItem item = make(static_cast<float>(random(100)) * 0.1f);
                    item.ground = random(2) == 0;
                    item.inventory = random(12) == 0;
                    item.blocked = random(3) == 0;
                    item.areaLoot = random(6) == 0;
                    item.inBase = random(3) == 0;
                    item.fits = random(4) != 0;
                    item.hasLive = random(6) != 0;
                    item.hasTemplate = random(6) != 0;
                    item.live.itemId = random(3) == 0 ? 0 : item.live.itemId;
                    item.live.amount = random(8) == 0 ? 0 : item.live.amount;
                    item.fromTemplate.itemId = !item.hasTemplate || random(3) == 0 ? 0 : item.fromTemplate.itemId;
                    items.push_back(item);
                }
                g_gates.items.clear();
                for (GateItem& item : items)
                    g_gates.items.push_back(&item);
                g_rights.value = static_cast<std::uint8_t>(random(4) == 0 ? 0x0A : 0x3F);
                g_rights.unknown = random(5) == 0;
                g_passChecks.rightsTest = random(5) != 0;
                std::vector<GateStep> first;
                for (int off = 0; off < 2; ++off)
                {
                    g_itemReadOff.store(static_cast<std::uint32_t>(off));
                    newWorld();
                    const int reads = g_gates.itemReads;
                    const LooseCounts before;
                    REQUIRE(call(), "extended");
                    const LooseCounts after;
                    std::uint32_t extended = 0, hookN = 0, taken = 0;
                    for (std::size_t i = 0; i < g_gates.steps.size(); ++i)
                    {
                        const GateStep& s = g_gates.steps[i];
                        REQUIRE(s.stage == 0 && (s.extended || s.scratchId == 0), "after hook A: only this item, at stage 0");
                        if (off != 0)
                            REQUIRE(first[i].extended == s.extended && first[i].cause == s.cause, "round %d: the item data changed a decision", round);
                        if (!s.extended)
                            continue;
                        ++extended;
                        hookN += s.cause == kCauseTaken || s.cause == kCauseLeft ? 1 : 0;
                        taken += s.cause == kCauseTaken ? 1 : 0;
                        const LooseCache::Entry* e = Me().loose.Find(s.id, GetTickCount());
                        REQUIRE(e != nullptr, "in the cache");
                        if (e == nullptr)
                            continue;
                        const GateItem& item = items[i];
                        const PickupItemData& data = item.live.itemId != 0 ? item.live : item.fromTemplate;
                        const bool ok = e->outcome == kNoPickupData ? !item.hasLive
                            : e->outcome == kSightBlocked ? s.cause == kCauseSight
                            : e->outcome == kSightOrBaseRights ? s.cause == kCauseSight || s.cause == kCauseBase
                            : e->outcome == kInventoryRefused ? s.cause == kCauseCanTake && data.itemId != 0 && data.amount != 0 && !item.fits
                            : e->outcome == kNoItemId ? s.cause == kCauseCanTake && data.itemId == 0
                            : e->outcome == kCanTakeUnknown ? s.cause == kCauseCanTake
                            : e->outcome == kHookNReached ? s.cause == kCauseTaken : s.cause != kCauseCanTake && s.cause != kCauseTaken;
                        REQUIRE(ok, "round %d item %zu: result %d, but the cause is %d", round, i, e->outcome, s.cause);
                        if (off == 0)
                            ++sure[e->outcome];
                        else
                            REQUIRE(e->outcome == kHookNReached || e->outcome == kStoppedUnknown || e->outcome == kCanTakeUnknown, "no data: unknown");
                    }
                    REQUIRE(after.Tries(before) == extended && extended <= kCandidateCap, "round %d: %u results for %u tries", round,
                        after.Tries(before), extended);
                    REQUIRE(after.Since(before, kTotalTries + kHookNReached) == hookN && after.Since(before, kTotalTakes) == taken &&
                            after.Since(before, kTotalRepeats) == 0 && after.Since(before, kTotalQuickRetries) == 0, "round %d: hook N", round);
                    REQUIRE(off == 0 || g_gates.itemReads == reads, "switched off: no reads");
                    if (off == 0)
                        first = g_gates.steps;
                    tries += extended;
                }
            }
            g_itemReadOff.store(0);
            g_rights = RightsModel{};
            g_passChecks.rightsTest = true;
            bool each = true;
            for (int i = 0; i < kLooseOutcomes; ++i)
                each = each && (i == kPartialRefused ? sure[i] == 0 : sure[i] >= 20); // no canTake stub in this model
            CHECK(tries > 5000 && each, "%d tries, each result often enough (fewest: %d)", tries, *std::min_element(sure, sure + kPartialRefused));
            while (g_looseRing.Pop(line))
            {
            }
        }

        // ---- several calls: lines, hook N twice, quick retries ----
        const auto find = [&](const GateItem& item) { return Me().loose.Find(item.id, GetTickCount()); };
        {
            GateItem near_ = make(3.5f), far_ = make(3.6f), full = make(2.0f), last = make(1.0f);
            near_.blocked = far_.blocked = last.blocked = true;
            last.ground = true;
            last.live.itemId = 0;
            full.fits = false;
            GateItem outside = make(8.5f), putDown = make(1.0f);
            putDown.inventory = true;
            // After an extended item, one that isn't extended: the first one's result is already fixed.
            g_gates.items = { &near_, &outside, &full, &putDown, &far_, &last };
            newWorld();
            const LooseCounts before;
            CHECK(call() && !g_looseRing.Pop(line), "first call: no lines yet");
            CHECK(g_gates.steps[0].extended && !g_gates.steps[1].extended && g_gates.steps[2].extended && !g_gates.steps[3].extended &&
                    g_gates.steps[4].extended && g_gates.steps[5].extended && g_gates.steps[1].scratchId == 0 && g_gates.steps[3].scratchId == 0,
                "an item that isn't extended doesn't keep the last one's slot");
            CHECK(!call(), "the next call comes too early: the game's own");
            LooseCounts after;
            CHECK(after.Tries(before) == 4 && after.Since(before, kTotalTries + kSightBlocked) == 3 && after.Since(before, kTotalTries + kInventoryRefused) == 1,
                "4 results, none from the other call");
            Sleep(120);
            CHECK(call(), "second call");
            CHECK(g_looseRing.Pop(line) && line.id == near_.id && line.outcome == kSightBlocked && line.stage == 0 && line.distance == 3.5f &&
                    line.source == kItemLive && line.item.itemId == 0xAABBCCDDu && line.item.level == 1 && line.item.rarity == 2 &&
                    line.item.amount == 4 && !line.areaLoot && line.haveGuid && std::memcmp(line.guid, kGateGuid, 16) == 0 &&
                    line.cls == kClassDrop && line.rights.known && line.rights.value == 0x3F && line.world == g_worldGeneration.load() &&
                    line.events == 0 && line.player[0] == 7.0f && line.player[1] == -3.0f && line.player[2] == 0.5f,
                "the line of the item at 3.5 m");
            CHECK(g_looseRing.Pop(line) && line.id == full.id && line.outcome == kInventoryRefused && line.stage == 1 && line.distance == 2.0f,
                "the one that doesn't fit");
            CHECK(g_looseRing.Pop(line) && line.id == last.id && line.outcome == kSightBlocked && line.cls == kClassGround &&
                    line.source == kItemTemplate && line.item.itemId == 0x11223344u && line.item.level == 5 && line.item.rarity == 6 &&
                    line.item.amount == 9,
                "the last item: all 8 bytes come from the template");
            CHECK(!g_looseRing.Pop(line), "none at 3.6 m");
            Sleep(120);
            CHECK(call() && !g_looseRing.Pop(line), "each line once");
            after = LooseCounts();
            CHECK(after.Tries(before) == 12 && after.Since(before, kTotalItems + kSightBlocked) == 3 && after.Since(before, kTotalItems + kInventoryRefused) == 1,
                "12 tries, 4 items");

            // The same item twice in one call: two tries, two results.
            GateItem twice = make(3.0f);
            twice.blocked = true;
            g_gates.items = { &twice, &twice };
            newWorld();
            const LooseCounts b2;
            CHECK(call(), "twice in one call");
            CHECK(LooseCounts().Tries(b2) == 2 && LooseCounts().Since(b2, kTotalItems + kSightBlocked) == 1, "two results for one item");
            // But only one quick retry in one call. The call must be short, so the test starts again
            // if the PC was too slow.
            bool done = false;
            for (int attempt = 0; attempt < 20 && !done; ++attempt)
            {
                Sleep(120);
                LooseCache::Entry* entry = find(twice);
                const std::uint32_t start = GetTickCount();
                entry->missed = kMissedExtensions;
                entry->quick = 5;
                entry->sightBlocked = 1;
                entry->lastSightMs = entry->lastExtendMs = start - 100;
                const LooseCounts b5;
                const bool extended = call();
                if (GetTickCount() - start >= 40)
                    continue;
                done = true;
                CHECK(extended && LooseCounts().Since(b5, kTotalQuickRetries) == 1 && LooseCounts().Tries(b5) == 1 && entry->quick == 4,
                    "twice in one call: one quick retry (%u)", LooseCounts().Since(b5, kTotalQuickRetries));
            }
            CHECK(done, "the PC was too slow 20 times");
            while (g_looseRing.Pop(line))
            {
            }

            // 24 new lines in one call (kCandidateCap): the ring has room for all of them.
            std::vector<GateItem> many(kCandidateCap, near_);
            g_gates.items.clear();
            for (GateItem& item : many)
            {
                item.id = nextId++;
                g_gates.items.push_back(&item);
            }
            newWorld();
            call();
            Sleep(120);
            const std::uint32_t lost = g_looseRing.Lost();
            call();
            int lines = 0;
            while (g_looseRing.Pop(line))
                CHECK(line.id == many[lines++].id, "in order");
            CHECK(lines == 24 && g_looseRing.Lost() == lost, "%d lines, %u lost", lines, g_looseRing.Lost() - lost);
        }
        {
            // An item that is still there after its loot event.
            GateItem stays = make(6.0f);
            g_gates.items = { &stays };
            newWorld();
            const LooseCounts before;
            CHECK(call() && g_gates.steps[0].cause == kCauseTaken, "taken");
            Sleep(120);
            CHECK(call() && g_gates.steps[0].cause == kCauseLeft && !g_looseRing.Pop(line), "a repeat within 1500 ms is skipped");
            const LooseCounts middle;
            CHECK(middle.Since(before, kTotalTries + kHookNReached) == 2 && middle.Since(before, kTotalTakes) == 1 && middle.Since(before, kTotalRepeats) == 1,
                "both reached hook N");
            Sleep(1500);
            CHECK(call() && g_gates.steps[0].cause == kCauseTaken && g_looseRing.Pop(line) && line.outcome == kHookNReached && line.stage == 2 &&
                    line.events == 2 && line.id == stays.id,
                "a second loot event: one line");
        }
        // Quick retries through the hooks, with and without the proven rights test. The test needs
        // the calls less than 1 s apart, so it starts again if the PC was too slow.
        for (int known = 0; known < 2; ++known)
        {
            bool done = false;
            for (int attempt = 0; attempt < 20 && !done; ++attempt)
            {
                GateItem item = make(7.0f);
                item.blocked = true;
                g_gates.items = { &item };
                g_passChecks.rightsTest = known != 0;
                newWorld();
                const LooseCounts before;
                std::uint32_t last = GetTickCount();
                bool slow = false;
                int tries = 0;
                for (int i = 0; i < (known != 0 ? 13 : 9); ++i)
                {
                    item.distance = i < 5 ? 7.0f : i == 5 ? 3.4f : i == 6 ? 4.5f : 3.0f;
                    if (call() && g_gates.steps[0].extended)
                    {
                        ++tries;
                        slow = slow || GetTickCount() - last >= 900;
                        last = GetTickCount();
                    }
                    Sleep(110);
                }
                slow = slow || GetTickCount() - last >= 900;
                if (slow)
                    continue;
                done = true;
                // 5 at 7 m, 1 at 3.4 m, then (after 4.5 m) 5 more at 3 m.
                CHECK(tries == (known != 0 ? 11 : 5) && LooseCounts().Since(before, kTotalQuickRetries) == (known != 0 ? 6u : 0u),
                    "rightsTest %d: %d tries, %u quick", known, tries, LooseCounts().Since(before, kTotalQuickRetries));
                CHECK(find(item)->band == 1, "the band is updated without a try, too");
                item.distance = 4.1f;
                g_dropsRadius.store(3.8f);
                g_groundRadius.store(3.8f);
                CHECK(call() && !g_gates.steps[0].extended && find(item)->band == 0 && find(item)->quick == 0, "also outside the radius");
                g_dropsRadius.store(8.0f);
                g_groundRadius.store(8.0f);
            }
            CHECK(done, "the PC was too slow 20 times");
        }
        g_passChecks.rightsTest = true;
        while (g_looseRing.Pop(line))
        {
        }

        // ---- other threads, nested calls, an evicted entry, faults and other worlds ----
        {
            GateItem first = make(3.0f), second = make(3.0f);
            first.blocked = true;
            g_gates.items = { &first, &second };
            newWorld();
            int checked = 0;
            g_gates.between = [&](GateItem& item) {
                std::thread other([&] {
                    CHECK(LootExtRangeA(record, &item, item.id, 1.0f) == 0.0f && LootNearDecision(item.id) == 2, "other thread: the game's own");
                    static HarnessCtx c;
                    PrepareCtx(c, reinterpret_cast<std::uint64_t>(rig.code + LootPatch::kCodeStubB));
                    c.inRdi = item.id;
                    SetXmm(c, 7, 1.0f);
                    SetXmm(c, 0, 1.75f);
                    reinterpret_cast<HarnessFn>(rig.harness)(&c);
                    CHECK(c.exitCode == kExitContB, "other thread: hook B is the game's own (%u)", c.exitCode);
                });
                other.join();
                CHECK(rig.data->scratchId == item.id && rig.data->stage == 0 && rig.data->scratchRange == 8.0f, "another thread changes nothing");
                ++checked;
            };
            const LooseCounts before;
            CHECK(call() && checked == 2 && LooseCounts().Since(before, kTotalTries + kSightBlocked) == 1 &&
                    LooseCounts().Since(before, kTotalTries + kHookNReached) == 1 && LooseCounts().Tries(before) == 2,
                "the two results are right");

            // A magnet call inside another one (the game has none): still one result for each try.
            GateItem inner = make(2.0f);
            g_gates.items = { &first, &second };
            newWorld();
            int depth = 0, nested = 0;
            g_gates.between = [&](GateItem&) {
                if (depth != 0)
                    return;
                ++depth;
                const std::vector<GateItem*> items = g_gates.items;
                const std::vector<GateStep> steps = g_gates.steps;
                g_gates.items = { &inner };
                LootMagnetWrapper(record, 0);
                nested += g_gates.steps[0].extended ? 1 : 0;
                g_gates.items = items;
                g_gates.steps = steps;
                --depth;
            };
            const LooseCounts b2;
            CHECK(call() && nested == 2 && LooseCounts().Tries(b2) == 4, "nested: %u results for 4 tries", LooseCounts().Tries(b2));
            CHECK(g_overlapSeen.load() == 1, "two calls at once are noticed");
            newWorld();
            CHECK(!call(), "and nothing is extended any more");
            g_overlapSeen.store(0); // as after a restart
            g_gates.between = nullptr;

            // The entry is evicted before the result: it is counted, and the new entry gets nothing.
            GateItem evicted = make(3.0f);
            g_gates.items = { &evicted };
            newWorld();
            std::vector<std::uint32_t> same;
            for (std::uint32_t id = 1000000; same.size() < LooseCache::kProbes * 2; ++id)
                if (((id * 2654435761u) >> 22) == ((evicted.id * 2654435761u) >> 22))
                    same.push_back(id);
            g_gates.between = [&](GateItem&) {
                bool inserted = false;
                for (std::uint32_t id : same)
                    Me().loose.Touch(id, GetTickCount() + 5, inserted);
            };
            const LooseCounts b3;
            CHECK(call() && find(evicted) == nullptr && LooseCounts().Tries(b3) == 1 && LooseCounts().Since(b3, kTotalTries + kHookNReached) == 1 &&
                    LooseCounts().Since(b3, kTotalItems + kHookNReached) == 0 && LooseCounts().Since(b3, kTotalTakes) == 0,
                "evicted: one result, no item");
            for (std::uint32_t id : same)
            {
                const LooseCache::Entry* e = Me().loose.Find(id, GetTickCount());
                CHECK(e == nullptr || (e->outcomes == 0 && e->missed == 0 && e->taken == 0), "the entry in its slot gets no result");
            }
            g_gates.between = nullptr;

            // The magnet faults, and something handles it: nothing stays, and the mod stays off.
            GateItem faulty = make(3.0f);
            g_gates.items = { &faulty };
            newWorld();
            g_trampoline = &OneItemMagnet;
            const LooseCounts b4;
            CHECK(CallHandlesFault(record) && idle() && LooseCounts().Tries(b4) == 0, "a fault in the magnet: no result, nothing stays");
            g_trampoline = &GateMagnet;
            Sleep(120);
            CHECK(!call() && LooseCounts().Tries(b4) == 0, "and everything is the game's own");
            g_passOwner = 0; // as after a restart
            CHECK(call() && LooseCounts().Tries(b4) == 1, "then only its own result counts");

            // Another world: no result, entry or band of the old one stays.
            faulty.blocked = true;
            newWorld();
            CHECK(call() && find(faulty)->sightBlocked == 1 && find(faulty)->band == 1, "old world");
            SetFrame(server, kRoleServer, 1001, ++sim);
            g_gates.items.clear();
            LootMagnetWrapper(record, 0);
            CHECK(find(faulty) == nullptr && idle(), "new world: nothing is known about the item");
        }
        while (g_looseRing.Pop(line))
        {
        }
        // Our own reads fault: only they go off. The item is still collected.
        for (int fault = kFaultLive; fault <= kFaultGuid; ++fault)
        {
            GateItem item = make(3.0f), blocked = make(3.0f), full = make(3.0f);
            blocked.blocked = true;
            full.fits = false;
            g_gates.items = { &item, &blocked, &full };
            newWorld();
            CHECK(call() && g_itemReadOff.load() == 0 && g_gates.steps[0].cause == kCauseTaken, "no fault yet");
            blocked.fault = fault;
            if (fault == kFaultStatic || fault == kFaultStaticData)
                blocked.live.itemId = 0;
            if (fault == kFaultGuid)
                blocked.guid = reinterpret_cast<const std::uint8_t*>(0x10);
            const std::uint32_t loose = g_looseFaults.load(), entry = g_entryFaults.load(), pass = g_passFaults.load();
            const LooseCounts before;
            Sleep(120);
            CHECK(call() && g_gates.steps[1].extended && g_gates.steps[2].extended, "fault %d: extended as before", fault);
            const int reads = g_gates.itemReads;
            CHECK(g_itemReadOff.load() == 1 && find(blocked)->outcome == kStoppedUnknown && find(blocked)->sightBlocked == 0 &&
                    find(full)->outcome == kCanTakeUnknown && LooseCounts().Tries(before) == 3 && g_looseFaults.load() == loose &&
                    g_entryFaults.load() == entry && g_passFaults.load() == pass && g_rightsOff.load() == 0,
                "fault %d: only the item data goes off", fault);
            CHECK(!g_looseRing.Pop(line), "fault %d: two different results, no line", fault);
            Sleep(120);
            CHECK(call() && g_gates.itemReads == reads && find(blocked)->outcome == kStoppedUnknown && g_looseRing.Pop(line) &&
                    line.id == blocked.id && line.source == kItemUnreadable && !line.haveGuid && g_looseRing.Pop(line) && line.id == full.id,
                "fault %d: never read again, and the lines say unreadable", fault);
            g_itemReadOff.store(0); // as after a restart
        }
        // A line from the call with the fault itself: nothing that was read before the fault is used.
        {
            GateItem item = make(3.0f);
            item.blocked = true;
            g_gates.items = { &item };
            g_passChecks.rightsTest = false; // the result is unknown before the fault, too
            newWorld();
            CHECK(call(), "first call");
            item.fault = kFaultAreaLoot; // the last read
            Sleep(120);
            CHECK(call() && g_itemReadOff.load() == 1 && g_looseRing.Pop(line) && line.id == item.id && line.outcome == kStoppedUnknown &&
                    line.source == kItemUnreadable && !line.haveGuid,
                "the call with the fault: all unreadable");
            g_itemReadOff.store(0);
            g_passChecks.rightsTest = true;
        }
        // An unknown component type: the data is unreadable. For AreaLoot, the whole call isn't extended.
        for (std::uint32_t offset : { 0x468u, 0x4D0u, 0x470u })
        {
            GateItem item = make(3.0f);
            item.blocked = true;
            g_gates.items = { &item };
            const std::uint64_t accessor = offset, missing = 0;
            std::memcpy(record + offset, &missing, 8);
            g_missingAccessors.store(0);
            newWorld();
            const LooseCounts before;
            const bool extended = call();
            CHECK(extended == (offset != 0x470) && LooseCounts().Tries(before) == (extended ? 1u : 0u) &&
                    LooseCounts().Since(before, kTotalNoAccessor) == (extended ? 0u : 1u),
                "no accessor at +0x%X", offset);
            if (extended)
                CHECK(find(item)->outcome == kStoppedUnknown && g_missingAccessors.load() == (offset == 0x468 ? kAccPickupStatic : kAccPickupDynamic),
                    "unknown, and kept for the log");
            std::memcpy(record + offset, &accessor, 8);
        }
        g_missingAccessors.store(0);

        g_passChecks = PassChecks{};
        g_effective.store(0);
        g_localIdentity.store(0);
        g_looseInstalled.store(0);
        g_data = nullptr;
        g_trampoline = nullptr;
        ResetHookState();
        VirtualFree(rig.block, 0, MEM_RELEASE);
        g_protectStacks.store(1);
        g_gates = GateGame{};
    }

    // ---- the exclusion list, whole stacks and the sight ray, through the stubs (CONTRACTS.md 9, 10.2, 10.3) ----

    struct LooseRig
    {
        StubRig& rig;
        std::uint32_t tick = 1000, nextId = 500;
        explicit LooseRig(const LootPlan::Plan& plan) : rig(BuildRig(plan))
        {
            CHECK(rig.ok, "stub rig");
            if (!rig.ok)
                return;
            SetUpGates(rig);
            LootRuntime::g_protectStacks.store(1);
            LootRuntime::g_partialInstalled.store(1);
            LootRuntime::g_raysInstalled.store(1);
            NewWorld();
        }
        ~LooseRig()
        {
            using namespace LootRuntime;
            g_protectStacks.store(1);
            g_partialInstalled.store(0);
            g_raysInstalled.store(0);
            g_shelfRays.store(0);
            g_filterGamePickup.store(1);
            g_overlapSeen.store(0);
            g_uiOpen.store(0);
            g_effective.store(0);
            g_localIdentity.store(0);
            g_looseInstalled.store(0);
            g_itemList = &g_emptyList;
            g_input = FakeInput{};
            g_data = nullptr;
            g_trampoline = nullptr;
            ResetHookState();
            LooseTry line;
            while (g_looseRing.Pop(line))
            {
            }
            VirtualFree(rig.block, 0, MEM_RELEASE);
            g_gates = GateGame{};
        }
        void NewWorld()
        {
            using namespace LootRuntime;
            ResetHookState();
            g_localIdentity.store(0);
            SetFrame(g_gateFrame, kRoleServer, ++tick, 0x1000);
            const std::vector<GateItem*> items = g_gates.items;
            g_gates.items.clear();
            LootMagnetWrapper(g_gateRecord, 0);
            g_gates.items = items;
            g_localIdentity.store(PackIdentity(g_worldGeneration.load(), 5));
        }
        GateItem Make(float distance, std::uint32_t itemId, std::uint32_t amount = 1)
        {
            GateItem item = {};
            item.guid = kGateGuid;
            item.id = nextId++;
            item.distance = distance;
            item.ground = item.fits = item.hasLive = item.hasTemplate = true;
            item.live.itemId = itemId;
            item.live.amount = static_cast<decltype(item.live.amount)>(amount);
            return item;
        }
        // One magnet call, extended or not. gate = its second argument. Returns whether it was extended.
        bool Call(bool extend, bool gate)
        {
            using namespace LootRuntime;
            if (LootInteract::PlayerState* p = LootInteract::FindPlayer(5, g_localIdentity.load(), GetTickCount()))
            {
                p->lastExtTick = GetTickCount() - (extend ? 1000 : 0);
                p->itemsWait = false;
            }
            return Tick(gate);
        }
        // The same without touching the 10 Hz of the extension.
        bool Tick(bool gate, bool newGameTick = true)
        {
            using namespace LootRuntime;
            SetFrame(g_gateFrame, kRoleServer, newGameTick ? ++tick : tick, 0x1000);
            const int before = g_gates.extendedCalls;
            LootMagnetWrapper(g_gateRecord, gate ? 1 : 0);
            CHECK(Idle(), "nothing of the call is left");
            return g_gates.extendedCalls != before;
        }
        bool Idle() const
        {
            const LootPatch::StubData& d = *rig.data;
            bool idle = d.extActive == 0 && d.extThread == 0 && d.scratchId == 0 && d.scratchRange == 0.0f && d.stage == 0 && d.boxSize == 7.0f &&
                d.rayPlayer == 0.25f && d.rayItem == 0.25f && d.watched == 0;
            for (long thread : d.wholeOnly)
                idle = idle && thread == 0;
            return idle;
        }
        static int Taken()
        {
            int bits = 0;
            for (std::size_t i = 0; i < g_gates.steps.size(); ++i)
                bits |= g_gates.steps[i].cause == kCauseTaken || g_gates.steps[i].pulled ? 1 << i : 0;
            return bits;
        }
    };

    // Each way a loose item can reach the player, with one item on the list and one that isn't.
    void TestLooseFilter(const LootPlan::Plan& plan)
    {
        using namespace LootRuntime;
        LooseRig r(plan);
        if (!r.rig.ok)
            return;
        g_protectStacks.store(0); // both items in one call
        constexpr std::uint32_t kStone = 1234, kTwig = 4321;
        const LootFilter::ItemFilter noStones = ListOf(kStone);
        static GateItem stone, twig;
        const auto fresh = [&](float distance) {
            stone = r.Make(distance, kStone);
            twig = r.Make(distance, kTwig);
            g_gates.items = { &stone, &twig };
            g_itemList = &noStones;
            g_uiOpen.store(0);
            g_effective.store(kRowGroundBit | kRowDropsBit);
            g_filterGamePickup.store(1);
            g_overlapSeen.store(0);
            g_input = FakeInput{};
            r.NewWorld();
        };
        const auto autoCollect = [](bool on) {
            const std::uint16_t flags = on ? 0x9234 : 0x8234;
            std::memcpy(g_input.options + 0x5B8, &flags, 2);
        };
        constexpr int kBoth = 3, kTwigOnly = 2;
        const float ways[] = { 0.3f, 1.0f }; // the magnet takes at once below 0.5 m, else it pulls

        fresh(6.0f);
        CHECK(r.Call(true, false) && r.Taken() == kTwigOnly && g_gates.steps[1].extended && !g_gates.steps[0].extended,
            "extended: the listed item doesn't even get a candidate slot");
        for (float distance : ways)
        {
            // The magnet's second argument is set because auto-collect is on. No key: the list counts.
            fresh(distance);
            autoCollect(true);
            CHECK(!r.Call(false, true) && r.Taken() == kTwigOnly && !g_gates.steps[0].extended, "%g m, the game's own call between two extended ones", distance);
            CHECK(r.Call(true, true) && (r.Taken() & 1) == 0, "%g m, an extended call: the listed item stays with the game's own rules, too", distance);
            fresh(distance);
            autoCollect(true);
            g_uiOpen.store(1);
            CHECK(!r.Call(true, true) && r.Taken() == kTwigOnly, "%g m, menu or map open", distance);
            fresh(distance);
            g_effective.store(0);
            CHECK(!r.Call(true, true) && r.Taken() == kTwigOnly, "%g m, every row off", distance);
            fresh(distance);
            g_overlapSeen.store(1);
            CHECK(!r.Call(true, true) && r.Taken() == kTwigOnly, "%g m, extension off for good after an overlap", distance);
            // The key: everything, whatever the list says, in every call between two extended ones.
            fresh(distance);
            g_input.held = true;
            CHECK(r.Call(true, true) && r.Taken() == kTwigOnly, "%g m, key held, an extended call: the mod takes nothing that is on the list", distance);
            fresh(distance);
            g_input.held = true;
            CHECK(!r.Call(false, true) && r.Taken() == kBoth, "%g m, key held", distance);
            g_uiOpen.store(1);
            CHECK(!r.Call(true, true) && r.Taken() == kBoth, "%g m, key held with a menu open", distance);
            // Not our player (yet), or the option is off: the game decides.
            fresh(distance);
            g_localIdentity.store(0);
            CHECK(!r.Call(true, true) && r.Taken() == kBoth, "%g m, player not recognised", distance);
            fresh(distance);
            g_filterGamePickup.store(0);
            CHECK(!r.Call(false, true) && r.Taken() == kBoth, "%g m, filter_game_pickup off", distance);
            fresh(6.0f);
            g_filterGamePickup.store(0);
            CHECK(r.Call(true, true) && r.Taken() == kTwigOnly, "filter_game_pickup off: extended items still obey the list");
            // A damaged list: nothing by itself. An empty one: everything.
            fresh(distance);
            LootFilter::ItemFilter paused = noStones;
            paused.state = LootFilter::kPaused;
            g_itemList = &paused;
            CHECK(!r.Call(false, true) && r.Taken() == 0 && r.Call(true, true) && r.Taken() == 0, "%g m, list paused", distance);
            g_itemList = &g_emptyList;
            CHECK(!r.Call(false, true) && r.Taken() == kBoth, "%g m, empty list", distance);
            // An item whose data can't be read could be a listed one.
            fresh(distance);
            twig.fault = kFaultLive;
            CHECK(!r.Call(false, true) && r.Taken() == 0 && g_itemReadOff.load() == 1, "%g m, unreadable item: left", distance);
            g_itemList = &g_emptyList;
            CHECK(!r.Call(false, true) && r.Taken() == kBoth, "%g m, unreadable, but nothing is on the list", distance);
            g_itemReadOff.store(0); // as after a restart
            // The list changes while the call runs.
            fresh(distance);
            g_itemList = &g_emptyList;
            g_gates.between = [&](GateItem& item) {
                if (item.id == stone.id)
                    g_itemList = &noStones;
            };
            CHECK(!r.Call(false, true) && r.Taken() == kTwigOnly, "%g m, on the list since a moment", distance);
            g_gates.between = nullptr;
        }
        // The key doesn't make the reach smaller. What only the mod reaches is taken at once, never pulled.
        for (float distance : { 3.0f, 6.0f, 8.0f })
            for (const bool gate : { true, false })
            {
                fresh(distance);
                g_input.held = true;
                CHECK(r.Call(true, gate) && g_gates.steps[1].extended && g_gates.steps[1].cause == kCauseTaken && !g_gates.steps[1].pulled,
                    "%g m, key held, second argument %d: the mod collects", distance, gate);
                CHECK(!g_gates.steps[0].extended && r.Taken() == kTwigOnly, "%g m, key held: what is on the list isn't fetched from farther away", distance);
                if (distance > 3.5f)
                    CHECK(!r.Call(false, gate) && r.Taken() == 0, "%g m, key held, between two extended calls: the game's own reach", distance);
            }
        // Switched off while the worker still says "go on": the game decides at once.
        fresh(0.3f);
        LootIdentity::g_active.store(false);
        CHECK(!r.Call(true, true) && g_passThrough.load() == 0 && r.Taken() == kBoth, "not active: the game's own work, without any help of the worker");
        LootIdentity::g_active.store(true);

        // A fault ends the extension, not the list. Only when nobody knows about the key, the game decides.
        static std::vector<std::string> said;
        LootEngine::Config config;
        config.policy = g_policy;
        config.seen = LootRuntime::g_seen;
        config.maxPlayers = g_maxPlayers;
        config.eventsPerTick = static_cast<std::uint8_t>(g_eventsPerTick);
        config.log = [](const char* line) { said.push_back(line); };
        LootEngine::Status status;
        LootEngine::Resolve(config, status);
        const auto pumpSays = [&](const char* text) {
            said.clear();
            LootEngine::Pump(GetTickCount());
            return std::any_of(said.begin(), said.end(), [&](const std::string& line) { return line.find(text) != std::string::npos; });
        };
        static GateItem bad;
        for (float distance : ways)
        {
            fresh(6.0f);
            bad = r.Make(6.0f, kTwig);
            bad.guid = reinterpret_cast<const std::uint8_t*>(0x10);
            g_gates.items = { &bad };
            CHECK(r.Call(true, true) && g_looseFaults.load() == 1, "a fault while classifying (%u)", g_looseFaults.load());
            CHECK(pumpSays("The exclusion list still holds") == (distance == ways[0]), "one line");
            fresh(distance);
            autoCollect(true);
            for (int n = 0; n < 2; ++n)
                CHECK(!r.Call(true, true) && (r.Taken() & 1) == 0 && (n != 0 || r.Taken() == kTwigOnly), "%g m, after a fault: not extended, the list holds", distance);
            g_looseFaults.store(0); // as after a restart
            fresh(distance);
            g_input.fault = true;
            CHECK(!r.Call(true, true) && r.Taken() == kBoth && g_inputOff.load() == 1, "%g m, key not readable: it counts as held", distance);
            CHECK(pumpSays("the exclusion list does NOT hold") == (distance == ways[0]), "one line says so");
            g_inputOff.store(0);
        }

        // Two calls at once: the inner one ends without taking the outer one's rules away.
        fresh(0.3f);
        static GateItem inner;
        inner = r.Make(0.3f, kStone);
        int depth = 0, innerTaken = 0;
        g_gates.between = [&](GateItem& item) {
            if (depth++ != 0 || item.id != stone.id)
                return;
            const std::vector<GateItem*> items = g_gates.items;
            const std::vector<GateStep> steps = g_gates.steps;
            g_gates.items = { &inner };
            std::thread([&] { LootMagnetWrapper(g_gateRecord, 1); }).join();
            innerTaken = r.Taken();
            g_gates.items = items;
            g_gates.steps = steps;
        };
        SetFrame(g_gateFrame, kRoleServer, ++r.tick, 0x1000);
        LootMagnetWrapper(g_gateRecord, 1);
        CHECK(depth == 3 && innerTaken == 0 && r.Taken() == kTwigOnly && r.Idle(), "overlapping calls on two threads: both obey the list");
        g_gates.between = nullptr;

        // The lines: what was left, once per item and reason, and what was taken after all.
        fresh(3.0f);
        LooseTry line;
        while (g_looseRing.Pop(line))
        {
        }
        CHECK(r.Call(true, false) && r.Call(true, false) && g_looseRing.Pop(line) && line.id == stone.id && line.reason == kReasonExcluded &&
                !line.laterTaken && line.item.itemId == kStone && !g_looseRing.Pop(line),
            "one line: excluded");
        g_itemList = &g_emptyList;
        CHECK(r.Call(true, false) && (r.Taken() & 1) != 0 && g_looseRing.Pop(line) && line.id == stone.id && line.reason == kReasonExcluded &&
                line.laterTaken && !g_looseRing.Pop(line),
            "taken off the list: collected, one more line");
    }

    struct StackRun
    {
        bool protect = true;
        float distance = 0.3f;
        float restDistance = 0.0f;               // of all but the first stack, 0 = the same
        int room = 56, stacks = 3;
        int arrives = 4;                         // game ticks from the event to the item in the bag
        int nearArrives = 0;                     // the same for items under 0.5 m, 0 = the same
        int keyTicks = 0;                        // the key is held that long
        int stuck = -1;                          // this one never goes: its events are lost
        int stuckFirst = 0;                      // so many more that never go, before all others
        int lateAt = -1;                         // the last stack drops at this tick
        int ticks = 60;
        int pauseAt = -1;                        // here the game tick stands still for 3 s, but the magnet runs
        std::function<int(int)> step = [](int) { return 16; }; // ms to the next game tick
        std::vector<int> rooms;                  // two players: one bag each, instead of `room`
    };
    struct StackOutcome
    {
        int inBag = 0, onGround = 0, lost = 0;
        int lostFar = 0;                         // of `lost`, from stacks that only the mod reaches
        int ticks = 0;                           // until the last one was in the bag
        int stuckEvents = -1;                    // of the one that had the fewest
        std::vector<int> bags;
    };

    constexpr int kStack = 40;
    constexpr std::uint32_t kStackPlayers[] = { 5, 6 };

    // Stacks on the ground and bags with little room. An item is gone when it reaches the bag, and what
    // does not fit then is lost, as in the game.
    StackOutcome PlayStacks(LooseRig& r, const StackRun& run)
    {
        using namespace LootRuntime;
        const std::vector<int> rooms = run.rooms.empty() ? std::vector<int>{ run.room } : run.rooms;
        const int stacks = run.stacks + run.stuckFirst + (run.stuck >= 0 ? 1 : 0);
        g_protectStacks.store(run.protect ? 1 : 0);
        static std::vector<GateItem> ground;
        ground.clear();
        for (int i = 0; i < stacks; ++i)
            ground.push_back(r.Make(i > 0 && run.restDistance > 0.0f ? run.restDistance : run.distance, 1234, kStack));
        g_gates.items.clear();
        for (GateItem& item : ground)
            g_gates.items.push_back(&item);
        if (run.lateAt >= 0)
            g_gates.items.pop_back();
        r.NewWorld();
        StackOutcome o;
        o.bags.assign(rooms.size(), 0);
        struct Flying
        {
            GateItem* item;
            std::size_t player;
            int left;
        };
        std::vector<Flying> flying;
        std::vector<int> stuckEvents(ground.size(), -1); // -1 = this one goes
        for (int i = 0; i < stacks; ++i)
            if (i < run.stuckFirst || i == run.stuck)
                stuckEvents[i] = 0;
        for (int t = 0; t < run.ticks; ++t)
        {
            if (t == run.lateAt)
                g_gates.items.push_back(&ground.back());
            const bool key = t < run.keyTicks;
            g_input.held = key;
            // The pickup handler gives what fits; the entity is gone, and so is the rest.
            for (std::size_t i = 0; i < flying.size();)
            {
                if (--flying[i].left > 0)
                {
                    ++i;
                    continue;
                }
                const Flying f = flying[i];
                flying.erase(flying.begin() + static_cast<std::ptrdiff_t>(i));
                const auto entity = std::find(g_gates.items.begin(), g_gates.items.end(), f.item);
                const int fits = (std::min)(kStack, rooms[f.player] - o.bags[f.player]);
                if (fits <= 0 || entity == g_gates.items.end()) // the other player was faster
                    continue;
                o.bags[f.player] += fits;
                o.lost += kStack - fits;
                o.lostFar += f.item->distance > 3.5f ? kStack - fits : 0;
                g_gates.items.erase(entity);
                o.ticks = t;
            }
            for (int call = 0; call < (t == run.pauseAt ? 101 : 1); ++call)
                for (std::size_t p = 0; p < rooms.size(); ++p)
                {
                    if (!run.rooms.empty())
                        g_fakePlayer = g_rights.player = kStackPlayers[p];
                    g_gates.room = rooms[p] - o.bags[p];
                    const std::vector<GateItem*> before = g_gates.items;
                    r.Tick(true, call == 0 && p == 0);
                    int taken = 0;
                    for (std::size_t i = 0; i < before.size(); ++i)
                        if (g_gates.steps[i].cause == kCauseTaken)
                        {
                            ++taken;
                            int& events = stuckEvents[before[i] - ground.data()];
                            if (events >= 0)
                                ++events;
                            else if (std::none_of(flying.begin(), flying.end(), [&](const Flying& f) { return f.item == before[i] && f.player == p; }))
                                flying.push_back({ before[i], p, run.nearArrives > 0 && before[i]->distance < 0.5f ? run.nearArrives : run.arrives });
                        }
                    CHECK(!run.protect || key || taken <= 1, "one take per call (%d)", taken);
                    if (call > 0)
                        FakeTicks::now += 30;
                }
            FakeTicks::now += static_cast<DWORD>(run.step(t));
        }
        for (const int bag : o.bags)
            o.inBag += bag;
        for (const int events : stuckEvents)
            if (events >= 0 && (o.stuckEvents < 0 || events < o.stuckEvents))
                o.stuckEvents = events;
        o.onGround = static_cast<int>(g_gates.items.size()) * kStack;
        CHECK(o.inBag + o.onGround + o.lost == stacks * kStack, "every item is somewhere");
        g_input.held = false;
        return o;
    }

    // A bag with room for 1.4 stacks and three stacks on the ground.
    void TestStacks(const LootPlan::Plan& plan)
    {
        using namespace LootRuntime;
        constexpr std::uint32_t kStone = 1234;
        constexpr int kRoom = 56;
        using Outcome = StackOutcome;
        const FakeTicks clock;
        LooseRig r(plan);
        if (!r.rig.ok)
            return;
        const auto play = [&](bool protect, bool key, float distance, int room, int stacks) {
            StackRun run;
            run.protect = protect;
            run.keyTicks = key ? run.ticks : 0;
            run.distance = distance;
            run.room = room;
            run.stacks = stacks;
            return PlayStacks(r, run);
        };
        for (float distance : { 0.3f, 3.0f })
        {
            LooseTry line;
            while (g_looseRing.Pop(line))
            {
            }
            const Outcome o = play(true, false, distance, kRoom, 3);
            CHECK(o.lost == 0 && o.inBag == kStack && o.onGround == 2 * kStack, "%g m: one stack in the bag, two on the ground, nothing lost (%d, %d, %d)",
                distance, o.inBag, o.onGround, o.lost);
            int partial = 0;
            while (g_looseRing.Pop(line))
                partial += line.reason == kReasonPartialStack && line.outcome == kPartialRefused ? 1 : 0;
            CHECK(partial == 2, "%g m: two lines with partial_stack (%d)", distance, partial);
            const Outcome old = play(false, false, distance, kRoom, 3);
            CHECK(old.lost != 0, "%g m: without the rule, %d of 120 are lost", distance, old.lost);
        }
        // Enough room: all of them, one after the other and faster than one per 100 ms.
        const Outcome all = play(true, false, 3.0f, 5 * kStack, 5);
        CHECK(all.lost == 0 && all.inBag == 5 * kStack && all.ticks <= 45, "five stacks in %d ticks", all.ticks);
        // The key: what fits is taken, as in the game.
        const Outcome key = play(true, true, 0.3f, 16, 1);
        CHECK(key.inBag == 16 && key.lost == 24, "key held: the game's own rule (%d in the bag)", key.inBag);
        // What only the mod reaches comes whole or not at all, also with the key held, and 10 times a second at most.
        for (float distance : { 6.0f, 8.0f })
        {
            const int calls = g_gates.extendedCalls;
            const Outcome whole = play(true, true, distance, kRoom, 3);
            const int reached = g_gates.extendedCalls - calls; // in 60 ticks of 16 ms
            CHECK(whole.lost == 0 && whole.inBag == kStack && whole.onGround == 2 * kStack, "%g m, key held: one stack in the bag, two on the ground, nothing lost (%d, %d, %d)",
                distance, whole.inBag, whole.onGround, whole.lost);
            CHECK(reached >= 5 && reached <= 10, "%g m, key held: %d extended calls, the others are the game's", distance, reached);
        }
        const int callsBefore = g_gates.extendedCalls;
        const Outcome farAll = play(true, true, 6.0f, 5 * kStack, 5);
        CHECK(g_gates.extendedCalls - callsBefore <= 10, "key held, items waiting: %d extended calls, every 100 ms at most", g_gates.extendedCalls - callsBefore);
        CHECK(farAll.lost == 0 && farAll.inBag == 5 * kStack, "key held, 6 m: all five come (%d)", farAll.inBag);
        // Few calls per second: the game still gets every second one with the key held, so E takes what the mod leaves.
        for (const int ms : { 100, 300 })
        {
            StackRun run;
            run.keyTicks = run.ticks;
            run.room = 16;
            run.stacks = 1;
            run.step = [ms](int) { return ms; };
            const Outcome part = PlayStacks(r, run);
            CHECK(part.inBag == 16 && part.lost == 24, "key held, %d ms per call: the game takes what fits (%d in the bag)", ms, part.inBag);
            const LootFilter::ItemFilter noStones = ListOf(kStone);
            static GateItem listed, far6;
            listed = r.Make(0.3f, kStone);
            far6 = r.Make(6.0f, kStone + 1);
            g_gates.items = { &listed, &far6 };
            g_gates.room = -1;
            r.NewWorld();
            g_itemList = &noStones;
            g_input.held = true;
            int taken[4] = {};
            for (int& bits : taken)
            {
                r.Tick(true);
                bits = r.Taken();
                if ((bits & 2) != 0)
                    g_gates.items = { &listed }; // the far one is in the bag before the next call
                FakeTicks::now += ms;
            }
            CHECK(taken[0] == 2 && (taken[1] & 1) != 0, "key held, %d ms per call: the far item with the first call, the listed one with the second (%d, %d)", ms,
                taken[0], taken[1]);
            CHECK((taken[2] & 1) == 0 && (taken[3] & 1) != 0, "key held, %d ms per call: and so on in turn (%d, %d)", ms, taken[2], taken[3]);
            g_input.held = false;
            g_itemList = &g_emptyList;
        }
        // Many far items one after the other: E still takes a listed item at the feet right after the first of them.
        for (const int ms : { 16, 33, 50, 100, 300 })
            for (const int arrives : { 1, 2, 4, 7, 8 })
            {
                constexpr int kFar = 12;
                const LootFilter::ItemFilter noStones = ListOf(kStone);
                static GateItem ground[kFar + 1];
                g_gates.items.clear();
                for (int i = 0; i <= kFar; ++i)
                {
                    ground[i] = i == 0 ? r.Make(0.3f, kStone) : r.Make(6.0f, kStone + 1);
                    g_gates.items.push_back(&ground[i]);
                }
                g_gates.room = -1;
                r.NewWorld();
                g_itemList = &noStones;
                g_input.held = true;
                int lands[kFar + 1] = {}, listedAt = -1, firstIn = -1;
                for (int t = 1; t <= 400 && g_gates.items.size() > 0; ++t)
                {
                    for (int i = 0; i <= kFar; ++i)
                        if (lands[i] == t)
                        {
                            g_gates.items.erase(std::find(g_gates.items.begin(), g_gates.items.end(), &ground[i]));
                            firstIn = firstIn < 0 ? t : firstIn;
                        }
                    const std::vector<GateItem*> before = g_gates.items;
                    r.Tick(true);
                    for (std::size_t i = 0; i < before.size(); ++i)
                    {
                        const std::ptrdiff_t n = before[i] - ground;
                        if (g_gates.steps[i].cause != kCauseTaken || lands[n] != 0)
                            continue;
                        lands[n] = t + arrives;
                        listedAt = n == 0 ? t : listedAt;
                    }
                    FakeTicks::now += ms;
                }
                CHECK(listedAt > 0 && listedAt <= firstIn + 1, "key held, %d ms per call, %d calls to the bag: the listed one at the feet with call %d (first one in the bag: %d)", ms,
                    arrives, listedAt, firstIn);
                CHECK(g_gates.items.empty(), "key held, %d ms per call, %d calls to the bag: all of them came (%d left)", ms, arrives, static_cast<int>(g_gates.items.size()));
                g_input.held = false;
                g_itemList = &g_emptyList;
            }
        // With a menu or the map open, and with every row off, the game picks up by itself: whole stacks, one per call.
        for (const bool menu : { true, false })
        {
            g_uiOpen.store(menu ? 1 : 0);
            g_effective.store(menu ? kRowDropsBit | kRowGroundBit : 0);
            const char* const what = menu ? "menu or map open" : "every row off";
            const int extended = g_gates.extendedCalls;
            const Outcome o = play(true, false, 0.3f, kRoom, 3);
            CHECK(o.lost == 0 && o.inBag == kStack && o.onGround == 2 * kStack, "%s: one stack in the bag, two on the ground, nothing lost (%d, %d, %d)",
                what, o.inBag, o.onGround, o.lost);
            const Outcome room = play(true, false, 0.3f, 3 * kStack, 3);
            CHECK(room.lost == 0 && room.inBag == 3 * kStack, "%s: with room, all three come (%d)", what, room.inBag);
            CHECK(g_gates.extendedCalls == extended, "%s: no call reaches farther", what);
            const Outcome held = play(true, true, 0.3f, 16, 1);
            CHECK(held.inBag == 16 && held.lost == 24, "%s, key held: the game's own rule (%d in the bag)", what, held.inBag);
            const Outcome off = play(false, false, 0.3f, 16, 1);
            CHECK(off.inBag == 16 && off.lost == 24, "%s, protect_partial_stacks off: the game's own rule (%d in the bag)", what, off.inBag);
            // Switched off: nothing of the mod may show, whether the worker has said so yet or not.
            for (const bool workerKnows : { false, true })
            {
                LootIdentity::g_active.store(false);
                g_passThrough.store(workerKnows ? 1 : 0);
                const Outcome gone = play(true, false, 0.3f, 16, 1);
                CHECK(gone.inBag == 16 && gone.lost == 24, "%s, mod switched off: the game's own rule (%d in the bag)", what, gone.inBag);
                const std::uint32_t heldBack = g_counters.heldBack.load();
                static GateItem first, second;
                first = r.Make(0.3f, kStone);
                second = r.Make(0.3f, kStone);
                g_gates.items = { &first, &second };
                g_gates.room = -1;
                r.NewWorld();
                r.Tick(true);
                CHECK(r.Taken() == 3 && g_counters.heldBack.load() == heldBack, "%s, mod switched off: two items in one call (0x%X)", what, r.Taken());
                LootIdentity::g_active.store(true);
                g_passThrough.store(0);
            }
        }
        g_uiOpen.store(0);
        g_effective.store(kRowDropsBit | kRowGroundBit);
        // After a fault nothing is extended any more, but a stack still comes whole or not at all.
        g_looseFaults.store(1);
        LootEngine::Pump(GetTickCount());
        const Outcome fault = play(true, false, 0.3f, 16, 1);
        CHECK(fault.lost == 0 && fault.inBag == 0 && fault.onGround == kStack, "after a fault: the stack stays (%d in the bag)", fault.inBag);
        g_looseFaults.store(0);
        // Somebody without rules: the same.
        g_gates.room = 16;
        static GateItem one;
        one = r.Make(0.3f, kStone, kStack);
        g_gates.items = { &one };
        r.NewWorld();
        g_localIdentity.store(0);
        r.Tick(true);
        CHECK(r.Taken() == 1, "no rules: the game's own canTake");
    }

    // The sight ray of a blocked item gets other heights, only for this item, and never more than six times.
    void TestShelfRays(const LootPlan::Plan& plan)
    {
        using namespace LootRuntime;
        LooseRig r(plan);
        if (!r.rig.ok)
            return;
        static GateItem shelf, other;
        const auto fresh = [&](float distance, float player, float item) {
            shelf = r.Make(distance, 1);
            shelf.blocked = true;
            shelf.openAt[0] = player;
            shelf.openAt[1] = item;
            other = r.Make(2.0f, 2);
            other.fits = false; // stays, and never blocked
            g_gates.items = { &shelf, &other };
            r.NewWorld();
        };
        const auto heights = [&](float& player, float& item) {
            const bool extended = r.Call(true, false);
            CHECK(g_gates.steps[1].rays[0] == 0.25f && g_gates.steps[1].rays[1] == 0.25f, "the next item has the game's own heights");
            player = g_gates.steps[0].rays[0];
            item = g_gates.steps[0].rays[1];
            return extended && g_gates.steps[0].extended;
        };
        float p = 0.0f, i = 0.0f;
        // Off: always the game's own.
        g_shelfRays.store(0);
        fresh(2.0f, 0.05f, 0.05f);
        for (int n = 0; n < 4; ++n)
            CHECK(!heights(p, i) || (p == 0.25f && i == 0.25f), "off");
        g_shelfRays.store(1);
        fresh(2.0f, 0.0f, 0.0f);
        LooseCache::Entry* entry = nullptr;
        int changed = 0, tries = 0;
        for (int n = 0; n < 12; ++n)
        {
            if (entry != nullptr)
                entry->missed = 0; // no wait for the back-off
            const bool extended = heights(p, i);
            entry = LootInteract::g_players[0].loose.Find(shelf.id, GetTickCount());
            REQUIRE(extended && entry != nullptr, "try %d", n);
            ++tries;
            const bool own = p == 0.25f && i == 0.25f;
            changed += own ? 0 : 1;
            CHECK(n == 0 || n > 6 ? own : n % 2 != 0 ? p == 0.05f && i == 0.05f : p == 0.6f && i == 0.1f, "try %d: %g/%g", n, p, i);
        }
        CHECK(changed == kRayTries && tries == 12, "%d of %d tries with other heights", changed, tries);
        // Walking away and back starts again.
        shelf.distance = 4.5f;
        CHECK(heights(p, i) && p == 0.25f && i == 0.25f, "farther away: the game's own heights");
        shelf.distance = 2.0f;
        entry->missed = 0;
        CHECK(heights(p, i) && p == 0.05f && entry->rays == 1, "a new approach: from the start (%g, %u)", p, entry->rays);
        // Too far away: the game's own.
        fresh(3.2f, 0.0f, 0.0f);
        for (int n = 0; n < 3; ++n)
            CHECK(heights(p, i) && p == 0.25f && i == 0.25f, "beyond 3 m");
        // Each pair can be the one that works. The line says what helped.
        for (int pair = 1; pair < 3; ++pair)
        {
            LooseTry line;
            while (g_looseRing.Pop(line))
            {
            }
            fresh(2.0f, kRayPairs[pair][0], kRayPairs[pair][1]);
            int calls = 0;
            while (calls < 6 && (r.Taken() & 1) == 0)
            {
                if (LooseCache::Entry* e = LootInteract::g_players[0].loose.Find(shelf.id, GetTickCount()))
                    e->missed = 0;
                heights(p, i);
                ++calls;
            }
            CHECK(calls == pair + 1 && p == kRayPairs[pair][0] && i == kRayPairs[pair][1], "pair %d takes it in call %d", pair, calls);
            bool later = false;
            while (g_looseRing.Pop(line))
                later = later || (line.id == shelf.id && line.laterTaken && line.reason == kReasonSightBlocked && line.rays == pair);
            CHECK(later == (pair == 2), "pair %d: a line if a line was written before", pair);
        }
        // Not without the proven sites, and not any more after an overlap: also not in the call it happens in.
        g_raysInstalled.store(0);
        fresh(2.0f, 0.0f, 0.0f);
        for (int n = 0; n < 3; ++n)
            CHECK(heights(p, i) && p == 0.25f, "sites not written");
        g_raysInstalled.store(1);
        fresh(2.0f, 0.0f, 0.0f);
        heights(p, i);
        const auto overlap = [&](GateItem& item) {
            if (item.id != shelf.id || g_overlapSeen.load() != 0)
                return;
            CHECK(r.rig.data->rayPlayer == 0.05f && r.rig.data->boxSize > 7.0f, "set for this item");
            std::thread([&] {
                g_gates.between = nullptr;
                const std::vector<GateItem*> items = g_gates.items;
                const std::vector<GateStep> steps = g_gates.steps;
                g_gates.items.clear();
                LootMagnetWrapper(g_gateRecord, 0);
                g_gates.items = items;
                g_gates.steps = steps;
            }).join();
            CHECK(r.rig.data->rayPlayer == 0.25f && r.rig.data->rayItem == 0.25f && r.rig.data->boxSize == 7.0f, "a second call: the game's own values at once");
        };
        g_gates.between = overlap;
        r.Call(true, false);
        CHECK(g_overlapSeen.load() == 1, "overlap seen");
        for (int n = 0; n < 3; ++n)
            CHECK(!heights(p, i) && p == 0.25f, "and for good");
        g_overlapSeen.store(0);
        // The magnet faults right after hook A: heights, box and guard go back.
        fresh(2.0f, 0.0f, 0.0f);
        heights(p, i);
        LootInteract::g_players[0].lastExtTick = GetTickCount() - 1000;
        bool wereSet = false;
        g_gates.between = [&](GateItem&) {
            wereSet = r.rig.data->rayPlayer == 0.05f && r.rig.data->boxSize > 7.0f && r.rig.data->watched == 1 &&
                r.rig.data->wholeOnly[0] == static_cast<long>(GetCurrentThreadId());
        };
        g_trampoline = &OneItemMagnet;
        CHECK(CallHandlesFault(g_gateRecord) && wereSet && r.Idle(), "a fault in the magnet: every value is the game's own again");
        g_trampoline = &GateMagnet;
        g_passOwner = 0;
        g_gates.between = nullptr;
    }

    // ---- the interact key and the option (CONTRACTS.md 8.4) ----

    void TestInput(const LootPlan::Plan& plan)
    {
        using namespace LootRuntime;
        StubRig& rig = BuildRig(plan);
        CHECK(rig.ok, "stub rig");
        if (!rig.ok)
            return;
        SetUpGates(rig);
        const auto option = [](bool on) {
            const std::uint16_t flags = on ? 0x9234 : 0x8234; // other bits around 0x1000
            std::memcpy(g_input.options + 0x5B8, &flags, 2);
        };
        LootCore::MagnetCall call;
        for (int i = 0; i < 4; ++i)
        {
            option((i & 1) != 0);
            g_input.held = (i & 2) != 0;
            ReadInput(g_gateRecord, call);
            CHECK(call.autoCollect == ((i & 1) != 0) && call.interactHeld == ((i & 2) != 0), "option %d, key %d", i & 1, i >> 1);
        }

        GateItem item = {};
        item.guid = kGateGuid;
        item.id = 77;
        item.distance = 6.0f;
        item.fits = item.hasLive = true;
        item.live = { 1234, 1, 0, 3 };
        g_gates.items = { &item };
        SetFrame(g_gateFrame, kRoleServer, 1000, 0x1000);
        // gate = the second argument of the magnet: set with the option on, without any key.
        const auto extended = [&](std::uintptr_t gate) {
            ResetHookState();
            g_localIdentity.store(kMe);
            const int before = g_gates.extendedCalls, asked = g_input.asked;
            LootMagnetWrapper(g_gateRecord, gate);
            CHECK(g_input.asked - asked <= 1, "the key is read once per call");
            return g_gates.extendedCalls != before && g_gates.steps[0].cause == kCauseTaken;
        };
        g_input.held = false;
        option(true);
        CHECK(extended(1), "option on, no key, second argument set: the mod collects");
        option(false);
        CHECK(extended(0), "option off, no key: the mod collects");
        g_input.held = true;
        CHECK(extended(1) && extended(0), "key held: the mod still collects from farther away");
        g_input.held = false;

        // Not readable: as if the key were held, and only the loose items go off, for good.
        const std::uint32_t entry = g_entryFaults.load();
        g_input.fault = true;
        CHECK(!extended(1) && g_inputOff.load() == 1 && g_entryFaults.load() == entry, "a fault: nothing extended");
        g_input.fault = false;
        CHECK(!extended(1), "and it isn't read again");
        g_inputOff.store(0); // as after a restart
        CHECK(extended(1), "control");
        GameFns f = g_fns;
        f.keyHeld = nullptr;
        g_fns = f;
        CHECK(!extended(1), "key function not proven: nothing extended");
        SetGameFns(f);

        g_effective.store(0);
        g_localIdentity.store(0);
        g_looseInstalled.store(0);
        g_data = nullptr;
        g_trampoline = nullptr;
        ResetHookState();
        VirtualFree(rig.block, 0, MEM_RELEASE);
        g_protectStacks.store(1);
        g_gates = GateGame{};
        g_input = FakeInput{};
    }

    // ---- two players with different rules (CONTRACTS.md 8.3) ----

    struct Wish
    {
        std::uint32_t player = 0;
        LootCore::Decision decision = LootCore::kCollect;
        LootCore::PlayerPolicy policy;
    };
    std::vector<Wish> g_wishes;
    LootCore::Decision WishPolicy(const LootCore::MagnetCall& call, LootCore::PlayerPolicy& out)
    {
        for (const Wish& w : g_wishes)
            if (w.player == call.playerId)
            {
                out = w.policy;
                return w.decision;
            }
        return LootCore::kVanilla;
    }

    LootInteract::PlayerState* StateOf(std::uint32_t player)
    {
        for (LootInteract::PlayerState& p : LootInteract::g_players)
            if (p.playerId == player)
                return &p;
        return nullptr;
    }

    // Server setup: 16 entries, and the provider is a table.
    struct ManyPlayers
    {
        ManyPlayers()
        {
            LootRuntime::g_policy = &WishPolicy;
            LootRuntime::g_maxPlayers = LootInteract::kMaxPlayers;
            LootRuntime::g_seen = &NoteSeenBy;
        }
        ~ManyPlayers()
        {
            LootRuntime::ResetHookState();
            LootRuntime::g_policy = &LootIdentity::ClientPolicy;
            LootRuntime::g_maxPlayers = 1;
            LootRuntime::g_seen = nullptr;
            g_wishes.clear();
            g_seenBy.clear();
        }
    };

    // Loose items, through the wrapper, the stubs and the hooks.
    void TestTwoPlayersLoose(const LootPlan::Plan& plan)
    {
        using namespace LootRuntime;
        StubRig& rig = BuildRig(plan);
        CHECK(rig.ok, "stub rig");
        if (!rig.ok)
            return;
        SetUpGates(rig);
        const ManyPlayers many;
        ResetHookState();
        constexpr std::uint32_t kA = 5, kB = 6, kGuest = 9;
        constexpr std::uint32_t kStone = 1234, kTwig = 4321;
        const LootFilter::ItemFilter noStones = ListOf(kStone);
        const auto reset = [&] {
            g_wishes.assign(2, Wish{});
            Wish& a = g_wishes[0];
            a.player = kA;
            a.policy.sessionKey = 0xA1;
            a.policy.rows = LootCore::kGround;
            a.policy.radius[0] = 10.0f;
            a.policy.filter = &g_emptyList;
            Wish& b = g_wishes[1];
            b = a;
            b.player = kB;
            b.policy.sessionKey = 0xB2;
            b.policy.radius[0] = 5.0f;
            b.policy.filter = &noStones;
        };
        reset();
        GateItem distant = {}, stone = {}, twig = {};
        distant.guid = kGateGuid;
        distant.ground = distant.fits = distant.hasLive = true;
        distant.id = 101;
        distant.distance = 8.0f;
        distant.live = { kTwig, 1, 0, 1 };
        stone = twig = distant;
        stone.id = 102;
        twig.id = 103;
        stone.distance = twig.distance = 4.5f;
        stone.live.itemId = kStone;
        g_gates.items = { &distant, &stone, &twig };
        std::uint32_t tick = 1000;
        float box = 0.0f;
        g_trampoline = [](void* r, std::uintptr_t g) { g_seen.box = g_data->boxSize; GateMagnet(r, g); };
        // One call for a player; bits: which of the three items were taken.
        const auto call = [&](std::uint32_t player) {
            SetFrame(g_gateFrame, kRoleServer, ++tick, 0x1000);
            g_fakePlayer = g_rights.player = player;
            if (LootInteract::PlayerState* p = StateOf(player))
                p->lastExtTick = GetTickCount() - 1000; // no wait for the 10 Hz
            LootMagnetWrapper(g_gateRecord, 0);
            box = g_seen.box;
            CHECK(rig.data->extActive == 0 && rig.data->boxSize == 7.0f && rig.data->scratchId == 0 && g_passOwner == 0, "nothing of the call is left");
            int taken = 0;
            for (std::size_t i = 0; i < g_gates.steps.size(); ++i)
                taken |= g_gates.steps[i].cause == kCauseTaken ? 1 << i : 0;
            return taken;
        };
        CHECK(call(kA) == 7 && box == 11.0f, "A: 10 m, no list: all three (box %g)", box);
        CHECK(call(kB) == 4 && box == 7.0f, "B: 5 m and no stones: only the twig (box %g)", box);
        CHECK(!g_gates.steps[0].extended && !g_gates.steps[1].extended, "for B the others were not even tried");
        CHECK(call(kGuest) == 0 && box == 7.0f && StateOf(kGuest) == nullptr, "somebody without a policy: vanilla, and nothing is remembered");
        CHECK(call(kA) == 0 && StateOf(kA) != StateOf(kB) && StateOf(kA)->loose.LiveCount(GetTickCount()) == 3, "A again: the repeat filter is A's own");
        {
            const std::uint32_t now = GetTickCount();
            CHECK(StateOf(kA)->loose.Find(103, now)->taken == 1 && StateOf(kB)->loose.Find(103, now)->taken == 1 &&
                    StateOf(kB)->loose.Find(102, now)->extended == 0,
                "each has his own counts");
        }
        bool foreign = false;
        for (const SeenBy& s : g_seenBy)
            foreign = foreign || s.verdict != (s.player == kB && s.item == kStone ? LootFilter::kExcluded : LootFilter::kAllow);
        CHECK(g_seenBy.size() == 5 && !foreign, "each item is reported once per player who may see it, with his verdict (%zu)", g_seenBy.size());

        // Nothing that A wants reaches B, one after the other.
        for (int i = 0; i < 20; ++i)
        {
            const std::uint32_t player = i % 2 == 0 ? kA : kB;
            call(player);
            CHECK(box == (player == kA ? 11.0f : 7.0f), "call %d: box %g", i, box);
        }
        // kFilterOnly and kVanilla: no longer reach, whatever the rows say.
        ResetHookState();
        g_wishes[0].decision = LootCore::kFilterOnly;
        CHECK(call(kA) == 0 && box == 7.0f && call(kB) == 4, "A's menu is open; B goes on");
        g_wishes[0].decision = LootCore::kCollect;
        g_wishes[0].policy.sessionKey = 0;
        CHECK(call(kA) == 0 && box == 7.0f, "no session: vanilla");

        // The rules change between hook A and hook N, inside one call.
        const struct { const char* what; std::function<void(Wish&)> change; } changes[] = {
            { "switched off", [](Wish& w) { w.decision = LootCore::kVanilla; } },
            { "row off", [](Wish& w) { w.policy.rows = 0; } },
            { "smaller radius", [](Wish& w) { w.policy.radius[0] = 2.0f; } },
            { "now on the list", [&](Wish& w) { w.policy.filter = &noStones; } },
            { "list damaged", [](Wish& w) { w.policy.filter = nullptr; } },
            { "another session", [](Wish& w) { w.policy.sessionKey = 0xA9; } } };
        for (const auto& change : changes)
        {
            ResetHookState();
            reset();
            g_gates.items = { &stone };
            g_gates.between = [&](GateItem&) { change.change(g_wishes[0]); };
            const std::uint32_t sent = g_rowTotals[0].sent.load();
            CHECK(call(kA) == 0 && g_gates.steps[0].extended && g_rowTotals[0].sent.load() == sent, "%s during the call: no event", change.what);
            g_gates.between = nullptr;
        }
        // Pass-through switches everything off at once.
        ResetHookState();
        reset();
        LootEngine::SetPassThrough(true);
        CHECK(call(kA) == 0 && box == 7.0f && call(kB) == 0, "pass-through");
        LootEngine::SetPassThrough(false);
        CHECK(call(kA) == 1, "and back");
        // The entity id goes to another account: it starts from scratch.
        CHECK(StateOf(kA)->loose.LiveCount(GetTickCount()) == 1, "known item");
        g_wishes[0].policy.sessionKey = 0xAA;
        CHECK(call(kA) == 1 && StateOf(kA)->sessionKey == 0xAA && StateOf(kA)->loose.Find(102, GetTickCount())->taken == 1, "a new session forgets the old one");
        // 16 entries. A 17th player waits until one was not used for a second.
        ResetHookState();
        const std::uint32_t now = GetTickCount();
        for (std::uint32_t id = 1; id <= 16; ++id)
            CHECK(LootInteract::FindPlayer(id, id, now + id) != nullptr, "entry %u", id);
        CHECK(LootInteract::FindPlayer(40, 40, now + 20) == nullptr && StateOf(1) != nullptr, "full: vanilla, nobody loses his entry");
        CHECK(LootInteract::FindPlayer(40, 40, now + 1001) != nullptr && StateOf(1) == nullptr && StateOf(2) != nullptr, "the oldest unused one");

        g_gates.items.clear();
        g_looseInstalled.store(0);
        g_data = nullptr;
        g_trampoline = nullptr;
        g_fakePlayer = 5;
        VirtualFree(rig.block, 0, MEM_RELEASE);
        g_protectStacks.store(1);
        g_gates = GateGame{};
        g_rights = RightsModel{};
    }

    // The next take waits until the last one is in the bag, however long a game tick takes, and one that
    // never comes holds up the others only for a moment.
    void TestTakeWait(const LootPlan::Plan& plan)
    {
        using namespace LootRuntime;
        const FakeTicks clock;
        LooseRig r(plan);
        if (!r.rig.ok)
            return;
        // The key is held, the mod has taken one from 6 m, and another one lies at the player's feet. Each
        // fits alone. The game's take waits, so the mod's stack comes whole, also if the near one is faster.
        for (const int ms : { 16, 100, 300 })
        {
            StackRun run;
            run.distance = 6.0f;
            run.restDistance = 0.3f;
            run.stacks = 2;
            run.arrives = 8;
            run.nearArrives = 2;
            run.keyTicks = run.ticks;
            run.step = [ms](int) { return ms; };
            const StackOutcome o = PlayStacks(r, run);
            CHECK(o.lostFar == 0 && o.inBag == 56, "key held, %d ms: the far stack comes whole, then the game takes what fits (%d lost of it, %d in the bag)", ms,
                o.lostFar, o.inBag);
            run.keyTicks = 4;
            const StackOutcome up = PlayStacks(r, run);
            CHECK(up.lost == 0 && up.inBag == kStack && up.onGround == kStack, "the key goes up meanwhile, %d ms: nothing lost (%d, %d, %d)", ms, up.inBag,
                up.onGround, up.lost);
            // The far one never goes: the near ones wait for it once, not again and again.
            run.keyTicks = run.ticks = 400;
            run.stuckFirst = 1;
            run.stacks = 5;
            run.room = 6 * kStack;
            const StackOutcome stuck = PlayStacks(r, run);
            const int wait = static_cast<int>(kTakeWaitMs) / (std::min)(ms, static_cast<int>(kTakeTickMs)) + 1;
            CHECK(stuck.lost == 0 && stuck.inBag == 5 * kStack && stuck.ticks <= wait + 12, "key held, %d ms, the far one never goes: the near ones came in %d ticks", ms,
                stuck.ticks);
        }
        // One that never goes at the player's feet, taken by the game again and again: the far ones still come.
        for (const int ms : { 16, 100, 300 })
        {
            const int wait = static_cast<int>(kTakeWaitMs) / (std::min)(ms, static_cast<int>(kTakeTickMs)) + 1;
            StackRun run;
            run.distance = 0.3f;
            run.restDistance = 6.0f;
            run.stuckFirst = 1;
            run.stacks = 3;
            run.room = 4 * kStack;
            run.keyTicks = run.ticks = 3 * (wait + 20);
            run.step = [ms](int) { return ms; };
            const StackOutcome o = PlayStacks(r, run);
            CHECK(o.lost == 0 && o.inBag == 3 * kStack, "key held, %d ms, a near one never goes: the far ones came (%d of 3 in %d ticks)", ms, o.inBag / kStack,
                o.ticks);
            run.room = 56;
            const StackOutcome little = PlayStacks(r, run);
            CHECK(little.lost == 0 && little.inBag == kStack, "and with little room one of them, whole (%d in the bag, %d lost)", little.inBag, little.lost);
        }
        // The record alone.
        {
            constexpr std::uint32_t kFar = 1, kNear = 2;
            const TakeWait::ExistsFn there = [](const void*, std::uint32_t) { return true; }, gone = [](const void*, std::uint32_t) { return false; };
            std::uint32_t tick = 1, now = 1000;
            const auto next = [&](TakeWait& w) { w.Tick(++tick, true, now += 50); };
            TakeWait w;
            next(w);
            CHECK(!w.WaitsForMod(kNear, there, nullptr), "nothing on its way");
            w.Took(kFar, false);
            next(w);
            CHECK(!w.WaitsForMod(kNear, there, nullptr), "the game doesn't wait for its own takes");
            w.Took(kFar, true);
            next(w);
            w.Took(kFar, false);
            CHECK(!w.WaitsForMod(kFar, there, nullptr) && w.WaitsForMod(kNear, there, nullptr), "the mod's take, also if the game takes the same item again");
            bool waits = false;
            CHECK(!w.MayTake(kFar, there, nullptr, waits), "no second event of the mod while the game's take waits");
            int ticks = 0;
            for (; ticks < 100 && w.WaitsForMod(kNear, there, nullptr); ++ticks)
            {
                w.Took(kFar, false);
                next(w);
            }
            CHECK(ticks >= 19 && ticks <= 21, "a second at most (%d ticks)", ticks);
            w.Took(kNear, false);
            next(w);
            CHECK(!w.MayTake(kFar, there, nullptr, waits) && !waits, "and then the mod leaves the item for a while");
            TakeWait v;
            next(v);
            v.Took(kFar, true);
            next(v);
            CHECK(!v.WaitsForMod(kNear, gone, nullptr) && !v.WaitsForMod(kNear, there, nullptr), "it is in the bag: no wait");
        }
        const auto whole = [&](const StackRun& run, const char* what, int number) {
            const StackOutcome o = PlayStacks(r, run);
            CHECK(o.lost == 0 && o.inBag == kStack && o.onGround == 2 * kStack, "%s %d, %g m: one stack in the bag, nothing lost (%d, %d, %d)", what, number,
                run.distance, o.inBag, o.onGround, o.lost);
        };
        for (const float distance : { 0.3f, 3.0f })
        {
            for (const int ms : { 16, 95, 300, 2000 })
            {
                StackRun run;
                run.distance = distance;
                run.step = [ms](int) { return ms; };
                whole(run, "every tick takes ms:", ms);
                run.stacks = 5;
                run.room = 5 * kStack;
                const StackOutcome all = PlayStacks(r, run);
                CHECK(all.lost == 0 && all.inBag == 5 * kStack && all.ticks <= (distance < 0.5f ? 20 : 28), "%g m, %d ms: five stacks in %d ticks", distance, ms, all.ticks);
                std::printf("  loose stacks, %g m, %d ms per tick: five in %d ticks\n", distance, ms, all.ticks);
            }
            for (int at = 0; at < 8; ++at)
                for (const int ms : { 95, 300, 2000 })
                {
                    StackRun run;
                    run.distance = distance;
                    run.step = [=](int t) { return t == at ? ms : 16; };
                    whole(run, "one hitch at tick", at);
                    run.step = [=](int t) { return t == at ? ms : 1; };
                    run.arrives = 25;
                    whole(run, "a hitch and then quick ticks, at tick", at);
                    run.step = [](int) { return 16; };
                    run.arrives = 4;
                    run.pauseAt = at;
                    whole(run, "the game tick stands still at", at);
                }
            {
                StackRun run;
                run.distance = distance;
                run.arrives = 40;
                run.ticks = 200;
                whole(run, "game ticks until an item is there:", run.arrives);
            }
            // The game takes the first one while the key is held; the next one comes after the key is up.
            {
                StackRun run;
                run.keyTicks = 1;
                run.restDistance = distance;
                run.step = [](int) { return 300; };
                run.stacks = 1;
                CHECK(PlayStacks(r, run).inBag == kStack, "the game takes it with the key held");
                if (distance > 0.5f) // else the game takes all three at once
                {
                    run.stacks = 3;
                    whole(run, "after the key, ms per tick:", 300);
                }
            }
            // One that never goes, first or last in the magnet's order: a second of waiting, not more.
            for (const int stuck : { 0, 5 })
                for (const int ms : { 16, 300 })
                {
                    StackRun run;
                    run.distance = distance;
                    run.stacks = 5;
                    run.stuck = stuck;
                    run.room = 6 * kStack;
                    run.ticks = 400;
                    run.step = [ms](int) { return ms; };
                    const StackOutcome o = PlayStacks(r, run);
                    const int wait = static_cast<int>(kTakeWaitMs) / (std::min)(ms, static_cast<int>(kTakeTickMs)) + 1;
                    CHECK(o.lost == 0 && o.inBag == 5 * kStack && o.ticks <= 45 + wait + 8, "%g m, %d ms, item %d never goes: the others came in %d ticks", distance, ms,
                        stuck, o.ticks);
                    CHECK(o.stuckEvents >= 2, "and it is tried again later (%d)", o.stuckEvents);
                }
            // Several that never go, before all others: each one costs the others one wait, and a stack
            // that drops later waits for one of them at most.
            for (const int ms : { 16, 100, 300 })
                for (const int count : { 2, 3, 4, 5, 6, 7, 20 })
                {
                    const int wait = static_cast<int>(kTakeWaitMs) / (std::min)(ms, static_cast<int>(kTakeTickMs)) + 1;
                    StackRun run;
                    run.distance = distance;
                    run.stacks = 5;
                    run.stuckFirst = count;
                    run.room = 5 * kStack;
                    run.step = [ms](int) { return ms; };
                    run.ticks = count * (wait + 8) + 45;
                    StackOutcome o = PlayStacks(r, run);
                    CHECK(o.lost == 0 && o.inBag == 5 * kStack, "%g m, %d ms, %d items never go: the others came (%d of 5 in %d ticks)", distance, ms, count,
                        o.inBag / kStack, run.ticks);
                    run.room = 100 * kStack;
                    run.ticks = 3 * count * (wait + 8) + 10 * wait;
                    for (const int at : { 0, wait / 2, wait - 4 })
                    {
                        run.lateAt = 2 * count * (wait + 8) + 6 * wait + at;
                        o = PlayStacks(r, run);
                        CHECK(o.lost == 0 && o.inBag == 5 * kStack && o.ticks <= run.lateAt + wait + 16, "%g m, %d ms, %d items never go: a late stack came after %d ticks",
                            distance, ms, count, o.ticks - run.lateAt);
                    }
                    CHECK(o.stuckEvents >= 2, "%g m, %d ms: each of the %d is tried again later (%d)", distance, ms, count, o.stuckEvents);
                }
        }
        // Without the game tick, each call counts as one.
        g_frame.worldTracking = false;
        for (const int ms : { 95, 300, 2000 })
        {
            StackRun run;
            run.step = [ms](int) { return ms; };
            whole(run, "game tick unknown, ms per call:", ms);
        }
        g_frame.worldTracking = true;

        // Two players on a server. Each one waits only for his own items.
        const ManyPlayers many;
        const auto wishes = [&](std::uint32_t count) {
            g_wishes.assign(count, Wish{});
            for (std::uint32_t i = 0; i < count; ++i)
            {
                g_wishes[i].player = count == 2 ? kStackPlayers[i] : i + 1;
                g_wishes[i].policy.sessionKey = 0xA0 + i;
                g_wishes[i].policy.rows = LootCore::kGround;
                g_wishes[i].policy.radius[0] = 8.0f;
                g_wishes[i].policy.filter = &g_emptyList;
            }
        };
        wishes(2);
        for (const float distance : { 0.3f, 3.0f })
            for (const int ms : { 16, 95, 300, 2000 })
            {
                StackRun run;
                run.distance = distance;
                run.stacks = 6;
                run.ticks = 150;
                run.step = [ms](int) { return ms; };
                run.rooms = { 56, 56 };
                StackOutcome o = PlayStacks(r, run);
                CHECK(o.lost == 0 && o.bags[0] == kStack && o.bags[1] == kStack && o.onGround == 4 * kStack, "two nearly full bags, %g m, %d ms: one stack each (%d, %d, lost %d)",
                    distance, ms, o.bags[0], o.bags[1], o.lost);
                run.rooms = { 56, 6 * kStack };
                o = PlayStacks(r, run);
                CHECK(o.lost == 0 && o.bags[0] <= kStack && o.onGround == 0, "one nearly full bag, %g m, %d ms (%d, %d, lost %d)", distance, ms, o.bags[0], o.bags[1], o.lost);
            }
        // Sixteen players, each with an item on its way: a hitch frees nobody's entry for somebody else.
        {
            wishes(17);
            r.NewWorld();
            static GateItem items[18][2];
            const auto call = [&](std::uint32_t player, bool newTick) {
                g_fakePlayer = g_rights.player = player;
                g_gates.items.clear();
                for (GateItem& item : items[player])
                    if (item.id != 0)
                        g_gates.items.push_back(&item);
                g_gates.room = -1;
                r.Tick(true, newTick);
                return r.Taken();
            };
            for (auto& pair : items)
                for (GateItem& item : pair)
                    item = r.Make(0.3f, 1234, kStack);
            for (std::uint32_t player = 1; player <= 16; ++player)
                CHECK(call(player, player == 1) == 1, "player %u: one item", player);
            CHECK(call(17, false) == 0, "no entry free: nothing is taken, so nothing can be lost");
            FakeTicks::now += 2000;
            for (std::uint32_t player = 1; player <= 16; ++player)
                CHECK(call(player, player == 1) == 0, "player %u after a hitch: still waiting", player);
            for (std::uint32_t player = 1; player <= 16; ++player)
                items[player][0].id = 0; // in the bag
            FakeTicks::now += 500;
            for (std::uint32_t player = 2; player <= 16; ++player)
                CHECK(call(player, player == 2) == 1, "player %u: the next one", player);
            FakeTicks::now += 499;
            CHECK(call(17, true) == 0, "player 1 may still be there");
            FakeTicks::now += 1;
            CHECK(call(17, true) == 1, "player 1 left: his entry is free");
        }
        g_fakePlayer = 5;
        g_rights = RightsModel{};
    }

    // Corpses, chests and plants: the passes of two players in one world.
    // Two players at a field.
    void TestTwoPlayersCrops()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        SetUpPass();
        const ManyPlayers many;
        static constexpr std::uint32_t kA = 7, kB = 8;
        static std::vector<FakeEntity> crops;
        static FakeEntity chest;
        const auto reset = [&](std::uint32_t n) {
            crops.clear();
            for (std::uint32_t i = 0; i < n; ++i)
            {
                crops.push_back(Entity(i % 2 == 0 ? "T2_Plant_Growth_BerryBush_3_harvest" : "T1_Plant_Growth_Mushroom_2_harvest", 3000 + i, -7.5 + 15.0 / n * i));
                crops.back().inDol = crops.back().destroyOnLoot = true;
            }
            std::vector<FakeEntity*> all;
            for (FakeEntity& e : crops)
                all.push_back(&e);
            StartWorld(all);
            g_worldGeneration.store(1);
            g_wishes.assign(2, Wish{});
            for (int i = 0; i < 2; ++i)
            {
                Wish& w = g_wishes[i];
                w.player = i == 0 ? kA : kB;
                w.policy.sessionKey = 0xA0u + i;
                w.policy.rows = LootCore::kGround | LootCore::kWorldChests;
                w.policy.radius[0] = w.policy.radius[3] = 8.0f;
                w.policy.filter = &g_emptyList;
            }
        };
        // Passes of both in the same game ticks. alternate = who comes first changes, otherwise A.
        const auto play = [&](int ticks, bool alternate, bool harvestB) {
            for (int t = 0; t < ticks; ++t)
            {
                ++g_world.tick;
                g_world.now += 100;
                for (std::size_t i = 0; i < g_world.entities.size();)
                {
                    FakeEntity* e = g_world.entities[i];
                    if (e->removeIn > 0 && --e->removeIn == 0)
                        g_world.entities.erase(g_world.entities.begin() + i);
                    else
                        ++i;
                }
                g_ring.Record(kA, GetTickCount(), g_playerAt);
                g_ring.Record(kB, GetTickCount(), g_playerAt);
                for (int i = 0; i < 2; ++i)
                {
                    const std::uint32_t player = (i == 0) == (!alternate || t % 2 == 0) ? kA : kB;
                    g_rights.player = player;
                    const LootCore::MagnetCall call = PassCall(g_world.now, g_world.tick, player);
                    LootCore::PlayerPolicy policy;
                    if (g_policy(call, policy) != LootCore::kCollect)
                        continue;
                    PlayerState* state = FindPlayer(player, policy.sessionKey, g_world.now);
                    g_fakeClockUs = g_world.now * 1000ull;
                    InteractPass(call, policy, *state, true, player == kA || harvestB);
                    ProcessAccepts(player);
                    ProcessLoots(player);
                    CheckResults(call, *state);
                }
                ProcessRolls();
            }
        };
        for (const bool alternate : { false, true })
        {
            reset(120);
            play(400, alternate, true);
            int harvested = 0;
            for (std::uint32_t i = 0; i < 120; ++i)
                harvested += g_world.lootsOf[3000 + i] == 1 && Bag(3100 + i) == 5 ? 1 : 0;
            CHECK(harvested == 120 && g_world.entities.empty(), "both hold the key: each crop once (%d of 120)", harvested);

            // B wants only a chest, and A's harvest uses up every event it gets.
            reset(300);
            play(20, alternate, false);
            chest = Container(kRandomChestName, 1201, 3.5);
            chest.random = true;
            g_wishes[0].policy.rows = LootCore::kGround;
            g_world.entities.push_back(&chest);
            const int before = g_world.loots;
            play(30, alternate, false);
            CHECK(g_world.lootsOf[1201] == 1, "the other player's chest within 3 s");
            CHECK(g_world.loots - before > 10, "and the harvest goes on (%d)", g_world.loots - before);
        }
        g_world.entities.clear();
        SetUpPass();
    }

    void TestTwoPlayersPass()
    {
        using namespace LootRuntime;
        using namespace LootInteract;
        SetUpPass();
        const ManyPlayers many;
        static constexpr std::uint32_t kA = 7, kB = 8;
        const auto reset = [&](std::vector<FakeEntity*> entities) {
            StartWorld(std::move(entities));
            g_worldGeneration.store(1);
            g_seenBy.clear();
            g_wishes.assign(2, Wish{});
            for (int i = 0; i < 2; ++i)
            {
                Wish& w = g_wishes[i];
                w.player = i == 0 ? kA : kB;
                w.policy.sessionKey = 0xA0u + i;
                w.policy.rows = LootCore::kGround | LootCore::kEnemyCorpses | LootCore::kWorldChests;
                w.policy.radius[0] = w.policy.radius[2] = w.policy.radius[3] = 8.0f;
                w.policy.filter = &g_emptyList;
            }
        };
        int events[2] = {};
        std::size_t mostPerTick = 0;
        // Passes of both players in the same game ticks. The fake game checks who the events name.
        const auto play = [&](int ticks) {
            for (int t = 0; t < ticks; ++t)
            {
                ++g_world.tick;
                g_world.now += 100;
                std::size_t perTick = 0;
                for (std::size_t i = 0; i < g_world.entities.size();)
                {
                    FakeEntity* e = g_world.entities[i];
                    if (e->removeIn > 0 && --e->removeIn == 0)
                        g_world.entities.erase(g_world.entities.begin() + i);
                    else
                        ++i;
                }
                g_ring.Record(kA, GetTickCount(), g_playerAt); // as the wrapper does for every player
                g_ring.Record(kB, GetTickCount(), g_playerAt);
                for (int i = 0; i < 2; ++i)
                {
                    const std::uint32_t player = (t + i) % 2 == 0 ? kA : kB; // who comes first changes
                    g_rights.player = player;
                    const LootCore::MagnetCall call = PassCall(g_world.now, g_world.tick, player);
                    LootCore::PlayerPolicy policy;
                    if (g_policy(call, policy) != LootCore::kCollect)
                        continue;
                    PlayerState* state = FindPlayer(player, policy.sessionKey, g_world.now);
                    g_fakeClockUs = g_world.now * 1000ull;
                    InteractPass(call, policy, *state);
                    const std::size_t sent = g_world.acceptEvents.size() + g_world.lootEvents.size();
                    events[player - kA] += static_cast<int>(sent);
                    perTick += sent;
                    ProcessAccepts(player);
                    ProcessLoots(player);
                    CheckResults(call, *state);
                }
                mostPerTick = (std::max)(mostPerTick, perTick);
                ProcessRolls();
            }
        };
        const auto played = [&](std::vector<FakeEntity*> entities, std::function<void(Wish&, Wish&)> set, int ticks = 60) {
            reset(std::move(entities));
            set(g_wishes[0], g_wishes[1]);
            events[0] = events[1] = 0;
            play(ticks);
        };
        static FakeEntity body, chest;
        const auto newBody = [&](double distance) {
            body = Container(kCorpseName, 301, distance);
            return std::vector<FakeEntity*>{ &body };
        };

        played(newBody(3), [](Wish&, Wish&) {});
        CHECK(g_world.accepts == 1 && g_world.loots == 1 && Bag(401) == 5 && (events[0] == 0 || events[1] == 0), "both may: one of them, once");
        played(newBody(3), [](Wish& a, Wish&) { a.policy.rows = LootCore::kGround; });
        CHECK(events[0] == 0 && events[1] == 2 && Bag(401) == 5, "A has the row off: only B sends events (%d/%d)", events[0], events[1]);
        played(newBody(6), [](Wish&, Wish& b) { b.policy.radius[2] = 4.0f; });
        CHECK(events[0] == 2 && events[1] == 0 && Bag(401) == 5, "6 m, B reaches 4 m: only A (%d/%d)", events[0], events[1]);
        played(newBody(3), [](Wish& a, Wish&) { a.decision = LootCore::kVanilla; });
        CHECK(events[0] == 0 && events[1] == 2, "A has no policy: only B");

        // The list of A: he leaves the body before he touches it, and B may have it.
        {
            const LootFilter::ItemFilter list = ListOf(401);
            const std::uint32_t skipped = g_skippedSources.load();
            played(newBody(3), [&](Wish& a, Wish& b) { a.policy.filter = &list; b.decision = LootCore::kVanilla; });
            CHECK(events[0] == 0 && g_skippedSources.load() == skipped + 1 && body.offer[0x18] == 0 && StateOf(kA)->tracked.LiveCount(StateOf(kA)->PassClock()) == 1,
                "on A's list: no event at all, counted once");
            const std::vector<AttemptLine> lines = TakeLines();
            CHECK(lines.size() == 1 && lines[0].info.end == kEndExcluded, "and the log says why");
            CHECK(!g_seenBy.empty() && g_seenBy[0].player == kA && g_seenBy[0].item == 401 && g_seenBy[0].verdict == LootFilter::kExcluded, "seen");
            g_wishes[1].decision = LootCore::kCollect;
            play(60);
            CHECK(events[0] == 0 && events[1] == 2 && Bag(401) == 5, "B, without a list, takes it");
        }
        // A list that is damaged stops only its owner, and only as long as it is.
        played(newBody(3), [](Wish& a, Wish& b) { a.policy.filter = nullptr; b.decision = LootCore::kVanilla; });
        CHECK(events[0] == 0, "no usable list: nothing");
        g_wishes[0].policy.filter = &g_emptyList;
        play(60);
        CHECK(events[0] == 2 && Bag(401) == 5, "usable again: collected");
        // The roll of a chest brings something from the list: nothing of it is taken, by nobody.
        {
            const LootFilter::ItemFilter list = ListOf(50302);
            chest = Container(kRandomChestName, 302, 3);
            chest.random = true;
            played({ &chest }, [&](Wish& a, Wish& b) { a.policy.filter = &list; b.decision = LootCore::kVanilla; });
            CHECK(events[0] == 1 && g_world.accepts == 1 && g_world.loots == 0 && chest.slots[0].count == 5 && chest.slots[1].count == 1,
                "after the accept: the chest keeps everything");
            g_wishes[1].decision = LootCore::kCollect;
            g_wishes[0].policy.filter = &g_emptyList;
            play(100);
            CHECK(events[0] == 1 && events[1] == 0 && g_world.bag.empty(), "and stays for the hand, also after the list changed");
        }
        // Switched off between the accept and the loot event: the loot event is dropped.
        for (int how = 0; how < 3; ++how)
        {
            played(newBody(3), [](Wish&, Wish& b) { b.decision = LootCore::kVanilla; }, 0);
            while (events[0] == 0 && g_world.tick < 100000)
                play(1);
            CHECK(g_world.accepts == 1 && g_world.loots == 0, "accepted");
            if (how == 0)
                g_wishes[0].decision = LootCore::kVanilla;
            else if (how == 1)
                g_wishes[0].policy.rows = LootCore::kGround;
            else
                g_wishes[0].policy.sessionKey = 0xAF; // another account under the same entity id
            g_wishes[1].decision = LootCore::kCollect;
            play(100);
            CHECK(events[0] == 1 && events[1] == 0 && g_world.loots == 0, "case %d: the planned event is gone, and nobody else takes over", how);
        }
        // The policy changes in the middle of a pass. Question 1 is that of the call, question 2
        // comes right before the event.
        {
            static int asked = 0;
            static int offAt = 0;
            static int how = 0;
            for (how = 0; how < 4; ++how)
            {
                for (offAt = 2; offAt <= 3; ++offAt)
                {
                    played(newBody(3), [](Wish&, Wish& b) { b.decision = LootCore::kVanilla; }, 2);
                    CHECK(g_world.accepts == 0, "not yet");
                    asked = 0;
                    g_policy = [](const LootCore::MagnetCall& call, LootCore::PlayerPolicy& out) {
                        const LootCore::Decision decision = WishPolicy(call, out);
                        if (call.playerId != kA || ++asked < offAt)
                            return decision;
                        if (how == 1)
                            out.rows = LootCore::kGround;
                        else if (how == 2)
                            out.radius[2] = 2.0f;
                        else if (how == 3)
                            out.sessionKey = 0xAF;
                        return how == 0 ? LootCore::kVanilla : decision;
                    };
                    play(1); // the accept is due in this pass
                    CHECK(g_world.accepts == (offAt == 2 ? 0 : 1), "change %d at question %d: %d accepts", how, offAt, g_world.accepts);
                    g_policy = &WishPolicy;
                }
            }
        }
        // Two events per game tick for all together.
        {
            static FakeEntity plants[12];
            std::vector<FakeEntity*> list;
            for (int i = 0; i < 12; ++i)
            {
                plants[i] = Entity(kPlantName, 330 + i, 1.0 + 0.2 * i);
                plants[i].inDol = plants[i].destroyOnLoot = true;
                list.push_back(&plants[i]);
            }
            mostPerTick = 0;
            played(list, [](Wish&, Wish&) {}, 200);
            CHECK(mostPerTick == 2 && g_world.accepts == 12 && g_world.loots == 12 && events[0] > 0 && events[1] > 0,
                "12 plants, both players: at most %zu events per tick (%d/%d), %d accepts, %d loots", mostPerTick, events[0], events[1],
                g_world.accepts, g_world.loots);
            CHECK(g_world.entities.empty() && g_world.bag.size() == 12 && Bag(430) == 5 && Bag(441) == 5, "each plant was harvested once");
        }
        g_ring.Clear();
        g_rights = RightsModel{};
    }

    // ---- our own player: the site in client_player_focus and its stub (CONTRACTS.md 8.1) ----

    void WriteFocusRecord(std::uint8_t* record, const std::int64_t* transform)
    {
        std::memset(record, 0xEE, LootIdentity::kRecordSize);
        std::memcpy(record + 8 * LootIdentity::kTransformSlot, &transform, 8);
    }

    void TestIdentityStub()
    {
        using namespace LootIdentity;
        // The place in the game as machine code: call compare; then the landing pad of the harness.
        auto* block = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x3000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
        CHECK(block != nullptr, "memory");
        if (block == nullptr)
            return;
        std::uint8_t* const harness = block + 0x1000;
        std::memcpy(harness, kHarness, sizeof(kHarness));
        const std::uint8_t compare[] = { 0x39, 0x4A, 0x04, 0x0F, 0x94, 0xC0, 0xC3 };
        std::memcpy(block + 0x200, compare, sizeof(compare));
        std::uint8_t* const call = block + 0x105; // the operand crosses 8 aligned bytes, as in the game
        call[0] = 0xE8;
        std::int32_t rel = static_cast<std::int32_t>(block + 0x200 - (call + 5));
        std::memcpy(call + 1, &rel, 4);
        WriteLanding(call + 5, 1, harness + kHarnessCommon);
        Site site;
        site.recordDisp = -0x29;
        std::memcpy(site.vanilla, call, sizeof(site.vanilla));
        site.call = reinterpret_cast<std::uint64_t>(call) - MinimapImage::CurrentProcessImage().runtimeBase;

        // The record is at rbp-29h, and rbp is the harness context.
        alignas(16) static std::uint8_t frame[0x40 + sizeof(HarnessCtx)];
        auto& c = *reinterpret_cast<HarnessCtx*>(frame + 0x40);
        static std::uint8_t local[0x20];
        const std::int64_t transform[7] = { 11ll << 32, -(22ll << 32), (33ll << 32) + 5, 1, 2, 3, 4 };
        const std::uint32_t myId = 0x1234;
        std::memcpy(local + 4, &myId, 4);
        const auto run = [&](std::uint32_t id, const std::int64_t* where) {
            PrepareCtx(c, reinterpret_cast<std::uint64_t>(call));
            c.inGpr[1] = 0xFFFFFFFF00000000ull | id; // ecx; the upper half is not cleared
            c.inGpr[2] = reinterpret_cast<std::uint64_t>(local);
            std::memcpy(reinterpret_cast<std::uint8_t*>(&c) - 0x29 + 8 * kTransformSlot, &where, 8);
            reinterpret_cast<HarnessFn>(harness)(&c);
            CHECK(c.exitCode == 1, "back behind the call");
            CHECK(c.outGpr[3] == c.inRbx && c.outGpr[7] == c.inRdi && c.outGpr[6] == c.inGpr[3] && c.outGpr[4] == c.frameRsp &&
                    c.outGpr[5] == reinterpret_cast<std::uint64_t>(&c),
                "rbx, rdi, rsi, rsp, rbp");
            for (int r = 12; r < 16; ++r)
                CHECK(c.outGpr[r] == c.inGpr[r - 4], "r%d", r);
            for (int x = 6; x < 16; ++x)
                CHECK(std::memcmp(c.outXmm[x], c.inXmm[x], 16) == 0, "xmm%d", x);
            return static_cast<int>(c.outGpr[0] & 0xFF);
        };
        ResetSample();
        Sample sample;
        for (std::uint32_t id : { myId, myId + 1, 0u })
            CHECK(run(id, transform) == (id == myId ? 1 : 0) && !ReadSample(sample), "the game's own answer for 0x%X", id);

        char message[200] = {};
        const InstallResult installed = Install(site, message, sizeof(message));
        CHECK(installed == kInstalled, "installed: %s", message);
        CHECK(call[0] == 0xE8 && std::memcmp(call + 1, site.vanilla + 1, 4) != 0 && call[5] == 0xC7, "only the operand changed");
        CHECK(run(myId + 1, transform) == 0 && run(0, transform) == 0 && !ReadSample(sample), "another player: the same answer, no sample");
        const std::uint32_t before = GetTickCount();
        CHECK(run(myId, transform) == 1 && ReadSample(sample) && sample.id == myId && std::memcmp(sample.pos, transform, 24) == 0 &&
                LootRuntime::TickAge(GetTickCount(), sample.tickMs) <= GetTickCount() - before,
            "our player: the same answer, id and position");
        const std::int64_t moved[3] = { 1, 2, 3 };
        CHECK(run(myId, moved) == 1 && ReadSample(sample) && sample.pos[0] == 1 && sample.pos[2] == 3, "the newest one counts");
        CHECK(run(myId + 1, transform) == 0 && ReadSample(sample) && sample.pos[0] == 1, "others don't change it");
        CHECK(run(myId, nullptr) == 1 && run(myId, reinterpret_cast<const std::int64_t*>(0x10)) == 1 && ReadSample(sample) && sample.pos[0] == 1,
            "no transform, or an unreadable one: the same answer, no new sample");
        const std::uint32_t zero = 0;
        std::memcpy(local + 4, &zero, 4);
        CHECK(run(0, transform) == 1 && ReadSample(sample) && sample.id == myId, "id 0 is nobody");
        CHECK(Install(site, message, sizeof(message)) == kInstallFailed, "a call that has other bytes now is refused");

        // One writer and many readers: never half a sample.
        {
            std::atomic<bool> stop{ false };
            std::atomic<int> torn{ 0 };
            std::uint8_t record[kRecordSize];
            std::memcpy(local + 4, &myId, 4);
            std::vector<std::thread> threads;
            for (int t = 0; t < 2; ++t)
                threads.emplace_back([&] {
                    Sample s;
                    while (!stop.load())
                        if (ReadSample(s) && s.pos[0] >= 1000 && (s.pos[1] != s.pos[0] || s.pos[2] != s.pos[0]))
                            ++torn;
                });
            for (std::int64_t i = 1000; i < 201000; ++i)
            {
                const std::int64_t at[3] = { i, i, i };
                WriteFocusRecord(record, at);
                LootFocusCompare(myId, local, record, nullptr);
            }
            stop.store(true);
            for (std::thread& t : threads)
                t.join();
            CHECK(torn.load() == 0 && ReadSample(sample) && sample.pos[1] == 200999, "%d torn samples", torn.load());
        }
        ResetSample();
        CHECK(!ReadSample(sample), "reset");
        VirtualFree(block, 0, MEM_RELEASE);
    }

    // The provider of the client: exactly one player, in one world.
    void TestClientPolicy()
    {
        using namespace LootIdentity;
        LootCore::MagnetCall call;
        call.playerId = 5;
        call.world = 3;
        const auto ask = [&](LootCore::PlayerPolicy& out) { out = LootCore::PlayerPolicy{}; return ClientPolicy(call, out); };
        LootCore::PlayerPolicy p;
        g_uiOpen.store(0);
        g_effective.store(0x5);
        g_corpseDelayMs.store(250);
        g_localIdentity.store(0);
        CHECK(ask(p) == LootCore::kVanilla, "nobody is ours");
        g_localIdentity.store(PackIdentity(3, 6));
        CHECK(ask(p) == LootCore::kVanilla, "another player");
        g_localIdentity.store(PackIdentity(2, 5));
        CHECK(ask(p) == LootCore::kVanilla, "another world");
        g_localIdentity.store(PackIdentity(3, 5));
        CHECK(ask(p) == LootCore::kCollect && p.sessionKey == PackIdentity(3, 5) && p.rows == 0x5 && p.radius[0] == g_groundRadius.load() &&
                p.radius[1] == g_dropsRadius.load() && p.radius[2] == g_corpseRadius.load() && p.radius[3] == g_chestRadius.load() &&
                p.extraCorpseDelayMs == 250 && p.filter == &g_emptyList,
            "ours, with the published wishes");
        g_uiOpen.store(1);
        CHECK(ask(p) == LootCore::kFilterOnly, "a window is open: only the list and whole stacks");
        g_uiOpen.store(0);
        g_effective.store(0);
        CHECK(ask(p) == LootCore::kFilterOnly && p.filter == &g_emptyList, "all rows off: only the list and whole stacks");
        LootIdentity::g_active.store(false);
        CHECK(ask(p) == LootCore::kVanilla, "the loader switched the mod off");
        LootIdentity::g_active.store(true);
        call.world = call.playerId = 0;
        g_localIdentity.store(0);
        CHECK(ask(p) == LootCore::kVanilla, "0 matches nobody");
    }

    // Every client build we have, and the server, which has no own player.
    void TestIdentitySite(const char* name, const std::vector<std::uint8_t>& vanilla, const MinimapImage::ImageView& base, std::uint64_t function)
    {
        using namespace LootIdentity;
        Site site;
        char message[200] = {};
        CHECK(ResolveSite(base, site, message, sizeof(message)), "%s: %s", name, message);
        CHECK(site.function == function && site.call == function + 0x65 && site.recordDisp == -0x29 && site.vanilla[0] == 0xE8,
            "%s: function 0x%llX, call 0x%llX, record %d", name, site.function, site.call, site.recordDisp);
        std::printf("%s: client_player_focus 0x%llX, compare call 0x%llX\n", name, site.function, site.call);
        std::uint64_t idHelper = 0, compare = 0;
        MinimapImage::DecodeRel32Call(base, site.call - 0x0A, idHelper);
        MinimapImage::DecodeRel32Call(base, site.call, compare);
        const std::uint64_t descriptor = LootPlan::FindNamedSystemDescriptorRva(base, "client_player_focus");
        std::uint64_t names38 = 0;
        CHECK(idHelper != 0 && compare != 0 && base.ReadRva(descriptor + 0x38, names38), "helpers and lists");
        const std::uint64_t names = names38 - base.runtimeBase;

        std::vector<std::uint8_t> image = vanilla;
        MinimapImage::ImageView view = base;
        view.bytes = image.data();
        const auto refused = [&](const char* what, std::uint64_t rva, std::initializer_list<std::uint8_t> bytes, const char* why) {
            Site bad;
            std::vector<std::uint8_t> old(image.begin() + rva, image.begin() + rva + bytes.size());
            std::copy(bytes.begin(), bytes.end(), image.begin() + rva);
            message[0] = 0;
            CHECK(!ResolveSite(view, bad, message, sizeof(message)) && bad.call == 0 && std::strstr(message, why) != nullptr, "%s, %s: '%s'", name, what, message);
            std::copy(old.begin(), old.end(), image.begin() + rva);
            CHECK(ResolveSite(view, bad, message, sizeof(message)) && bad.call == site.call, "%s: put back", name);
        };
        const std::uint64_t filter = site.call - 0x15;
        refused("LocalPlayerData in slot 8", filter + 3, { 0x17 }, "slot");
        refused("LocalPlayerData in slot 10", filter + 3, { 0x27 }, "slot");
        int buffers = 0; // for the first entity, and for each next one
        for (std::uint64_t at = function; at < function + 0x40; ++at)
            if (image[at] == 0x41 && image[at + 1] == 0xB8)
            {
                ++buffers;
                refused("record of 0x60 bytes", at + 2, { 0x60 }, "size");
                refused("record moved by one slot", at + 9, { 0xCF }, "slot");
            }
        CHECK(buffers == 2, "%s: both places were tried (%d)", name, buffers);
        refused("the context in another register", filter + 10, { 0xCF }, "exactly once");
        refused("no jump behind the test", filter + 0x1D, { 0x85 }, "exactly once");
        refused("another compare helper", compare + 2, { 0x08 }, "bodies");
        refused("another id helper", idHelper + 2, { 0x0C }, "bodies");
        refused("the second entry of the list is another one", names + 16, { image[names], image[names + 1], image[names + 2] }, "components");
        std::vector<std::uint8_t> pattern(image.begin() + filter, image.begin() + filter + 0x1F);
        std::vector<std::uint8_t> rest(image.begin() + function + 0xD0, image.begin() + function + 0xD0 + pattern.size());
        std::copy(pattern.begin(), pattern.end(), image.begin() + function + 0xD0);
        Site twice;
        CHECK(!ResolveSite(view, twice, message, sizeof(message)) && std::strstr(message, "exactly once") != nullptr, "%s: the filter twice: '%s'", name, message);
        std::copy(rest.begin(), rest.end(), image.begin() + function + 0xD0);
    }

    // Layout contracts (compile time).
    static_assert(sizeof(LootInteract::HandledRecord::Body) == 24 && sizeof(LootInteract::HandledRecord::Chest) == 32, "compact records");
    static_assert(sizeof(LootPatch::StubData) == 0x50 && offsetof(LootPatch::StubData, extActive) == LootPatch::kDataExt &&
            offsetof(LootPatch::StubData, extThread) == LootPatch::kDataThread && offsetof(LootPatch::StubData, scratchId) == LootPatch::kDataScratchId &&
            offsetof(LootPatch::StubData, scratchRange) == LootPatch::kDataScratchRange &&
            offsetof(LootPatch::StubData, stage) == LootPatch::kDataStage && LootPatch::kDataStage == 0x14 &&
            offsetof(LootPatch::StubData, rayPlayer) == LootPatch::kDataRayPlayer && offsetof(LootPatch::StubData, rayItem) == LootPatch::kDataRayItem &&
            offsetof(LootPatch::StubData, watched) == LootPatch::kDataWatched && offsetof(LootPatch::StubData, partial) == LootPatch::kDataPartial &&
            offsetof(LootPatch::StubData, wholeOnly) == LootPatch::kDataWholeOnly && LootPatch::kDataWholeOnly % 4 == 0,
        "stub data layout");
}

int main(int argc, char** argv)
{
    std::string exePath, oldPath, serverPath, dumps;
    std::vector<std::string> prevPaths; // the supported builds after kBuilds[0], in that order
    std::vector<std::string> clientPaths; // kFocusBuilds, in that order
    std::vector<std::string> entryPaths;  // any supported exe, client or server; also with --no-exe
    const char* dumpStubs = nullptr;
    bool noExe = false;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--no-exe") == 0)
            noExe = true;
        else if (std::strcmp(argv[i], "--entries") == 0 && i + 1 < argc)
            entryPaths.push_back(argv[++i]);
        else if (std::strcmp(argv[i], "--dump-stubs") == 0 && i + 1 < argc)
            dumpStubs = argv[++i];
        else if (std::strcmp(argv[i], "--prev") == 0 && i + 1 < argc)
            prevPaths.push_back(argv[++i]);
        else if (std::strcmp(argv[i], "--old") == 0 && i + 1 < argc)
            oldPath = argv[++i];
        else if (std::strcmp(argv[i], "--client") == 0 && i + 1 < argc)
            clientPaths.push_back(argv[++i]);
        else if (std::strcmp(argv[i], "--server") == 0 && i + 1 < argc)
            serverPath = argv[++i];
        else if (std::strcmp(argv[i], "--alc") == 0 && i + 1 < argc)
            dumps = argv[++i];
        else
            exePath = argv[i];
    }
    // Without exe copies only with --no-exe: a run that forgets them fails instead of skipping.
    const bool withExes = !noExe;
    CHECK(!noExe || (exePath.empty() && prevPaths.empty() && oldPath.empty()), "--no-exe and an exe path");
    constexpr std::size_t kBuildCount = sizeof(kBuilds) / sizeof(kBuilds[0]);
    CHECK(prevPaths.size() < kBuildCount, "%zu --prev, but only %zu previous builds are supported", prevPaths.size(), kBuildCount - 1);
    if (withExes && exePath.empty() && prevPaths.empty() && oldPath.empty())
        std::printf("no exe copies given: a release run needs all seven; only --no-exe runs without them\n");

    LootRuntime::g_policy = &LootIdentity::ClientPolicy;
    LootIdentity::g_active.store(true);
    LootIdentity::g_filter.store([] { return g_itemList; });

    TestTables();
    TestAdmission();
    TestChestComponents();
    TestStateMachine();
    TestHandledRecord();
    TestLoose();
    TestLooseOutcomes();
    TestQuickRetries();
    TestLooseLines();
    TestLocalPlayer();
    TestModeMachine();
    TestWorldTracker();
    TestResultTable();
    TestSettings();
    TestSettingsPage();
    TestSettingsVersions();
    TestToggles();
    TestInteractPass();
    TestHeldKeyCrops();
    TestBodies();
    TestPassRules();
    TestCorpseTraces();
    TestNoSecondLoot();
    TestSourceFilter();
    TestPlacedCorpses();
    TestChests();
    TestMovedChests();
    TestPlants();
    TestReplays();
    TestPassFault();

    std::vector<std::uint8_t> image, oldImage;
    MinimapImage::ImageView view, oldView;
    LootPlan::Plan plan;
    if (withExes)
    {
        // Every supported build gets the same tests; the first one's plan drives the stub tests.
        std::string paths[kBuildCount];
        paths[0] = exePath;
        for (std::size_t i = 0; i < prevPaths.size() && i + 1 < kBuildCount; ++i)
            paths[i + 1] = prevPaths[i];
        bool haveNew = false;
        for (std::size_t i = 0; i < kBuildCount; ++i)
        {
            std::vector<std::uint8_t> copy;
            MinimapImage::ImageView copyView;
            const Build& b = kBuilds[i];
            const std::string what = std::string("exe ") + b.name;
            if (!LoadExe(what.c_str(), paths[i], b.sha256, copy, copyView))
                continue;
            TestPlan(b, copyView);
            TestIdentitySite(what.c_str(), copy, copyView, b.shift != 0 ? 0x2B8010 : 0x2B7EE0);
            TestConflict(b, copy, copyView);
            TestLayoutDrift(b, copy, copyView);
            TestHelperEntries(what.c_str(), copy, copyView);
            if (i != 0)
            {
                // The same stubs, byte for byte, from this build's plan.
                LootPlan::Plan other;
                LootPlan::ResolvePlan(copyView, other);
                TestStubsGolden(other, nullptr);
                continue;
            }
            haveNew = true;
            image.swap(copy);
            view = copyView;
            view.bytes = image.data();
            LootPlan::ResolvePlan(view, plan);
        }
        const bool haveOld = LoadExe("old exe", oldPath, kOldExe, oldImage, oldView);
        if (haveOld)
            TestIdentitySite("old exe", oldImage, oldView, 0x2B5120);
        {
            std::vector<std::uint8_t> copy;
            MinimapImage::ImageView copyView;
            clientPaths.resize(sizeof(kFocusBuilds) / sizeof(kFocusBuilds[0]));
            for (std::size_t i = 0; i < clientPaths.size(); ++i)
            {
                const std::string what = std::string("exe ") + kFocusBuilds[i].name;
                if (LoadExe(what.c_str(), clientPaths[i], kFocusBuilds[i].sha256, copy, copyView))
                {
                    TestIdentitySite(what.c_str(), copy, copyView, kFocusBuilds[i].function);
                    TestHelperEntries(what.c_str(), copy, copyView);
                }
            }
            LootIdentity::Site site;
            char message[200] = {};
            if (LoadExe("server exe 27410843", serverPath, kServerExe, copy, copyView))
            {
                TestHelperEntries("server exe 27410843", copy, copyView);
                CHECK(!LootIdentity::ResolveSite(copyView, site, message, sizeof(message)) && site.call == 0 &&
                        std::strcmp(message, "system client_player_focus not found") == 0,
                    "the server has no own player: '%s'", message);
            }
        }
        if (haveNew && haveOld)
        {
            if (dumps.empty())
                dumps = oldPath.substr(0, oldPath.find_last_of("\\/") + 1) + "..\\alc\\rpm\\live";
            TestOldExe(oldImage, oldView, kBuilds[0], view, dumps);
        }
    }
    for (const std::string& path : entryPaths)
    {
        std::vector<std::uint8_t> file, copy;
        MinimapImage::ImageView copyView;
        const bool ok = ReadFile(path, file) && MapImage(file, copy, copyView);
        CHECK(ok, "--entries '%s' is not a readable exe", path.c_str());
        if (ok)
            TestHelperEntries(path.substr(path.find_last_of("\\/") + 1).c_str(), copy, copyView);
    }
    if (!plan.Has(LootPlan::kFeatureLoose))
        plan = SyntheticPlan();
    TestStubsGolden(plan, dumpStubs);
    TestStubsExecute(plan);
    TestHookC(plan);
    TestWrapper();
    TestCollectGate();
    TestDropCapOrder();
    TestLooseTries(plan);
    TestLooseFilter(plan);
    TestStacks(plan);
    TestShelfRays(plan);
    TestInput(plan);
    TestTwoPlayersLoose(plan);
    TestTakeWait(plan);
    TestTwoPlayersPass();
    TestTwoPlayersCrops();
    TestClientPolicy();
    TestIdentityStub();
    TestThreadFreeze();

    if (!withExes)
        std::printf("exe: SKIPPED the plan, old exe, conflict and drift tests (--no-exe): NOT ENOUGH FOR A RELEASE\n");
    std::printf("%s: %d checks, %d failures\n", g_failures == 0 ? "PASS" : "FAIL", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

/* Source of kHarness (ml64 /c harness.asm; bytes of .text$mn, REL32 at 0x28E fixed up at load):

; Test harness for the loot stubs (tests/loot_core_test.cpp). Position independent.
; rcx = HarnessCtx*. Layout (bytes): see loot_core_test.cpp.
_TEXT SEGMENT
PUBLIC harness_entry
PUBLIC harness_common
PUBLIC fake_c
PUBLIC fake_data
harness_entry PROC
  push rbx
  push rbp
  push rsi
  push rdi
  push r12
  push r13
  push r14
  push r15
  mov rbp, rcx
  movups xmmword ptr [rbp+2B0h], xmm6
  movups xmmword ptr [rbp+2C0h], xmm7
  movups xmmword ptr [rbp+2D0h], xmm8
  movups xmmword ptr [rbp+2E0h], xmm9
  movups xmmword ptr [rbp+2F0h], xmm10
  movups xmmword ptr [rbp+300h], xmm11
  movups xmmword ptr [rbp+310h], xmm12
  movups xmmword ptr [rbp+320h], xmm13
  movups xmmword ptr [rbp+330h], xmm14
  movups xmmword ptr [rbp+340h], xmm15
  mov qword ptr [rbp+8h], rsp
  sub rsp, 200h
  and rsp, -16
  mov rax, qword ptr [rbp+20h]
  mov qword ptr [rsp+50h], rax
  mov qword ptr [rbp+3B0h], rsp
  movups xmm0, xmmword ptr [rbp+30h]
  movups xmm1, xmmword ptr [rbp+40h]
  movups xmm2, xmmword ptr [rbp+50h]
  movups xmm3, xmmword ptr [rbp+60h]
  movups xmm4, xmmword ptr [rbp+70h]
  movups xmm5, xmmword ptr [rbp+80h]
  movups xmm6, xmmword ptr [rbp+90h]
  movups xmm7, xmmword ptr [rbp+0A0h]
  movups xmm8, xmmword ptr [rbp+0B0h]
  movups xmm9, xmmword ptr [rbp+0C0h]
  movups xmm10, xmmword ptr [rbp+0D0h]
  movups xmm11, xmmword ptr [rbp+0E0h]
  movups xmm12, xmmword ptr [rbp+0F0h]
  movups xmm13, xmmword ptr [rbp+100h]
  movups xmm14, xmmword ptr [rbp+110h]
  movups xmm15, xmmword ptr [rbp+120h]
  mov rbx, qword ptr [rbp+10h]
  mov rdi, qword ptr [rbp+18h]
  mov rax, qword ptr [rbp+350h]
  mov rcx, qword ptr [rbp+358h]
  mov rdx, qword ptr [rbp+360h]
  mov rsi, qword ptr [rbp+368h]
  mov r8, qword ptr [rbp+370h]
  mov r9, qword ptr [rbp+378h]
  mov r10, qword ptr [rbp+380h]
  mov r11, qword ptr [rbp+388h]
  mov r12, qword ptr [rbp+390h]
  mov r13, qword ptr [rbp+398h]
  mov r14, qword ptr [rbp+3A0h]
  mov r15, qword ptr [rbp+3A8h]
  jmp qword ptr [rbp+0h]
harness_entry ENDP

harness_common PROC
  mov qword ptr [rbp+130h], rax
  mov qword ptr [rbp+138h], rcx
  mov qword ptr [rbp+140h], rdx
  mov qword ptr [rbp+148h], rbx
  mov qword ptr [rbp+150h], rsp
  mov qword ptr [rbp+158h], rbp
  mov qword ptr [rbp+160h], rsi
  mov qword ptr [rbp+168h], rdi
  mov qword ptr [rbp+170h], r8
  mov qword ptr [rbp+178h], r9
  mov qword ptr [rbp+180h], r10
  mov qword ptr [rbp+188h], r11
  mov qword ptr [rbp+190h], r12
  mov qword ptr [rbp+198h], r13
  mov qword ptr [rbp+1A0h], r14
  mov qword ptr [rbp+1A8h], r15
  movups xmmword ptr [rbp+1B0h], xmm0
  movups xmmword ptr [rbp+1C0h], xmm1
  movups xmmword ptr [rbp+1D0h], xmm2
  movups xmmword ptr [rbp+1E0h], xmm3
  movups xmmword ptr [rbp+1F0h], xmm4
  movups xmmword ptr [rbp+200h], xmm5
  movups xmmword ptr [rbp+210h], xmm6
  movups xmmword ptr [rbp+220h], xmm7
  movups xmmword ptr [rbp+230h], xmm8
  movups xmmword ptr [rbp+240h], xmm9
  movups xmmword ptr [rbp+250h], xmm10
  movups xmmword ptr [rbp+260h], xmm11
  movups xmmword ptr [rbp+270h], xmm12
  movups xmmword ptr [rbp+280h], xmm13
  movups xmmword ptr [rbp+290h], xmm14
  movups xmmword ptr [rbp+2A0h], xmm15
  mov rsp, qword ptr [rbp+8h]
  movups xmm6, xmmword ptr [rbp+2B0h]
  movups xmm7, xmmword ptr [rbp+2C0h]
  movups xmm8, xmmword ptr [rbp+2D0h]
  movups xmm9, xmmword ptr [rbp+2E0h]
  movups xmm10, xmmword ptr [rbp+2F0h]
  movups xmm11, xmmword ptr [rbp+300h]
  movups xmm12, xmmword ptr [rbp+310h]
  movups xmm13, xmmword ptr [rbp+320h]
  movups xmm14, xmmword ptr [rbp+330h]
  movups xmm15, xmmword ptr [rbp+340h]
  pop r15
  pop r14
  pop r13
  pop r12
  pop rdi
  pop rsi
  pop rbp
  pop rbx
  ret
harness_common ENDP

; Fake C target: records rcx, rdx, r8, rsp mod 16 and a call count; returns xmm0 = float at +24h
; and eax = int at +28h; clobbers every other volatile register.
fake_c PROC
  mov rax, qword ptr [fake_data]
  mov qword ptr [rax], rcx
  mov qword ptr [rax+8h], rdx
  mov qword ptr [rax+10h], r8
  mov r9, rsp
  and r9, 0Fh
  mov qword ptr [rax+18h], r9
  inc dword ptr [rax+20h]
  movss xmm0, dword ptr [rax+24h]
  mov rcx, 0BAD0BAD0BAD0BAD1h
  mov rdx, 0BAD0BAD0BAD0BAD2h
  mov r8, 0BAD0BAD0BAD0BAD3h
  mov r9, 0BAD0BAD0BAD0BAD4h
  mov r10, 0BAD0BAD0BAD0BAD5h
  mov r11, 0BAD0BAD0BAD0BAD6h
  pcmpeqd xmm1, xmm1
  pcmpeqd xmm2, xmm2
  pcmpeqd xmm3, xmm3
  pcmpeqd xmm4, xmm4
  pcmpeqd xmm5, xmm5
  mov eax, dword ptr [rax+28h]
  ret
fake_c ENDP
ALIGN 8
fake_data QWORD 0
_TEXT ENDS
END
*/
