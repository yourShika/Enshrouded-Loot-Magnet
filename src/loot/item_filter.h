#pragma once
// item_filter.h - the exclusion list as the hooks see it. Pure; client and server builds use it.
// CONTRACT FILE (analysis/CONTRACTS.md section 9): change it only through the coordinator.

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace LootFilter
{
    constexpr std::size_t kMaxIds = 1024;

    enum State : std::uint8_t
    {
        kReady = 0,
        kPaused = 1,  // the saved list is damaged and there is no valid copy: collect nothing automatically
    };

    // Immutable once published. The publisher keeps an old snapshot for at least 10 s after it
    // replaced it; a hook never keeps the pointer longer than one call.
    struct ItemFilter
    {
        std::uint32_t version = 0;   // ++ with every published change
        std::uint16_t count = 0;
        State state = kReady;
        std::uint8_t reserved = 0;
        std::uint32_t ids[kMaxIds] = {};  // ascending, no duplicates, never 0

        bool Contains(std::uint32_t id) const { return std::binary_search(ids, ids + count, id); }
    };

    enum Verdict : std::uint8_t
    {
        kAllow = 0,
        kExcluded = 1,     // the id is on the list
        kUnreadable = 2,   // the item could not be read and the list is not empty
        kListPaused = 3,   // no usable list
    };

    // The only decision function. Every automatic way (loose, plant, corpse, chest) asks it before the
    // event. The game's own calls while E is held never ask it.
    inline Verdict Check(const ItemFilter* filter, bool readable, std::uint32_t id)
    {
        if (filter == nullptr || filter->state != kReady)
            return kListPaused;
        if (filter->count == 0)
            return kAllow;
        if (!readable || id == 0)
            return kUnreadable;
        return filter->Contains(id) ? kExcluded : kAllow;
    }

    // Sorts and removes duplicates. false (out unchanged) when an id is 0 or more than kMaxIds remain:
    // a list that does not fit is refused, never cut.
    inline bool Build(ItemFilter& out, std::uint32_t* ids, std::size_t count, std::uint32_t version)
    {
        std::sort(ids, ids + count);
        const std::size_t unique = static_cast<std::size_t>(std::unique(ids, ids + count) - ids);
        if (unique > kMaxIds || (unique != 0 && ids[0] == 0))
            return false;
        std::copy(ids, ids + unique, out.ids);
        out.count = static_cast<std::uint16_t>(unique);
        out.state = kReady;
        out.version = version;
        return true;
    }
}
