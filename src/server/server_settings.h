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
    // One entry under "players", or "everyone" (account 0).
    struct PlayerRules
    {
        std::uint64_t account = 0;
        bool on = false;                       // off, or the entry has a mistake: this player gets nothing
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
        PlayerRules everyone;                  // for everybody who is not in players
        std::vector<PlayerRules> players;      // ascending account, every entry with a readable key, also those that are off

        // The entry of this player, or else everyone. nullptr: nothing for this player. No lock, no allocation.
        const PlayerRules* Find(std::uint64_t account) const;
        std::size_t PlayersOn() const;
    };

    struct ParseReport
    {
        std::string error;                     // why the whole file is not used
        std::vector<std::string> notes;        // log lines: players by their position, never by key or label
        long long revision = 0;
        std::size_t entries = 0;               // players in the file, on or not
        bool minedDrops = false;               // somebody asked for mined_drops, which this version ignores
    };

    // What the mod writes and uses if there is no file: ground, plants and enemies for everybody.
    extern const char* const kDefaultSettings;

    // False: the file as a whole is wrong, out is unchanged. A mistake inside one player or in everyone
    // switches off only this part and leaves a note.
    bool ParseSettings(std::string_view text, ServerRules& out, ParseReport& report);

    // "0x" and 16 lower-case hex digits, not 0. ParseKey takes nothing else.
    std::string FormatKey(std::uint64_t account);
    bool ParseKey(std::string_view text, std::uint64_t& account);
}
