#include "loot/loot_plan.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

// docs/loot-menu.md 2.0, 2.0.1, 2.1.1-2.1.5, 2.2.2. See loot_plan.h for the rules.

namespace LootPlan
{
    namespace
    {
        using MinimapImage::ImageView;

        // ---- anchor patterns (offsets relative to the match, build 27054636 RVAs in comments) ----

        // Magnet entry 0x2F4960 (AutolootCoop pattern 9908). Must be unique in .text.
        constexpr const char* kPatEntry =
            "88 54 24 10 48 89 4C 24 08 55 53 57 48 8D AC 24 ?? ?? ?? ?? 48 81 EC ?? ?? ?? ?? 48 8B 39 48 8B D9 "
            "48 8B CF 48 89 7C 24 30 E8 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 48 89 B4 24 ?? ?? ?? ?? 48 8D 54 24 48 "
            "48 8B CF 44 0F 29 ?? 24 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 43 ?? 48 8D 95 ?? ?? ?? ?? F3 0F 10 2D";
        constexpr std::uint32_t kEntryIsRemoteCall = 0x29;  // E8 -> 0x9D7B30
        constexpr std::uint32_t kEntryPlayerIdCall = 0x4F;  // E8 -> 0x9C6120
        constexpr std::uint32_t kEntryBoxTail = 0x54;       // kPatBoxTail (0x2F49B4)
        constexpr std::uint32_t kEntryBoxMovss = 0x5F;      // F3 0F 10 2D disp32 (0x2F49BF)
        constexpr std::uint32_t kEntryLeaRbpDisp = 0x10;    // lea rbp,[rsp-5A0h] (after three pushes)
        constexpr std::uint8_t kEntryStolen[12] = { 0x88, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x57 };

        // At entry+0x54 (0x2F49B4): player position pointer, box movss, position scale (xmm10).
        constexpr const char* kPatBoxTail =
            "48 8B 43 ?? 48 8D 95 ?? ?? ?? ?? F3 0F 10 2D ?? ?? ?? ?? 0F 57 C9 F3 44 0F 10 15 ?? ?? ?? ??";
        constexpr std::uint32_t kBoxTailPosDisp8 = 0x03;
        constexpr std::uint32_t kBoxTailScaleDisp = 0x1B;   // rip base = +0x1F

        // 0x2F4B4B: loads the record from its home slot again (before that, rbx was
        // BasicPlayerInfos), then builds the result list, hands the inventory code its accessors
        // and calls the box query.
        constexpr const char* kPatList =
            "48 8B 9D ?? ?? ?? ?? 4C 8D 4D F0 40 88 74 24 28 48 8D 95 ?? ?? ?? ?? 48 8B CF 48 89 B5 ?? ?? ?? ?? "
            "48 89 B5 ?? ?? ?? ?? 48 8B 83 ?? ?? ?? ?? 4C 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? "
            "48 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? 48 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? "
            "48 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? 48 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? "
            "48 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? 48 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? "
            "48 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? 48 8B 83 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? "
            "8B 44 24 48 89 85 ?? ?? ?? ?? 48 8D 85 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? "
            "48 89 85 ?? ?? ?? ?? 8B 05 ?? ?? ?? ?? 89 44 24 20 48 C7 85 ?? ?? ?? ?? 20 00 00 00 E8";
        constexpr std::uint32_t kListRecordDisp = 0x03;     // mov rbx,[rbp+5C0h]
        constexpr std::uint32_t kListRdxDisp = 0x13;        // lea rdx,[rbp+L]
        constexpr std::uint32_t kListZeroDisp = 0x1D;       // mov [rbp+L+20h],rsi
        constexpr std::uint32_t kListCountDisp = 0x24;      // mov [rbp+L+8],rsi
        constexpr std::uint32_t kListGridDisp = 0x32;       // mov r8,[rbx+408h]
        constexpr std::uint32_t kInventorySetupDisp = 0x4E; // record+520h
        constexpr std::uint32_t kInventorySetupSlot = 0x55;
        constexpr std::uint32_t kInventoryDisp = 0x5C;      // record+510h
        constexpr std::uint32_t kInventorySlot = 0x63;      // 8 above the slot before
        constexpr std::uint32_t kListInlineDisp = 0xBA;     // lea rax,[rbp+L+28h]
        constexpr std::uint32_t kListDataDisp = 0xC1;       // mov [rbp+L],rax
        constexpr std::uint32_t kListAllocLea = 0xC5;       // lea rax,[rip+fn] (7 bytes)
        constexpr std::uint32_t kListAllocDisp = 0xCF;      // mov [rbp+L+18h],rax
        constexpr std::uint32_t kListHashMov = 0xD3;        // mov eax,[rip+hash] (6 bytes)
        constexpr std::uint32_t kListCapDisp = 0xE0;        // mov qword [rbp+L+10h],20h
        constexpr std::uint32_t kListCapImm = 0xE4;
        constexpr std::uint32_t kListQueryCall = 0xE8;      // E8 -> 0x9E5000

        // 0x2F4C97 (AutolootCoop pattern 9a10): xorps xmm11; xmm12/13/14 constant loads. Only unique
        // in the magnet.
        constexpr const char* kPatConst =
            "45 0F 57 DB 44 0F 29 A4 24 ?? ?? ?? ?? F3 44 0F 10 25 ?? ?? ?? ?? 44 0F 29 AC 24 ?? ?? ?? ?? "
            "F3 44 0F 10 2D ?? ?? ?? ?? 44 0F 29 B4 24 ?? ?? ?? ?? F3 44 0F 10 35 ?? ?? ?? ?? 44 0F 29 BC 24";
        constexpr std::uint32_t kConstXmm12Disp = 0x12;  // rip base +0x16
        constexpr std::uint32_t kConstXmm13Disp = 0x24;  // rip base +0x28
        constexpr std::uint32_t kConstXmm14Disp = 0x36;  // rip base +0x3A

        // 0x2F4D10: candidate loop head: entity lookup, AreaLootOverride getComponent.
        constexpr const char* kPatLoop =
            "48 8B BD ?? ?? ?? ?? 48 03 C0 48 8B 4C 24 30 8B 3C C7 8B D7 E8 ?? ?? ?? ?? 48 89 44 24 50 "
            "48 85 C0 0F 84 ?? ?? ?? ?? 4C 8B 83 ?? ?? ?? ?? 48 8D 8D ?? ?? ?? ?? 48 8B D0 E8 ?? ?? ?? ?? 48 8B 00";
        constexpr std::uint32_t kLoopListDisp = 0x03;    // mov rdi,[rbp+L]
        constexpr std::uint32_t kLoopLookupCall = 0x14;  // E8 -> 0x9B8D10
        constexpr std::uint32_t kLoopSkipJe = 0x21;      // 0F 84 rel32 -> skip
        constexpr std::uint32_t kLoopAloDisp = 0x2A;     // mov r8,[rbx+478h]
        constexpr std::uint32_t kLoopGetCall = 0x38;     // E8 -> 0x9C5C80

        // 0x2F4DC5: CurrentTransform getComponent, MovementColliderConfig static read.
        constexpr const char* kPatTransform =
            "4C 8B 83 ?? ?? ?? ?? 48 8D 8D ?? ?? ?? ?? 48 8B 54 24 50 E8 ?? ?? ?? ?? 48 8B 00 48 89 44 24 38 "
            "48 85 C0 0F 84 ?? ?? ?? ?? 48 8B 93 ?? ?? ?? ?? 48 8B 4C 24 50 E8";
        constexpr std::uint32_t kTransformDisp = 0x03;   // 0x480
        constexpr std::uint32_t kTransformGetCall = 0x13;
        constexpr std::uint32_t kTransformMccDisp = 0x2C; // 0x460
        constexpr std::uint32_t kTransformStaticCall = 0x35; // E8 -> 0x9C63E0

        // 0x2F4F1B: hook A (AutolootCoop 9ad0; xmm11 = 0) plus the AreaLoot hasComponent that follows.
        constexpr const char* kPatHookA =
            "F3 0F 5C C6 41 0F 28 FB F3 0F 5F F8 41 0F 2F FD 0F 87 ?? ?? ?? ?? 48 8B 93 ?? ?? ?? ?? "
            "48 8B 4C 24 50 E8";
        constexpr std::uint8_t kHookAVanilla[18] = { 0xF3, 0x0F, 0x5C, 0xC6, 0x41, 0x0F, 0x28, 0xFB, 0xF3, 0x0F,
            0x5F, 0xF8, 0x41, 0x0F, 0x2F, 0xFD, 0x0F, 0x87 };
        constexpr std::uint32_t kHookALength = 22;
        constexpr std::uint32_t kHookAAreaLootDisp = 0x19; // mov rdx,[rbx+470h]
        constexpr std::uint32_t kHookAHasCall = 0x22;       // E8 -> 0x9CE180

        // 0x2F513B, between hooks A and B: resolve(out, world, entity, DynamicRuntimePickupItem,
        // RuntimePickupItem); the item is skipped if out[0] != 0. The EditWorld and base checks follow.
        constexpr const char* kPatPickup =
            "48 8B 83 ?? ?? ?? ?? 48 8D 8D ?? ?? ?? ?? 4C 8B 8B ?? ?? ?? ?? 4C 8B 44 24 50 48 8B 54 24 30 "
            "48 89 44 24 20 E8 ?? ?? ?? ?? 80 BD ?? ?? ?? ?? 00 0F 85 ?? ?? ?? ??";
        constexpr std::uint32_t kPickupStaticDisp = 0x03;   // 0x468
        constexpr std::uint32_t kPickupOutDisp = 0x0A;      // out = rbp+110h
        constexpr std::uint32_t kPickupDynamicDisp = 0x11;  // 0x4D0
        constexpr std::uint32_t kPickupCall = 0x24;         // E8 -> 0x3BB9B0
        constexpr std::uint32_t kPickupTestDisp = 0x2B;     // the same slot as out
        constexpr std::uint32_t kPickupSkipJne = 0x30;      // 0F 85 rel32 -> skip

        // 0x3BB9B0, the whole resolver. No live component: status 1Fh. Live item id 0: the static data.
        constexpr const char* kPatResolver =
            "48 89 5C 24 08 57 48 83 EC 30 49 8B F8 48 8B D9 48 8B D7 48 8D 4C 24 20 4D 8B C1 E8 ?? ?? ?? ?? "
            "48 8B 00 48 85 C0 74 50 83 38 00 74 1F 48 8B 00 48 89 43 08 48 8B C3 C7 43 04 00 00 00 00 C6 03 00 "
            "48 8B 5C 24 40 48 83 C4 30 5F C3 48 8B 54 24 60 48 8B CF E8 ?? ?? ?? ?? 48 8B 08 48 8B C3 "
            "48 89 4B 08 C7 43 04 00 00 00 00 C6 03 00 48 8B 5C 24 40 48 83 C4 30 5F C3 "
            "48 89 43 08 89 43 04 48 8B C3 C6 03 1F 48 8B 5C 24 40 48 83 C4 30 5F C3";
        constexpr std::uint32_t kResolverGetCall = 0x1B;    // E8 -> 0x9C5C80 (4th argument)
        constexpr std::uint32_t kResolverStaticCall = 0x54; // E8 -> 0x9C63E0 (5th argument)

        // 0x9CE180, the whole hasComponent: the entity's component bit, the same test for static and
        // dynamic components. Leaf function, unique in .text.
        constexpr const char* kPatHas = "48 8B 41 18 0F B7 0A 8B D1 48 C1 EA 06 48 8B 04 D0 48 D3 E8 24 01 C3";

        // 0x2F52AE (AutolootCoop 9b08): pull range select, hook B compare, gate, then canTake.
        constexpr const char* kPatHookB =
            "41 0F 28 C6 EB 04 41 0F 28 C5 0F 2F F8 0F 87 ?? ?? ?? ?? 80 BD ?? ?? ?? ?? 00 0F 84 ?? ?? ?? ?? "
            "48 8D 8D ?? ?? ?? ?? E8";
        constexpr std::uint32_t kHookBSite = 0x0A;          // 0x2F52B8
        constexpr std::uint8_t kHookBVanilla[5] = { 0x0F, 0x2F, 0xF8, 0x0F, 0x87 };
        constexpr std::uint32_t kHookBLength = 9;
        constexpr std::uint32_t kHookBGateLength = 13;      // cmp byte [rbp+disp32],0 (7) + je rel32 (6)
        constexpr std::uint32_t kHookBGateJe = 0x1A;        // 0F 84 rel32 -> skip

        // 0x2F5287, right before kPatHookB: the pull range depends on the auto-collect bit
        // (component +5B8h, 1000h) and on input 8 of the PlayerInput accessor.
        constexpr const char* kPatRange =
            "48 8B 83 ?? ?? ?? ?? B9 00 10 00 00 66 85 88 ?? ?? ?? ?? 74 18 48 8B 8B ?? ?? ?? ?? B2 08 "
            "E8 ?? ?? ?? ?? 84 C0 75 06";
        constexpr std::uint32_t kRangeSize = 0x27;
        constexpr std::uint32_t kRangeSettingsDisp = 0x03;   // record+80h
        constexpr std::uint32_t kRangeFlagDisp = 0x0F;       // +5B8h
        constexpr std::uint32_t kRangeKeyDisp = 0x18;        // record+2F8h
        constexpr std::uint32_t kRangeInputCall = 0x1E;      // E8 -> 0x47F890 "input 8 held"

        // 0x2F57B3, right before kPatCleanup: the magnet toggles PlayerState+34h bit 80h ("loose
        // item in reach").
        constexpr const char* kPatReachBit = "48 8B 83 ?? ?? ?? ?? 81 70 34 80 00 00 00";
        constexpr std::uint32_t kReachBitSize = 0x0E;
        constexpr std::uint32_t kReachStateDisp = 0x03;      // record+298h

        // 0x2E1454: helper(record+80h, record+298h, PlayerInput accessor), its result to edx, the
        // record to rcx, then the call of the magnet.
        constexpr const char* kPatGateCaller =
            "48 8B 95 ?? ?? ?? ?? 4D 8B C5 48 8B 4D ?? E8 ?? ?? ?? ?? 0F B6 D0 48 8D 4D ?? E8";
        constexpr std::uint32_t kGateMagnetCall = 0x1A;
        constexpr std::uint32_t kGateStateDisp = 0x03;       // rbp offset of record+298h
        constexpr std::uint32_t kGateSettingsDisp8 = 0x0D;   // rbp offset of record+80h
        constexpr std::uint32_t kGateHelperCall = 0x0E;      // E8 -> 0x2C2540
        constexpr std::uint32_t kGateRecordDisp8 = 0x19;     // rbp offset of the record

        // 0x2C2540, the whole helper: "in reach" bit AND (auto-collect bit OR input 8 held).
        constexpr const char* kPatGateHelper =
            "F6 42 34 80 75 03 32 C0 C3 B8 00 10 00 00 66 85 81 ?? ?? ?? ?? 74 03 B0 01 C3 B2 08 49 8B C8 E9";
        constexpr std::uint32_t kGateHelperFlagDisp = 0x11;  // +5B8h
        constexpr std::uint32_t kGateHelperInputJmp = 0x1F;  // E9 -> 0x47F890

        // 0x2F52CE, right after the gate: canTake call, its skip branch; hook N follows at +0x14
        // (0x2F52E2).
        constexpr const char* kPatNear = "48 8D 8D ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 0F 84 ?? ?? ?? ??";
        constexpr std::uint32_t kNearCanTakeCall = 0x07;
        constexpr std::uint32_t kNearSkipJe = 0x0E;
        constexpr std::uint32_t kNearSite = 0x14;
        constexpr std::uint8_t kHookNVanilla[6] = { 0x44, 0x0F, 0x2F, 0xE7, 0x0F, 0x86 };
        constexpr std::uint32_t kHookNLength = 10;
        constexpr std::uint8_t kNearTakeVanilla[3] = { 0x48, 0x8B, 0x83 }; // mov rax,[rbx+568h] (+disp32)

        // 0x2F52F3: LootInteractionEvent allocation (queue handle, storage, event alloc).
        constexpr const char* kPatLootEvent =
            "48 8B C8 48 89 44 24 70 E8 ?? ?? ?? ?? 48 8B 4C 24 70 0F B7 D8 E8 ?? ?? ?? ?? 44 0F B7 CB "
            "BA 6D B5 0A 73 41 B8 80 00 00 00 48 8B C8 E8";
        constexpr std::uint32_t kLootHandleCall = 0x08;
        constexpr std::uint32_t kLootStorageCall = 0x15;
        constexpr std::uint32_t kLootAllocCall = 0x2C;

        // 0x2F535F: event fields (+8, +0xC, +0x14 = 1, +0x78 = 1) and the knowledge-trigger list.
        constexpr const char* kPatKnowledge =
            "89 4B 08 48 8D 8D ?? ?? ?? ?? 89 7B 0C C6 43 14 01 C6 43 78 01 48 8B 9D ?? ?? ?? ?? "
            "48 89 85 ?? ?? ?? ?? 4C 8B 83 ?? ?? ?? ?? E8";
        constexpr std::uint32_t kKnowledgeDisp = 0x26;  // 0x4B0
        constexpr std::uint32_t kKnowledgeCall = 0x2A;  // E8 -> 0x21B8B0

        // 0x2F57C1: list release after the loop, then the epilogue.
        constexpr const char* kPatCleanup =
            "45 33 C0 48 8D 8D ?? ?? ?? ?? 33 D2 E8 ?? ?? ?? ?? 48 81 C4 ?? ?? ?? ?? 5F 5B 5D C3";
        constexpr std::uint32_t kCleanupListDisp = 0x06;
        constexpr std::uint32_t kCleanupCall = 0x0C;

        // 0x2BE710 (AutolootCoop 9d28): HUD "Hold E" bit test; the je byte is at +0x0B.
        constexpr const char* kPatPrompt = "48 8B 85 ?? ?? ?? ?? F6 40 34 80 ?? ?? 48 8B 8D ?? ?? ?? ?? B2 12 E8";
        constexpr std::uint32_t kPromptSite = 0x0B;

        // The heights of the sight ray over the player (addss xmm1) and the item (addss xmm4, 0x30 on).
        constexpr const char* kPatRay = "F3 0F 58 0D ?? ?? ?? ?? F3 48 0F 2A 5D ?? 0F 57 F6 F3 41 0F 59 EA";
        constexpr std::uint32_t kRayItem = 0x30;
        constexpr float kRayOffset = 0.25f;

        // canTake: movzx eax,[rbx+10Eh]; cmp [rsp+58h],eax; jae (some of it doesn't fit).
        constexpr const char* kPatPartial = "0F B7 83 0E 01 00 00 39 44 24 58 73";
        constexpr std::uint8_t kPartialLength = 7;

        // 0x2C32C0 (AutolootCoop a130): AcceptOfferedInteractionEvent allocator.
        constexpr const char* kPatAccept =
            "48 89 5C 24 08 57 48 83 EC 20 48 8B F9 E8 ?? ?? ?? ?? 48 8B CF 0F B7 D8 E8 ?? ?? ?? ?? 44 0F B7 CB "
            "BA B2 04 E4 82 41 B8 18 00 00 00 48 8B C8 48 8B 5C 24 30 48 83 C4 20 5F E9";
        constexpr std::uint32_t kAcceptHandleCall = 0x0D;
        constexpr std::uint32_t kAcceptStorageCall = 0x18;
        constexpr std::uint32_t kAcceptAllocJmp = 0x39; // E9 -> 0x967BB0

        // 0x2CEBFC / 0x2CEC36 (AutolootCoop a218): event header time and player id.
        constexpr const char* kPatTime =
            "48 8D 55 67 49 8B CC E8 ?? ?? ?? ?? 48 8D 55 67 48 8B 08 48 89 0B 49 8B CC E8";
        constexpr std::uint32_t kTimeCall = 0x07;
        constexpr std::uint32_t kTimePlayerCall = 0x19;
        // 0x2CEC22: mov rcx,[r14+550h]; call 0x2C32C0 (record offset of the accept queue).
        constexpr const char* kPatAcceptUse = "49 8B 8E ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B D8 48 85 C0 74 ?? 48 8D 55 67";

        // 0x9D7B30: mov rax,[rcx]; cmp byte [rax+A1h],1; sete al; ret (role of the job's world).
        constexpr const char* kPatRole = "48 8B 01 80 B8 ?? ?? ?? ?? 01 0F 94 C0 C3";
        constexpr std::uint32_t kRoleDisp = 0x05;
        // 0x9CB500: mov rax,[rcx]; mov r8d,[rax+6Ch]; mov rax,[rax+50h]; test r8,r8 (tick * step).
        constexpr const char* kPatTick = "48 8B 01 44 8B 40 ?? 48 8B 40 ?? 4D 85 C0";
        constexpr std::uint32_t kTickDisp8 = 0x06;
        // 0x9B8D10: entity lookup; mov rbx,[rax+30h] loads the simulation from the frame.
        constexpr const char* kPatSim = "40 53 48 83 EC 20 48 8B 01 89 54 24 38 48 8D 54 24 38 48 8B 58 ??";
        constexpr std::uint32_t kSimDisp8 = 0x15;

        // 0x9C6560, the whole template GUID getter: rdx = entity (null gives a zero GUID), then
        // mov rax,[rdx+28h]; movups xmm0,[rax]; store to [rcx]. Leaf function, unique in .text.
        constexpr const char* kPatEntityGuid =
            "48 85 D2 75 0D 33 C0 48 89 01 48 89 41 08 48 8B C1 C3 48 8B 42 ?? 0F 10 00 48 8B C1 0F 11 01 C3";
        constexpr std::uint32_t kEntityGuidDisp8 = 0x15;

        // 0x2F4B1C: rights(out, playerId(world), BasicPlayerInfos), kept in a stack slot.
        constexpr const char* kPatRightsCall =
            "E8 ?? ?? ?? ?? 4C 8B C3 48 8D 8D ?? ?? ?? ?? 8B 10 E8 ?? ?? ?? ?? 0F B6 08 88 8D ?? ?? ?? ??";
        constexpr std::uint32_t kRightsFunctionCall = 0x11; // E8 -> 0x3BD4E0
        constexpr std::uint32_t kRightsSlotDisp = 0x1B;     // rbp+150h
        // 0x2F4A29, before that: mov rbx,[rbx+3C8h] loads BasicPlayerInfos.
        constexpr const char* kPatRightsInfos = "48 8B 9B ?? ?? ?? ?? F3 41 0F 59 D2";
        constexpr std::uint32_t kRightsInfosDisp = 0x03;
        // 0x3BD4E0, the whole function: A0h bytes per player, the rights are the byte at +9Dh. An
        // unknown player has none. Leaf function, unique in .text.
        constexpr const char* kPatRightsBody =
            "8D 42 FF 3D FE 03 00 00 77 1D 4C 8D 0C 80 49 C1 E1 05 43 39 14 01 75 0F 43 0F B6 84 01 9D 00 00 00 "
            "88 01 48 8B C1 C3 C6 01 00 48 8B C1 C3";

        // 0x2F5184, after kPatPickup: without EditWorld (8) the item is skipped; with EditBase (4)
        // the base check is.
        constexpr const char* kPatRightsTest =
            "0F B6 85 ?? ?? ?? ?? 0F 10 01 0F 29 85 ?? ?? ?? ?? F2 0F 10 49 10 F2 0F 11 8D ?? ?? ?? ?? "
            "A8 08 0F 84 ?? ?? ?? ?? A8 04 0F 85 ?? ?? ?? ??";
        constexpr std::uint32_t kRightsTestSlotDisp = 0x03; // rbp+150h
        constexpr std::uint32_t kRightsTestJe = 0x20;       // 0F 84 rel32 -> skip
        constexpr std::uint32_t kRightsTestJne = 0x28;      // 0F 85 rel32 -> kPatRightsPassed
        // 0x2F5243, after the base check: the item is in reach.
        constexpr const char* kPatRightsPassed = "48 8B 8B ?? ?? ?? ?? C6 85 ?? ?? ?? ?? 01";

        // random_loot_on_interaction (0x40F3F0), 0x40F651: an entity with a RandomLootLock is not
        // rolled; one with an Actor only if hasState(actor, 7).
        constexpr const char* kPatRollState =
            "48 85 F6 0F 85 ?? ?? ?? ?? 48 85 C9 74 0F B2 ?? E8 ?? ?? ?? ?? 84 C0 0F 84";
        constexpr std::uint32_t kRollStateId = 0x0F;
        constexpr std::uint32_t kRollStateCall = 0x10;       // E8 -> 0x220960
        // 0x40FBD2, after the commit of a successful roll: adds the lock (one byte, 0), then stores
        // the rolled version.
        constexpr const char* kPatRollLock =
            "48 85 C0 74 11 C7 40 0C ?? ?? ?? ?? 66 C7 40 4C 01 00 44 88 60 6C 0F B6 44 24 ?? 89 07";
        constexpr std::uint32_t kRollLockHash = 0x08;
        constexpr std::uint32_t kRollScan = 0x900;           // 0x856 bytes in this build

        // 0x9D915C, where the entities of a part of the world are created: id = bit 31 | part << 20 |
        // (load count & 3) << 18 | index. 0x9D91FB: the key of their saved state is the id without
        // the load count.
        constexpr const char* kPatSceneId =
            "41 0F B6 45 02 4C 8D 44 24 ?? 41 8B 5D ?? 83 E0 03 81 CB 00 F8 FF FF 48 C7 44 24 ?? 00 00 00 00 C1 E3 02 45 33 C9 0B D8";
        constexpr const char* kPatSceneIdIndex = "C1 E3 12 48 8B ?? 41 0B 9D ?? ?? ?? ?? 8B D3";
        constexpr const char* kPatSceneIdKey = "81 E3 ?? ?? ?? ?? 48 8B 8E ?? ?? ?? ?? 8B D3 FF D0";
        constexpr std::uint32_t kSceneIdKeyMask = 0x02;
        constexpr std::uint32_t kSceneIdScan = 0xC0;

        // What the functions of the game look like that the mod calls or relies on. The sites only prove
        // that the magnet calls them, not that they still do the same. Whole functions, or for long ones
        // the first 0x3C to 0x4D bytes, with wildcards for the addresses in them; identical in the
        // clients 27054636, 27063612 and 27410447 and in the server 27410843.
        struct HelperCode
        {
            const char* name;                           // for the log
            const char* entry;
            const char* behind;                         // if the entry ends with a jmp to the function: what is there
        };
        constexpr HelperCode kHelperCode[] = {          // by HelperId
            { "query",
                "40 53 0F B6 44 24 38 4D 8B D1 44 8B 4C 24 30 4D 8B D8 48 8B CA 88 44 24 30 4D 8B C2 49 8B D3 5B "
                "E9 ?? ?? ?? ??",
                "48 8B C4 48 89 50 10 55 53 56 57 41 54 41 56 41 57 48 8D 68 98 48 81 EC 30 01 00 00 48 8B 1A 4C "
                "8B E2 44 0F 29 40 98 48 8D 95 88 00 00 00 48 8B F1" },
            { "lookup",
                "40 53 48 83 EC 20 48 8B 01 89 54 24 38 48 8D 54 24 38 48 8B 58 30 48 8D 8B 48 01 00 00 E8 ?? ?? "
                "?? ?? 48 3B 83 58 01 00 00 73 19 48 8B 8B 88 01 00 00 48 8D 04 C1 48 85 C0 74 09 48 8B 00 48 83 "
                "C4 20 5B C3 33 C0 48 83 C4 20 5B C3",
                nullptr },
            { "getComponent",
                "4C 8B D2 4C 8B C9 4D 85 C0 74 5D 48 85 D2 74 58 45 0F B7 00 4C 8B 5A 18 41 8B C0 48 C1 E8 06 41 "
                "0F B6 C8 49 8B 14 C3 48 D3 EA F6 C2 01 75 0D 33 D2 49 8B C1 49 89 11 49 89 51 08 C3 43 0F B7 94 "
                "43 84 0A 00 00 41 8B 42 30 43 0F B7 8C 43 84 00 00 00 48 0F AF C2 48 03 C8 49 8B C1 49 03 4A 20 "
                "49 89 09 49 89 51 08 C3 0F 10 05 ?? ?? ?? ?? 49 8B C1 0F 11 01 C3",
                nullptr },
            { "playerId",
                "8B 41 08 4C 8B C2 85 C0 75 06 89 02 48 8B C2 C3 8D 50 FF 48 8B 01 48 03 D2 48 8B 88 38 08 00 00 "
                "8B 04 D1 41 89 00 49 8B C0 C3",
                nullptr },
            { "time",
                "48 8B 01 44 8B 40 6C 48 8B 40 50 4D 85 C0 75 07 4C 89 02 48 8B C2 C3 48 B9 FF FF FF FF FF FF FF "
                "7F 48 03 C8 48 83 F9 FD 77 04 49 0F AF C0 48 89 02 48 8B C2 C3",
                nullptr },
            { "acceptAlloc", kPatAccept, nullptr },
            { "queueHandle",
                "0F B7 81 B8 00 00 00 C3",
                nullptr },
            { "queueStorage",
                "48 8B 81 B8 01 00 00 C3",
                nullptr },
            { "eventAlloc",
                "48 83 EC 28 4C 8B D9 41 81 F8 00 01 00 00 73 64 45 8B D0 41 8B C0 41 83 E2 07 74 06 41 2B C2 83 "
                "C0 08 8B 49 10 44 8D 51 08 44 03 D0 41 8B C2 49 3B 43 08 77 3F 49 8B 03 45 89 53 10 48 89 5C 24 "
                "20 89 14 01 48 8D 1C 01 44 88 44 01 06 33 D2 66 44 89 4C 01 04 C6 44 01 07 00 48 8D 4B 08 45 8B "
                "C0 E8 ?? ?? ?? ?? 48 8D 43 08 48 8B 5C 24 20 48 83 C4 28 C3 33 C0 48 83 C4 28 C3",
                nullptr },
            { "knowledge",
                "48 89 5C 24 18 48 89 7C 24 20 41 56 48 83 EC 30 4C 8B F1 41 8B D9 48 8B 0A 49 8B F8 E8 ?? ?? ?? "
                "?? 48 8B D0 48 8D 4C 24 20 44 8B CB 4C 8B C7 E8 ?? ?? ?? ?? 48 8B 18 48 85 DB 74 63",
                nullptr },
            { "isRemote", kPatRole, nullptr },
            { "staticComponent",
                "4C 8B C1 48 85 D2 74 42 48 85 C9 74 3D 44 0F B7 0A 4C 8B 51 18 41 8B C1 48 C1 E8 06 41 0F B6 C9 "
                "49 8B 14 C2 48 D3 EA F6 C2 01 74 1E 41 8B 40 30 43 0F B7 8C 4A 84 05 00 00 48 8D 14 C1 49 8B 40 "
                "20 48 03 C2 74 04 48 8B 00 C3 33 C0 C3",
                nullptr },
            { "hasComponent", kPatHas, nullptr },
            { "listAlloc",
                "45 0F B6 C8 48 8B C2 48 85 D2 79 32 4C 8B 41 10 48 F7 D8 41 BA 01 00 00 00 49 8B D0 4D 3B C2 49 "
                "0F 42 D2 48 3B D0 73 08 48 03 D2 48 3B D0 72 F8 49 3B D0 77 05 41 0F B6 C2 C3 45 0F B6 C1 E9 ?? "
                "?? ?? ??",
                nullptr },
            { "listCleanup",
                "40 56 57 41 56 48 83 EC 30 4C 8B 71 10 48 8B F2 48 8B F9 49 3B D6 75 0B B0 01 48 83 C4 30 41 5E "
                "5F 5E C3 48 89 6C 24 28 4C 89 7C 24 20 4D 85 F6 74 09 F6 41 20 01 49 8B D6 74 05 BA 20 00 00 00",
                nullptr },
            { "canTake",
                "40 53 B8 10 72 00 00 E8 ?? ?? ?? ?? 48 2B E0 83 B9 08 01 00 00 00 48 8B D9 75 0B 32 C0 48 81 C4 "
                "10 72 00 00 5B C3 48 8D 4C 24 60 48 89 BC 24 38 72 00 00 E8 ?? ?? ?? ?? 48 8D 53 18 48 8D 4C 24 "
                "60 E8 ?? ?? ?? ?? 0F B6 83 0D 01 00 00",
                nullptr },
            { "actorState",
                "4C 8B C1 0F B6 CA BA 01 00 00 00 48 D3 E2 41 F6 80 B1 01 00 00 01 49 8B 80 F8 0B 00 00 74 14 49 "
                "8B 88 D8 0B 00 00 49 0B 80 D0 0B 00 00 48 F7 D1 48 23 C1 48 23 C2 48 3B C2 0F 94 C0 C3",
                nullptr },
        };
        static_assert(sizeof(kHelperCode) / sizeof(kHelperCode[0]) == kHelperTotal, "one for every helper");
        constexpr HelperCode kKeyHeldCode = { "keyHeld",
                "E9 ?? ?? ?? ??",
                "4C 8B C1 B8 01 00 00 00 0F B6 CA 48 D3 E0 49 85 40 08 74 08 49 85 00 75 03 B0 01 C3 32 C0 C3" };

        constexpr std::uint32_t kMagnetScan = 0x1000;  // magnet body search window
        constexpr std::uint32_t kSystemScan = 0x4000;  // system function E8 scan window

        // ---- small helpers ----

        void SetMessage(char* out, const char* format, ...)
        {
            if (out[0] != 0)
                return; // first failure wins
            va_list args;
            va_start(args, format);
            std::vsnprintf(out, kMaxMessage, format, args);
            va_end(args);
        }

        int FeatureIndex(std::uint32_t feature)
        {
            for (int i = 0; i < kFeatureCount; ++i)
                if (feature == (1u << i))
                    return i;
            return 0;
        }

        void Fail(Plan& plan, std::uint32_t feature, const char* format, const char* detail)
        {
            plan.failedFeatures |= feature;
            char* slot = plan.failMessage[FeatureIndex(feature)];
            if (slot[0] == 0)
                std::snprintf(slot, kMaxMessage, format, detail);
        }

        void Conflict(Plan& plan, const char* what)
        {
            plan.conflict = true;
            if (plan.conflictMessage[0] == 0)
                std::snprintf(plan.conflictMessage, kMaxMessage, "%s", what);
        }

        bool Section(const ImageView& image, const char* name, std::uint64_t& start, std::uint64_t& size)
        {
            start = 0;
            size = 0;
            IMAGE_DOS_HEADER dos{};
            if (!image.ReadRva(0, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE)
                return false;
            IMAGE_NT_HEADERS64 nt{};
            if (!image.ReadRva(static_cast<std::uint64_t>(dos.e_lfanew), nt) || nt.Signature != IMAGE_NT_SIGNATURE)
                return false;
            const std::uint64_t sectionTable = static_cast<std::uint64_t>(dos.e_lfanew) + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                nt.FileHeader.SizeOfOptionalHeader;
            for (unsigned i = 0; i < nt.FileHeader.NumberOfSections; ++i)
            {
                IMAGE_SECTION_HEADER section{};
                if (!image.ReadRva(sectionTable + i * sizeof(IMAGE_SECTION_HEADER), section))
                    return false;
                if (std::strncmp(reinterpret_cast<const char*>(section.Name), name, 8) == 0)
                {
                    start = section.VirtualAddress;
                    size = section.Misc.VirtualSize;
                    return image.Contains(start, static_cast<std::size_t>(size));
                }
            }
            return false;
        }

        bool InSection(const ImageView& image, std::uint64_t rva, const char* name)
        {
            IMAGE_DOS_HEADER dos{};
            if (!image.ReadRva(0, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE)
                return false;
            IMAGE_NT_HEADERS64 nt{};
            if (!image.ReadRva(static_cast<std::uint64_t>(dos.e_lfanew), nt) || nt.Signature != IMAGE_NT_SIGNATURE)
                return false;
            const std::uint64_t sectionTable = static_cast<std::uint64_t>(dos.e_lfanew) + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                nt.FileHeader.SizeOfOptionalHeader;
            for (unsigned i = 0; i < nt.FileHeader.NumberOfSections; ++i)
            {
                IMAGE_SECTION_HEADER section{};
                if (!image.ReadRva(sectionTable + i * sizeof(IMAGE_SECTION_HEADER), section))
                    return false;
                if (std::strncmp(reinterpret_cast<const char*>(section.Name), name, 8) == 0)
                    return rva >= section.VirtualAddress && rva < section.VirtualAddress + static_cast<std::uint64_t>(section.Misc.VirtualSize);
            }
            return false;
        }

        // Unique match in [start, start+length). Returns the count; rva = the match when count == 1.
        std::size_t FindOne(const ImageView& image, std::uint64_t start, std::size_t length, const char* pattern, std::uint64_t& rva)
        {
            std::uint64_t results[4] = {};
            const std::size_t count = MinimapImage::FindPatternRvas(image, start, length, pattern, results, 4);
            rva = count == 1 ? results[0] : 0;
            return count;
        }

        // Helper entry point: a primary .pdata function start, or a leaf function (no .pdata entry
        // covers it) that starts 16-byte aligned right after padding or a ret.
        bool IsCallableStart(const ImageView& image, std::uint64_t rva)
        {
            if (rva == 0 || !InSection(image, rva, ".text"))
                return false;
            MinimapImage::RuntimeFunction entry{};
            if (MinimapImage::LookupRuntimeFunction(image, rva, entry))
                return entry.begin == rva && !MinimapImage::IsChainedUnwind(image, entry);
            const std::uint8_t* before = image.At(rva - 1, 1);
            return (rva & 0xF) == 0 && before != nullptr && (before[0] == 0xCC || before[0] == 0xC3 || before[0] == 0x90);
        }

        bool ReadU32(const ImageView& image, std::uint64_t rva, std::uint32_t& value) { return image.ReadRva(rva, value); }

        bool ReadS32(const ImageView& image, std::uint64_t rva, std::int32_t& value) { return image.ReadRva(rva, value); }

        // Target of a rip-relative field: disp32 at dispRva, instruction ends at nextRva.
        bool RipTarget(const ImageView& image, std::uint64_t dispRva, std::uint64_t nextRva, std::uint64_t& target)
        {
            target = 0;
            std::int32_t disp = 0;
            if (!ReadS32(image, dispRva, disp))
                return false;
            const std::int64_t value = static_cast<std::int64_t>(nextRva) + disp;
            if (value <= 0 || value >= static_cast<std::int64_t>(image.size))
                return false;
            target = static_cast<std::uint64_t>(value);
            return true;
        }

        // Jcc rel32 (0F 8x) at rva -> target.
        bool JccTarget(const ImageView& image, std::uint64_t rva, std::uint8_t opcode2, std::uint64_t& target)
        {
            const std::uint8_t* code = image.At(rva, 6);
            if (code == nullptr || code[0] != 0x0F || code[1] != opcode2)
                return false;
            return RipTarget(image, rva + 2, rva + 6, target);
        }

        bool CallTarget(const ImageView& image, std::uint64_t rva, std::uint64_t& target)
        {
            return MinimapImage::DecodeRel32Call(image, rva, target);
        }

        bool JmpTarget(const ImageView& image, std::uint64_t rva, std::uint64_t& target)
        {
            const std::uint8_t* code = image.At(rva, 5);
            if (code == nullptr || code[0] != 0xE9)
                return false;
            return RipTarget(image, rva + 1, rva + 5, target);
        }

        bool IsKnownCode(const ImageView& image, std::uint64_t rva, const HelperCode& code)
        {
            MinimapImage::BytePattern pattern;
            std::uint64_t target = 0;
            if (!IsCallableStart(image, rva) || !MinimapImage::ParsePattern(code.entry, pattern) || !MinimapImage::MatchPatternAt(image, rva, pattern))
                return false;
            return code.behind == nullptr || (JmpTarget(image, rva + pattern.bytes.size() - 5, target) &&
                MinimapImage::ParsePattern(code.behind, pattern) && MinimapImage::MatchPatternAt(image, target, pattern));
        }

        // Keeps the helper only if its code is the known one. The reason is for Fail.
        bool CheckHelper(const ImageView& image, Plan& plan, int id, char (&reason)[96])
        {
            const std::uint64_t rva = plan.helpers[id];
            if (rva != 0 && IsKnownCode(image, rva, kHelperCode[id]))
                return true;
            if (rva == 0)
                std::snprintf(reason, sizeof(reason), "%s not found", kHelperCode[id].name);
            else
                std::snprintf(reason, sizeof(reason), "%s at 0x%llX is not the known function", kHelperCode[id].name, static_cast<unsigned long long>(rva));
            plan.helpers[id] = 0;
            return false;
        }

        bool ReadFloatAt(const ImageView& image, std::uint64_t rva, float& value)
        {
            return image.ReadRva(rva, value);
        }

        void CopySite(const ImageView& image, Site& site, std::uint64_t rva, std::uint8_t length)
        {
            site.rva = rva;
            site.length = length;
            const std::uint8_t* code = image.At(rva, length);
            if (code != nullptr)
                std::memcpy(site.vanilla, code, length);
        }

        // The magnet's second argument must mean what hook B relies on when it skips the collect
        // gate: "a loose item was in reach AND (auto-collect OR the collect key)". Checks the call
        // before the magnet call and the whole helper, and that both read the same fields and the
        // same input function as the magnet itself. nullptr = ok, else what differs.
        const char* CheckGateArgument(const ImageView& image, std::uint64_t magnetCall, std::uint64_t rangeSite,
            std::uint64_t reachSite, Plan& plan)
        {
            MinimapImage::BytePattern caller, body, range, reach;
            MinimapImage::ParsePattern(kPatGateCaller, caller);
            MinimapImage::ParsePattern(kPatGateHelper, body);
            MinimapImage::ParsePattern(kPatRange, range);
            MinimapImage::ParsePattern(kPatReachBit, reach);
            if (magnetCall <= kGateMagnetCall || !MinimapImage::MatchPatternAt(image, magnetCall - kGateMagnetCall, caller))
                return "the code before the magnet call differs";
            if (rangeSite == 0 || !MinimapImage::MatchPatternAt(image, rangeSite, range))
                return "the pull range selection before hook B differs";
            if (reachSite == 0 || !MinimapImage::MatchPatternAt(image, reachSite, reach))
                return "the \"item in reach\" bit update differs";
            const std::uint64_t call = magnetCall - kGateMagnetCall;
            std::uint64_t target = 0;
            if (!CallTarget(image, call + kGateHelperCall, target) || !IsCallableStart(image, target) ||
                !MinimapImage::MatchPatternAt(image, target, body))
                return "the function that computes it (0x2C2540) differs";
            std::int32_t stateSlot = 0;
            std::int8_t settingsSlot = 0, recordSlot = 0;
            std::uint32_t settings = 0, state = 0, flag = 0, helperFlag = 0, keys = 0;
            std::uint64_t input = 0, helperInput = 0;
            if (!ReadS32(image, call + kGateStateDisp, stateSlot) || !image.ReadRva(call + kGateSettingsDisp8, settingsSlot) ||
                !image.ReadRva(call + kGateRecordDisp8, recordSlot) || !ReadU32(image, rangeSite + kRangeSettingsDisp, settings) ||
                !ReadU32(image, reachSite + kReachStateDisp, state) || !ReadU32(image, rangeSite + kRangeFlagDisp, flag) ||
                !ReadU32(image, target + kGateHelperFlagDisp, helperFlag) || !ReadU32(image, rangeSite + kRangeKeyDisp, keys) ||
                !CallTarget(image, rangeSite + kRangeInputCall, input) || !JmpTarget(image, target + kGateHelperInputJmp, helperInput))
                return "its fields could not be read";
            if (static_cast<std::int64_t>(stateSlot) - recordSlot != static_cast<std::int64_t>(state) ||
                static_cast<std::int64_t>(settingsSlot) - recordSlot != static_cast<std::int64_t>(settings) || helperFlag != flag ||
                helperInput != input)
                return "it reads other fields than the magnet";
            if (!IsKnownCode(image, input, kKeyHeldCode))
                return "keyHeld (0x47F890) is not the known function";
            plan.gateHelper = target;
            plan.keyHeld = input;
            plan.offsets.playerOptions = settings;
            plan.offsets.autoCollect = flag;
            plan.offsets.keyInput = keys;
            return nullptr;
        }

        // ---- descriptor slot lists ----

        struct NameList
        {
            std::uint32_t slotOffset = 0;
            std::uint64_t arrayRva = 0;
            std::uint32_t count = 0;
        };

        bool ReadNameAt(const ImageView& image, std::uint64_t entryRva, char* out, std::size_t outSize)
        {
            std::uint64_t pointer = 0, length = 0;
            if (!image.ReadRva(entryRva, pointer) || !image.ReadRva(entryRva + 8, length))
                return false;
            if (pointer <= image.runtimeBase || pointer - image.runtimeBase >= image.size || length == 0 || length >= 200 ||
                length + 1 > outSize)
                return false;
            const std::uint8_t* text = image.At(pointer - image.runtimeBase, static_cast<std::size_t>(length));
            if (text == nullptr)
                return false;
            for (std::uint64_t i = 0; i < length; ++i)
            {
                if (text[i] < 0x20 || text[i] > 0x7E)
                    return false;
                out[i] = static_cast<char>(text[i]);
            }
            out[length] = 0;
            return true;
        }

        // Slot lists from +0x098 on (resources, static, random access, events), in offset order.
        int ReadNameLists(const ImageView& image, std::uint64_t descriptorRva, NameList* lists, int maxLists)
        {
            int count = 0;
            for (std::uint32_t offset = 0x98; offset < 0x1A0 && count < maxLists; offset += 8)
            {
                std::uint64_t pointer = 0, entries = 0;
                if (!image.ReadRva(descriptorRva + offset, pointer) || !image.ReadRva(descriptorRva + offset + 8, entries))
                    break;
                if (pointer <= image.runtimeBase || pointer - image.runtimeBase >= image.size || entries == 0 || entries >= 64)
                    continue;
                const std::uint64_t arrayRva = pointer - image.runtimeBase;
                bool valid = true;
                char name[200];
                for (std::uint64_t i = 0; i < entries && valid; ++i)
                    valid = ReadNameAt(image, arrayRva + 16 * i, name, sizeof(name));
                if (!valid)
                    continue;
                lists[count].slotOffset = offset;
                lists[count].arrayRva = arrayRva;
                lists[count].count = static_cast<std::uint32_t>(entries);
                ++count;
                offset += 8; // skip the count field
            }
            return count;
        }
    }

    namespace
    {
        struct FieldCheck
        {
            const char* name;
            std::uint32_t offset;
        };

        // The exe describes its types: three names (pointer and length each, the qualified one at
        // +20h), size at +40h, field count at +48h, FNV-1a hash of the qualified name at +50h, fields
        // at +58h (30h bytes each: name, length, type, offset). True when exactly one type has this
        // name and hash, and its size and these fields match.
        bool CheckType(const ImageView& image, const char* name, std::uint32_t size, const FieldCheck* fields, int fieldCount)
        {
            const std::uint32_t hash = Fnv1a32(name);
            std::uint64_t start = 0, length = 0;
            if (!Section(image, ".rdata", start, length))
                return false;
            std::uint64_t type = 0;
            char text[200];
            for (std::uint64_t rva = start + 0x50; rva + 8 <= start + length; rva += 8)
            {
                std::uint32_t value = 0;
                std::memcpy(&value, image.bytes + rva, sizeof(value));
                if (value != hash || !ReadNameAt(image, rva - 0x30, text, sizeof(text)) || std::strcmp(text, name) != 0)
                    continue;
                if (type != 0)
                    return false;
                type = rva - 0x50;
            }
            std::uint32_t typeSize = 0, count = 0;
            std::uint64_t table = 0;
            if (type == 0 || !ReadU32(image, type + 0x40, typeSize) || typeSize != size || !ReadU32(image, type + 0x48, count) ||
                count > 64 || !image.ReadRva(type + 0x58, table) || table <= image.runtimeBase)
                return false;
            for (int f = 0; f < fieldCount; ++f)
            {
                bool found = false;
                for (std::uint32_t i = 0; i < count && !found; ++i)
                {
                    const std::uint64_t field = table - image.runtimeBase + 0x30ull * i;
                    std::uint64_t offset = 0;
                    found = ReadNameAt(image, field, text, sizeof(text)) && std::strcmp(text, fields[f].name) == 0 &&
                        image.ReadRva(field + 0x18, offset) && offset == fields[f].offset;
                }
                if (!found)
                    return false;
            }
            return true;
        }

        bool CheckOffer(const ImageView& image)
        {
            // lastAcceptData ends with the accepted id, right before offerId.
            static_assert(kOfferAcceptedId + 4 == kOfferId, "accepted id");
            const FieldCheck fields[] = { { "lastAcceptData", kOfferOwner }, { "offerId", kOfferId }, { "isOffered", kOfferIsOffered },
                { "isDisabled", kOfferIsDisabled } };
            return CheckType(image, "keen::ecs::InteractionOfferRuntime", 0x38, fields, 4);
        }

        // Which part of an id stays the same when an entity placed in the world is loaded again.
        bool CheckSceneIds(const ImageView& image, std::uint64_t textStart, std::size_t textSize)
        {
            std::uint64_t site = 0, index = 0, key = 0;
            std::uint32_t mask = 0;
            return FindOne(image, textStart, textSize, kPatSceneId, site) == 1 &&
                FindOne(image, site, kSceneIdScan, kPatSceneIdIndex, index) == 1 &&
                FindOne(image, index, kSceneIdScan, kPatSceneIdKey, key) == 1 && ReadU32(image, key + kSceneIdKeyMask, mask) &&
                mask == kSceneIdKey;
        }

        // Ties "dead" and "rolled" to the game's own random roll: the actor state test it calls, and
        // the component it adds only after a successful roll.
        void CheckRoll(const ImageView& image, std::uint64_t& actorState, bool& lockKnown)
        {
            actorState = 0;
            lockKnown = false;
            const std::uint64_t descriptor = FindNamedSystemDescriptorRva(image, "random_loot_on_interaction");
            std::uint64_t function = 0;
            if (descriptor == 0 || !image.ReadRva(descriptor + 0x10, function) || function <= image.runtimeBase)
                return;
            function -= image.runtimeBase;

            std::uint64_t site = 0, target = 0;
            std::uint32_t hash = 0;
            const FieldCheck fields[] = { { "isEmpty", 0 } };
            lockKnown = FindOne(image, function, kRollScan, kPatRollLock, site) == 1 &&
                MinimapImage::FunctionRootRva(image, site) == function && ReadU32(image, site + kRollLockHash, hash) &&
                hash == kHashRandomLootLock && RecordOffsetForName(image, descriptor, 8, "RandomLootLock") != 0 &&
                CheckType(image, "keen::ecs::RandomLootLock", 1, fields, 1);

            const std::uint8_t* state = FindOne(image, function, kRollScan, kPatRollState, site) == 1 &&
                MinimapImage::FunctionRootRva(image, site) == function ? image.At(site + kRollStateId, 1) : nullptr;
            if (state != nullptr && state[0] == kActorStateDead && CallTarget(image, site + kRollStateCall, target) &&
                IsCallableStart(image, target))
                actorState = target;
        }

        // Unique in the magnet's search window, and part of the magnet itself.
        bool FindInMagnet(const ImageView& image, std::uint64_t magnet, const char* pattern, std::uint64_t& rva)
        {
            return FindOne(image, magnet, kMagnetScan, pattern, rva) == 1 && MinimapImage::FunctionRootRva(image, rva) == magnet;
        }

        // Between hooks A and B: addss with the same 0.25 for both ends of the ray.
        bool ResolveRaySites(const ImageView& image, Plan& plan)
        {
            std::uint64_t rva = 0, player = 0, item = 0;
            float value = 0.0f;
            if (!FindInMagnet(image, plan.magnet, kPatRay, rva) || rva <= plan.sites[kSiteHookA].rva ||
                rva + kRayItem + 8 > plan.sites[kSiteHookB].rva)
                return false;
            const std::uint8_t* second = image.At(rva + kRayItem, 4);
            if (second == nullptr || second[0] != 0xF3 || second[1] != 0x0F || second[2] != 0x58 || second[3] != 0x25 ||
                !RipTarget(image, rva + 4, rva + 8, player) || !RipTarget(image, rva + kRayItem + 4, rva + kRayItem + 8, item) ||
                player != item || !ReadFloatAt(image, player, value) || value != kRayOffset)
                return false;
            plan.rayConstant = player;
            const std::uint64_t sites[] = { rva + 4, rva + kRayItem + 4 };
            for (int i = 0; i < 2; ++i)
            {
                Site& site = plan.extras[kExtraRayPlayer + i];
                CopySite(image, site, sites[i], 4);
                site.writeLength = 4;
                site.functionRoot = plan.magnet;
            }
            return true;
        }

        bool ResolvePartialSite(const ImageView& image, std::uint64_t textStart, std::size_t textSize, Plan& plan)
        {
            std::uint64_t rva = 0;
            if (FindOne(image, textStart, textSize, kPatPartial, rva) != 1 || plan.helpers[kHelperCanTake] == 0 ||
                MinimapImage::FunctionRootRva(image, rva) != plan.helpers[kHelperCanTake])
                return false;
            Site& site = plan.extras[kExtraPartial];
            CopySite(image, site, rva, kPartialLength);
            site.writeLength = kPartialLength;
            site.functionRoot = plan.helpers[kHelperCanTake];
            return true;
        }

        // Where the magnet reads what an entity picks up as. The two functions that the resolver
        // calls tell the accessors apart. None of this depends on hook A or B. nullptr = ok, else
        // what differs (then nothing is stored).
        const char* CheckPickup(const ImageView& image, Plan& plan, std::uint64_t skip, std::uint64_t& site)
        {
            MinimapImage::BytePattern body;
            MinimapImage::ParsePattern(kPatResolver, body);
            std::uint64_t at = 0, resolver = 0, get = 0, fixed = 0, jne = 0;
            std::uint32_t fixedOffset = 0, liveOffset = 0, out = 0, tested = 0;
            if (!FindInMagnet(image, plan.magnet, kPatPickup, at) || !ReadU32(image, at + kPickupStaticDisp, fixedOffset) ||
                !ReadU32(image, at + kPickupDynamicDisp, liveOffset) || !ReadU32(image, at + kPickupOutDisp, out) ||
                !ReadU32(image, at + kPickupTestDisp, tested))
                return "the pickup data check (0x2F513B) was not found";
            if (out != tested || skip == 0 || !JccTarget(image, at + kPickupSkipJne, 0x85, jne) || jne != skip)
                return "the pickup data check (0x2F513B) does not skip items without data";
            if (!CallTarget(image, at + kPickupCall, resolver) || !IsCallableStart(image, resolver) ||
                !MinimapImage::MatchPatternAt(image, resolver, body) || !CallTarget(image, resolver + kResolverGetCall, get) ||
                !CallTarget(image, resolver + kResolverStaticCall, fixed) || get == 0 || fixed == 0 ||
                get != plan.helpers[kHelperGetComponent] || fixed != plan.helpers[kHelperStatic])
                return "the function that reads the pickup data (0x3BB9B0) differs";
            if (plan.helpers[kHelperHas] == 0)
                return "hasComponent (0x9CE180) not found";
            const FieldCheck wrapper[] = { { "data", 0 } };
            const FieldCheck data[] = { { "itemId", 0 }, { "level", 4 }, { "rarity", 5 }, { "pickupAmount", 6 } };
            if (!CheckType(image, "keen::ecs::RuntimePickupItem", 8, wrapper, 1) ||
                !CheckType(image, "keen::ecs::DynamicRuntimePickupItem", 8, wrapper, 1) ||
                !CheckType(image, "keen::ecs::PickupItemData", 8, data, 4))
                return "a pickup component has another layout";
            site = at;
            plan.pickupResolver = resolver;
            plan.offsets.pickupItemStatic = fixedOffset;
            plan.offsets.pickupItemDynamic = liveOffset;
            return nullptr;
        }

        // The function that reads a player's rights, and the data the magnet gives it. slot = where
        // the magnet keeps the result. nullptr = ok, else what differs (then nothing is stored).
        const char* CheckRights(const ImageView& image, Plan& plan, std::uint64_t textStart, std::size_t textSize,
            std::uint32_t infosByName, std::uint32_t& slot)
        {
            MinimapImage::BytePattern body;
            MinimapImage::ParsePattern(kPatRightsBody, body);
            std::uint64_t call = 0, playerId = 0, rights = 0, unique = 0, load = 0;
            std::uint32_t infos = 0;
            if (!FindInMagnet(image, plan.magnet, kPatRightsCall, call) || !CallTarget(image, call, playerId) || playerId == 0 ||
                playerId != plan.helpers[kHelperPlayerId] || !ReadU32(image, call + kRightsSlotDisp, slot))
                return "the magnet's rights call (0x2F4B1C) was not found";
            if (!CallTarget(image, call + kRightsFunctionCall, rights) || !IsCallableStart(image, rights) ||
                !MinimapImage::MatchPatternAt(image, rights, body) ||
                FindOne(image, textStart, textSize, kPatRightsBody, unique) != 1 || unique != rights)
                return "the function that reads a player's rights (0x3BD4E0) differs";
            if (!FindInMagnet(image, plan.magnet, kPatRightsInfos, load) || load >= call ||
                !ReadU32(image, load + kRightsInfosDisp, infos) || infosByName == 0 || infos != infosByName)
                return "BasicPlayerInfos: the code at 0x2F4A29 and the slot name disagree";
            plan.rightsHelper = rights;
            plan.offsets.basicPlayerInfos = infos;
            return nullptr;
        }

        // The magnet's own test of these rights, between the pickup data check and hook B.
        bool CheckRightsTest(const ImageView& image, const Plan& plan, std::uint32_t slot, std::uint64_t pickupSite, std::uint64_t skip)
        {
            MinimapImage::BytePattern passed;
            MinimapImage::ParsePattern(kPatRightsPassed, passed);
            const std::uint64_t hookB = plan.sites[kSiteHookB].rva;
            std::uint64_t test = 0, je = 0, jne = 0;
            std::uint32_t tested = 0;
            return pickupSite != 0 && FindInMagnet(image, plan.magnet, kPatRightsTest, test) && test > pickupSite && test < hookB &&
                ReadU32(image, test + kRightsTestSlotDisp, tested) && tested == slot &&
                JccTarget(image, test + kRightsTestJe, 0x84, je) && je == skip &&
                JccTarget(image, test + kRightsTestJne, 0x85, jne) && jne > test && jne < hookB &&
                MinimapImage::MatchPatternAt(image, jne, passed);
        }
    }

    const char* FormatBytes(const std::uint8_t* bytes, std::size_t count, char* out, std::size_t outSize)
    {
        if (out == nullptr || outSize == 0)
            return out;
        out[0] = 0;
        std::size_t used = 0;
        for (std::size_t i = 0; i < count && bytes != nullptr && used + 4 < outSize; ++i)
            used += static_cast<std::size_t>(std::snprintf(out + used, outSize - used, i == 0 ? "%02X" : " %02X", bytes[i]));
        return out;
    }

    std::uint64_t FindNamedSystemDescriptorRva(const ImageView& image, const char* name)
    {
        if (!image.Valid() || name == nullptr || name[0] == 0)
            return 0;
        const std::size_t length = std::strlen(name);
        __try
        {
            const std::uint8_t* bytes = image.bytes;
            for (std::size_t stringRva = 1; stringRva + length + 1 <= image.size; ++stringRva)
            {
                if (bytes[stringRva] != static_cast<std::uint8_t>(name[0]) || bytes[stringRva - 1] != 0 ||
                    bytes[stringRva + length] != 0 || std::memcmp(bytes + stringRva, name, length) != 0)
                    continue;
                const std::uint64_t stringAddress = image.runtimeBase + stringRva;
                for (std::size_t rva = 0; rva + 3 * sizeof(std::uint64_t) <= image.size; rva += sizeof(std::uint64_t))
                {
                    std::uint64_t descriptor[3];
                    std::memcpy(descriptor, bytes + rva, sizeof(descriptor));
                    if (descriptor[0] != stringAddress || descriptor[1] != length)
                        continue;
                    if (descriptor[2] > image.runtimeBase && descriptor[2] - image.runtimeBase < image.size)
                        return rva;
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return 0;
        }
        return 0;
    }

    std::uint32_t RecordOffsetForName(const ImageView& image, std::uint64_t descriptorRva, std::uint32_t baseOffset, const char* name)
    {
        NameList lists[24];
        const int listCount = ReadNameLists(image, descriptorRva, lists, 24);
        std::uint32_t index = 0;
        char text[200];
        for (int l = 0; l < listCount; ++l)
        {
            for (std::uint32_t i = 0; i < lists[l].count; ++i, ++index)
            {
                if (ReadNameAt(image, lists[l].arrayRva + 16ull * i, text, sizeof(text)) && std::strcmp(text, name) == 0)
                    return baseOffset + 8 * index;
            }
        }
        return 0;
    }

    bool RecordNameForOffset(const ImageView& image, std::uint64_t descriptorRva, std::uint32_t baseOffset, std::uint32_t offset,
        char* out, std::size_t outSize)
    {
        if (out == nullptr || outSize == 0)
            return false;
        out[0] = 0;
        if (offset < baseOffset || ((offset - baseOffset) % 8) != 0)
            return false;
        std::uint32_t wanted = (offset - baseOffset) / 8;
        NameList lists[24];
        const int listCount = ReadNameLists(image, descriptorRva, lists, 24);
        for (int l = 0; l < listCount; ++l)
        {
            if (wanted < lists[l].count)
                return ReadNameAt(image, lists[l].arrayRva + 16ull * wanted, out, outSize);
            wanted -= lists[l].count;
        }
        return false;
    }

    bool DescriptorName(const ImageView& image, std::uint64_t descriptorRva, std::uint32_t listOffset, std::uint32_t index,
        char* out, std::size_t outSize)
    {
        std::uint64_t pointer = 0, entries = 0;
        if (descriptorRva == 0 || !image.ReadRva(descriptorRva + listOffset, pointer) ||
            !image.ReadRva(descriptorRva + listOffset + 8, entries) || pointer <= image.runtimeBase ||
            pointer - image.runtimeBase >= image.size || index >= entries || entries >= 64)
            return false;
        return ReadNameAt(image, pointer - image.runtimeBase + 16ull * index, out, outSize);
    }

    std::uint64_t FunctionRootInProcess(std::uint64_t rva)
    {
        const auto exeBase = reinterpret_cast<std::uint64_t>(GetModuleHandleW(nullptr));
        if (exeBase == 0 || rva == 0)
            return 0;
        DWORD64 imageBase = 0;
        PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(static_cast<DWORD64>(exeBase + rva), &imageBase, nullptr);
        if (entry == nullptr || imageBase != exeBase)
            return 0;
        RUNTIME_FUNCTION current = *entry;
        for (int depth = 0; depth < 32; ++depth)
        {
            std::uint8_t header[4] = {};
            if (!MinimapImage::SafeRead(static_cast<std::uintptr_t>(imageBase + current.UnwindData), header, sizeof(header)))
                return 0;
            if (((header[0] >> 3) & MinimapImage::UNWIND_FLAG_CHAININFO_BIT) == 0)
                return current.BeginAddress;
            const std::uint64_t parent = imageBase + current.UnwindData + 4 + static_cast<std::uint64_t>((header[2] + 1) & ~1) * 2;
            if (!MinimapImage::SafeRead(static_cast<std::uintptr_t>(parent), &current, sizeof(current)))
                return 0;
        }
        return 0;
    }

    bool GateSitesInProcess(const Plan& plan, char* message, std::size_t messageSize)
    {
        if (message != nullptr && messageSize != 0)
            message[0] = 0;
        if (!MinimapImage::IsFunctionStartInProcess(plan.magnet))
        {
            if (message != nullptr)
                std::snprintf(message, messageSize, "magnet 0x%llX is not a function start (RtlLookupFunctionEntry)",
                    static_cast<unsigned long long>(plan.magnet));
            return false;
        }
        for (int i = 0; i < kSiteCount + kExtraCount; ++i)
        {
            const Site& site = i < kSiteCount ? plan.sites[i] : plan.extras[i - kSiteCount];
            if (site.rva == 0)
                continue;
            const std::uint64_t root = FunctionRootInProcess(site.rva);
            if (root == 0 || root != site.functionRoot)
            {
                if (message != nullptr)
                    std::snprintf(message, messageSize, "site %d at 0x%llX: unwinder root 0x%llX, plan root 0x%llX", i,
                        static_cast<unsigned long long>(site.rva), static_cast<unsigned long long>(root),
                        static_cast<unsigned long long>(site.functionRoot));
                return false;
            }
        }
        return true;
    }

    void ResolvePlan(const ImageView& image, Plan& plan)
    {
        plan = Plan{};
        if (!image.Valid())
        {
            Fail(plan, kFeatureEntry, "%s", "image not valid");
            return;
        }
        std::uint64_t textStart = 0, textSize = 0;
        if (!Section(image, ".text", textStart, textSize))
        {
            Fail(plan, kFeatureEntry, "%s", ".text section not found");
            return;
        }

        // 1. Named system and its descriptor.
        plan.systemFunction = MinimapImage::FindNamedSystemFunctionRva(image, "player_control_action_sequence");
        plan.systemDescriptor = FindNamedSystemDescriptorRva(image, "player_control_action_sequence");
        if (plan.systemFunction == 0 || plan.systemDescriptor == 0)
        {
            Fail(plan, kFeatureEntry, "%s", "named system player_control_action_sequence not found");
            return;
        }

        // 2. Magnet entry: unique pattern in .text, unique E8 target inside the system function.
        std::uint64_t entry = 0;
        const std::size_t entryMatches = FindOne(image, textStart, static_cast<std::size_t>(textSize), kPatEntry, entry);
        std::uint64_t callSites = 0, callSite = 0;
        std::uint64_t lootAllocBody = 0;
        {
            const std::uint8_t* code = image.At(plan.systemFunction, kSystemScan);
            for (std::uint32_t i = 0; code != nullptr && i + 5 <= kSystemScan; ++i)
            {
                if (code[i] != 0xE8)
                    continue;
                std::uint64_t target = 0;
                if (!CallTarget(image, plan.systemFunction + i, target))
                    continue;
                if (entryMatches == 1 && target == entry)
                {
                    ++callSites;
                    callSite = plan.systemFunction + i;
                }
                else if (entryMatches != 1 && lootAllocBody == 0)
                {
                    // Entry pattern missing: is a hooked copy of the magnet called from here?
                    std::uint64_t found = 0;
                    if (FindOne(image, target, kMagnetScan, "BA 6D B5 0A 73 41 B8 80 00 00 00", found) == 1 &&
                        MinimapImage::IsFunctionStartRva(image, target))
                    {
                        const std::uint8_t* head = image.At(target, 1);
                        if (head != nullptr && (head[0] == 0xE9 || head[0] == 0xFF || head[0] == 0xCC))
                            lootAllocBody = target;
                    }
                }
            }
        }
        if (entryMatches != 1)
        {
            if (lootAllocBody != 0)
                Conflict(plan, "magnet entry is already hooked (jump at its first byte)");
            char detail[64];
            std::snprintf(detail, sizeof(detail), "%zu", entryMatches);
            Fail(plan, kFeatureEntry, "magnet entry pattern 9908 matched %s times (want 1)", detail);
            return;
        }
        if (callSites != 1)
        {
            Fail(plan, kFeatureEntry, "%s", "magnet is not the target of exactly one E8 call in player_control_action_sequence");
            return;
        }
        plan.magnet = entry;
        plan.magnetCallSite = callSite;
        if (!MinimapImage::IsFunctionStartRva(image, entry) || MinimapImage::FunctionRootRva(image, entry) != entry)
        {
            Fail(plan, kFeatureEntry, "%s", "magnet entry is not a primary function start (.pdata)");
            return;
        }
        {
            std::uint64_t alloc = 0;
            if (FindOne(image, entry, kMagnetScan, "BA 6D B5 0A 73 41 B8 80 00 00 00", alloc) != 1)
            {
                Fail(plan, kFeatureEntry, "%s", "magnet body lacks the LootInteractionEvent allocation");
                return;
            }
        }
        CopySite(image, plan.sites[kSiteEntry], entry, 12);
        plan.sites[kSiteEntry].writeLength = 9; // mov [rsp+10h],dl (4) + mov [rsp+8],rcx (5)
        plan.sites[kSiteEntry].functionRoot = entry;
        if (std::memcmp(plan.sites[kSiteEntry].vanilla, kEntryStolen, sizeof(kEntryStolen)) != 0)
        {
            Conflict(plan, "magnet entry bytes differ");
            Fail(plan, kFeatureEntry, "%s", "magnet entry bytes differ");
            return;
        }

        std::uint64_t target = 0;
        if (CallTarget(image, entry + kEntryIsRemoteCall, target))
            plan.helpers[kHelperIsRemote] = target;
        if (CallTarget(image, entry + kEntryPlayerIdCall, target))
            plan.helpers[kHelperPlayerId] = target;
        // The role byte decides between the server world and client prediction. Its offset comes
        // from the body of the magnet's own role check; without it nothing may be armed.
        {
            MinimapImage::BytePattern pattern;
            MinimapImage::ParsePattern(kPatRole, pattern);
            const std::uint64_t role = plan.helpers[kHelperIsRemote];
            if (role == 0 || !IsCallableStart(image, role) || !MinimapImage::MatchPatternAt(image, role, pattern) ||
                !ReadU32(image, role + kRoleDisp, plan.frameRole) || plan.frameRole == 0 || plan.frameRole > 0x1000)
            {
                plan.frameRole = 0;
                Fail(plan, kFeatureEntry, "%s", "world role check (0x9D7B30) does not have the expected body");
                return;
            }
        }
        // Every hook asks for the player first.
        char reason[96] = {};
        if (!CheckHelper(image, plan, kHelperPlayerId, reason))
        {
            Fail(plan, kFeatureEntry, "%s", reason);
            return;
        }
        plan.okFeatures |= kFeatureEntry;

        // 3. Box site, player position pointer, position scale.
        bool looseOk = true;
        bool passOk = true;
        {
            const std::uint64_t movss = entry + kEntryBoxMovss;
            MinimapImage::BytePattern pattern;
            MinimapImage::ParsePattern(kPatBoxTail, pattern);
            if (!MinimapImage::MatchPatternAt(image, entry + kEntryBoxTail, pattern))
            {
                Fail(plan, kFeatureLoose, "%s", "box movss/player position pattern at magnet+0x54 not found");
                Fail(plan, kFeaturePass, "%s", "player position pattern at magnet+0x54 not found");
                looseOk = passOk = false;
            }
            else
            {
                CopySite(image, plan.sites[kSiteBox], movss + 4, 4);
                plan.sites[kSiteBox].writeLength = 4;
                plan.sites[kSiteBox].functionRoot = MinimapImage::FunctionRootRva(image, movss + 4);
                std::uint64_t boxConst = 0;
                float boxValue = 0.0f;
                if (!RipTarget(image, movss + 4, movss + 8, boxConst) || !InSection(image, boxConst, ".rdata") ||
                    !ReadFloatAt(image, boxConst, boxValue) || boxValue != 7.0f)
                {
                    Conflict(plan, "box disp32 at magnet+0x63 does not point at the vanilla 7.0 constant");
                    looseOk = false;
                }
                plan.boxConstant = boxConst;
                const std::uint64_t tail = entry + kEntryBoxTail;
                const std::uint8_t* pos = image.At(tail + kBoxTailPosDisp8, 1);
                plan.playerPosOffset = pos != nullptr ? pos[0] : 0;
                std::uint64_t scaleRva = 0;
                if (RipTarget(image, tail + kBoxTailScaleDisp, tail + kBoxTailScaleDisp + 4, scaleRva))
                    ReadFloatAt(image, scaleRva, plan.positionScale);
                if (plan.playerPosOffset != 0x28 || plan.positionScale != std::ldexp(1.0f, -32))
                {
                    Fail(plan, kFeaturePass, "%s", "player position pointer / scale differ from [record+0x28], 2^-32");
                    Fail(plan, kFeatureLoose, "%s", "player position pointer / scale differ from [record+0x28], 2^-32");
                    looseOk = passOk = false;
                }
            }
        }

        // 4. Range constants xmm12/13/14 and xmm11 = 0.
        {
            std::uint64_t rva = 0;
            if (FindOne(image, entry, kMagnetScan, kPatConst, rva) != 1)
            {
                Fail(plan, kFeatureLoose, "%s", "range constant loads (pattern 9a10) not found in the magnet");
                looseOk = false;
            }
            else
            {
                std::uint64_t c12 = 0, c13 = 0, c14 = 0;
                const bool decoded = RipTarget(image, rva + kConstXmm12Disp, rva + kConstXmm12Disp + 4, c12) &&
                    RipTarget(image, rva + kConstXmm13Disp, rva + kConstXmm13Disp + 4, c13) &&
                    RipTarget(image, rva + kConstXmm14Disp, rva + kConstXmm14Disp + 4, c14) &&
                    ReadFloatAt(image, c12, plan.nearRange) && ReadFloatAt(image, c13, plan.holdRange) &&
                    ReadFloatAt(image, c14, plan.passiveRange);
                if (!decoded || plan.nearRange != 0.5f || plan.holdRange != 3.5f || plan.passiveRange != 1.75f)
                {
                    Conflict(plan, "magnet range constants (0.5/3.5/1.75) are not the vanilla ones");
                    looseOk = false;
                }
            }
        }

        // 5. Result list and box query.
        std::uint32_t listFrame = 0;
        {
            std::uint64_t rva = 0;
            if (FindOne(image, entry, kMagnetScan, kPatList, rva) != 1)
            {
                Fail(plan, kFeaturePass, "%s", "result list construction (0x2F4B4B) not found in the magnet");
                passOk = false;
            }
            else
            {
                plan.sites[kSiteQueryList].rva = rva;
                plan.sites[kSiteQueryList].functionRoot = MinimapImage::FunctionRootRva(image, rva);
                // Only with the record in rbx are the next offsets the record's. Its home slot is the
                // one of rcx in the prologue (rbp = entry rsp - 18h + disp, rcx saved at entry rsp + 8h).
                std::int32_t leaDisp = 0;
                std::uint32_t home = 0;
                if (!ReadS32(image, entry + kEntryLeaRbpDisp, leaDisp) || leaDisp >= 0 || !ReadU32(image, rva + kListRecordDisp, home) ||
                    home != static_cast<std::uint32_t>(-leaDisp) + 0x18 + 8)
                {
                    Fail(plan, kFeaturePass, "%s", "the result list code (0x2F4B4B) does not load the record from its home slot");
                    passOk = false;
                }
                std::uint32_t grid = 0, rdxDisp = 0, inlineDisp = 0, dataDisp = 0, zeroDisp = 0, allocDisp = 0, countDisp = 0,
                    capDisp = 0, capImm = 0;
                ReadU32(image, rva + kListGridDisp, grid);
                ReadU32(image, rva + kListRdxDisp, rdxDisp);
                ReadU32(image, rva + kListInlineDisp, inlineDisp);
                ReadU32(image, rva + kListDataDisp, dataDisp);
                ReadU32(image, rva + kListZeroDisp, zeroDisp);
                ReadU32(image, rva + kListAllocDisp, allocDisp);
                ReadU32(image, rva + kListCountDisp, countDisp);
                ReadU32(image, rva + kListCapDisp, capDisp);
                ReadU32(image, rva + kListCapImm, capImm);
                plan.offsets.entityGrid = grid;
                listFrame = rdxDisp;
                plan.list.frameOffset = rdxDisp;
                plan.list.dataOffset = dataDisp - rdxDisp;
                plan.list.countOffset = countDisp - rdxDisp;
                plan.list.capacityOffset = capDisp - rdxDisp;
                plan.list.allocFnOffset = allocDisp - rdxDisp;
                plan.list.zeroOffset = zeroDisp - rdxDisp;
                plan.list.inlineOffset = inlineDisp - rdxDisp;
                plan.list.inlineCapacity = capImm;
                const ListLayout& l = plan.list;
                if (l.dataOffset != 0 || l.countOffset != 8 || l.capacityOffset != 0x10 || l.allocFnOffset != 0x18 ||
                    l.zeroOffset != 0x20 || l.inlineOffset != 0x28 || l.inlineCapacity != 0x20)
                {
                    Fail(plan, kFeaturePass, "%s", "result list layout differs from {data,count,cap,allocFn,0,inline[0x20]}");
                    passOk = false;
                }
                std::uint64_t allocFn = 0, hashGlobal = 0, query = 0;
                if (RipTarget(image, rva + kListAllocLea + 3, rva + kListAllocLea + 7, allocFn))
                    plan.helpers[kHelperListAllocFn] = allocFn;
                if (RipTarget(image, rva + kListHashMov + 2, rva + kListHashMov + 6, hashGlobal))
                    plan.pickupHashGlobal = hashGlobal;
                std::uint32_t hashValue = 0;
                if (plan.pickupHashGlobal == 0 || !ReadU32(image, plan.pickupHashGlobal, hashValue) || hashValue != kHashRuntimePickupItem)
                {
                    Conflict(plan, "magnet query hash is not RuntimePickupItem");
                    passOk = false;
                }
                if (!CallTarget(image, rva + kListQueryCall, query) || !IsCallableStart(image, query))
                {
                    Conflict(plan, "magnet box-query call does not target a function in the exe (hooked)");
                    passOk = false;
                }
                else
                    plan.helpers[kHelperQuery] = query;
                if (!CheckHelper(image, plan, kHelperListAllocFn, reason))
                {
                    Fail(plan, kFeaturePass, "%s", reason);
                    passOk = false;
                }
            }
        }

        // 6. Candidate loop: lookup, AreaLootOverride, getComponent, skip target.
        std::uint64_t skipLoop = 0;
        {
            std::uint64_t rva = 0;
            if (FindOne(image, entry, kMagnetScan, kPatLoop, rva) != 1)
            {
                Fail(plan, kFeatureLoose, "%s", "candidate loop head (0x2F4D10) not found");
                Fail(plan, kFeaturePass, "%s", "candidate loop head (0x2F4D10) not found");
                looseOk = passOk = false;
            }
            else
            {
                std::uint32_t listDisp = 0, alo = 0;
                ReadU32(image, rva + kLoopListDisp, listDisp);
                ReadU32(image, rva + kLoopAloDisp, alo);
                plan.offsets.areaLootOverride = alo;
                if (listFrame != 0 && listDisp != listFrame)
                {
                    Fail(plan, kFeaturePass, "%s", "loop reads a different result list than the query fills");
                    passOk = false;
                }
                if (CallTarget(image, rva + kLoopLookupCall, target))
                    plan.helpers[kHelperLookup] = target;
                if (CallTarget(image, rva + kLoopGetCall, target))
                    plan.helpers[kHelperGetComponent] = target;
                JccTarget(image, rva + kLoopSkipJe, 0x84, skipLoop);
            }
        }

        // 7. CurrentTransform, MovementColliderConfig, static component helper.
        {
            std::uint64_t rva = 0;
            if (FindOne(image, entry, kMagnetScan, kPatTransform, rva) != 1)
            {
                Fail(plan, kFeaturePass, "%s", "CurrentTransform read (0x2F4DC5) not found");
                Fail(plan, kFeatureLoose, "%s", "CurrentTransform read (0x2F4DC5) not found");
                looseOk = passOk = false;
            }
            else
            {
                ReadU32(image, rva + kTransformDisp, plan.offsets.currentTransform);
                ReadU32(image, rva + kTransformMccDisp, plan.offsets.movementColliderCfg);
                std::uint64_t get2 = 0;
                if (!CallTarget(image, rva + kTransformGetCall, get2) || get2 != plan.helpers[kHelperGetComponent])
                {
                    Fail(plan, kFeaturePass, "%s", "getComponent call targets disagree");
                    passOk = false;
                }
                if (CallTarget(image, rva + kTransformStaticCall, target))
                    plan.helpers[kHelperStatic] = target;
            }
        }

        // 7b. hasComponent by its whole body: the pass and row 3 must not depend on hook A.
        if (FindOne(image, textStart, static_cast<std::size_t>(textSize), kPatHas, target) == 1 && IsCallableStart(image, target))
            plan.helpers[kHelperHas] = target;

        // 8. Hook A.
        std::uint64_t skipA = 0;
        {
            std::uint64_t rva = 0;
            if (FindOne(image, entry, kMagnetScan, kPatHookA, rva) != 1)
            {
                Fail(plan, kFeatureLoose, "%s", "hook A site (pattern 9ad0) not found");
                looseOk = false;
            }
            else
            {
                CopySite(image, plan.sites[kSiteHookA], rva, kHookALength);
                plan.sites[kSiteHookA].writeLength = 8; // subss (4) + movaps (4)
                plan.sites[kSiteHookA].functionRoot = MinimapImage::FunctionRootRva(image, rva);
                if (std::memcmp(plan.sites[kSiteHookA].vanilla, kHookAVanilla, sizeof(kHookAVanilla)) != 0)
                    Conflict(plan, "hook A bytes differ");
                JccTarget(image, rva + 16, 0x87, skipA);
                plan.hookAContinue = rva + kHookALength;
                ReadU32(image, rva + kHookAAreaLootDisp, plan.offsets.areaLoot);
                if (!CallTarget(image, rva + kHookAHasCall, target) || target != plan.helpers[kHelperHas])
                {
                    Fail(plan, kFeatureLoose, "%s", "hook A is not followed by a call of hasComponent (0x9CE180)");
                    looseOk = false;
                }
            }
        }

        // 9. Hook B and the gate.
        std::uint64_t skipB = 0, skipGate = 0, rangeSite = 0;
        {
            std::uint64_t rva = 0;
            if (FindOne(image, entry, kMagnetScan, kPatHookB, rva) != 1)
            {
                Fail(plan, kFeatureLoose, "%s", "hook B site (pattern 9b08) not found");
                looseOk = false;
            }
            else
            {
                const std::uint64_t site = rva + kHookBSite;
                rangeSite = rva - kRangeSize;
                CopySite(image, plan.sites[kSiteHookB], site, kHookBLength);
                plan.sites[kSiteHookB].writeLength = 9; // comiss (3) + ja rel32 (6)
                plan.sites[kSiteHookB].functionRoot = MinimapImage::FunctionRootRva(image, site);
                if (std::memcmp(plan.sites[kSiteHookB].vanilla, kHookBVanilla, sizeof(kHookBVanilla)) != 0)
                    Conflict(plan, "hook B bytes differ");
                JccTarget(image, site + 3, 0x87, skipB);
                plan.hookBContinue = site + kHookBLength;
                JccTarget(image, rva + kHookBGateJe, 0x84, skipGate);
                // The collect gate between hook B and canTake tests the magnet's saved
                // second argument. Hook B jumps past exactly these 13 bytes for an extended item, so
                // they must be that gate: the pattern fixes the opcodes, the slot must be the home
                // slot of dl in the prologue (rbp = entry rsp - 18h + disp, dl saved at entry
                // rsp + 10h), and step 12 checks that the je goes to the skip target.
                {
                    std::int32_t leaDisp = 0;
                    std::uint32_t slot = 0;
                    if (!ReadS32(image, entry + kEntryLeaRbpDisp, leaDisp) || leaDisp >= 0 ||
                        !ReadU32(image, plan.hookBContinue + 2, slot) ||
                        slot != static_cast<std::uint32_t>(-leaDisp) + 0x18 + 0x10)
                    {
                        Fail(plan, kFeatureLoose, "%s", "collect gate after hook B does not test the magnet's second argument");
                        looseOk = false;
                    }
                    else
                    {
                        plan.gateSlot = slot;
                        plan.hookBAfterGate = plan.hookBContinue + kHookBGateLength;
                    }
                }
            }
        }

        // 10. Hook N (after canTake), the take bytes.
        std::uint64_t skipN = 0;
        {
            // The canTake anchor is not unique. It must be right after the gate, so hook B skips
            // nothing else.
            MinimapImage::BytePattern pattern;
            MinimapImage::ParsePattern(kPatNear, pattern);
            const std::uint64_t rva = plan.hookBAfterGate;
            if (rva == 0 || !MinimapImage::MatchPatternAt(image, rva, pattern))
            {
                Fail(plan, kFeatureLoose, "%s", "canTake call right after the collect gate not found");
                looseOk = false;
            }
            else
            {
                const std::uint64_t site = rva + kNearSite;
                CopySite(image, plan.sites[kSiteHookN], site, kHookNLength);
                plan.sites[kSiteHookN].writeLength = 10; // comiss (4) + jbe rel32 (6)
                plan.sites[kSiteHookN].functionRoot = MinimapImage::FunctionRootRva(image, site);
                if (CallTarget(image, rva + kNearCanTakeCall, target))
                    plan.helpers[kHelperCanTake] = target;
                if (!CheckHelper(image, plan, kHelperCanTake, reason))
                {
                    Fail(plan, kFeatureLoose, "%s", reason);
                    looseOk = false;
                }
                JccTarget(image, rva + kNearSkipJe, 0x84, skipN);
                const std::uint8_t* take = image.At(site + kHookNLength, 7);
                std::uint32_t takeDisp = 0;
                ReadU32(image, site + kHookNLength + 3, takeDisp);
                if (std::memcmp(plan.sites[kSiteHookN].vanilla, kHookNVanilla, sizeof(kHookNVanilla)) != 0 || take == nullptr ||
                    std::memcmp(take, kNearTakeVanilla, sizeof(kNearTakeVanilla)) != 0)
                {
                    Conflict(plan, "hook N / take bytes differ");
                    looseOk = false;
                }
                else
                {
                    plan.offsets.lootEvent = takeDisp;
                    JccTarget(image, site + 4, 0x86, plan.nearPull);
                    plan.nearTake = site + kHookNLength;
                }
            }
        }

        // 11. Loot event allocation helpers, knowledge triggers, cleanup.
        {
            std::uint64_t rva = 0;
            if (FindOne(image, entry, kMagnetScan, kPatLootEvent, rva) != 1)
            {
                Fail(plan, kFeaturePass, "%s", "LootInteractionEvent allocation (0x2F52F3) not found");
                passOk = false;
            }
            else
            {
                if (plan.nearTake != 0 && rva != plan.nearTake + 7)
                {
                    Fail(plan, kFeaturePass, "%s", "loot event allocation is not right after the take");
                    passOk = false;
                }
                if (CallTarget(image, rva + kLootHandleCall, target))
                    plan.helpers[kHelperQueueHandle] = target;
                if (CallTarget(image, rva + kLootStorageCall, target))
                    plan.helpers[kHelperQueueStorage] = target;
                if (CallTarget(image, rva + kLootAllocCall, target))
                    plan.helpers[kHelperEventAlloc] = target;
            }
            if (FindOne(image, entry, kMagnetScan, kPatKnowledge, rva) != 1)
            {
                Fail(plan, kFeaturePass, "%s", "loot event fields / knowledge list (0x2F535F) not found");
                passOk = false;
            }
            else
            {
                ReadU32(image, rva + kKnowledgeDisp, plan.offsets.knowledgeTrigger);
                if (CallTarget(image, rva + kKnowledgeCall, target))
                    plan.helpers[kHelperKnowledge] = target;
            }
            if (FindOne(image, entry, kMagnetScan + 0x400, kPatCleanup, rva) != 1)
            {
                Fail(plan, kFeaturePass, "%s", "result list release after the loop (0x2F57C1) not found");
                passOk = false;
            }
            else
            {
                plan.sites[kSiteListRelease].rva = rva;
                plan.sites[kSiteListRelease].functionRoot = MinimapImage::FunctionRootRva(image, rva);
                std::uint32_t disp = 0;
                ReadU32(image, rva + kCleanupListDisp, disp);
                if (listFrame == 0 || disp != listFrame)
                {
                    Fail(plan, kFeaturePass, "%s", "list release uses a different list than the query");
                    passOk = false;
                }
                if (CallTarget(image, rva + kCleanupCall, target))
                    plan.helpers[kHelperListCleanup] = target;
                if (!CheckHelper(image, plan, kHelperListCleanup, reason))
                {
                    Fail(plan, kFeaturePass, "%s", reason);
                    passOk = false;
                }
            }
        }

        // 11b. Where the gate's argument comes from. A rule the game adds there must not be skipped.
        {
            const std::uint64_t cleanup = plan.sites[kSiteListRelease].rva;
            const char* problem = CheckGateArgument(image, plan.magnetCallSite, rangeSite,
                cleanup > kReachBitSize ? cleanup - kReachBitSize : 0, plan);
            if (problem != nullptr)
            {
                Fail(plan, kFeatureLoose, "the collect gate's argument is not the expected one: %s", problem);
                looseOk = false;
            }
        }

        // 11c. The template GUID offset. Bait (rows 1 and 2) and the pass's tables depend on it.
        {
            std::uint64_t getter = 0;
            const std::size_t count = FindOne(image, textStart, static_cast<std::size_t>(textSize), kPatEntityGuid, getter);
            const std::uint8_t* disp = count == 1 ? image.At(getter + kEntityGuidDisp8, 1) : nullptr;
            if (disp == nullptr || disp[0] != kEntityGuidOffset || !IsCallableStart(image, getter))
            {
                Fail(plan, kFeatureLoose, "%s", "template GUID getter (0x9C6560) not found or reads another field");
                Fail(plan, kFeaturePass, "%s", "template GUID getter (0x9C6560) not found or reads another field");
                looseOk = passOk = false;
            }
        }

        // 11d. The pickup data. For rows 1 and 2, the check must lie between hooks A and B, so it
        // runs for extended items too. Row 3 only needs the two components (15b).
        std::uint64_t pickupSite = 0;
        const char* pickupProblem = CheckPickup(image, plan, skipLoop, pickupSite);
        const bool pickupBetween = plan.hookAContinue != 0 && pickupSite > plan.hookAContinue && pickupSite < plan.sites[kSiteHookB].rva;
        if (pickupProblem != nullptr || !pickupBetween)
        {
            Fail(plan, kFeatureLoose, "%s",
                pickupProblem != nullptr ? pickupProblem : "the pickup data check (0x2F513B) is not between hooks A and B");
            looseOk = false;
        }

        // 12. Skip targets agree (loop, A, B, gate, N).
        plan.skipTarget = skipLoop;
        if (looseOk && (skipLoop == 0 || skipA != skipLoop || skipB != skipLoop || skipGate != skipLoop || skipN != skipLoop))
        {
            Fail(plan, kFeatureLoose, "%s", "skip targets of the loop, hooks A/B and canTake differ");
            looseOk = false;
        }
        for (int s : { kSiteQueryList, kSiteListRelease })
        {
            if (plan.sites[s].rva != 0 && plan.sites[s].functionRoot != entry)
            {
                Fail(plan, kFeaturePass, "%s", "a result-list anchor is not inside the magnet function (.pdata root)");
                passOk = false;
            }
        }
        for (int s : { kSiteBox, kSiteHookA, kSiteHookB, kSiteHookN })
        {
            if (plan.sites[s].rva != 0 && plan.sites[s].functionRoot != entry)
            {
                Fail(plan, kFeatureLoose, "%s", "a loose-item site is not inside the magnet function (.pdata root)");
                looseOk = false;
            }
        }
        if (plan.nearTake == 0 || plan.nearPull == 0 || plan.hookAContinue == 0 || plan.hookBContinue == 0 ||
            plan.hookBAfterGate == 0)
            looseOk = false;

        // 13. Global helpers: accept allocator, time, accept queue offset.
        {
            std::uint64_t rva = 0;
            if (FindOne(image, textStart, static_cast<std::size_t>(textSize), kPatAccept, rva) != 1 ||
                !IsCallableStart(image, rva))
            {
                Fail(plan, kFeaturePass, "%s", "AcceptOfferedInteractionEvent allocator (a130) not found");
                passOk = false;
            }
            else
            {
                plan.helpers[kHelperAcceptAlloc] = rva;
                std::uint64_t h = 0, s = 0, a = 0;
                if (!CallTarget(image, rva + kAcceptHandleCall, h) || !CallTarget(image, rva + kAcceptStorageCall, s) ||
                    !JmpTarget(image, rva + kAcceptAllocJmp, a) || h != plan.helpers[kHelperQueueHandle] ||
                    s != plan.helpers[kHelperQueueStorage] || a != plan.helpers[kHelperEventAlloc])
                {
                    Fail(plan, kFeaturePass, "%s", "accept allocator helpers disagree with the loot event helpers");
                    passOk = false;
                }
            }
            std::uint64_t matches[4] = {};
            const std::size_t count = MinimapImage::FindPatternRvas(image, textStart, static_cast<std::size_t>(textSize), kPatTime, matches, 4);
            std::uint64_t timeFn = 0;
            bool agree = count >= 1 && count <= 4;
            for (std::size_t i = 0; agree && i < count; ++i)
            {
                std::uint64_t t = 0, p = 0;
                agree = CallTarget(image, matches[i] + kTimeCall, t) && CallTarget(image, matches[i] + kTimePlayerCall, p) &&
                    (timeFn == 0 || t == timeFn) && p == plan.helpers[kHelperPlayerId];
                timeFn = t;
            }
            if (!agree)
            {
                Fail(plan, kFeaturePass, "%s", "event time helper (a218) not resolved or disagrees");
                passOk = false;
            }
            else
                plan.helpers[kHelperTime] = timeFn;
            // Optional cross-check of the accept queue offset (0x2CEC22).
            if (count >= 1)
            {
                std::uint64_t use = 0;
                if (FindOne(image, matches[0], 0x40, kPatAcceptUse, use) == 1)
                {
                    std::uint32_t disp = 0;
                    std::uint64_t callee = 0;
                    if (ReadU32(image, use + 3, disp) && CallTarget(image, use + 7, callee) &&
                        callee == plan.helpers[kHelperAcceptAlloc])
                        plan.offsets.acceptEvent = disp;
                }
            }
        }

        // 14. Every helper is a primary function start with the known code. The pass needs all of
        // them, the loose items only those that read an entity.
        for (int i = 0; i < kHelperCount; ++i)
        {
            if (CheckHelper(image, plan, i, reason))
            {
                ++plan.helpersResolved;
                continue;
            }
            Fail(plan, kFeaturePass, "%s", reason);
            passOk = false;
            if (i == kHelperGetComponent || i == kHelperLookup || i == kHelperStatic || i == kHelperHas)
            {
                Fail(plan, kFeatureLoose, "%s", reason);
                looseOk = false;
            }
        }

        // 14b. World identity in the job frame: tick and simulation, from the bodies of two helpers
        // the magnet itself calls. Optional: without them an identity is never kept without fresh
        // proof (IdentifyLocalPlayer, LocalEvidence::worldTracked).
        {
            MinimapImage::BytePattern tickPattern, simPattern;
            MinimapImage::ParsePattern(kPatTick, tickPattern);
            MinimapImage::ParsePattern(kPatSim, simPattern);
            const std::uint64_t time = plan.helpers[kHelperTime];
            const std::uint64_t lookup = plan.helpers[kHelperLookup];
            if (time != 0 && lookup != 0 && MinimapImage::MatchPatternAt(image, time, tickPattern) &&
                MinimapImage::MatchPatternAt(image, lookup, simPattern))
            {
                const std::uint8_t* tick = image.At(time + kTickDisp8, 1);
                const std::uint8_t* sim = image.At(lookup + kSimDisp8, 1);
                if (tick != nullptr && sim != nullptr && tick[0] < 0x80 && sim[0] < 0x80 && (tick[0] & 3) == 0 && (sim[0] & 7) == 0)
                {
                    plan.frameTick = tick[0];
                    plan.frameSim = sim[0];
                    plan.worldTracking = true;
                }
            }
        }

        // 15. Record offsets by descriptor slot name, anchored at EntityGrid.
        {
            const std::uint32_t gridIndexOffset = RecordOffsetForName(image, plan.systemDescriptor, 0, "ecs::EntityGrid");
            const std::uint32_t base = plan.offsets.entityGrid >= gridIndexOffset && plan.offsets.entityGrid != 0
                ? plan.offsets.entityGrid - gridIndexOffset : 0;
            struct Expect { const char* name; std::uint32_t* field; bool fromCode; std::uint32_t feature; };
            RecordOffsets& o = plan.offsets;
            Expect expects[] = {
                { "ecs::EntityGrid", &o.entityGrid, true, kFeaturePass },
                { "InteractionLock", &o.interactionLock, false, kFeatureLock },
                { "MovementColliderConfig", &o.movementColliderCfg, true, kFeatureLoose },
                { "AreaLoot", &o.areaLoot, true, kFeatureLoose },
                { "AreaLootOverride", &o.areaLootOverride, true, kFeatureLoose },
                { "CurrentTransform", &o.currentTransform, true, kFeaturePass },
                { "DespawnLink", &o.despawnLink, false, kFeatureLoose },
                { "DynamicInteractionLock", &o.dynInteractionLock, false, kFeatureLock },
                { "InteractionOfferRuntime", &o.offer, false, kFeaturePass },
                { "KnowledgeTrigger", &o.knowledgeTrigger, true, kFeaturePass },
                { "RuntimePickupItem", &o.pickupItemStatic, true, kFeatureLoose },
                { "DynamicRuntimePickupItem", &o.pickupItemDynamic, true, kFeatureLoose },
                { "Velocity", &o.velocity, false, kFeatureLoose },
                { "Actor", &o.actor, false, kFeatureLoose },
                { "Inventory", &o.inventory, false, kFeatureLoose },
                { "AcceptOfferedInteractionEvent", &o.acceptEvent, o.acceptEvent != 0, kFeaturePass },
                { "InventoryFull", &o.inventoryFull, false, kFeaturePass },
                { "LootInteractionEvent", &o.lootEvent, o.lootEvent != 0, kFeaturePass },
            };
            bool lockOk = true;
            for (const Expect& e : expects)
            {
                const std::uint32_t byName = base != 0 ? RecordOffsetForName(image, plan.systemDescriptor, base, e.name) : 0;
                bool ok = byName != 0;
                if (ok && e.fromCode)
                    ok = *e.field == byName;
                if (ok)
                    *e.field = byName;
                if (!ok)
                {
                    char detail[160];
                    char found[96] = {};
                    if (*e.field != 0)
                        RecordNameForOffset(image, plan.systemDescriptor, base, *e.field, found, sizeof(found));
                    std::snprintf(detail, sizeof(detail), "%s (code 0x%X, name 0x%X, slot name '%s')", e.name, *e.field, byName, found);
                    Fail(plan, e.feature, "record offset %s", detail);
                    if (e.feature == kFeatureLoose)
                        looseOk = false;
                    else if (e.feature == kFeatureLock)
                        lockOk = false;
                    else
                        passOk = false;
                }
            }
            // The pass needs Inventory too: its main query names that type, and the box query
            // faults on a type the world does not know.
            if (o.inventory == 0)
            {
                Fail(plan, kFeaturePass, "record offset %s", "Inventory (not a component of the magnet's system)");
                passOk = false;
            }
            // Velocity, DespawnLink and Actor are not used by any code anchor: require that they sit
            // where the contiguous random-access lists put them next to the anchored slots. The
            // Actor list follows the one that ends with Velocity.
            if (o.velocity == 0 || o.despawnLink == 0 || o.despawnLink != o.currentTransform + 8 ||
                o.velocity != o.areaLoot + 14 * 8 || o.actor != o.velocity + 8)
            {
                char detail[96];
                std::snprintf(detail, sizeof(detail), "DespawnLink 0x%X Velocity 0x%X Actor 0x%X", o.despawnLink, o.velocity, o.actor);
                Fail(plan, kFeatureLoose, "record offsets not adjacent to the anchored slots: %s", detail);
                looseOk = false;
            }
            const FieldCheck lockFields[] = { { "requiredItem", kLockItem }, { "requiredPermission", kLockPermission },
                { "enableWaterLock", kLockWater }, { "enableToggleLock", kLockToggle }, { "enableBuffLock", kLockBuff },
                { "enableDaytimeLock", kLockDaytime } };
            const FieldCheck dynLockFields[] = { { "itemUsed", kLockItemUsed } };
            if (!CheckType(image, "keen::ecs::InteractionLock", 0x100, lockFields, 6) ||
                !CheckType(image, "keen::ecs::DynamicInteractionLock", 2, dynLockFields, 1))
            {
                Fail(plan, kFeatureLock, "%s", "InteractionLock or DynamicInteractionLock has another layout");
                lockOk = false;
            }
            if (lockOk)
                plan.okFeatures |= kFeatureLock;
            else
                plan.failedFeatures |= kFeatureLock;

            // 15a. The local player's rights: without them, the pass sends nothing. No hook skips the
            // magnet's own test of them, so that one only helps to tell why an item was not taken.
            std::uint32_t slot = 0;
            const char* rightsProblem = CheckRights(image, plan, textStart, static_cast<std::size_t>(textSize),
                base != 0 ? RecordOffsetForName(image, plan.systemDescriptor, base, "BasicPlayerInfos") : 0, slot);
            if (rightsProblem != nullptr)
            {
                Fail(plan, kFeaturePass, "%s", rightsProblem);
                passOk = false;
            }
            plan.rightsTest = rightsProblem == nullptr && CheckRightsTest(image, plan, slot, pickupSite, skipLoop);
        }

        // 15b. What rows 3 and 4 check before each of their events. A problem here turns off only the
        // row that needs the check. Nothing here depends on whether the loose items resolved.
        {
            std::uint64_t actorState = 0;
            bool lockKnown = false;
            CheckRoll(image, actorState, lockKnown);
            const bool offerOk = CheckOffer(image);

            RecordOffsets& o = plan.offsets;
            const std::uint32_t gridIndexOffset = RecordOffsetForName(image, plan.systemDescriptor, 0, "ecs::EntityGrid");
            const std::uint32_t base = o.entityGrid > gridIndexOffset ? o.entityGrid - gridIndexOffset : 0;
            const auto byName = [&](const char* name) {
                return base != 0 ? RecordOffsetForName(image, plan.systemDescriptor, base, name) : 0u;
            };
            const std::uint32_t inventory = byName("Inventory"), setup = byName("InventorySetup"),
                fixed = byName("RuntimePickupItem"), live = byName("DynamicRuntimePickupItem"), actor = byName("Actor");
            std::uint64_t rva = 0;
            std::uint32_t codeSetup = 0, codeInventory = 0;
            std::int32_t setupSlot = 0, inventorySlot = 0;
            const bool anchored = FindInMagnet(image, entry, kPatList, rva) &&
                ReadU32(image, rva + kInventorySetupDisp, codeSetup) && ReadS32(image, rva + kInventorySetupSlot, setupSlot) &&
                ReadU32(image, rva + kInventoryDisp, codeInventory) && ReadS32(image, rva + kInventorySlot, inventorySlot) &&
                inventorySlot == setupSlot + 8;
            const FieldCheck setupFields[] = { { "isInitialized", kSetupInitialized } };

            plan.helpers[kHelperActorState] = actorState;
            const bool actorStateOk = CheckHelper(image, plan, kHelperActorState, reason);
            const char* problem = nullptr;
            if (!anchored || inventory == 0 || setup == 0 || codeSetup != setup || codeInventory != inventory || o.inventory != inventory)
                problem = "Inventory/InventorySetup: the code at 0x2F4B4B and the slot names disagree";
            else if (pickupProblem != nullptr)
                problem = pickupProblem;
            else if (fixed == 0 || live == 0 || o.pickupItemStatic != fixed || o.pickupItemDynamic != live)
                problem = "RuntimePickupItem/DynamicRuntimePickupItem: the code at 0x2F513B and the slot names disagree";
            else if (actor == 0 || (o.actor != 0 && o.actor != actor))
                problem = "record offset of Actor not found";
            else if (!CheckType(image, "keen::ecs::InventorySetup", 0x54, setupFields, 1))
                problem = "InventorySetup has another layout";
            else if (actorState == 0)
                problem = "the random roll (0x40F651) tests another actor state than Dead";
            else if (!actorStateOk)
                problem = reason;
            else if (!offerOk)
                problem = "InteractionOfferRuntime has another layout";
            if (problem == nullptr)
            {
                o.inventorySetup = setup;
                o.actor = actor;
                plan.okFeatures |= kFeatureBody;
            }
            else
            {
                plan.helpers[kHelperActorState] = 0;
                Fail(plan, kFeatureBody, "%s", problem);
            }

            plan.sceneIds = CheckSceneIds(image, textStart, static_cast<std::size_t>(textSize));
            if (!lockKnown)
                Fail(plan, kFeatureRoll, "%s", "the random roll (0x40FBD2) does not add the known RandomLootLock");
            else if (!offerOk)
                Fail(plan, kFeatureRoll, "%s", "InteractionOfferRuntime has another layout");
            else if (!plan.sceneIds)
                Fail(plan, kFeatureRoll, "%s", "the ids of entities placed in the world (0x9D915C) have another layout");
            else
                plan.okFeatures |= kFeatureRoll;

            const FieldCheck inventoryFields[] = { { "slots", 0 } };
            const FieldCheck stackFields[] = { { "id", 0 }, { "data", 4 } };
            const FieldCheck dataFields[] = { { "count", 0 } };
            plan.slotLayout = inventory != 0 && o.inventory == inventory &&
                CheckType(image, "keen::ecs::Inventory", kSlotCount * kSlotSize, inventoryFields, 1) &&
                CheckType(image, "keen::ItemStack", kSlotSize, stackFields, 2) &&
                CheckType(image, "keen::ItemData", kSlotSize - 4, dataFields, 1);
        }

        // 16. Prompt byte (optional).
        {
            std::uint64_t rva = 0;
            if (FindOne(image, textStart, static_cast<std::size_t>(textSize), kPatPrompt, rva) != 1)
                Fail(plan, kFeaturePrompt, "%s", "HUD prompt pattern 9d28 not unique");
            else
            {
                const std::uint64_t site = rva + kPromptSite;
                CopySite(image, plan.sites[kSitePrompt], site, 1);
                plan.sites[kSitePrompt].writeLength = 1;
                plan.hudFunction = MinimapImage::FunctionRootRva(image, site);
                plan.sites[kSitePrompt].functionRoot = plan.hudFunction;
                const std::uint8_t value = plan.sites[kSitePrompt].vanilla[0];
                if ((value != 0x74 && value != 0xEB) || plan.hudFunction == 0 || plan.hudFunction == plan.magnet)
                    Fail(plan, kFeaturePrompt, "%s", "HUD prompt byte is neither 74 nor EB, or no function root");
                else
                    plan.okFeatures |= kFeaturePrompt;
            }
        }

        if (looseOk)
            plan.okFeatures |= kFeatureLoose;
        else
        {
            plan.failedFeatures |= kFeatureLoose;
            plan.hookBAfterGate = 0; // nothing may skip the gate
        }
        if (passOk)
            plan.okFeatures |= kFeaturePass;
        else
            plan.failedFeatures |= kFeaturePass;
        if (plan.conflict)
            plan.okFeatures &= kFeatureEntry; // nothing may be installed next to another mod's patches

        if (looseOk && !plan.conflict)
        {
            plan.raySites = ResolveRaySites(image, plan);
            plan.partialSite = ResolvePartialSite(image, textStart, static_cast<std::size_t>(textSize), plan);
        }

        for (int i = 0; i < kSiteCount; ++i)
            if (plan.sites[i].rva != 0)
                ++plan.sitesResolved;
    }
}
