#include "server/server_settings.h"

#include "server/server_json.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace LootServer
{
    namespace
    {
        using Json::Value;

        constexpr const char* kRowNames[LootCore::kRows] = { "ground_pickables", "mined_drops", "enemy_corpses", "world_chests" };
        constexpr double kRowMaxM[LootCore::kRows] = { 12.0, 12.0, 12.0, 8.0 };
        constexpr double kMinRadiusM = 2.0, kMaxRadiusM = 12.0, kDefaultRadiusM = 6.0;

        // The reader of one object. The first mistake is kept as the path of its field.
        struct Fields
        {
            const Value& object;
            std::string prefix;
            std::string& wrong;

            bool Fail(std::string_view name) const
            {
                if (wrong.empty())
                    wrong = prefix + std::string(name);
                return false;
            }

            const Value* Get(const char* name, Json::Type type, bool required) const
            {
                const Value* value = object.Find(name);
                if (value == nullptr ? required : value->type != type)
                {
                    Fail(name);
                    return nullptr;
                }
                return value;
            }

            bool Flag(const char* name, bool& out) const
            {
                const Value* value = Get(name, Json::kBool, true);
                if (value != nullptr)
                    out = value->flag;
                return value != nullptr;
            }

            bool Number(const char* name, double low, double high, double& out) const
            {
                const Value* value = Get(name, Json::kNumber, true);
                if (value == nullptr)
                    return false;
                out = value->Number();
                return (out >= low && out <= high) || Fail(name);
            }

            bool Whole(const char* name, double low, double high, long long& out) const
            {
                double number = 0;
                if (!Number(name, low, high, number))
                    return false;
                out = static_cast<long long>(number);
                return std::floor(number) == number || Fail(name);
            }

            // A list of category names; without the list, none.
            bool Rows(bool required, std::uint32_t& rows) const
            {
                rows = 0;
                const Value* list = Get("categories", Json::kArray, required);
                if (list == nullptr)
                    return wrong.empty();
                for (const Value& item : list->items)
                {
                    const auto* row = std::find_if(std::begin(kRowNames), std::end(kRowNames),
                        [&](const char* name) { return item.type == Json::kString && item.text == name; });
                    if (row == std::end(kRowNames))
                        return Fail("categories");
                    rows |= 1u << (row - kRowNames);
                }
                return true;
            }
        };

        bool Matches(std::string_view text, std::string_view pattern) // 'd' in the pattern: a digit
        {
            return text.size() == pattern.size() && std::equal(text.begin(), text.end(), pattern.begin(),
                [](char c, char p) { return p == 'd' ? c >= '0' && c <= '9' : c == p; });
        }

        // "0x" and exactly `digits` hex digits with letters from `ten` on ('a' or 'A'), not 0.
        bool ParseHex(std::string_view text, std::size_t digits, char ten, std::uint64_t& out)
        {
            if (text.size() != digits + 2 || text.substr(0, 2) != "0x")
                return false;
            out = 0;
            for (const char c : text.substr(2))
            {
                const bool letter = c >= ten && c < ten + 6;
                if (!letter && (c < '0' || c > '9'))
                    return false;
                out = out << 4 | static_cast<std::uint64_t>(letter ? c - ten + 10 : c - '0');
            }
            return out != 0;
        }

        struct Limits
        {
            std::uint32_t rows = 0;
            double radius = 0;
        };

        // Checks the whole entry, also of a player who is off. everyone: without consent and label.
        bool ReadPlayer(const Value& entry, bool everyone, const Limits& limits, PlayerRules& out, std::uint32_t& asked, std::string& wrong,
            std::vector<std::string>& reduced)
        {
            if (entry.type != Json::kObject)
            {
                wrong = "entry";
                return false;
            }
            const Fields fields{ entry, "", wrong };
            bool enabled = false, confirmed = true;
            if (!fields.Flag("enabled", enabled) || !fields.Rows(false, asked))
                return false;
            if (!everyone)
            {
                if (const Value* consent = fields.Get("consent", Json::kObject, false))
                {
                    const Fields given{ *consent, "consent.", wrong };
                    const Value* at = nullptr;
                    if (!given.Flag("confirmed_by_player", confirmed) || (at = given.Get("at", Json::kString, true)) == nullptr)
                        return false;
                    if (!Matches(at->text, "dddd-dd-ddTdd:dd:ddZ"))
                        return given.Fail("at");
                }
                fields.Get("label", Json::kString, false);
            }
            const Value* radii = fields.Get("radius_m", Json::kObject, false);
            const Value* exclude = fields.Get("exclude", Json::kArray, false);
            if (!wrong.empty())
                return false;

            out.rows = asked & limits.rows;
            for (int row = 0; row < LootCore::kRows; ++row)
            {
                double radius = (std::min)(kDefaultRadiusM, limits.radius);
                if (radii != nullptr && radii->Find(kRowNames[row]) != nullptr)
                {
                    if (!Fields{ *radii, "radius_m.", wrong }.Number(kRowNames[row], kMinRadiusM, kRowMaxM[row], radius))
                        return false;
                    if (radius > limits.radius && (out.rows >> row & 1) != 0)
                        reduced.push_back(std::string("radius_m.") + kRowNames[row] + " is above limits.max_radius_m, the limit counts");
                    radius = (std::min)(radius, limits.radius);
                }
                out.radius[row] = static_cast<float>(radius);
                if (((asked & ~limits.rows & ~LootCore::kMinedDrops) >> row & 1) != 0)
                    reduced.push_back(std::string(kRowNames[row]) + " is not in limits.categories and stays off");
            }

            std::vector<std::uint32_t> ids;
            for (std::size_t i = 0; exclude != nullptr && i < exclude->items.size(); ++i)
            {
                const Value& item = exclude->items[i];
                std::uint64_t id = 0;
                if (item.type != Json::kString || !ParseHex(item.text, 8, 'A', id))
                    return fields.Fail("exclude");
                ids.push_back(static_cast<std::uint32_t>(id));
            }
            if (ids.size() > LootFilter::kMaxIds || !LootFilter::Build(out.filter, ids.data(), ids.size(), 1))
                return fields.Fail("exclude");
            out.on = enabled && confirmed;
            return true;
        }
    }

    const char* const kDefaultSettings = R"({
  "schema": 1,
  "revision": 0,
  "enabled": true,
  "observe_only": false,
  "limits": {
    "categories": ["ground_pickables", "enemy_corpses", "world_chests"],
    "max_radius_m": 8.0,
    "events_per_player_pass": 2,
    "events_per_tick": 4
  },
  "everyone": {
    "enabled": true,
    "categories": ["ground_pickables", "enemy_corpses"]
  },
  "players": {}
}
)";

    const PlayerRules* ServerRules::Find(std::uint64_t account) const
    {
        const auto found = std::lower_bound(players.begin(), players.end(), account,
            [](const PlayerRules& rules, std::uint64_t key) { return rules.account < key; });
        const PlayerRules& rules = found != players.end() && found->account == account ? *found : everyone;
        return rules.on ? &rules : nullptr;
    }

    std::size_t ServerRules::PlayersOn() const
    {
        return static_cast<std::size_t>(std::count_if(players.begin(), players.end(), [](const PlayerRules& rules) { return rules.on; }));
    }

    std::string FormatKey(std::uint64_t account)
    {
        char text[24];
        std::snprintf(text, sizeof(text), "0x%016llx", static_cast<unsigned long long>(account));
        return text;
    }

    bool ParseKey(std::string_view text, std::uint64_t& account) { return ParseHex(text, 16, 'a', account); }

    bool ParseSettings(std::string_view text, ServerRules& out, ParseReport& report)
    {
        report = ParseReport{};
        Value root;
        if (!Json::Parse(text, root, report.error))
            return false;
        std::string wrong;
        const Fields top{ root, "", wrong };
        ServerRules rules;
        long long schema = 0, perPass = 0, perTick = 0;
        const Value *limitsObject = nullptr, *players = nullptr;
        const bool topOk = root.type == Json::kObject && top.Whole("schema", 1, 1e9, schema) && top.Whole("revision", 0, 9e15, report.revision) &&
            top.Flag("enabled", rules.enabled) && top.Flag("observe_only", rules.observeOnly) &&
            (limitsObject = top.Get("limits", Json::kObject, true)) != nullptr && (players = top.Get("players", Json::kObject, true)) != nullptr;
        Limits limits;
        const auto limitsOk = [&]
        {
            const Fields fields{ *limitsObject, "limits.", wrong };
            return fields.Rows(true, limits.rows) && fields.Number("max_radius_m", kMinRadiusM, kMaxRadiusM, limits.radius) &&
                fields.Whole("events_per_player_pass", 1, 2, perPass) && fields.Whole("events_per_tick", 1, 8, perTick);
        };
        if (!topOk || !limitsOk())
        {
            report.error = "missing or wrong: " + (wrong.empty() ? std::string("the file is not an object") : wrong);
            return false;
        }
        // Whose mined drops these are cannot be proven on the server, so nobody gets them.
        report.minedDrops = (limits.rows & LootCore::kMinedDrops) != 0;
        limits.rows &= ~LootCore::kMinedDrops;
        rules.eventsPerPass = static_cast<std::uint8_t>(perPass);
        rules.eventsPerTick = static_cast<std::uint8_t>(perTick);
        if (schema > 1)
            report.notes.push_back("the settings come from a newer version: what this version does not know is ignored");

        const auto read = [&](const Value& entry, bool everyone, const std::string& name, PlayerRules& player)
        {
            std::vector<std::string> reduced;
            std::uint32_t asked = 0;
            wrong.clear();
            if (!ReadPlayer(entry, everyone, limits, player, asked, wrong, reduced))
                report.notes.push_back(name + " invalid: " + wrong);
            if (!player.on)
                return;
            for (const std::string& what : reduced)
                report.notes.push_back(name + ": " + what);
            report.minedDrops = report.minedDrops || (asked & LootCore::kMinedDrops) != 0;
        };
        if (const Value* everyone = root.Find("everyone"))
            read(*everyone, true, "everyone", rules.everyone);
        if (rules.everyone.on && rules.everyone.rows == 0)
            report.notes.push_back("everyone: no categories are left, nothing is collected");
        report.entries = players->members.size();
        for (std::size_t i = 0; i < players->members.size(); ++i)
        {
            const Json::Member& member = players->members[i];
            const std::string name = "player entry " + std::to_string(i + 1);
            PlayerRules player;
            std::string key = member.name; // typed by hand perhaps: capital letters name the same player
            std::transform(key.begin(), key.end(), key.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
            if (!ParseKey(key, player.account))
            {
                report.notes.push_back(name + " invalid: key");
                continue;
            }
            const auto same = std::find_if(rules.players.begin(), rules.players.end(), [&](const PlayerRules& other) { return other.account == player.account; });
            if (same != rules.players.end()) // nobody knows which entry is meant: off
            {
                same->on = false;
                report.notes.push_back(name + " invalid: key used twice");
                continue;
            }
            // Also an entry that is off or wrong stays in the list: everyone does not count for this player.
            read(member.value, false, name, player);
            rules.players.push_back(player);
        }
        std::sort(rules.players.begin(), rules.players.end(), [](const PlayerRules& a, const PlayerRules& b) { return a.account < b.account; });
        out = std::move(rules);
        return true;
    }
}
