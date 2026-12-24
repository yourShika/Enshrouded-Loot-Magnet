#include "menu/exclusion_page.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>

#include "menu/game_input.h"

namespace LootMenu
{
    using LootCatalog::CatalogEntry;
    using LootCatalog::LoadState;
    using LootConfig::ChangeResult;
    using LootConfig::ListChange;
    using LootConfig::ListState;

    namespace
    {
        std::string Narrow(const std::wstring& text)
        {
            const int size = static_cast<int>(text.size());
            std::string utf8(static_cast<std::size_t>(size == 0 ? 0 : WideCharToMultiByte(CP_UTF8, 0, text.data(), size, nullptr, 0, nullptr, nullptr)), '\0');
            if (!utf8.empty())
                WideCharToMultiByte(CP_UTF8, 0, text.data(), size, &utf8[0], static_cast<int>(utf8.size()), nullptr, nullptr);
            return utf8;
        }

        std::wstring IdText(std::uint32_t id) { return LootCatalog::Widen(LootConfig::FormatItemId(id)); }

        std::wstring Count(std::size_t count, const wchar_t* one, const wchar_t* many)
        {
            return std::to_wstring(count) + (count == 1 ? one : many);
        }
    }

    bool ExclusionPage::IsExcluded(std::uint32_t id) const
    {
        return std::binary_search(m_excludedIds.begin(), m_excludedIds.end(), id);
    }

    void ExclusionPage::SetView(const ExclusionView& view)
    {
        m_view = view;
        m_excludedIds.clear();
        for (const LootConfig::Exclusion& item : view.excluded)
            m_excludedIds.push_back(item.id);
        std::sort(m_excludedIds.begin(), m_excludedIds.end());
        Rebuild(true);
    }

    void ExclusionPage::Enter()
    {
        m_seen = m_latestSeen;
        m_search.clear();
        m_confirm = m_haveNotice = false;
        Rebuild(false);
    }

    void ExclusionPage::AddItem(std::uint8_t section, std::uint32_t id, const CatalogEntry* entry)
    {
        PageRow row;
        row.section = section;
        row.id = id;
        row.entry = entry;
        row.excluded = IsExcluded(id);
        m_rows.push_back(std::move(row));
    }

    void ExclusionPage::AddText(RowKind kind, const wchar_t* text)
    {
        PageRow row;
        row.kind = kind;
        row.text = text;
        m_rows.push_back(std::move(row));
    }

    void ExclusionPage::Rebuild(bool keepSelection)
    {
        const std::size_t oldIndex = m_selected;
        const bool hadRow = keepSelection && SelectedRow() != nullptr;
        const PageRow old = hadRow ? m_rows[m_selected] : PageRow{};
        const LootCatalog::ItemCatalog* const catalog = m_view.catalog.get();
        m_rows.clear();
        m_hits = 0;
        if (!keepSelection)
            m_first = 0;

        // Entries in the order of the catalogue (by title), items without a name behind them.
        std::vector<std::pair<const CatalogEntry*, std::uint32_t>> excluded;
        for (const std::uint32_t id : m_excludedIds)
            excluded.emplace_back(catalog != nullptr ? catalog->Find(id) : nullptr, id);
        std::sort(excluded.begin(), excluded.end(), [](const auto& a, const auto& b) {
            return (a.first == nullptr) != (b.first == nullptr) ? b.first == nullptr : a != b && (a.first != b.first ? a.first < b.first : a.second < b.second);
        });

        if (!m_search.empty())
        {
            for (const auto& item : excluded)
                if (item.first == nullptr && LootCatalog::MatchesAllWords(LootCatalog::FoldForSearch(IdText(item.second), false), m_search))
                    AddItem(0, item.second, nullptr);
            if (catalog != nullptr)
                for (const CatalogEntry& entry : catalog->Entries())
                    if (LootCatalog::MatchesAllWords(entry.search, m_search))
                        AddItem(0, entry.id, &entry);
            m_hits = m_rows.size();
            if (m_rows.empty())
                AddText(RowKind::Note, m_view.names == LoadState::Loading ? L"Die Namen der Gegenst\u00E4nde werden noch gelesen \u2026" :
                    m_view.names == LoadState::Failed ? L"Die Namen der Gegenst\u00E4nde sind nicht verf\u00FCgbar (siehe Log)." : L"Kein Gegenstand gefunden.");
        }
        else
        {
            if (m_view.state == ListState::Paused)
                AddText(RowKind::Note, L"Die Liste ist besch\u00E4digt. Automatisches Sammeln ist pausiert.");
            else if (m_view.state == ListState::FromBackup)
                AddText(RowKind::Note, L"Die Liste war besch\u00E4digt. Die letzte gute Kopie gilt.");
            else if (m_view.state == ListState::ReadOnly)
                AddText(RowKind::Note, L"Die Liste stammt von einer neueren Version und bleibt unver\u00E4ndert.");
            if (!m_seen.empty())
                AddText(RowKind::Heading, L"Zuletzt gesehen");
            for (const std::uint32_t id : m_seen)
                AddItem(1, id, catalog != nullptr ? catalog->Find(id) : nullptr);
            if (m_view.state != ListState::Paused)
            {
                AddText(RowKind::Heading, L"Ausgeschlossen");
                for (const auto& item : excluded)
                    AddItem(2, item.second, item.first);
                if (excluded.empty())
                    AddText(RowKind::Note, L"Nichts. Zum Hinzuf\u00FCgen oben einen Namen tippen.");
            }
            if (m_view.state == ListState::Paused || (!excluded.empty() && m_view.state != ListState::ReadOnly))
                AddText(RowKind::Reset, L"");
        }

        // The same row again, else what stands there now, else the first one.
        const auto selectable = [](const PageRow& row) { return row.kind == RowKind::Item || row.kind == RowKind::Reset; };
        auto found = m_rows.end();
        if (hadRow)
        {
            found = std::find_if(m_rows.begin(), m_rows.end(), [&](const PageRow& row) {
                return selectable(row) && row.kind == old.kind && row.section == old.section && row.id == old.id;
            });
            if (found == m_rows.end() && oldIndex < m_rows.size())
                found = std::find_if(m_rows.begin() + oldIndex, m_rows.end(), selectable);
        }
        if (found == m_rows.end())
            found = std::find_if(m_rows.begin(), m_rows.end(), selectable);
        m_selected = static_cast<std::size_t>(found - m_rows.begin());
        ScrollToSelected();
    }

    void ExclusionPage::ScrollToSelected()
    {
        const std::size_t last = m_rows.size() > kVisibleRows ? m_rows.size() - kVisibleRows : 0;
        // Headings and notes above the first item come into view with it.
        std::size_t top = m_selected;
        while (top > 0 && top < m_rows.size() && m_rows[top - 1].kind != RowKind::Item)
            --top;
        if (SelectedRow() == nullptr)
            m_first = 0;
        else if (top < m_first)
            m_first = top;
        else if (m_selected >= m_first + kVisibleRows)
            m_first = m_selected - kVisibleRows + 1;
        m_first = (std::min)(m_first, last);
    }

    void ExclusionPage::Move(int by, bool wrap)
    {
        std::vector<std::size_t> stops;
        std::size_t at = 0;
        for (std::size_t i = 0; i < m_rows.size(); ++i)
            if (m_rows[i].kind == RowKind::Item || m_rows[i].kind == RowKind::Reset)
            {
                if (i == m_selected)
                    at = stops.size();
                stops.push_back(i);
            }
        if (stops.empty())
            return;
        const std::ptrdiff_t count = static_cast<std::ptrdiff_t>(stops.size()), to = static_cast<std::ptrdiff_t>(at) + by;
        m_selected = stops[static_cast<std::size_t>(wrap ? (to + count) % count : (std::min)((std::max)(to, std::ptrdiff_t{ 0 }), count - 1))];
        ScrollToSelected();
    }

    void ExclusionPage::Wish(ListChange::Kind kind, const std::vector<std::uint32_t>& ids)
    {
        ListChange change;
        change.kind = kind;
        for (const std::uint32_t id : ids)
        {
            const CatalogEntry* const entry = m_view.catalog != nullptr ? m_view.catalog->Find(id) : nullptr;
            change.items.push_back({ id, entry != nullptr ? Narrow(entry->title) : std::string() });
        }
        m_changes.push_back(std::move(change));
    }

    void ExclusionPage::WishForName(ListChange::Kind kind)
    {
        const PageRow* const row = SelectedRow();
        if (row != nullptr && row->entry != nullptr && row->entry->sameName > 1)
            Wish(kind, m_view.catalog->IdsWithTitleOf(*row->entry));
    }

    void ExclusionPage::Act(std::uint32_t now)
    {
        const PageRow* const row = SelectedRow();
        if (row == nullptr)
            return;
        if (row->kind == RowKind::Item)
            Wish(row->excluded ? ListChange::Kind::Remove : ListChange::Kind::Add, { row->id });
        else if (ConfirmsReset(now))
        {
            m_confirm = false;
            Wish(ListChange::Kind::Reset, {});
        }
        else
        {
            m_confirm = true;
            m_confirmAt = now;
        }
    }

    void ExclusionPage::HandleKey(std::uint32_t vk, std::uint32_t now)
    {
        const bool acts = vk == VK_RETURN || vk == VK_NUMPAD5;
        if (!acts)
            m_confirm = false;
        const std::string before = m_search;
        switch (vk)
        {
        case VK_UP: case VK_NUMPAD8: Move(-1, true); break;
        case VK_DOWN: case VK_NUMPAD2: Move(1, true); break;
        case VK_PRIOR: Move(1 - static_cast<int>(kVisibleRows), false); break;
        case VK_NEXT: Move(static_cast<int>(kVisibleRows) - 1, false); break;
        case VK_RIGHT: WishForName(ListChange::Kind::Add); break;
        case VK_LEFT: WishForName(ListChange::Kind::Remove); break;
        case VK_DELETE:
            if (SelectedRow() != nullptr && SelectedRow()->excluded)
                Wish(ListChange::Kind::Remove, { SelectedRow()->id });
            break;
        case VK_BACK:
            if (!m_search.empty())
                m_search.pop_back();
            break;
        default:
            if (acts)
                Act(now);
            else if (GameInput::IsTextKey(vk) && m_search.size() < kMaxSearchChars && !(vk == VK_SPACE && m_search.empty()))
                m_search.push_back(static_cast<char>(vk >= 'A' && vk <= 'Z' ? vk - 'A' + 'a' : vk));   // VK_SPACE and digits are their characters
            break;
        }
        if (m_search != before)
            Rebuild(false);
    }

    void ExclusionPage::SetResult(ChangeResult result, std::uint32_t now)
    {
        m_haveNotice = result != ChangeResult::Done;
        m_notice = result;
        m_noticeAt = now;
    }

    std::wstring ExclusionPage::TitleOf(const PageRow& row, std::uint32_t now) const
    {
        if (row.kind == RowKind::Item)
            return row.entry != nullptr ? row.entry->title : L"Unbekannter Gegenstand " + IdText(row.id);
        if (row.kind != RowKind::Reset)
            return row.text;
        if (m_view.state == ListState::Paused)
            return ConfirmsReset(now) ? L"Wirklich eine leere Liste anlegen? Noch einmal Enter." : L"Neue leere Liste anlegen \u2026";
        return ConfirmsReset(now) ? L"Wirklich alles erlauben? Noch einmal Enter." : L"Liste zur\u00FCcksetzen \u2026";
    }

    std::wstring ExclusionPage::DetailOf(const PageRow& row) const
    {
        return row.entry != nullptr && row.entry->sameName > 1 ? row.entry->key : std::wstring();
    }

    std::wstring ExclusionPage::StatusLine(std::uint32_t skippedSources, std::uint32_t now, bool& warning) const
    {
        warning = m_haveNotice && now - m_noticeAt < kNoticeMs;
        if (warning)
            switch (m_notice)
            {
            case ChangeResult::Busy: return L"Nicht ge\u00E4ndert: Die Liste wird gerade bearbeitet. Bitte noch einmal.";
            case ChangeResult::TooMany: return L"Nicht ge\u00E4ndert: H\u00F6chstens 1024 Gegenst\u00E4nde sind m\u00F6glich.";
            case ChangeResult::Damaged: return L"Nicht ge\u00E4ndert: Die Liste ist besch\u00E4digt. Bitte neu anlegen.";
            case ChangeResult::NewerVersion: return L"Nicht ge\u00E4ndert: Die Liste stammt von einer neueren Version.";
            default: return L"Gilt nur bis zum Spielende: Speichern nicht m\u00F6glich.";
            }
        std::wstring text = Count(m_excludedIds.size(), L" Gegenstand ausgeschlossen", L" Gegenst\u00E4nde ausgeschlossen");
        if (!m_search.empty())
            text += L" \u00B7 " + Count(m_hits, L" Treffer", L" Treffer");
        else if (skippedSources != 0)
            text += L" \u00B7 " + Count(skippedSources, L" Fund liegen gelassen", L" Funde liegen gelassen");
        return text;
    }

    std::wstring ExclusionPage::InfoLine(int line) const
    {
        const PageRow* const row = SelectedRow();
        if (row == nullptr || row->kind != RowKind::Item)
            return std::wstring();
        if (row->entry != nullptr)
        {
            if (line == 0)
                return IdText(row->id) + L" \u00B7 " + row->entry->key;
            return row->entry->sameName < 2 ? std::wstring()
                : L"Pfeil rechts: alle " + std::to_wstring(row->entry->sameName) + L" mit diesem Namen ausschlie\u00DFen, links: erlauben";
        }
        // The memo of a name that the game files no longer have.
        const auto memo = std::find_if(m_view.excluded.begin(), m_view.excluded.end(), [&](const LootConfig::Exclusion& item) { return item.id == row->id; });
        return line == 0 && memo != m_view.excluded.end() && !memo->name.empty() ? L"Notiz in der Liste: " + LootCatalog::Widen(memo->name) : std::wstring();
    }
}
