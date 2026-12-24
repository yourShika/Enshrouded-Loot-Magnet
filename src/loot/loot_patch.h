#pragma once

// Near pages, stub assembly and verified code writes (docs/loot-menu.md 2.0 "Stub rules",
// 2.0.1, 2.1.1-2.1.5). AssembleStubs is pure (offline-testable with fake addresses); the
// Install*/Write* functions touch the running process.

#include "loot/loot_plan.h"

#include <cstddef>
#include <cstdint>

namespace LootPatch
{
    constexpr std::size_t kPageSize = 0x1000;

    // RW data page shared by the stubs (rip-relative) and the C side.
    struct StubData
    {
        volatile float boxSize;            // +0x00 F_box: 7.0 (vanilla) or max(7, Rext + 1)
        volatile std::uint8_t extActive;   // +0x04 g_extActiveByte
        std::uint8_t pad0[3];
        volatile std::uint32_t extThread;  // +0x08 g_extThreadId
        volatile std::uint32_t scratchId;  // +0x0C scratch slot {entityId, range}
        volatile float scratchRange;       // +0x10
        volatile std::uint32_t stage;      // +0x14 how far the item in the scratch slot came: 0 not to hook B, 1 hook B, 2 hook N
        volatile float rayPlayer;          // +0x18 heights of the next sight ray: 0.25 (vanilla), or one item's own
        volatile float rayItem;            // +0x1C
        // Per call and thread, so they also hold while two calls overlap:
        volatile long watched;             // +0x20 calls whose player has rules: stub N asks for every item
        volatile std::uint32_t partial;    // +0x24 thread whose call last left a stack that fits only in part
        volatile long wholeOnly[8];        // +0x28 threads in whose calls canTake wants whole stacks, 0 = free
        std::uint32_t pad1[2];
    };
    static_assert(sizeof(StubData) == 0x50, "StubData layout");
    constexpr float kRayVanilla = 0.25f;
    constexpr int kWatchSlots = 8;
    constexpr std::uint32_t kDataBox = 0x00;
    constexpr std::uint32_t kDataExt = 0x04;
    constexpr std::uint32_t kDataThread = 0x08;
    constexpr std::uint32_t kDataScratchId = 0x0C;
    constexpr std::uint32_t kDataScratchRange = 0x10;
    constexpr std::uint32_t kDataStage = 0x14;
    constexpr std::uint32_t kDataRayPlayer = 0x18;
    constexpr std::uint32_t kDataRayItem = 0x1C;
    constexpr std::uint32_t kDataWatched = 0x20;
    constexpr std::uint32_t kDataPartial = 0x24;
    constexpr std::uint32_t kDataWholeOnly = 0x28;

    // Code page layout.
    constexpr std::uint32_t kCodeEntryJump = 0x000;  // jmp [rip+0]; dq MagnetWrapper
    constexpr std::uint32_t kCodeTrampoline = 0x010; // 12 stolen bytes; jmp entry+12
    constexpr std::uint32_t kCodePointers = 0x030;   // dq ExtRangeA, dq HookN
    constexpr std::uint32_t kCodeStubA = 0x040;
    constexpr std::uint32_t kCodeStubB = 0x140;
    constexpr std::uint32_t kCodeStubN = 0x1C0;
    constexpr std::uint32_t kCodeStubPartial = 0x2C0;
    constexpr std::uint32_t kCodeUsed = 0x380;

    struct Addresses
    {
        std::uint64_t exeBase = 0;   // runtime base of the image the plan describes
        std::uint64_t codePage = 0;  // runtime address of the code page
        std::uint64_t dataPage = 0;  // runtime address of the StubData page
        std::uint64_t magnetWrapper = 0;
        std::uint64_t extRangeA = 0;
        std::uint64_t hookN = 0;
    };

    struct SitePatch
    {
        std::uint64_t rva = 0;
        std::uint8_t length = 0;
        std::uint8_t bytes[24] = {};
        std::uint8_t expected[24] = {}; // vanilla bytes, compared right before the write
    };

    struct Assembled
    {
        std::uint8_t code[kPageSize] = {};
        std::uint32_t codeSize = 0;
        SitePatch sites[LootPlan::kSitePatchedCount]; // entry, box, A, B, N (prompt is separate)
        SitePatch extras[LootPlan::kExtraCount]; // length 0 = not in the plan
        std::uint64_t trampoline = 0;  // runtime address of the trampoline
        std::uint32_t stubASize = 0, stubBSize = 0, stubNSize = 0, stubPartialSize = 0;
    };

    // rel32 reach between two runtime addresses (from = address after the instruction).
    bool Rel32Reachable(std::uint64_t from, std::uint64_t to);

    // Builds the code page and the site patches. Needs Plan::Has(kFeatureEntry); the loose-item
    // stubs are built only when withLoose is true. Returns false with a message on any range or
    // layout error (nothing is installed then).
    bool AssembleStubs(const LootPlan::Plan& plan, const Addresses& addresses, bool withLoose, Assembled& out,
        char* message, std::size_t messageSize);

    // ---- in-process ----

    // VirtualAlloc within +-1.8 GB of near (64 KB steps), committed, PAGE_READWRITE. 0 on failure.
    std::uint64_t AllocateNear(std::uint64_t nearAddress, std::size_t size);

    // VirtualProtect, compare expected (if not null), copy, restore, FlushInstructionCache.
    // 1 byte: plain store; aligned 4 bytes: interlocked; within one aligned qword: one interlocked
    // qword store; longer: "EB FE" spin head first, then the rest, then the real head (2-byte
    // interlocked stores), so no thread entering the site can see a partial jump. A thread already
    // between the two instructions a jump site overlaps is not protected by this: those sites are
    // written only through WriteSitesFrozen, with every other thread suspended and none of them
    // stopped inside a site (ThreadFreeze). With message == nullptr nothing is formatted (no CRT
    // call), so it may run while the other threads are suspended.
    bool WriteCode(std::uint64_t address, const std::uint8_t* bytes, std::size_t length, const std::uint8_t* expected,
        char* message, std::size_t messageSize);

    // ---- writing the jump sites with the other threads suspended (docs/loot-menu.md 9.8) ----

    // A written byte range. A thread whose instruction pointer lies strictly inside
    // (address, address + length) would resume in rewritten bytes; one at address itself runs the
    // new jump. None of the overlapped instructions is a call, so no return address points inside.
    struct CodeRange
    {
        std::uint64_t address = 0;
        std::uint32_t length = 0;
    };

    enum FreezeStatus : int
    {
        kFreezeOk = 0,      // every other thread is suspended and none is inside a range
        kFreezeBusy = 1,    // a thread is stopped inside a range: all resumed, try again later
        kFreezeFailed = 2,  // a thread could not be suspended or read, or the list overflowed: all resumed
    };

    // Suspends every other thread of this process. The thread list comes from
    // NtQuerySystemInformation into a VirtualAlloc buffer and is re-read after each round of
    // suspensions until a round finds no new thread, so a thread created meanwhile is caught too.
    // Between Freeze and Thaw the caller may do nothing that can take a lock a suspended thread may
    // hold: no heap, no CRT formatting, no logging, no loader calls. Worker thread only, one at a time.
    // The caller runs at THREAD_PRIORITY_TIME_CRITICAL from Freeze to Thaw, so the game is stopped
    // for as short a time as possible (a few milliseconds).
    class ThreadFreeze
    {
    public:
        static constexpr int kMaxThreads = 2048;
        ThreadFreeze() = default;
        ThreadFreeze(const ThreadFreeze&) = delete;
        ThreadFreeze& operator=(const ThreadFreeze&) = delete;
        ~ThreadFreeze();

        FreezeStatus Freeze(const CodeRange* ranges, int rangeCount);
        void Thaw();
        bool Frozen() const { return m_count != 0; }
        int Count() const { return m_count; }
        bool Contains(unsigned long threadId) const;
        // Diagnostics of the last Freeze (formatted by the caller after Thaw).
        unsigned long busyThread = 0;      // kFreezeBusy: the thread inside a range
        std::uint64_t busyIp = 0;
        const char* failStep = nullptr;    // kFreezeFailed: which step failed
        unsigned long failError = 0;       // GetLastError / NTSTATUS of that step
        int rounds = 0;

    private:
        bool Query(bool mayGrow);
        int SuspendNew(bool& failed);
        void* m_buffer = nullptr;
        std::size_t m_bufferSize = 0;
        std::size_t m_used = 0;
        void* m_handles[kMaxThreads] = {};
        unsigned long m_ids[kMaxThreads] = {};
        int m_count = 0;
        bool m_growNext = false;
        int m_savedPriority = 0;
        bool m_priorityRaised = false;   // the list outgrew the buffer while frozen: grow before the next Freeze
    };

    // Pins the module that contains pinAddress and installs the code page (made PAGE_EXECUTE_READ).
    // Nothing reaches the code page before a site is written, so it may be called again after a
    // deferred attempt. Call it before ThreadFreeze::Freeze (it takes the loader lock).
    bool PrepareInstall(const Assembled& assembled, const void* pinAddress, char* message, std::size_t messageSize);

    constexpr int kMaxRanges = LootPlan::kSitePatchedCount + LootPlan::kExtraCount;
    // The ranges WriteSitesFrozen may write: the loose and extra sites (if withLoose) and the entry.
    int SiteRanges(const Assembled& assembled, std::uint64_t exeBase, bool withLoose, CodeRange* out, int capacity);

    struct SitesResult
    {
        bool entryWritten = false;
        bool looseWritten = false;   // all four loose sites
        bool rayWritten = false;     // both
        bool partialWritten = false;
        int failedSite = -1;         // LootPlan site index of the first failed write, -1 = none
        int failedEntry = 0;         // 1 = the entry write failed (nothing reachable)
    };
    // Writes the loose sites and the extra ones (if withLoose), then the entry jump last. If a loose
    // site fails, the written loose stubs are pass-through (ext byte 0) and the entry is written
    // alone. A failed extra site only turns its own function off. No heap, no
    // CRT, no locks: call it between ThreadFreeze::Freeze (kFreezeOk) and Thaw.
    SitesResult WriteSitesFrozen(const Assembled& assembled, std::uint64_t exeBase, bool withLoose);

    // After Thaw: a message for a failed site of WriteSitesFrozen (re-reads the bytes).
    void DescribeSiteFailure(const Assembled& assembled, std::uint64_t exeBase, int site, char* message, std::size_t messageSize);

    // One-byte "Hold E" prompt write (74 or EB); the current byte must be 74 or EB.
    bool WritePromptByte(std::uint64_t address, std::uint8_t value, char* message, std::size_t messageSize);
}
