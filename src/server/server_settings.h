#pragma once
// loot_server_settings.json (CONTRACTS.md section 11): for whom this server collects, and what.
// Pure: text in, finished rules out. Worker thread only; the hooks read the finished rules.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "loot/player_policy.h"

namespace LootServer
{
    // One player who is on: released by the administrator, confirmed by the player, entry without a mistake.
    struct PlayerRules
    {
        std::uint64_t account = 0;
        std::uint32_t rows = 0;                // RowBit, already reduced to what the server allows
        float radius[LootCore::kRows] = {};    // metres, already the smaller of both values
        LootFilter::ItemFilter filter;
    };

    struct ServerRules
    {
        bool enabled = false;
        bool observeOnly = false;
        std::uint8_t eventsPerPass = 1;
        std::uint8_t eventsPerTick = 1;
        std::vector<PlayerRules> players;      // ascending account, only those who are on

        const PlayerRules* Find(std::uint64_t account) const; // no lock, no allocation
    };

    struct ParseReport
    {
        std::string error;                     // why the whole file is not used
        std::vector<std::string> notes;        // log lines: players by their position, never by key or label
        long long revision = 0;
        std::size_t entries = 0;               // players in the file, on or not
        bool minedDrops = false;               // somebody asked for mined_drops, which this version ignores
    };

    // False: the file as a whole is wrong, out is unchanged. A mistake inside one player switches off
    // only this player and leaves a note.
    bool ParseSettings(std::string_view text, ServerRules& out, ParseReport& report);

    // "0x" and 16 lower-case hex digits, not 0. ParseKey takes nothing else.
    std::string FormatKey(std::uint64_t account);
    bool ParseKey(std::string_view text, std::uint64_t& account);
}
