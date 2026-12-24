#pragma once

// The names of all items: what the menu shows and searches, and item_catalog.json, which keeps the
// result of game_items.h for the next start and for the launcher. A catalogue does not change any more
// once it is made, so several threads may read it.

#include <cstdint>
#include <string>
#include <vector>

#include "catalog/game_items.h"

namespace LootCatalog
{
    struct CatalogEntry
    {
        std::uint32_t id = 0;
        std::uint32_t sameName = 1;                      // items with exactly this title, this one included
        std::wstring title;                              // German, else English, else the internal name
        std::wstring key;                                // internal name, tells items with the same title apart
        std::string search;                              // see FoldForSearch
    };

    class ItemCatalog
    {
    public:
        // Takes items with ascending ids, as ReadGameItems and ReadCatalogFile return them.
        explicit ItemCatalog(const std::vector<GameItem>& items);

        const std::vector<CatalogEntry>& Entries() const { return m_entries; }   // sorted by title, then id
        const CatalogEntry* Find(std::uint32_t id) const;                        // nullptr = unknown
        std::vector<std::uint32_t> IdsWithTitleOf(const CatalogEntry& entry) const;

    private:
        std::vector<CatalogEntry> m_entries;
        std::vector<std::uint32_t> m_byId;               // indices into m_entries, ascending ids
    };

    // The search field knows only a-z, 0-9 and space (contract 7.3). Letters become a-z, a hyphen or
    // underscore a space, everything else is dropped. With `twoLetters` an umlaut is ae/oe/ue, else a/o/u.
    std::string FoldForSearch(const std::wstring& text, bool twoLetters);
    // True when every word of `query` (already folded, separated by spaces) is part of `folded`.
    bool MatchesAllWords(const std::string& folded, const std::string& query);

    std::wstring Widen(const std::string& utf8);

    struct CatalogFile
    {
        std::string build;
        std::vector<SourceFile> files;
        std::vector<GameItem> items;
    };

    // False for a missing or damaged file.
    bool ReadCatalogFile(const std::wstring& path, CatalogFile& catalog);
    bool WriteCatalogFile(const std::wstring& path, const CatalogFile& catalog);
}
