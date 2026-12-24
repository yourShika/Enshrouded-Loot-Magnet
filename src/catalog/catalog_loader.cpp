#include "catalog/catalog_loader.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>

namespace LootCatalog
{
    namespace
    {
        // Written by StartLoading before the thread starts.
        std::wstring g_gameDir, g_dataDir;
        void (*g_log)(const char*) = nullptr;
        HANDLE g_thread = nullptr;                       // a plain handle: nothing to do when the process just ends

        std::atomic<bool> g_cancel{ false };
        std::atomic<LoadState> g_state{ LoadState::Failed };
        std::shared_ptr<const ItemCatalog> g_catalog;    // written before g_state becomes Ready, read after

        class GameFolder : public FileSource
        {
        public:
            explicit GameFolder(const std::wstring& folder) : m_folder(folder) {}

            bool Stat(const std::string& name, SourceFile& file) override
            {
                WIN32_FILE_ATTRIBUTE_DATA data{};
                if (!GetFileAttributesExW(PathOf(name).c_str(), GetFileExInfoStandard, &data))
                    return false;
                file.name = name;
                file.size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
                file.time = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
                return true;
            }

            bool Read(const std::string& name, std::uint64_t offset, std::uint8_t* to, std::size_t size) override
            {
                const HANDLE file = CreateFileW(PathOf(name).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, 0, nullptr);
                if (file == INVALID_HANDLE_VALUE)
                    return false;
                LARGE_INTEGER position{};
                position.QuadPart = static_cast<LONGLONG>(offset);
                bool ok = SetFilePointerEx(file, position, nullptr, FILE_BEGIN) != FALSE;
                while (ok && size != 0)
                {
                    DWORD read = 0;
                    ok = !g_cancel.load() && ReadFile(file, to, static_cast<DWORD>((std::min)(size, std::size_t{ 1 } << 18)), &read, nullptr) && read != 0;
                    to += read;
                    size -= read;
                }
                CloseHandle(file);
                return ok;
            }

        private:
            std::wstring PathOf(const std::string& name) const { return m_folder + L"\\" + std::wstring(name.begin(), name.end()); }

            std::wstring m_folder;
        };

        bool IsCurrent(FileSource& source, const CatalogFile& catalog)
        {
            std::string build;
            return !catalog.files.empty() && ReadBuild(source, build) && build == catalog.build &&
                std::all_of(catalog.files.begin(), catalog.files.end(), [&](const SourceFile& file) {
                    SourceFile now;
                    return source.Stat(file.name, now) && now == file;
                });
        }

        void Log(const std::string& text) { g_log(("[Loot] names | " + text).c_str()); }

        void Load()
        {
            const std::uint32_t start = GetTickCount();
            const std::wstring path = g_dataDir + L"\\item_catalog.json";
            GameFolder folder(g_gameDir);
            CatalogFile cached, fresh;
            const bool haveCache = ReadCatalogFile(path, cached);
            const bool current = haveCache && IsCurrent(folder, cached);
            std::string error;
            bool read = false;
            if (!current)
            {
                read = ReadBuild(folder, fresh.build) && ReadGameItems(folder, fresh.items, fresh.files, error);
                if (g_cancel.load())
                    return;
                if (!read)
                    Log("the game files could not be read (" + (error.empty() ? std::string("no build text in enshrouded.kfc") : error) +
                        (haveCache ? "): using the names of an older game version" : "): items are shown by number"));
                else if (!WriteCatalogFile(path, fresh))
                    Log("item_catalog.json could not be written");
            }
            if (!read && !haveCache)
                return;
            const std::vector<GameItem>& items = read ? fresh.items : cached.items;
            g_catalog = std::make_shared<const ItemCatalog>(items);
            char text[120];
            std::snprintf(text, sizeof(text), "%zu items from %s in %lu ms", items.size(), read ? "the game files" : "item_catalog.json", GetTickCount() - start);
            Log(text);
            g_state.store(LoadState::Ready);
        }

        DWORD WINAPI ThreadMain(LPVOID)
        {
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);   // processor, disk and memory
            try
            {
                Load();
            }
            catch (...)
            {
                Log("out of memory: items are shown by number");
            }
            LoadState loading = LoadState::Loading;
            g_state.compare_exchange_strong(loading, LoadState::Failed);
            return 0;
        }
    }

    void StartLoading(const std::wstring& gameDir, const std::wstring& dataDir, void (*log)(const char*))
    {
        StopLoading();
        g_gameDir = gameDir;
        g_dataDir = dataDir;
        g_log = log;
        g_cancel.store(false);
        g_state.store(LoadState::Loading);
        g_thread = CreateThread(nullptr, 0, &ThreadMain, nullptr, 0, nullptr);
        if (g_thread == nullptr)
            g_state.store(LoadState::Failed);
    }

    LoadState State() { return g_state.load(); }

    std::shared_ptr<const ItemCatalog> Catalog()
    {
        return State() == LoadState::Ready ? g_catalog : nullptr;
    }

    void StopLoading()
    {
        if (g_thread != nullptr)
        {
            g_cancel.store(true);
            WaitForSingleObject(g_thread, INFINITE);
            CloseHandle(g_thread);
            g_thread = nullptr;
        }
        g_state.store(LoadState::Failed);
        g_catalog.reset();
    }
}
