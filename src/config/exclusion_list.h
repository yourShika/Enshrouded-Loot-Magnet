#pragma once

// loot_exclusions.json: the items that are never collected automatically (analysis contract, section 9
// rules 1 to 4). The launcher changes the same file, so a change is an operation that is applied to the
// newest content under the lock of file_io.h. The launcher's Exclusions.cs has the same rules.
// Worker thread only.

#include <cstdint>
#include <string>
#include <vector>

#include "config/json.h"
#include "loot/item_filter.h"

namespace LootConfig
{
    struct Exclusion
    {
        std::uint32_t id = 0;                            // decides alone
        std::string name;                                // memo for unknown ids, never compared
    };

    enum class ListState : std::uint8_t
    {
        Empty,                                           // neither the file nor its copy exists
        Valid,
        FromBackup,                                      // file damaged or gone, .bak is used
        ReadOnly,                                        // written by a newer version: used, never changed
        Paused,                                          // nothing usable: collect nothing automatically
    };

    struct ListChange
    {
        enum class Kind : std::uint8_t { Add, Remove, Reset };
        Kind kind = Kind::Add;
        std::vector<Exclusion> items;                    // not for Reset; Remove looks at the ids only
    };

    enum class ChangeResult : std::uint8_t
    {
        Done,
        NotSaved,                                        // counts in memory, the file could not be written
        // Refused, nothing changed:
        Busy,
        TooMany,
        Damaged,                                         // only Reset helps
        NewerVersion,
    };

    class ExclusionList
    {
    public:
        void Open(const std::wstring& path, void (*log)(const char*));
        // Call it once a second: reads a changed file and tries to save again what could not be saved.
        // True when the list or its state may have changed.
        bool Poll(std::uint32_t nowMs);
        ChangeResult Apply(const ListChange& change, std::uint32_t waitMs);

        ListState State() const { return m_state; }
        const std::vector<Exclusion>& Items() const { return m_items; }   // in the order of the file
        // The list as the hooks see it.
        void Fill(LootFilter::ItemFilter& filter, std::uint32_t version) const;

    private:
        struct Content
        {
            ListState state = ListState::Empty;
            Json root;
            bool newer = false;                          // schema above 1
            bool unreadable = false;                     // locked by somebody, says nothing about the content
        };


        Content Load() const;
        void Use(const Content& content);
        ChangeResult Change(const ListChange* change, std::uint32_t waitMs);
        void Keep(const Content& content) const;
        void KeepCopy() const;
        bool KeepDamaged() const;
        void Log(const char* text) const;

        std::wstring m_path;
        void (*m_log)(const char*) = nullptr;
        std::uint64_t m_stamp = 0;
        ListState m_state = ListState::Empty;
        std::vector<Exclusion> m_items;
        std::vector<ListChange> m_unsaved;               // count in memory, still missing in the file
        std::uint32_t m_lastSaveTry = 0;
    };

    // "0xACB994B8". 0 for anything else, also for lower case.
    std::uint32_t ParseItemId(const std::string& text);
    std::string FormatItemId(std::uint32_t id);
}
