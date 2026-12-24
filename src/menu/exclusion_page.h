#pragma once

// The page "Ausschluesse" of the loot menu without drawing: rows, selection, search field and what a
// key does. The page only shows the list. A change is a wish (TakeChanges) that the worker thread
// carries out on the file; the result comes back with SetList. Pure: no file, no clock, no lock.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "catalog/catalog_loader.h"
#include "config/exclusion_list.h"

namespace LootMenu
{
    constexpr std::size_t kMaxSearchChars = 24;

    // What the worker knows.
    struct ExclusionView
    {
        LootConfig::ListState state = LootConfig::ListState::Empty;
        std::vector<LootConfig::Exclusion> excluded;
        LootCatalog::LoadState names = LootCatalog::LoadState::Loading;
        std::shared_ptr<const LootCatalog::ItemCatalog> catalog;   // nullptr unless Ready
    };

    enum class RowKind : std::uint8_t { Heading, Note, Item, Reset };

    struct PageRow
    {
        RowKind kind = RowKind::Item;
        bool excluded = false;
        std::uint8_t section = 0;                        // the same item may stand in two sections
        std::uint32_t id = 0;
        const LootCatalog::CatalogEntry* entry = nullptr; // nullptr = no name known
        std::wstring text;                               // Heading and Note only
    };

    class ExclusionPage
    {
    public:
        static constexpr std::size_t kVisibleRows = 10;
        static constexpr std::uint32_t kConfirmMs = 5000;
        static constexpr std::uint32_t kNoticeMs = 5000;

        void SetView(const ExclusionView& view);
        // "Zuletzt gesehen", newest first. Shown from the next Enter on.
        void SetSeen(const std::vector<std::uint32_t>& ids) { m_latestSeen = ids; }
        // The menu opens: empty search field. "Zuletzt gesehen" stands still from here on, so that no row
        // moves away under the selection.
        void Enter();
        void HandleKey(std::uint32_t vk, std::uint32_t now);
        void SetResult(LootConfig::ChangeResult result, std::uint32_t now);
        std::vector<LootConfig::ListChange> TakeChanges() { return std::move(m_changes); }

        const std::string& Search() const { return m_search; }     // a-z, 0-9 and space
        const std::vector<PageRow>& Rows() const { return m_rows; }
        std::size_t FirstVisible() const { return m_first; }
        std::size_t Selected() const { return m_selected; }        // Rows().size() = nothing to select
        bool ConfirmsReset(std::uint32_t now) const { return m_confirm && now - m_confirmAt < kConfirmMs; }

        std::wstring TitleOf(const PageRow& row, std::uint32_t now) const;
        // Tells items with the same name apart; empty when the name is unique.
        std::wstring DetailOf(const PageRow& row) const;
        // The line above the list. `warning`: it is the result of a change that did not work.
        std::wstring StatusLine(std::uint32_t skippedSources, std::uint32_t now, bool& warning) const;
        // Two lines about the selected row.
        std::wstring InfoLine(int line) const;

    private:
        const PageRow* SelectedRow() const { return m_selected < m_rows.size() ? &m_rows[m_selected] : nullptr; }
        bool IsExcluded(std::uint32_t id) const;
        void AddItem(std::uint8_t section, std::uint32_t id, const LootCatalog::CatalogEntry* entry);
        void AddText(RowKind kind, const wchar_t* text);
        void Rebuild(bool keepSelection);
        void Move(int by, bool wrap);
        void ScrollToSelected();
        void Act(std::uint32_t now);
        void Wish(LootConfig::ListChange::Kind kind, const std::vector<std::uint32_t>& ids);
        void WishForName(LootConfig::ListChange::Kind kind);

        ExclusionView m_view;
        std::vector<std::uint32_t> m_excludedIds;        // ascending
        std::vector<std::uint32_t> m_latestSeen, m_seen; // m_seen: as of Enter
        std::string m_search;
        std::vector<PageRow> m_rows;
        std::size_t m_selected = 0, m_first = 0, m_hits = 0;
        bool m_confirm = false, m_haveNotice = false;
        std::uint32_t m_confirmAt = 0, m_noticeAt = 0;
        LootConfig::ChangeResult m_notice = LootConfig::ChangeResult::Done;
        std::vector<LootConfig::ListChange> m_changes;
    };
}
