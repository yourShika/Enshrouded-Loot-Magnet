#pragma once

// Pure site and helper resolution for the loot mod (docs/loot-menu.md 2.0, 2.0.1, 2.1, 2.2.2).
// Everything here works on a MinimapImage::ImageView only, so the same code runs in process
// (CurrentProcessImage) and offline against the exe copy (tests/loot_core_test.cpp).
//
// Rules:
//   - every site is found by an anchor pattern that does not cover the bytes another mod
//     (AutolootCoop) is known to patch, then its vanilla opcode bytes are compared;
//   - anchor not found / not unique                  -> the feature fails (reason 2),
//   - anchor found but the vanilla bytes differ      -> conflict (reason 3, all rows),
//   - rel32/disp32 fields are checked semantically (targets, constants), not byte for byte;
//   - the game's functions that the mod calls or relies on must have the known code, too: other code
//     fails the features that need the function, and the message names it.
// RVAs in comments and failure messages are build 27054636 (image base 0x140000000). This
// version targets its hotfix 27063612, where the helpers from 0x816700 up are 0x90 lower
// (docs/loot-menu.md 9.15). They appear only in comments, logs and tests.

#include "rework/exe_image.h"

#include <cstddef>
#include <cstdint>

namespace LootPlan
{
    // Feature groups used for fail-closed decisions.
    enum Feature : std::uint32_t
    {
        kFeatureEntry = 1u << 0,   // magnet entry hook: every row
        kFeatureLoose = 1u << 1,   // box + hooks A, B, N: rows 1 (loose part) and 2
        kFeaturePass = 1u << 2,    // queries, events, offsets, rights: rows 3, 4 and the plants of row 1
        kFeatureLock = 1u << 3,    // InteractionLock offsets and layout: row 4
        kFeaturePrompt = 1u << 4,  // optional "Hold E" byte
        kFeatureBody = 1u << 5,    // what is checked before every event for a body: row 3
        kFeatureRoll = 1u << 6,    // the RandomLootLock query and the entity ids: row 4
    };
    constexpr int kFeatureCount = 7;

    enum SiteId : int
    {
        kSiteEntry = 0,   // 0x2F4960, 12 stolen bytes
        kSiteBox,         // 0x2F49C3, disp32 of movss xmm5,[7.0]
        kSiteHookA,       // 0x2F4F1B, 22 bytes
        kSiteHookB,       // 0x2F52B8, 9 bytes
        kSiteHookN,       // 0x2F52E2, 10 bytes
        kSitePrompt,      // 0x2BE71B, 1 byte (74 or EB)
        kSitePatchedCount,
        kSiteQueryList = kSitePatchedCount, // 0x2F4B4B result list construction (anchor, not patched)
        kSiteListRelease, // 0x2F57C1 result list release (anchor, not patched)
        kSiteCount        // 8: the "sites=8/8" of the status line

    };

    // Patched too, but not counted above: without one of them only its own function is off.
    enum ExtraSiteId : int
    {
        kExtraRayPlayer = 0, // 0x2F51B8 (27410447), disp32 of addss xmm1,[0.25]: height of the sight ray at the player
        kExtraRayItem,       // 0x2F51E8, disp32 of addss xmm4,[0.25]: ... and at the item
        kExtraPartial,       // 0x2C5341, movzx eax,[rbx+10Eh] in canTake: the amount that is compared with what doesn't fit
        kExtraCount
    };

    struct Site
    {
        std::uint64_t rva = 0;
        std::uint8_t length = 0;       // replaced instructions (what the stub replays / continues after)
        std::uint8_t writeLength = 0;  // bytes actually written: the 5-byte jmp plus the rest of the
                                       // instruction it overlaps; later instructions stay intact (dead)
        std::uint8_t vanilla[24] = {}; // exact bytes found (offline: vanilla image)
        std::uint64_t functionRoot = 0;
    };

    enum HelperId : int
    {
        kHelperQuery = 0,      // 0x9E5000 box query(world, list*, grid, aabb*, typeHash, u8 0)
        kHelperLookup,         // 0x9B8D10 entity(world, id)
        kHelperGetComponent,   // 0x9C5C80 getComponent(out, entity, accessor) -> *out = data
        kHelperPlayerId,       // 0x9C6120 playerId(world, out) -> u32*
        kHelperTime,           // 0x9CB500 time(world, out) -> u64*
        kHelperAcceptAlloc,    // 0x2C32C0 AcceptOfferedInteractionEvent alloc(queue)
        kHelperQueueHandle,    // 0x9C9EA0 u16 handle(queue)
        kHelperQueueStorage,   // 0x9CBAB0 storage(queue)
        kHelperEventAlloc,     // 0x967BB0 alloc(storage, hash, size, handle)
        kHelperKnowledge,      // 0x21B8B0 knowledge(&{buf,cap}, world, accessor, entity)
        kHelperIsRemote,       // 0x9D7B30 bool isRemote(world)
        kHelperStatic,         // 0x9C63E0 static/template component(entity, accessor)
        kHelperHas,            // 0x9CE180 bool hasComponent(entity, accessor)
        kHelperCount,
        kHelperListAllocFn = kHelperCount, // 0x2B1A70 growth allocator stored in the result list
        kHelperListCleanup,    // 0x2B60A0 list release(list, 0, 0)
        kHelperCanTake,        // 0x2C5040 inventory fit check (logged only)
        kHelperActorState,     // 0x220960 bool hasState(actor, state): the random roll's own "is it dead" test
        kHelperTotal
    };

    // Iterator-record offsets of player_control_action_sequence (resolved by descriptor slot
    // name and cross-checked against code anchors).
    struct RecordOffsets
    {
        std::uint32_t basicPlayerInfos = 0;    // 0x3C8 BasicPlayerInfos (resource: the rights)
        std::uint32_t entityGrid = 0;          // 0x408 ecs::EntityGrid
        std::uint32_t interactionLock = 0;     // 0x458 InteractionLock (static)
        std::uint32_t movementColliderCfg = 0; // 0x460 MovementColliderConfig (static)
        std::uint32_t pickupItemStatic = 0;    // 0x468 RuntimePickupItem (static)
        std::uint32_t areaLoot = 0;            // 0x470 AreaLoot
        std::uint32_t areaLootOverride = 0;    // 0x478 AreaLootOverride
        std::uint32_t currentTransform = 0;    // 0x480 CurrentTransform
        std::uint32_t despawnLink = 0;         // 0x488 DespawnLink
        std::uint32_t dynInteractionLock = 0;  // 0x498 DynamicInteractionLock
        std::uint32_t offer = 0;               // 0x4A0 InteractionOfferRuntime
        std::uint32_t knowledgeTrigger = 0;    // 0x4B0 KnowledgeTrigger
        std::uint32_t pickupItemDynamic = 0;   // 0x4D0 DynamicRuntimePickupItem
        std::uint32_t velocity = 0;            // 0x4E0 Velocity
        std::uint32_t actor = 0;               // 0x4E8 Actor
        std::uint32_t inventory = 0;           // 0x510 Inventory
        std::uint32_t inventorySetup = 0;      // 0x520 InventorySetup
        std::uint32_t acceptEvent = 0;         // 0x550 AcceptOfferedInteractionEvent
        std::uint32_t inventoryFull = 0;       // 0x560 InventoryFull
        std::uint32_t lootEvent = 0;           // 0x568 LootInteractionEvent
        std::uint32_t playerOptions = 0;       // 0x80 the player's own settings, as sent by the client
        std::uint32_t autoCollect = 0;         // 0x5B8 in them: u16, kAutoCollectBit
        std::uint32_t keyInput = 0;            // 0x2F8 first argument of Plan::keyHeld
    };

    // Layout of the magnet's on-stack query result list (0x2F4B4B..0x2F4C38), relative to the list.
    struct ListLayout
    {
        std::uint32_t dataOffset = 0;      // +0x00 data pointer (initially the inline storage)
        std::uint32_t countOffset = 0;     // +0x08
        std::uint32_t capacityOffset = 0;  // +0x10
        std::uint32_t allocFnOffset = 0;   // +0x18
        std::uint32_t zeroOffset = 0;      // +0x20
        std::uint32_t inlineOffset = 0;    // +0x28
        std::uint32_t inlineCapacity = 0;  // 0x20 entries of 16 bytes
        std::uint32_t frameOffset = 0;     // rbp+0x2A0 in the magnet (cleanup must use the same)
    };

    // *(entity + 0x28) points at the 16 bytes of the entity's template GUID. Compiled in, so the
    // plan compares it with the game's own getter (0x9C6560): with a wrong offset no thrown bait
    // would be recognised, and it would be collected like a mined drop.
    constexpr std::uint32_t kEntityGuidOffset = 0x28;

    // Component fields the pass reads. Compiled in, so the plan compares them with the game's own
    // type data (name, hash, size and field offsets).
    constexpr std::uint32_t kOfferOwner = 0x18;        // lastAcceptData: player id
    constexpr std::uint32_t kOfferAcceptedId = 0x24;   // ... and the accepted offer id
    constexpr std::uint32_t kOfferId = 0x28;           // InteractionOfferRuntime.offerId
    constexpr std::uint32_t kOfferIsOffered = 0x2D;
    constexpr std::uint32_t kOfferIsDisabled = 0x2E;   // not "empty" (docs/loot-menu.md 9.10)
    constexpr std::uint32_t kSetupInitialized = 0x53;  // InventorySetup.isInitialized
    constexpr std::uint32_t kLockItem = 0x10;          // InteractionLock.requiredItem
    constexpr std::uint32_t kLockPermission = 0x14;    // requiredPermission, rights as below
    constexpr std::uint32_t kLockWater = 0x19;         // enableWaterLock, and so on
    constexpr std::uint32_t kLockToggle = 0x3C;
    constexpr std::uint32_t kLockBuff = 0x64;
    constexpr std::uint32_t kLockDaytime = 0xA0;
    constexpr std::uint32_t kLockItemUsed = 1;         // DynamicInteractionLock.itemUsed
    constexpr std::uint32_t kSlotCount = 8;            // Inventory.slots
    constexpr std::uint32_t kSlotSize = 12;            // ItemStack: u32 id, u32 count, u32 instance
    constexpr std::uint8_t kActorStateDead = 7;        // ActorState "Dead"

    // Ids of entities placed in the world: bit 31, part of the world (11 bits), how often it was
    // loaded (mod 4, bits 18 and 19), index (18 bits). Loaded again, such an entity has the same
    // id except for the load count. Also checked by the plan. Spawned ones get theirs from a
    // counter (0x98F113).
    constexpr std::uint32_t kSceneIdBit = 0x80000000u;
    constexpr std::uint32_t kSceneIdKey = 0xFFF3FFFFu; // what stays the same

    // The game's option "auto-collect loose loot", and the interact key for Plan::keyHeld.
    constexpr std::uint16_t kAutoCollectBit = 0x1000;
    constexpr std::uint8_t kInteractKey = 8;

    // Rights of a player: bits of keen::PlayerPermissions.
    constexpr std::uint8_t kRightAccessInventories = 0x02;
    constexpr std::uint8_t kRightEditBase = 0x04;
    constexpr std::uint8_t kRightEditWorld = 0x08;

    constexpr std::uint32_t kHashRuntimePickupItem = 0x334F689A;
    constexpr std::uint32_t kHashInventory = 0xB19528A9;
    constexpr std::uint32_t kHashDestroyOnLoot = 0x6158772C;
    constexpr std::uint32_t kHashDisableColliderModeChanges = 0x761CCA43;
    constexpr std::uint32_t kHashRandomLootLock = 0x53F8DF2D;
    constexpr std::uint32_t kHashLootInteractionEvent = 0x730AB56D;
    constexpr std::uint32_t kHashAcceptOfferedInteractionEvent = 0x82E404B2;

    // FNV-1a 32 of "keen::ecs::<Name>" (component and event type hashes).
    constexpr std::uint32_t Fnv1a32(const char* text, std::uint32_t hash = 0x811C9DC5u)
    {
        return *text == 0 ? hash : Fnv1a32(text + 1, (hash ^ static_cast<std::uint8_t>(*text)) * 0x01000193u);
    }

    constexpr std::size_t kMaxMessage = 240;

    struct Plan
    {
        std::uint32_t okFeatures = 0;        // Feature bits that resolved
        std::uint32_t failedFeatures = 0;    // Feature bits that failed (reason 2)
        bool conflict = false;               // vanilla bytes differ (reason 3, all rows)
        char conflictMessage[kMaxMessage] = {};
        char failMessage[kFeatureCount][kMaxMessage] = {}; // per Feature bit index, first failure

        std::uint64_t systemFunction = 0;    // 0x2DFC40 player_control_action_sequence
        std::uint64_t systemDescriptor = 0;  // 0x1E584B0
        std::uint64_t magnet = 0;            // 0x2F4960
        std::uint64_t magnetCallSite = 0;    // 0x2E146E
        std::uint64_t hudFunction = 0;       // 0x2BB1F0 (root of the prompt site)

        Site sites[kSiteCount];
        Site extras[kExtraCount];
        bool raySites = false;               // both ray sites
        bool partialSite = false;
        std::uint64_t rayConstant = 0;       // 0x140295C (0.25, never edited)
        std::uint64_t helpers[kHelperTotal] = {};

        std::uint64_t skipTarget = 0;        // 0x2F56BA (A, B, N and the loop agree)
        std::uint64_t hookAContinue = 0;     // 0x2F4F31
        std::uint64_t hookBContinue = 0;     // 0x2F52C1 (the collect gate: cmp byte [rbp+5C8h],0; je skip)
        std::uint64_t hookBAfterGate = 0;    // 0x2F52CE (behind the gate: canTake, hook N)
        std::uint32_t gateSlot = 0;          // 0x5C8: rbp offset of the saved second argument (dl)
        std::uint64_t gateHelper = 0;        // 0x2C2540: computes that argument (body checked)
        std::uint64_t keyHeld = 0;           // 0x47F890: bool held(input, key 8), of the gate helper and the magnet
        std::uint64_t nearTake = 0;          // 0x2F52EC
        std::uint64_t nearPull = 0;          // 0x2F5393
        std::uint64_t boxConstant = 0;       // 0x1405BCC (7.0, never edited)
        std::uint64_t pickupHashGlobal = 0;  // 0x155A838 (RuntimePickupItem hash, read-only)
        float positionScale = 0.0f;          // [0x140165C] = 2^-32
        float nearRange = 0.0f;              // xmm12 = 0.5
        float holdRange = 0.0f;              // xmm13 = 3.5
        float passiveRange = 0.0f;           // xmm14 = 1.75
        std::uint32_t playerPosOffset = 0;   // record+0x28 -> int64[3]

        // Job frame of the running system (frame = *ctx, ctx = *record; ctx itself is a stack
        // object of the job and says nothing about the world). Decoded from code bytes.
        std::uint32_t frameRole = 0;         // 0xA1: 0 = server world, 1 = client prediction (required)
        std::uint32_t frameTick = 0;         // 0x6C: u32 simulation tick (only rises within one world)
        std::uint32_t frameSim = 0;          // 0x30: the simulation (fixed place inside its world object)
        bool worldTracking = false;          // frameTick and frameSim decoded

        std::uint64_t pickupResolver = 0;    // 0x3BB9B0: reads what an entity picks up as (body checked)
        std::uint64_t rightsHelper = 0;      // 0x3BD4E0: u8* rights(u8* out, player id, BasicPlayerInfos), 0 = pass off
        bool rightsTest = false;             // the magnet's own test of these rights is the known one (quick retries and the log)
        bool slotLayout = false;             // Inventory slots as expected (only for the results in the log)
        bool sceneIds = false;               // kSceneIdBit and kSceneIdKey (row 4, and placed corpses in row 3)

        RecordOffsets offsets;
        ListLayout list;

        int sitesResolved = 0;               // of kSiteCount
        int helpersResolved = 0;             // of kHelperCount

        bool Has(std::uint32_t features) const { return (okFeatures & features) == features; }
    };

    // Resolves everything. Never throws; failures are recorded in the plan.
    void ResolvePlan(const MinimapImage::ImageView& image, Plan& plan);

    // Descriptor RVA for a named ECS system ({char* name, size_t len, fn*}), 0 if not found.
    std::uint64_t FindNamedSystemDescriptorRva(const MinimapImage::ImageView& image, const char* name);

    // Record offset (iterator record) for a slot name of the system descriptor; 0 if absent.
    // baseOffset is the record offset of the first name of the +0x098 list.
    std::uint32_t RecordOffsetForName(const MinimapImage::ImageView& image, std::uint64_t descriptorRva,
        std::uint32_t baseOffset, const char* name);

    // Name of the descriptor slot that maps to a record offset ("" if none). out >= 96 chars.
    bool RecordNameForOffset(const MinimapImage::ImageView& image, std::uint64_t descriptorRva,
        std::uint32_t baseOffset, std::uint32_t offset, char* out, std::size_t outSize);

    // Entry index of the name list at descriptor + listOffset ({char*, length}[] and a count).
    bool DescriptorName(const MinimapImage::ImageView& image, std::uint64_t descriptorRva, std::uint32_t listOffset,
        std::uint32_t index, char* out, std::size_t outSize);

    // Root (primary) function through the in-process unwinder (RtlLookupFunctionEntry, chained
    // unwind info followed). 0 if unknown.
    std::uint64_t FunctionRootInProcess(std::uint64_t rva);

    // In-process gate for every patched site: the OS unwinder must agree with the plan.
    bool GateSitesInProcess(const Plan& plan, char* message, std::size_t messageSize);

    // Formats bytes as "F3 0F 5C C6 ..." (for log lines). Returns out.
    const char* FormatBytes(const std::uint8_t* bytes, std::size_t count, char* out, std::size_t outSize);
}
