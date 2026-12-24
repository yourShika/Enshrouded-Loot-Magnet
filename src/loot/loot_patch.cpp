#include "loot/loot_patch.h"

#include <cstddef>
#include <cstdio>
#include <cstring>

namespace LootPatch
{
    namespace
    {
        // Minimal emitter with forward labels (rel32 only, so no range surprises).
        class Emitter
        {
        public:
            Emitter(std::uint8_t* buffer, std::size_t capacity, std::uint64_t runtimeBase)
                : m_buffer(buffer), m_capacity(capacity), m_base(runtimeBase) {}

            void Byte(std::uint8_t value)
            {
                if (m_pos < m_capacity)
                    m_buffer[m_pos] = value;
                else
                    m_overflow = true;
                ++m_pos;
            }

            void Bytes(std::initializer_list<std::uint8_t> values)
            {
                for (std::uint8_t value : values)
                    Byte(value);
            }

            void U32(std::uint32_t value)
            {
                for (int i = 0; i < 4; ++i)
                    Byte(static_cast<std::uint8_t>(value >> (8 * i)));
            }

            void U64(std::uint64_t value)
            {
                for (int i = 0; i < 8; ++i)
                    Byte(static_cast<std::uint8_t>(value >> (8 * i)));
            }

            // rel32/disp32 to an absolute runtime address; `trailing` bytes follow the field
            // inside the same instruction (e.g. the imm8 of cmp byte [rip+x], 0).
            void Rel32(std::uint64_t target, std::size_t trailing = 0)
            {
                const std::uint64_t next = Here() + 4 + trailing;
                const std::int64_t delta = static_cast<std::int64_t>(target - next);
                if (delta < INT32_MIN || delta > INT32_MAX)
                    m_rangeError = true;
                U32(static_cast<std::uint32_t>(static_cast<std::int32_t>(delta)));
            }

            // Jump to a label; resolved by Bind.
            int Jcc(std::uint8_t cc) // 0x80..0x8F
            {
                Bytes({ 0x0F, cc });
                return Placeholder();
            }

            int Jmp()
            {
                Byte(0xE9);
                return Placeholder();
            }

            void JccAbs(std::uint8_t cc, std::uint64_t target)
            {
                Bytes({ 0x0F, cc });
                Rel32(target);
            }

            void JmpAbs(std::uint64_t target)
            {
                Byte(0xE9);
                Rel32(target);
            }

            int Label() const { return static_cast<int>(m_pos); }

            void Bind(int fixup, int label)
            {
                if (fixup < 0 || static_cast<std::size_t>(fixup) + 4 > m_capacity)
                {
                    m_overflow = true;
                    return;
                }
                const std::int32_t rel = label - (fixup + 4);
                std::memcpy(m_buffer + fixup, &rel, 4);
            }

            void Align(std::size_t alignment, std::uint8_t fill = 0xCC)
            {
                while ((m_pos % alignment) != 0)
                    Byte(fill);
            }

            void Seek(std::size_t pos, std::uint8_t fill = 0xCC)
            {
                while (m_pos < pos)
                    Byte(fill);
            }

            std::uint64_t Here() const { return m_base + m_pos; }
            std::size_t Pos() const { return m_pos; }
            bool Ok() const { return !m_overflow && !m_rangeError; }
            bool RangeError() const { return m_rangeError; }

        private:
            int Placeholder()
            {
                const int at = static_cast<int>(m_pos);
                U32(0);
                return at;
            }

            std::uint8_t* m_buffer;
            std::size_t m_capacity;
            std::uint64_t m_base;
            std::size_t m_pos = 0;
            bool m_overflow = false;
            bool m_rangeError = false;
        };

        // push rax,rcx,rdx,r8,r9,r10,r11,rbx after "sub rsp,8" (temp slot at [rbx+40h]);
        // rbx = frame; aligned rsp; xmm0-5 at [rsp+20h..7Fh]; 0x20 shadow space.
        void EmitSave(Emitter& e)
        {
            e.Bytes({ 0x48, 0x83, 0xEC, 0x08 });                       // sub rsp,8 (temp slot)
            e.Bytes({ 0x50, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53, 0x53 }); // pushes
            e.Bytes({ 0x48, 0x8B, 0xDC });                             // mov rbx,rsp
            e.Bytes({ 0x48, 0x83, 0xE4, 0xF0 });                       // and rsp,-16
            e.Bytes({ 0x48, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00 });     // sub rsp,80h
            e.Bytes({ 0x0F, 0x29, 0x44, 0x24, 0x20 });                 // movaps [rsp+20h],xmm0
            e.Bytes({ 0x0F, 0x29, 0x4C, 0x24, 0x30 });                 // movaps [rsp+30h],xmm1
            e.Bytes({ 0x0F, 0x29, 0x54, 0x24, 0x40 });                 // movaps [rsp+40h],xmm2
            e.Bytes({ 0x0F, 0x29, 0x5C, 0x24, 0x50 });                 // movaps [rsp+50h],xmm3
            e.Bytes({ 0x0F, 0x29, 0x64, 0x24, 0x60 });                 // movaps [rsp+60h],xmm4
            e.Bytes({ 0x0F, 0x29, 0x6C, 0x24, 0x70 });                 // movaps [rsp+70h],xmm5
        }

        void EmitRestore(Emitter& e)
        {
            e.Bytes({ 0x0F, 0x28, 0x44, 0x24, 0x20 });                 // movaps xmm0,[rsp+20h]
            e.Bytes({ 0x0F, 0x28, 0x4C, 0x24, 0x30 });
            e.Bytes({ 0x0F, 0x28, 0x54, 0x24, 0x40 });
            e.Bytes({ 0x0F, 0x28, 0x5C, 0x24, 0x50 });
            e.Bytes({ 0x0F, 0x28, 0x64, 0x24, 0x60 });
            e.Bytes({ 0x0F, 0x28, 0x6C, 0x24, 0x70 });                 // movaps xmm5,[rsp+70h]
            e.Bytes({ 0x48, 0x8B, 0xE3 });                             // mov rsp,rbx
            e.Bytes({ 0x5B, 0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59, 0x58 }); // pops
            // rsp now points at the temp slot; the caller reads it, then lea rsp,[rsp+8].
        }

        void CmpExtByte(Emitter& e, std::uint64_t data)
        {
            e.Bytes({ 0x80, 0x3D });                                   // cmp byte [rip+ext],0
            e.Rel32(data + kDataExt, 1);
            e.Byte(0x00);
        }

        void SetMessage(char* message, std::size_t size, const char* text)
        {
            if (message != nullptr && size != 0)
                std::snprintf(message, size, "%s", text);
        }

        void JmpRel32Patch(SitePatch& patch, std::uint64_t siteAddress, std::uint64_t target, std::uint8_t length,
            const std::uint8_t* expected)
        {
            patch.length = length;
            patch.bytes[0] = 0xE9;
            const std::int32_t rel = static_cast<std::int32_t>(static_cast<std::int64_t>(target - (siteAddress + 5)));
            std::memcpy(patch.bytes + 1, &rel, 4);
            for (std::uint8_t i = 5; i < length; ++i)
                patch.bytes[i] = 0x90;
            std::memcpy(patch.expected, expected, length);
        }
    }

    bool Rel32Reachable(std::uint64_t from, std::uint64_t to)
    {
        const std::int64_t delta = static_cast<std::int64_t>(to - from);
        return delta >= INT32_MIN && delta <= INT32_MAX;
    }

    bool AssembleStubs(const LootPlan::Plan& plan, const Addresses& a, bool withLoose, Assembled& out, char* message,
        std::size_t messageSize)
    {
        out = Assembled{};
        if (!plan.Has(LootPlan::kFeatureEntry) || plan.magnet == 0 || a.exeBase == 0 || a.codePage == 0 || a.dataPage == 0 ||
            a.magnetWrapper == 0)
        {
            SetMessage(message, messageSize, "assemble: plan entry or addresses missing");
            return false;
        }
        if (withLoose && (!plan.Has(LootPlan::kFeatureLoose) || a.extRangeA == 0 || a.hookN == 0))
        {
            SetMessage(message, messageSize, "assemble: loose-item plan or C targets missing");
            return false;
        }
        const std::uint64_t X = a.exeBase;
        const std::uint64_t D = a.dataPage;
        Emitter e(out.code, kPageSize, a.codePage);

        // Entry jump: jmp [rip+0]; dq MagnetWrapper
        e.Bytes({ 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 });
        e.U64(a.magnetWrapper);

        // Trampoline: stolen bytes, jmp entry+12.
        e.Seek(kCodeTrampoline);
        out.trampoline = e.Here();
        for (int i = 0; i < 12; ++i)
            e.Byte(plan.sites[LootPlan::kSiteEntry].vanilla[i]);
        e.JmpAbs(X + plan.magnet + 12);

        // Absolute C targets.
        e.Seek(kCodePointers, 0x00);
        const std::uint64_t pExtRangeA = e.Here();
        e.U64(a.extRangeA);
        const std::uint64_t pHookN = e.Here();
        e.U64(a.hookN);

        if (withLoose)
        {
            const std::uint64_t skip = X + plan.skipTarget;

            // ---- hook A (0x2F4F1B): replay, then vanilla compare or max(xmm13, ExtRangeA()) ----
            e.Seek(kCodeStubA);
            const std::size_t startA = e.Pos();
            // subss xmm0,xmm6; movaps xmm7,xmm11; maxss xmm7,xmm0: the checked bytes of the site.
            for (int i = 0; i < 12; ++i)
                e.Byte(plan.sites[LootPlan::kSiteHookA].vanilla[i]);
            CmpExtByte(e, D);
            const int toSlowA = e.Jcc(0x85);               // jne slow
            e.Bytes({ 0x41, 0x0F, 0x2F, 0xFD });          // comiss xmm7,xmm13
            e.JccAbs(0x87, skip);                         // ja skip
            e.JmpAbs(X + plan.hookAContinue);             // jmp 0x2F4F31
            e.Bind(toSlowA, e.Label());
            EmitSave(e);
            e.Bytes({ 0x48, 0x8B, 0x0B });                // mov rcx,[rbx]        (saved rbx = record)
            e.Bytes({ 0x48, 0x8B, 0x93, 0x98, 0x00, 0x00, 0x00 }); // mov rdx,[rbx+98h] (caller [rsp+50h] = entity)
            e.Bytes({ 0x44, 0x8B, 0xC7 });                // mov r8d,edi           (entity id)
            e.Bytes({ 0x0F, 0x28, 0xDF });                // movaps xmm3,xmm7      (distance; xmm3 is saved)
            e.Bytes({ 0xFF, 0x15 });                      // call [rip+pExtRangeA]
            e.Rel32(pExtRangeA);
            e.Bytes({ 0xF3, 0x41, 0x0F, 0x5F, 0xC5 });    // maxss xmm0,xmm13
            e.Bytes({ 0xF3, 0x0F, 0x11, 0x43, 0x40 });    // movss [rbx+40h],xmm0 (temp slot)
            EmitRestore(e);
            e.Bytes({ 0x0F, 0x2F, 0x3C, 0x24 });          // comiss xmm7,[rsp]
            e.Bytes({ 0x48, 0x8D, 0x64, 0x24, 0x08 });    // lea rsp,[rsp+8]
            e.JccAbs(0x87, skip);                         // ja skip
            e.JmpAbs(X + plan.hookAContinue);
            out.stubASize = static_cast<std::uint32_t>(e.Pos() - startA);

            // ---- hook B (0x2F52B8): vanilla compare or max(xmm0, scratch.range) for our thread/id.
            // An extended item in range continues behind the collect gate (0x2F52CE). The game
            // derives the gate's argument from the previous magnet call (its "loose item in reach"
            // bit AND the auto-collect option or the key), and at 60 Hz the vanilla calls between
            // two extended ones clear that bit. Every other item still meets the gate. ----
            e.Seek(kCodeStubB);
            const std::size_t startB = e.Pos();
            CmpExtByte(e, D);
            const int toSlowB = e.Jcc(0x85);
            const int vanillaB = e.Label();
            e.Bytes({ 0x0F, 0x2F, 0xF8 });                // comiss xmm7,xmm0
            e.JccAbs(0x87, skip);                         // ja skip
            e.JmpAbs(X + plan.hookBContinue);             // jmp 0x2F52C1
            e.Bind(toSlowB, e.Label());
            e.Byte(0x50);                                 // push rax
            e.Bytes({ 0x65, 0x8B, 0x04, 0x25, 0x48, 0x00, 0x00, 0x00 }); // mov eax,gs:[48h] (thread id)
            e.Bytes({ 0x3B, 0x05 });                      // cmp eax,[rip+extThread]
            e.Rel32(D + kDataThread);
            e.Byte(0x58);                                 // pop rax (flags kept)
            e.Bind(e.Jcc(0x85), vanillaB);                // jne vanilla
            e.Bytes({ 0x3B, 0x3D });                      // cmp edi,[rip+scratchId]
            e.Rel32(D + kDataScratchId);
            e.Bind(e.Jcc(0x85), vanillaB);                // jne vanilla
            e.Bytes({ 0xC7, 0x05 });                      // mov dword [rip+stage],1 (the item came this far)
            e.Rel32(D + kDataStage, 4);
            e.U32(1);
            e.Bytes({ 0x48, 0x83, 0xEC, 0x10 });          // sub rsp,10h
            e.Bytes({ 0x0F, 0x11, 0x0C, 0x24 });          // movups [rsp],xmm1
            e.Bytes({ 0xF3, 0x0F, 0x10, 0x0D });          // movss xmm1,[rip+scratchRange]
            e.Rel32(D + kDataScratchRange);
            e.Bytes({ 0xF3, 0x0F, 0x5F, 0xC8 });          // maxss xmm1,xmm0
            e.Bytes({ 0x0F, 0x2F, 0xF9 });                // comiss xmm7,xmm1
            e.Bytes({ 0x0F, 0x10, 0x0C, 0x24 });          // movups xmm1,[rsp]
            e.Bytes({ 0x48, 0x8D, 0x64, 0x24, 0x10 });    // lea rsp,[rsp+10h]
            e.JccAbs(0x87, skip);                         // ja skip
            e.JmpAbs(X + plan.hookBAfterGate);            // jmp 0x2F52CE
            out.stubBSize = static_cast<std::uint32_t>(e.Pos() - startB);

            // ---- hook N (0x2F52E2): vanilla near test, or HookN(): 1 take, 0 skip, 2 vanilla. It is
            // asked for every item while a player with rules is in a call, not only for extended ones. ----
            e.Seek(kCodeStubN);
            const std::size_t startN = e.Pos();
            e.Bytes({ 0x83, 0x3D });                      // cmp dword [rip+watched],0
            e.Rel32(D + kDataWatched, 1);
            e.Byte(0x00);
            const int toSlowN = e.Jcc(0x85);
            const int vanillaN = e.Label();
            e.Bytes({ 0x44, 0x0F, 0x2F, 0xE7 });          // comiss xmm12,xmm7
            e.JccAbs(0x86, X + plan.nearPull);            // jbe pull (0x2F5393)
            e.JmpAbs(X + plan.nearTake);                  // jmp take (0x2F52EC)
            e.Bind(toSlowN, e.Label());
            EmitSave(e);
            e.Bytes({ 0x48, 0x8B, 0x0B });                // mov rcx,[rbx]        (record)
            e.Bytes({ 0x48, 0x8B, 0x93, 0x98, 0x00, 0x00, 0x00 }); // mov rdx,[rbx+98h] (entity)
            e.Bytes({ 0x44, 0x8B, 0xC7 });                // mov r8d,edi           (entity id)
            e.Bytes({ 0x0F, 0x28, 0xDF });                // movaps xmm3,xmm7      (distance)
            e.Bytes({ 0xFF, 0x15 });                      // call [rip+pHookN]
            e.Rel32(pHookN);
            e.Bytes({ 0x89, 0x43, 0x40 });                // mov [rbx+40h],eax
            EmitRestore(e);
            e.Bytes({ 0x83, 0x3C, 0x24, 0x01 });          // cmp dword [rsp],1
            e.Bytes({ 0x48, 0x8D, 0x64, 0x24, 0x08 });    // lea rsp,[rsp+8]
            e.JccAbs(0x84, X + plan.nearTake);            // je take
            e.JccAbs(0x82, skip);                         // jb skip (0)
            e.Bind(e.Jmp(), vanillaN);                    // jmp vanilla (2)
            out.stubNSize = static_cast<std::uint32_t>(e.Pos() - startN);

            // ---- canTake (0x2C5341): the amount that is compared with what doesn't fit. In a call of
            // a thread in wholeOnly it is 1 when only a part fits, so "some doesn't fit" refuses too.
            // Flags are free here: the next instruction sets them. ----
            if (plan.partialSite)
            {
                const LootPlan::Site& site = plan.extras[LootPlan::kExtraPartial];
                e.Seek(kCodeStubPartial);
                const std::size_t startP = e.Pos();
                for (int i = 0; i < site.length; ++i)         // movzx eax,word [rbx+10Eh]
                    e.Byte(site.vanilla[i]);
                e.Byte(0x51);                                 // push rcx
                e.Bytes({ 0x39, 0x44, 0x24, 0x60 });          // cmp [rsp+60h],eax    (the caller's [rsp+58h])
                const int nothingFits = e.Jcc(0x83);          // jae done             (also amount 0)
                e.Bytes({ 0x83, 0x7C, 0x24, 0x60, 0x01 });    // cmp dword [rsp+60h],1
                const int allFits = e.Jcc(0x82);              // jb done
                e.Bytes({ 0x65, 0x8B, 0x0C, 0x25, 0x48, 0x00, 0x00, 0x00 }); // mov ecx,gs:[48h] (thread id)
                int hit[kWatchSlots];
                for (int i = 0; i < kWatchSlots; ++i)
                {
                    e.Bytes({ 0x3B, 0x0D });                  // cmp ecx,[rip+wholeOnly[i]]
                    e.Rel32(D + kDataWholeOnly + 4 * i);
                    hit[i] = e.Jcc(0x84);                     // je hit
                }
                const int done = e.Label();
                e.Byte(0x59);                                 // pop rcx
                e.JmpAbs(X + site.rva + site.length);
                for (int fixup : hit)
                    e.Bind(fixup, e.Label());
                e.Bytes({ 0x89, 0x0D });                      // mov [rip+partial],ecx
                e.Rel32(D + kDataPartial);
                e.Bytes({ 0xB8, 0x01, 0x00, 0x00, 0x00 });    // mov eax,1
                e.Bind(e.Jmp(), done);
                e.Bind(nothingFits, done);
                e.Bind(allFits, done);
                out.stubPartialSize = static_cast<std::uint32_t>(e.Pos() - startP);
            }
        }
        e.Seek(kCodeUsed);
        out.codeSize = static_cast<std::uint32_t>(e.Pos());
        if (!e.Ok() || out.stubASize > kCodeStubB - kCodeStubA || out.stubBSize > kCodeStubN - kCodeStubB ||
            out.stubNSize > kCodeStubPartial - kCodeStubN || out.stubPartialSize > kCodeUsed - kCodeStubPartial)
        {
            SetMessage(message, messageSize, e.RangeError() ? "assemble: rel32 out of range" : "assemble: stub overflow");
            return false;
        }
        while (e.Pos() < kPageSize)
            e.Byte(0xCC);

        // ---- site patches ----
        const LootPlan::Site& entry = plan.sites[LootPlan::kSiteEntry];
        SitePatch& pe = out.sites[LootPlan::kSiteEntry];
        pe.rva = entry.rva;
        if (!Rel32Reachable(X + entry.rva + 5, a.codePage + kCodeEntryJump))
        {
            SetMessage(message, messageSize, "assemble: code page not reachable from the magnet entry");
            return false;
        }
        if (entry.writeLength < 5 || entry.writeLength > entry.length)
        {
            SetMessage(message, messageSize, "assemble: entry write length invalid");
            return false;
        }
        JmpRel32Patch(pe, X + entry.rva, a.codePage + kCodeEntryJump, entry.writeLength, entry.vanilla);

        if (withLoose)
        {
            const LootPlan::Site& box = plan.sites[LootPlan::kSiteBox];
            SitePatch& pb = out.sites[LootPlan::kSiteBox];
            pb.rva = box.rva;
            pb.length = 4;
            const std::uint64_t next = X + box.rva + 4; // movss xmm5,[rip+disp32]: disp is the last field
            if (!Rel32Reachable(next, D + kDataBox))
            {
                SetMessage(message, messageSize, "assemble: data page not reachable from the box site");
                return false;
            }
            const std::int32_t disp = static_cast<std::int32_t>(static_cast<std::int64_t>((D + kDataBox) - next));
            std::memcpy(pb.bytes, &disp, 4);
            std::memcpy(pb.expected, box.vanilla, 4);

            const struct { int site; std::uint32_t stub; } jumps[] = {
                { LootPlan::kSiteHookA, kCodeStubA }, { LootPlan::kSiteHookB, kCodeStubB }, { LootPlan::kSiteHookN, kCodeStubN } };
            for (const auto& j : jumps)
            {
                const LootPlan::Site& site = plan.sites[j.site];
                SitePatch& patch = out.sites[j.site];
                patch.rva = site.rva;
                if (site.length < 5 || site.writeLength < 5 || site.writeLength > site.length ||
                    !Rel32Reachable(X + site.rva + 5, a.codePage + j.stub))
                {
                    SetMessage(message, messageSize, "assemble: stub not reachable from a loose-item site");
                    return false;
                }
                JmpRel32Patch(patch, X + site.rva, a.codePage + j.stub, site.writeLength, site.vanilla);
            }
            const std::uint32_t rayData[] = { kDataRayPlayer, kDataRayItem };
            for (int i = 0; i < 2 && plan.raySites; ++i)
            {
                const LootPlan::Site& site = plan.extras[LootPlan::kExtraRayPlayer + i];
                SitePatch& patch = out.extras[LootPlan::kExtraRayPlayer + i];
                patch.rva = site.rva;
                patch.length = 4;
                const std::uint64_t after = X + site.rva + 4; // addss xmm,[rip+disp32]: disp is the last field
                if (!Rel32Reachable(after, D + rayData[i]))
                {
                    SetMessage(message, messageSize, "assemble: data page not reachable from a ray site");
                    return false;
                }
                const std::int32_t to = static_cast<std::int32_t>(static_cast<std::int64_t>((D + rayData[i]) - after));
                std::memcpy(patch.bytes, &to, 4);
                std::memcpy(patch.expected, site.vanilla, 4);
            }
            if (plan.partialSite)
            {
                const LootPlan::Site& site = plan.extras[LootPlan::kExtraPartial];
                out.extras[LootPlan::kExtraPartial].rva = site.rva;
                if (!Rel32Reachable(X + site.rva + 5, a.codePage + kCodeStubPartial))
                {
                    SetMessage(message, messageSize, "assemble: stub not reachable from canTake");
                    return false;
                }
                JmpRel32Patch(out.extras[LootPlan::kExtraPartial], X + site.rva, a.codePage + kCodeStubPartial, site.writeLength, site.vanilla);
            }
            // The stubs jump back into the exe: every target must be reachable from the code page.
            const std::uint64_t targets[] = { plan.skipTarget, plan.hookAContinue, plan.hookBContinue, plan.hookBAfterGate,
                plan.nearTake, plan.nearPull };
            for (std::uint64_t t : targets)
            {
                if (t == 0 || !Rel32Reachable(a.codePage + kCodeStubA, X + t) || !Rel32Reachable(a.codePage + kCodeUsed, X + t))
                {
                    SetMessage(message, messageSize, "assemble: exe target not reachable from the code page");
                    return false;
                }
            }
        }
        return true;
    }

    std::uint64_t AllocateNear(std::uint64_t nearAddress, std::size_t size)
    {
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        const std::uint64_t granularity = info.dwAllocationGranularity != 0 ? info.dwAllocationGranularity : 0x10000;
        const std::uint64_t range = 0x70000000ull; // ~1.8 GB
        const std::uint64_t low = nearAddress > range ? nearAddress - range : granularity;
        const std::uint64_t high = nearAddress + range;
        // Search downward first (closest below the image), then upward.
        for (int direction = 0; direction < 2; ++direction)
        {
            std::uint64_t address = (nearAddress & ~(granularity - 1));
            for (int step = 0; step < 0x8000; ++step)
            {
                address = direction == 0 ? address - granularity : address + granularity;
                if (address < low || address > high)
                    break;
                MEMORY_BASIC_INFORMATION mbi{};
                if (VirtualQuery(reinterpret_cast<void*>(address), &mbi, sizeof(mbi)) == 0)
                    continue;
                if (mbi.State != MEM_FREE || mbi.RegionSize < size)
                    continue;
                void* result = VirtualAlloc(reinterpret_cast<void*>(address), size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
                if (result != nullptr)
                    return reinterpret_cast<std::uint64_t>(result);
            }
        }
        return 0;
    }

    bool WriteCode(std::uint64_t address, const std::uint8_t* bytes, std::size_t length, const std::uint8_t* expected,
        char* message, std::size_t messageSize)
    {
        if (address == 0 || bytes == nullptr || length == 0 || length > 64)
        {
            SetMessage(message, messageSize, "write: bad arguments");
            return false;
        }
        auto* target = reinterpret_cast<std::uint8_t*>(address);
        if (expected != nullptr)
        {
            std::uint8_t current[64] = {};
            if (!MinimapImage::SafeRead(static_cast<std::uintptr_t>(address), current, length) || std::memcmp(current, expected, length) != 0)
            {
                if (message == nullptr)
                    return false; // frozen caller: no formatting (DescribeSiteFailure does it later)
                char text[200], want[100], have[100];
                LootPlan::FormatBytes(expected, length, want, sizeof(want));
                LootPlan::FormatBytes(current, length, have, sizeof(have));
                std::snprintf(text, sizeof(text), "bytes differ right before the write (want %s, have %s)", want, have);
                SetMessage(message, messageSize, text);
                return false;
            }
        }
        // Protect the whole span (it may cross a page) including the aligned qword of the head.
        const std::uint64_t head = address & ~7ull;
        const std::uint64_t spanStart = head;
        const std::uint64_t spanEnd = address + length;
        DWORD oldProtect = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(spanStart), static_cast<SIZE_T>(spanEnd - spanStart), PAGE_EXECUTE_READWRITE, &oldProtect))
        {
            SetMessage(message, messageSize, "write: VirtualProtect failed");
            return false;
        }
        const bool inOneQword = (address & 7) + length <= 8;
        const bool headInOneLine = (address & 63) != 63; // the 2-byte head store stays inside a cache line
        if (length == 1)
            *reinterpret_cast<volatile std::uint8_t*>(target) = bytes[0];
        else if (length == 4 && (address & 3) == 0)
        {
            std::uint32_t value = 0;
            std::memcpy(&value, bytes, 4);
            InterlockedExchange(reinterpret_cast<volatile LONG*>(address), static_cast<LONG>(value));
        }
        else if (inOneQword)
        {
            // One interlocked store of the aligned qword: no thread can see a partial jump.
            std::uint64_t qword = 0;
            std::memcpy(&qword, reinterpret_cast<const void*>(head), 8);
            std::memcpy(reinterpret_cast<std::uint8_t*>(&qword) + (address & 7), bytes, length);
            InterlockedExchange64(reinterpret_cast<volatile LONG64*>(head), static_cast<LONG64>(qword));
        }
        else if (length >= 5 && headInOneLine)
        {
            // Park entering threads on a 2-byte "jmp $" (EB FE), write the rest, then release
            // them with the real first two bytes: a thread that reaches the site during the write
            // never sees a partial jump. This does NOT protect a thread that is already past the
            // first instruction: every jump site overlaps two instructions (entry 9 = 4+5,
            // hook A 8 = 4+4, hook B 9 = 3+6, hook N 10 = 4+6 bytes), so a thread preempted
            // between them would resume in rewritten bytes. The caller therefore writes these
            // sites (and the box disp32) only through WriteSitesFrozen: every other thread is
            // suspended and none is stopped inside a site (ThreadFreeze, docs/loot-menu.md 9.8).
            // Only the 1-byte prompt write (a jcc opcode, 74 <-> EB, same length) is done
            // without that.
            const SHORT spin = static_cast<SHORT>(0xFEEB);
            InterlockedExchange16(reinterpret_cast<volatile SHORT*>(address), spin);
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(address), 2);
            std::memcpy(target + 2, bytes + 2, length - 2);
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(address), length);
            SHORT first = 0;
            std::memcpy(&first, bytes, 2);
            InterlockedExchange16(reinterpret_cast<volatile SHORT*>(address), first);
        }
        else
            std::memcpy(target, bytes, length);
        DWORD ignored = 0;
        VirtualProtect(reinterpret_cast<void*>(spanStart), static_cast<SIZE_T>(spanEnd - spanStart), oldProtect, &ignored);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(spanStart), static_cast<SIZE_T>(spanEnd - spanStart));
        return std::memcmp(target, bytes, length) == 0;
    }

    // ---- ThreadFreeze ----

    namespace
    {
        // NtQuerySystemInformation(SystemProcessInformation) records, x64 layout (winternl.h
        // documents them only in part). The thread array follows the 0x100-byte process record.
        struct SysThreadInfo
        {
            LARGE_INTEGER kernelTime;
            LARGE_INTEGER userTime;
            LARGE_INTEGER createTime;
            ULONG waitTime;
            void* startAddress;
            HANDLE uniqueProcess;
            HANDLE uniqueThread;
            LONG priority;
            LONG basePriority;
            ULONG contextSwitches;
            ULONG threadState;
            ULONG waitReason;
        };
        static_assert(sizeof(SysThreadInfo) == 0x50, "SYSTEM_THREAD_INFORMATION layout");
        static_assert(offsetof(SysThreadInfo, uniqueThread) == 0x30, "SYSTEM_THREAD_INFORMATION layout");
        constexpr std::size_t kProcNextOffset = 0x00;
        constexpr std::size_t kProcThreadCount = 0x04;
        constexpr std::size_t kProcUniqueId = 0x50;
        constexpr std::size_t kProcThreads = 0x100;
        constexpr ULONG kSystemProcessInformation = 5;
        constexpr LONG kStatusInfoLengthMismatch = static_cast<LONG>(0xC0000004);
        constexpr std::size_t kFreezeBufferStart = 1u << 20;
        constexpr std::size_t kFreezeBufferMax = 64u << 20;
        constexpr int kFreezeMaxRounds = 8;

        using NtQuerySystemInformationFn = LONG(NTAPI*)(ULONG, void*, ULONG, ULONG*);

        NtQuerySystemInformationFn ResolveNtQsi()
        {
            static NtQuerySystemInformationFn fn = nullptr;
            if (fn == nullptr)
            {
                const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
                if (ntdll != nullptr)
                    fn = reinterpret_cast<NtQuerySystemInformationFn>(GetProcAddress(ntdll, "NtQuerySystemInformation"));
            }
            return fn;
        }
    }

    ThreadFreeze::~ThreadFreeze()
    {
        Thaw();
        if (m_buffer != nullptr)
            VirtualFree(m_buffer, 0, MEM_RELEASE);
    }

    bool ThreadFreeze::Contains(unsigned long threadId) const
    {
        for (int i = 0; i < m_count; ++i)
            if (m_ids[i] == threadId)
                return true;
        return false;
    }

    // mayGrow: no thread is suspended yet, so the buffer may be reallocated (VirtualAlloc only).
    bool ThreadFreeze::Query(bool mayGrow)
    {
        const NtQuerySystemInformationFn query = ResolveNtQsi();
        if (query == nullptr)
        {
            failStep = "NtQuerySystemInformation missing";
            return false;
        }
        for (;;)
        {
            if (m_buffer == nullptr)
            {
                if (!mayGrow)
                {
                    failStep = "thread list buffer";
                    return false;
                }
                if (m_bufferSize == 0)
                    m_bufferSize = kFreezeBufferStart;
                m_buffer = VirtualAlloc(nullptr, m_bufferSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
                if (m_buffer == nullptr)
                {
                    failStep = "thread list buffer";
                    failError = GetLastError();
                    return false;
                }
            }
            ULONG needed = 0;
            const LONG status = query(kSystemProcessInformation, m_buffer, static_cast<ULONG>(m_bufferSize), &needed);
            if (status >= 0)
            {
                m_used = needed != 0 && needed <= m_bufferSize ? needed : m_bufferSize;
                return true;
            }
            if (status != kStatusInfoLengthMismatch || !mayGrow || m_bufferSize >= kFreezeBufferMax)
            {
                // While threads are suspended the buffer cannot be reallocated: a larger one is
                // allocated before the next attempt.
                if (status == kStatusInfoLengthMismatch && m_bufferSize < kFreezeBufferMax && m_buffer != nullptr && !mayGrow)
                {
                    m_growNext = true;
                }
                failStep = status == kStatusInfoLengthMismatch ? "thread list grew while suspending" : "NtQuerySystemInformation";
                failError = static_cast<unsigned long>(status);
                return false;
            }
            VirtualFree(m_buffer, 0, MEM_RELEASE);
            m_buffer = nullptr;
            std::size_t next = m_bufferSize * 2;
            while (next < static_cast<std::size_t>(needed) + (256u << 10) && next < kFreezeBufferMax)
                next *= 2;
            m_bufferSize = next < kFreezeBufferMax ? next : kFreezeBufferMax;
        }
    }

    // Suspends every thread of this process in the last list that is not suspended yet (and not
    // the caller). Returns how many were added; failed = a thread could not be suspended.
    int ThreadFreeze::SuspendNew(bool& failed)
    {
        failed = false;
        const DWORD self = GetCurrentThreadId();
        const std::uintptr_t pid = GetCurrentProcessId();
        auto* base = static_cast<const std::uint8_t*>(m_buffer);
        std::size_t offset = 0;
        int added = 0;
        for (;;)
        {
            if (offset + kProcThreads > m_used)
            {
                failStep = "thread list truncated";
                failed = true;
                return added;
            }
            const std::uint8_t* proc = base + offset;
            ULONG next = 0, threads = 0;
            std::uintptr_t id = 0;
            std::memcpy(&next, proc + kProcNextOffset, sizeof(next));
            std::memcpy(&threads, proc + kProcThreadCount, sizeof(threads));
            std::memcpy(&id, proc + kProcUniqueId, sizeof(id));
            if (id == pid)
            {
                if (offset + kProcThreads + static_cast<std::size_t>(threads) * sizeof(SysThreadInfo) > m_used)
                {
                    failStep = "thread list truncated";
                    failed = true;
                    return added;
                }
                const auto* list = reinterpret_cast<const SysThreadInfo*>(proc + kProcThreads);
                for (ULONG t = 0; t < threads; ++t)
                {
                    const DWORD tid = static_cast<DWORD>(reinterpret_cast<std::uintptr_t>(list[t].uniqueThread));
                    if (tid == 0 || tid == self || Contains(tid))
                        continue;
                    if (m_count >= kMaxThreads)
                    {
                        failStep = "too many threads";
                        failed = true;
                        return added;
                    }
                    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,
                        FALSE, tid);
                    if (thread == nullptr)
                    {
                        const DWORD error = GetLastError();
                        if (error == ERROR_INVALID_PARAMETER)
                            continue; // exited since the list was taken
                        failStep = "OpenThread";
                        failError = error;
                        failed = true;
                        return added;
                    }
                    if (SuspendThread(thread) == static_cast<DWORD>(-1))
                    {
                        const DWORD error = GetLastError();
                        const bool exited = WaitForSingleObject(thread, 0) == WAIT_OBJECT_0;
                        CloseHandle(thread);
                        if (exited)
                            continue;
                        failStep = "SuspendThread";
                        failError = error;
                        failed = true;
                        return added;
                    }
                    m_handles[m_count] = thread;
                    m_ids[m_count] = tid;
                    ++m_count;
                    ++added;
                }
                return added;
            }
            if (next == 0)
            {
                failStep = "own process not in the thread list";
                failed = true;
                return added;
            }
            offset += next;
        }
    }

    FreezeStatus ThreadFreeze::Freeze(const CodeRange* ranges, int rangeCount)
    {
        Thaw();
        busyThread = 0;
        busyIp = 0;
        failStep = nullptr;
        failError = 0;
        rounds = 0;
        if (m_growNext && m_buffer != nullptr)
        {
            VirtualFree(m_buffer, 0, MEM_RELEASE);
            m_buffer = nullptr;
            m_bufferSize = m_bufferSize * 2 < kFreezeBufferMax ? m_bufferSize * 2 : kFreezeBufferMax;
        }
        m_growNext = false;
        if (!Query(true))
            return kFreezeFailed;
        // Not starved by the game threads while some of them are already suspended.
        m_savedPriority = GetThreadPriority(GetCurrentThread());
        m_priorityRaised = m_savedPriority != THREAD_PRIORITY_ERROR_RETURN &&
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL) != FALSE;
        // Round 1 uses the list taken before any suspension; every later round re-reads it with the
        // threads of the earlier rounds suspended. Done when a re-read finds no new thread.
        bool stable = false;
        for (int round = 0; round < kFreezeMaxRounds; ++round)
        {
            rounds = round + 1;
            if (round != 0 && !Query(false))
                break;
            bool failed = false;
            const int added = SuspendNew(failed);
            if (failed)
                break;
            if (round != 0 && added == 0)
            {
                stable = true;
                break;
            }
        }
        if (!stable)
        {
            if (failStep == nullptr)
                failStep = "threads kept starting";
            Thaw();
            return kFreezeFailed;
        }
        // GetThreadContext also waits until each suspension has taken effect.
        for (int i = 0; i < m_count; ++i)
        {
            alignas(16) CONTEXT context{};
            context.ContextFlags = CONTEXT_CONTROL;
            if (!GetThreadContext(m_handles[i], &context))
            {
                const DWORD error = GetLastError();
                if (WaitForSingleObject(m_handles[i], 0) == WAIT_OBJECT_0)
                    continue; // exited before the suspension took effect
                failStep = "GetThreadContext";
                failError = error;
                Thaw();
                return kFreezeFailed;
            }
            const std::uint64_t ip = context.Rip;
            for (int r = 0; r < rangeCount; ++r)
            {
                if (ip > ranges[r].address && ip < ranges[r].address + ranges[r].length)
                {
                    busyThread = m_ids[i];
                    busyIp = ip;
                    Thaw();
                    return kFreezeBusy;
                }
            }
        }
        return kFreezeOk;
    }

    void ThreadFreeze::Thaw()
    {
        for (int i = m_count - 1; i >= 0; --i)
        {
            ResumeThread(m_handles[i]);
            CloseHandle(m_handles[i]);
            m_handles[i] = nullptr;
            m_ids[i] = 0;
        }
        m_count = 0;
        if (m_priorityRaised)
        {
            SetThreadPriority(GetCurrentThread(), m_savedPriority);
            m_priorityRaised = false;
        }
    }

    // ---- install ----

    bool PrepareInstall(const Assembled& assembled, const void* pinAddress, char* message, std::size_t messageSize)
    {
        const std::uint64_t codePage = assembled.trampoline - kCodeTrampoline;
        // Pin our module so the C targets of the stubs outlive any FreeLibrary.
        HMODULE pinned = nullptr;
        if (pinAddress != nullptr &&
            !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                reinterpret_cast<LPCWSTR>(pinAddress), &pinned))
        {
            SetMessage(message, messageSize, "install: could not pin loot_mod.dll");
            return false;
        }
        // A deferred earlier attempt may have made the page executable already; no site jumps to
        // it before WriteSitesFrozen, so rewriting it here is safe.
        DWORD oldProtect = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(codePage), kPageSize, PAGE_READWRITE, &oldProtect))
        {
            SetMessage(message, messageSize, "install: code page could not be made writable");
            return false;
        }
        std::memcpy(reinterpret_cast<void*>(codePage), assembled.code, kPageSize);
        if (!VirtualProtect(reinterpret_cast<void*>(codePage), kPageSize, PAGE_EXECUTE_READ, &oldProtect))
        {
            SetMessage(message, messageSize, "install: code page could not be made executable");
            return false;
        }
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(codePage), kPageSize);
        return true;
    }

    namespace
    {
        const int kLooseOrder[] = { LootPlan::kSiteHookA, LootPlan::kSiteHookB, LootPlan::kSiteHookN, LootPlan::kSiteBox };
    }

    int SiteRanges(const Assembled& assembled, std::uint64_t exeBase, bool withLoose, CodeRange* out, int capacity)
    {
        int n = 0;
        auto add = [&](const SitePatch& patch) {
            if (n < capacity && patch.length != 0)
            {
                out[n].address = exeBase + patch.rva;
                out[n].length = patch.length;
                ++n;
            }
        };
        if (withLoose)
        {
            for (int site : kLooseOrder)
                add(assembled.sites[site]);
            for (const SitePatch& extra : assembled.extras)
                add(extra);
        }
        add(assembled.sites[LootPlan::kSiteEntry]);
        return n;
    }

    SitesResult WriteSitesFrozen(const Assembled& assembled, std::uint64_t exeBase, bool withLoose)
    {
        SitesResult result;
        bool looseOk = withLoose;
        if (withLoose)
        {
            for (int site : kLooseOrder)
            {
                const SitePatch& patch = assembled.sites[site];
                if (!WriteCode(exeBase + patch.rva, patch.bytes, patch.length, patch.expected, nullptr, 0))
                {
                    // Already-written loose stubs are pass-through while the ext byte is 0.
                    result.failedSite = site;
                    looseOk = false;
                    break;
                }
            }
        }
        result.looseWritten = looseOk;
        if (looseOk)
        {
            // Without rules in the data page they do what the game does, so half of a pair is harmless.
            const auto write = [&](int extra) {
                const SitePatch& patch = assembled.extras[extra];
                return patch.length != 0 && WriteCode(exeBase + patch.rva, patch.bytes, patch.length, patch.expected, nullptr, 0);
            };
            result.rayWritten = write(LootPlan::kExtraRayPlayer) && write(LootPlan::kExtraRayItem);
            result.partialWritten = write(LootPlan::kExtraPartial);
        }
        const SitePatch& entry = assembled.sites[LootPlan::kSiteEntry];
        result.entryWritten = WriteCode(exeBase + entry.rva, entry.bytes, entry.length, entry.expected, nullptr, 0);
        if (!result.entryWritten)
        {
            result.failedEntry = 1;
            if (result.failedSite < 0)
                result.failedSite = LootPlan::kSiteEntry;
        }
        return result;
    }

    void DescribeSiteFailure(const Assembled& assembled, std::uint64_t exeBase, int site, char* message, std::size_t messageSize)
    {
        if (message == nullptr || messageSize == 0)
            return;
        if (site < 0 || site >= LootPlan::kSitePatchedCount)
        {
            SetMessage(message, messageSize, "install: no failed site");
            return;
        }
        const SitePatch& patch = assembled.sites[site];
        std::uint8_t current[24] = {};
        char want[100] = {}, have[100] = {};
        const std::size_t length = patch.length <= sizeof(current) ? patch.length : sizeof(current);
        const bool read = MinimapImage::SafeRead(static_cast<std::uintptr_t>(exeBase + patch.rva), current, length);
        LootPlan::FormatBytes(patch.expected, length, want, sizeof(want));
        if (read)
            LootPlan::FormatBytes(current, length, have, sizeof(have));
        else
            std::snprintf(have, sizeof(have), "unreadable");
        const bool written = read && std::memcmp(current, patch.bytes, length) == 0;
        std::snprintf(message, messageSize, "install: %s 0x%llX: %s (want %s, have %s)", site == LootPlan::kSiteEntry ? "magnet entry" : "site",
            static_cast<unsigned long long>(patch.rva), written ? "the write did not verify" : "bytes differ or the write failed", want, have);
    }

    bool WritePromptByte(std::uint64_t address, std::uint8_t value, char* message, std::size_t messageSize)
    {
        if (value != 0x74 && value != 0xEB)
        {
            SetMessage(message, messageSize, "prompt: value must be 74 or EB");
            return false;
        }
        std::uint8_t current = 0;
        if (!MinimapImage::SafeReadValue(static_cast<std::uintptr_t>(address), current) || (current != 0x74 && current != 0xEB))
        {
            SetMessage(message, messageSize, "prompt: current byte is neither 74 nor EB");
            return false;
        }
        if (current == value)
            return true;
        return WriteCode(address, &value, 1, &current, message, messageSize);
    }
}
