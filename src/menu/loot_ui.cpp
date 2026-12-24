// loot_ui.cpp - the interface of the menu side for src/loot/loot_mod.cpp (LootUi in menu_state.h).
// Puts the parts together: settings file, exclusion list, item names, menu and overlay.

#include <algorithm>
#include <atomic>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "catalog/catalog_loader.h"
#include "config/exclusion_list.h"
#include "config/file_io.h"
#include "config/menu_config.h"
#include "menu/loot_menu.h"
#include "menu/menu_state.h"
#include "overlay/overlay_host.h"

namespace LootUi
{
    namespace
    {
        constexpr std::uint32_t kFileCheckMs = 1000;
        constexpr std::uint32_t kKeepFilterMs = 10000;   // item_filter.h: as long as a hook could still look at it
        constexpr std::uint32_t kListBusyMs = 500;       // then a change is refused
        constexpr std::uint32_t kLockWaitMs = 5;         // per tick, the collecting must go on
        constexpr std::size_t kSeenItems = 5;

        // Worker thread only.
        void (*g_log)(const char*) = nullptr;
        std::wstring g_menuPath;
        std::uint64_t g_menuStamp = 0;
        std::uint32_t g_lastFileCheck = 0;
        LootConfig::MenuConfig g_config;

        LootConfig::ExclusionList g_list;
        std::vector<LootConfig::ListChange> g_changes;   // from the menu, oldest first, not carried out yet
        std::uint32_t g_changeSince = 0;                 // when the oldest one was tried first
        LootMenu::ExclusionView g_view;                  // what the menu got last
        std::vector<std::uint32_t> g_seenItems;          // newest first, each one once

        struct Snapshot { std::unique_ptr<LootFilter::ItemFilter> filter; std::uint32_t replacedAt; };
        std::vector<Snapshot> g_snapshots;               // the last one is published
        std::atomic<const LootFilter::ItemFilter*> g_published{ nullptr };

        // NoteSeen puts {time, id} into a slot; the worker empties them. 0 = free (an id is never 0).
        std::atomic<std::uint64_t> g_seen[64];
        std::atomic<std::uint32_t> g_nextSeen{ 0 };

        LootMenu::Environment ReadEnvironment()
        {
            LootMenu::Environment environment;
            DWORD process = 0;
            const HWND front = GetForegroundWindow();
            if (front != nullptr)
                GetWindowThreadProcessId(front, &process);
            environment.foreground = process == GetCurrentProcessId();
            CURSORINFO cursor{};
            cursor.cbSize = sizeof(cursor);
            environment.cursorVisible = GetCursorInfo(&cursor) && (cursor.flags & CURSOR_SHOWING) != 0;
            environment.canDraw = LootOverlay::CanDraw();
            return environment;
        }

        // The hooks and the menu get the list as it is now.
        void PublishList(std::uint32_t nowMs)
        {
            const LootFilter::ItemFilter* const old = g_published.load(std::memory_order_relaxed);
            auto filter = std::make_unique<LootFilter::ItemFilter>();
            g_list.Fill(*filter, old != nullptr ? old->version + 1 : 1);
            if (old == nullptr || filter->state != old->state || filter->count != old->count || !std::equal(filter->ids, filter->ids + filter->count, old->ids))
            {
                g_published.store(filter.get(), std::memory_order_release);
                if (!g_snapshots.empty())
                    g_snapshots.back().replacedAt = nowMs;
                g_snapshots.push_back({ std::move(filter), 0 });
            }
            g_view.state = g_list.State();
            g_view.excluded = g_list.Items();
            LootMenu::SetExclusions(g_view);
        }

        void CarryOutChanges(std::uint32_t nowMs, std::uint32_t lockWaitMs)
        {
            std::vector<LootConfig::ListChange> wishes = LootMenu::TakeListChanges();
            if (g_changes.empty())
                g_changeSince = nowMs;
            g_changes.insert(g_changes.end(), std::make_move_iterator(wishes.begin()), std::make_move_iterator(wishes.end()));
            while (!g_changes.empty())
            {
                const LootConfig::ChangeResult result = g_list.Apply(g_changes.front(), lockWaitMs);
                if (result == LootConfig::ChangeResult::Busy)
                {
                    if (nowMs - g_changeSince < kListBusyMs)
                        return;                          // again in the next tick
                    g_log("[Loot] list | loot_exclusions.json is in use by another program: change refused");
                    g_changes.clear();
                }
                else
                {
                    g_changes.erase(g_changes.begin());
                    g_changeSince = nowMs;
                }
                LootMenu::SetListResult(result, nowMs);
                PublishList(nowMs);
            }
        }

        void CollectSeen()
        {
            std::vector<std::uint64_t> news;
            for (std::atomic<std::uint64_t>& slot : g_seen)
                if (const std::uint64_t value = slot.exchange(0, std::memory_order_acquire))
                    news.push_back(value);
            std::sort(news.begin(), news.end());
            if (news.empty())
                return;
            for (const std::uint64_t value : news)
            {
                const std::uint32_t id = static_cast<std::uint32_t>(value);
                g_seenItems.erase(std::remove(g_seenItems.begin(), g_seenItems.end(), id), g_seenItems.end());
                g_seenItems.insert(g_seenItems.begin(), id);
            }
            if (g_seenItems.size() > kSeenItems)
                g_seenItems.resize(kSeenItems);
            LootMenu::SetSeenItems(g_seenItems);
        }
    }

    bool Start(const StartParams& params)
    {
        if (params.log == nullptr || params.configDir == nullptr)
            return false;
        g_log = params.log;
        const std::wstring directory = params.configDir;
        const std::uint32_t now = GetTickCount();

        g_menuPath = directory + L"\\loot_menu.json";
        g_config = LootConfig::LoadMenuConfig(g_menuPath, params.legacyConfigFile != nullptr ? params.legacyConfigFile : L"", g_log);
        g_menuStamp = LootConfig::FileStamp(g_menuPath);
        g_lastFileCheck = now;
        LootMenu::Initialize(g_log, g_config, now);

        // Only the first start opens the list. After a Stop it still has the changes that could not be
        // written, and g_changes those that found the list in use: both go on.
        g_changeSince = now;
        g_view = LootMenu::ExclusionView{};
        if (g_published.load(std::memory_order_relaxed) == nullptr)
            g_list.Open(directory + L"\\loot_exclusions.json", g_log);
        else
            g_list.Poll(now);
        PublishList(now);
        if (params.gameDir != nullptr && params.dataDir != nullptr)
            LootCatalog::StartLoading(params.gameDir, params.dataDir, g_log);
        return true;
    }

    void Tick(std::uint32_t nowMs)
    {
        if (nowMs - g_lastFileCheck >= kFileCheckMs)
        {
            g_lastFileCheck = nowMs;
            const std::uint64_t stamp = LootConfig::FileStamp(g_menuPath);
            if (stamp != g_menuStamp)
            {
                g_menuStamp = stamp;
                if (LootConfig::ReloadMenuConfig(g_menuPath, g_config, g_log))
                    LootMenu::SetOptions(g_config);
            }
            if (g_list.Poll(nowMs))
                PublishList(nowMs);
            g_snapshots.erase(std::remove_if(g_snapshots.begin(), g_snapshots.end() - 1,
                [&](const Snapshot& old) { return nowMs - old.replacedAt >= kKeepFilterMs; }), g_snapshots.end() - 1);
        }
        const LootCatalog::LoadState names = LootCatalog::State();
        if (names != g_view.names)
        {
            g_view.names = names;
            g_view.catalog = LootCatalog::Catalog();
            LootMenu::SetExclusions(g_view);
        }
        CollectSeen();
        LootMenu::Tick(nowMs, ReadEnvironment());
        CarryOutChanges(nowMs, kLockWaitMs);
        LootOverlay::FlushLog(g_log);
    }

    void Stop()
    {
        LootMenu::Shutdown();
        CarryOutChanges(GetTickCount(), kListBusyMs);
        LootCatalog::StopLoading();
        LootOverlay::FlushLog(g_log);
    }

    void SetActive(bool active)
    {
        LootMenu::SetActive(active);
    }

    const LootFilter::ItemFilter* CurrentFilter()
    {
        return g_published.load(std::memory_order_acquire);
    }

    void NoteSeen(const LootEngine::SeenItem& item)
    {
        if (item.itemId == 0)
            return;
        std::uint64_t free = 0;                          // a full slot: this sighting is dropped
        g_seen[g_nextSeen.fetch_add(1, std::memory_order_relaxed) % 64].compare_exchange_strong(free,
            (static_cast<std::uint64_t>(item.tickMs) << 32) | item.itemId, std::memory_order_release, std::memory_order_relaxed);
    }
}
