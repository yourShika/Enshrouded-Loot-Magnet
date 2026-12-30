#pragma once
// Watches loot_server_settings.json and hands finished rules to the hooks. Worker thread only.

#include <memory>
#include <string>
#include <vector>

#include "server/server_files.h"
#include "server/server_settings.h"

namespace LootServer
{
    enum class SettingsState
    {
        kUnread,   // not readable since the start (another program holds it)
        kMissing,  // no file, and none can be created: the defaults count
        kValid,
        kDamaged,  // the last valid rules stay; without any, everybody is off. The file is never replaced
    };

    class SettingsFile
    {
    public:
        static constexpr std::uint32_t kKeepMs = 10000;  // a hook may still read rules that were replaced

        explicit SettingsFile(std::wstring path) : m_path(std::move(path)) {}
        ~SettingsFile();

        // Once per second. Reads the file if its size or time changed, creates it if there is none.
        // lines: for the log.
        void Poll(std::uint32_t nowMs, std::vector<std::string>& lines);

        SettingsState State() const { return m_state; }
        const ServerRules* Rules() const { return m_rules.get(); }  // nullptr: everybody is off

    private:
        void Replace(std::unique_ptr<ServerRules> rules, std::uint32_t nowMs);
        void Take(const std::string& text, std::uint32_t nowMs, std::vector<std::string>& lines);

        struct Retired
        {
            std::unique_ptr<ServerRules> rules;
            std::uint32_t sinceMs;
        };

        std::wstring m_path;
        FileStamp m_stamp;
        SettingsState m_state = SettingsState::kUnread;
        std::unique_ptr<ServerRules> m_rules;
        std::vector<Retired> m_retired;
        bool m_gone = false;                             // not there with the last look
        bool m_busyLogged = false;
        bool m_minedDropsLogged = false;
    };
}
