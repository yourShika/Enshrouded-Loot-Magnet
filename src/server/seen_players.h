#pragma once
// seen_players.json in the data folder (CONTRACTS.md 11 rule 6): whom the administrator can release.
// The key can be traced back to a Steam account, so it is personal data: it stands only in this file.
// Worker thread only.

#include <cstdint>
#include <string>
#include <vector>

#include "server/server_json.h"
#include "server/server_policy.h"

namespace LootServer
{
    class SeenPlayers
    {
    public:
        static constexpr std::size_t kMaxPlayers = 64;
        static constexpr std::uint32_t kOnlineMs = 10000;  // so long without a call: gone
        static constexpr std::uint32_t kWriteMs = 60000;   // a new "last" alone is written this often

        explicit SeenPlayers(std::wstring path); // counts only calls from now on

        // Takes what the policy saw and writes the file if something changed. lines: for the log,
        // players only as player#<slot>. now: UTC, like UtcNow().
        void Update(std::uint32_t nowMs, const std::string& now, std::vector<std::string>& lines);

    private:
        // When the calls of a slot last changed. No tick is compared later than kOnlineMs after it was
        // taken, so a server that runs for weeks shows nobody who left long ago.
        struct Slot
        {
            std::uint64_t account = 0;
            std::uint32_t calls = 0, changedMs = 0;
            std::uint8_t rights = 0;
            bool online = false;
        };
        struct Online
        {
            std::string key;
            int number;
            const Slot* slot;
        };
        std::vector<Online> ReadOnline(std::uint32_t nowMs);
        bool Load(std::vector<std::string>& lines);
        bool Merge(std::uint32_t nowMs, const std::string& now, std::vector<std::string>& lines);

        std::wstring m_path;
        Slot m_slots[kSlots];
        Json::Value m_root;           // as in the file, with what this version does not know
        bool m_loaded = false;
        bool m_readOnly = false;      // the file comes from a newer version
        bool m_dirty = false;
        bool m_writeFailed = false;
        std::uint32_t m_lastWrite = 0;
    };
}
