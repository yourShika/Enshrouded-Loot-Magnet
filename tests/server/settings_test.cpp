// The rules of CONTRACTS.md section 11 without the game: the settings file and its reader, the
// lookup of a player in BasicPlayerInfos, and seen_players.json.
//   settings_test <folder for files> <folder of the contract examples, or nothing>

#include "test_common.h"

#include "server/seen_players.h"
#include "server/server_policy.h"
#include "server/settings_file.h"

#include <algorithm>
#include <cstring>
#include <thread>

using namespace LootServer;

namespace
{
    std::wstring g_folder;

    const char* const kLimits = R"({"categories":["ground_pickables","enemy_corpses","world_chests"],"max_radius_m":8.0,)"
                                R"("events_per_player_pass":2,"events_per_tick":4})";
    const char* const kConsent = R"("consent":{"confirmed_by_player":true,"at":"2026-12-24T12:00:00Z"})";
    const char* const kKeyA = "0x0123456789abcdef";
    const char* const kKeyB = "0x1122334455667788";

    std::string Player(const std::string& key, const std::string& body) { return "\"" + key + "\":{" + body + "}"; }
    std::string On(const std::string& more = "") // everything the server allows
    {
        return std::string(R"("enabled":true,"categories":["ground_pickables","enemy_corpses","world_chests"],)") + kConsent + (more.empty() ? "" : "," + more);
    }
    std::string File(const std::string& players, const std::string& top = R"("enabled":true,"observe_only":false)", const std::string& limits = kLimits)
    {
        return R"({"schema":1,"revision":3,)" + top + R"(,"limits":)" + limits + R"(,"players":{)" + players + "}}";
    }

    struct Parsed
    {
        bool ok;
        ServerRules rules;
        ParseReport report;
        const PlayerRules* a() const { return rules.Find(kAccountA); }
        const PlayerRules* b() const { return rules.Find(kAccountB); }
    };
    Parsed Parse(const std::string& text)
    {
        Parsed p{};
        p.ok = ParseSettings(text, p.rules, p.report);
        TakeLog(p.report.error);
        for (const std::string& note : p.report.notes)
            TakeLog(note);
        return p;
    }
    bool Has(const ParseReport& report, const char* note)
    {
        for (const std::string& line : report.notes)
            if (line == note)
                return true;
        return false;
    }

    // ---- JSON ----

    void TestJson()
    {
        Json::Value v;
        std::string error;
        for (const char* good : { "{}", "[]", " { \"a\" : [ 1 , -2.5e3, true, false, null, \"x\\n\\u00e4\\ud83d\\ude00\" ] } ", "\xEF\xBB\xBF{}", "0", "\"\"" })
            CHECK(Json::Parse(good, v, error), "good: %s (%s)", good, error.c_str());
        for (const char* bad : { "", " ", "{", "}", "{\"a\"}", "{\"a\":}", "{\"a\":1,}", "[1,]", "[1 2]", "01", "1.", ".5", "+1", "1e", "-", "tru", "nul",
                 "'a'", "{a:1}", "\"a", "\"\\x\"", "\"\\u12\"", "\"\\ud83d\"", "\"\\udc00\"", "\"a\nb\"", "{} {}", "// x\n{}", "{\"a\":1,\"a\":2}", "\"\xFF\"",
                 "NaN", "Infinity" })
            CHECK(!Json::Parse(bad, v, error) && !error.empty(), "bad: %s", bad);
        CHECK(!Json::Parse(std::string(100000, '['), v, error), "too deep is refused, not a crash");
        CHECK(Json::Parse("{\n \"a\": 1,\n \"b\": x }", v, error) == false && error.find("line 3") == 0, "the line of a mistake: %s", error.c_str());

        // What is read and written back keeps its content.
        const std::string text = "{\n  \"a\": 1.50,\n  \"b\": [\n    {},\n    []\n  ],\n  \"c\": \"\\\"\\\\\\u0001\xC3\xA4\"\n}\n";
        CHECK(Json::Parse(text, v, error) && Json::Write(v) == text, "round trip: %s", Json::Write(v).c_str());
        CHECK(Json::Parse("\"\\u00e4\\ud83d\\ude00\\/\"", v, error) && v.text == "\xC3\xA4\xF0\x9F\x98\x80/", "escapes");
    }

    // ---- the rules ----

    void TestRules()
    {
        Parsed p = Parse(File(Player(kKeyA, On(R"("radius_m":{"enemy_corpses":5.0},"exclude":["0xACB994B8","0x00000001"],"label":"Geheimname")"))));
        CHECK(p.ok && p.rules.enabled && !p.rules.observeOnly && p.rules.eventsPerPass == 2 && p.rules.eventsPerTick == 4 && p.report.revision == 3, "top level");
        CHECK(p.a() != nullptr && p.a()->rows == (LootCore::kGround | LootCore::kEnemyCorpses | LootCore::kWorldChests), "rows");
        CHECK(p.a()->radius[0] == 6.0f && p.a()->radius[2] == 5.0f && p.a()->radius[3] == 6.0f, "6 m if nothing is given");
        CHECK(p.a()->filter.count == 2 && p.a()->filter.Contains(0xACB994B8) && p.a()->filter.Contains(1) && !p.a()->filter.Contains(2), "own list");
        CHECK(p.report.notes.empty() && !p.report.minedDrops, "nothing to say");

        // Rule 1: who is off.
        CHECK(Parse(File("")).rules.players.empty(), "nobody in the file");
        CHECK(p.b() == nullptr, "unknown player");
        p = Parse(File(Player(kKeyA, std::string(R"("enabled":false,"categories":["enemy_corpses"],)") + kConsent)));
        CHECK(p.ok && p.a() == nullptr && p.report.notes.empty() && p.report.entries == 1, "switched off");
        p = Parse(File(Player(kKeyA, R"("enabled":true,"categories":["enemy_corpses"],"consent":{"confirmed_by_player":false,"at":"2026-12-24T12:00:00Z"})")));
        CHECK(p.ok && p.a() == nullptr && p.report.notes.empty(), "not confirmed by the player");
        CHECK(!Parse(File(Player(kKeyA, On()), R"("enabled":false,"observe_only":false)")).rules.enabled, "main switch");
        CHECK(Parse(File("", R"("enabled":true,"observe_only":true)")).rules.observeOnly, "observe only");

        // Rule 2: the stricter value counts, and nothing is cut silently.
        p = Parse(File(Player(kKeyA, std::string(R"("enabled":true,)") + kConsent)));
        CHECK(p.a() != nullptr && p.a()->rows == 0, "no categories = none");
        const char* const narrow = R"({"categories":["enemy_corpses"],"max_radius_m":4.0,"events_per_player_pass":1,"events_per_tick":1})";
        p = Parse(File(Player(kKeyA, On(R"("radius_m":{"enemy_corpses":7.5,"world_chests":3})")), R"("enabled":true,"observe_only":false)", narrow));
        CHECK(p.a() != nullptr && p.a()->rows == LootCore::kEnemyCorpses && p.a()->radius[2] == 4.0f && p.a()->radius[3] == 3.0f && p.rules.eventsPerPass == 1, "limits win");
        CHECK(Has(p.report, "player entry 1: radius_m.enemy_corpses is above limits.max_radius_m, the limit counts") &&
                Has(p.report, "player entry 1: ground_pickables is not in limits.categories and stays off") && p.report.notes.size() == 3,
            "and the log says so (%zu)", p.report.notes.size());
        CHECK(Parse(File(Player(kKeyA, On()), R"("enabled":true,"observe_only":false)", narrow)).a()->radius[2] == 4.0f, "missing radius: the limit, if it is below 6 m");
        const char* const wide = R"({"categories":["ground_pickables","enemy_corpses","world_chests"],"max_radius_m":12,"events_per_player_pass":2,"events_per_tick":8})";
        p = Parse(File(Player(kKeyA, On(R"("radius_m":{"ground_pickables":12.0,"world_chests":8.0})")), R"("enabled":true,"observe_only":false)", wide));
        CHECK(p.a() != nullptr && p.a()->radius[0] == 12.0f && p.a()->radius[3] == 8.0f, "row maxima 12 m and 8 m");

        // A wrong value at the top or in limits: the file is invalid.
        const std::string players = Player(kKeyA, On());
        const std::string good = File(players);
        const struct { const char *from, *to, *field; } wrongTop[] = {
            { "\"schema\":1", "\"schema\":0", "schema" }, { "\"schema\":1", "\"schema\":\"1\"", "schema" }, { "\"schema\":1,", "", "schema" },
            { "\"revision\":3", "\"revision\":-1", "revision" }, { "\"revision\":3", "\"revision\":1.5", "revision" }, { "\"revision\":3,", "", "revision" },
            { "\"enabled\":true,\"observe_only\"", "\"enabled\":1,\"observe_only\"", "enabled" }, { "\"observe_only\":false", "\"observe_only\":null", "observe_only" },
            { ",\"observe_only\":false", "", "observe_only" }, { "\"max_radius_m\":8.0", "\"max_radius_m\":99.0", "limits.max_radius_m" },
            { "\"max_radius_m\":8.0", "\"max_radius_m\":1.9", "limits.max_radius_m" }, { "\"max_radius_m\":8.0,", "", "limits.max_radius_m" },
            { "\"max_radius_m\":8.0", "\"max_radius_m\":\"8\"", "limits.max_radius_m" },
            { "\"events_per_player_pass\":2", "\"events_per_player_pass\":3", "limits.events_per_player_pass" },
            { "\"events_per_player_pass\":2", "\"events_per_player_pass\":1.5", "limits.events_per_player_pass" },
            { "\"events_per_tick\":4", "\"events_per_tick\":9", "limits.events_per_tick" }, { "\"events_per_tick\":4", "\"events_per_tick\":0", "limits.events_per_tick" },
            { "{\"categories\":[\"ground_pickables\"", "{\"categories\":[\"everything\"", "limits.categories" }, { "\"limits\":{", "\"limit\":{", "limits" },
            { "\"players\":{", "\"player\":{", "players" } };
        for (const auto& w : wrongTop)
        {
            std::string text = good;
            const std::size_t at = text.find(w.from);
            CHECK(at != std::string::npos, "test text has %s", w.from);
            text.replace(at, std::strlen(w.from), w.to);
            p = Parse(text);
            CHECK(!p.ok && p.report.error == std::string("missing or wrong: ") + w.field && p.rules.players.empty(), "%s: %s", w.field, p.report.error.c_str());
        }
        CHECK(!Parse("[]").ok && !Parse("").ok && !Parse("{").ok, "no settings at all");

        // A wrong value inside one player: only this one is off, and the log names the position.
        const struct { std::string body; const char* field; } wrongPlayer[] = {
            { On(R"("radius_m":{"enemy_corpses":99.0})"), "radius_m.enemy_corpses" }, { On(R"("radius_m":{"world_chests":8.5})"), "radius_m.world_chests" },
            { On(R"("radius_m":{"enemy_corpses":1.5})"), "radius_m.enemy_corpses" }, { On(R"("radius_m":{"enemy_corpses":"6"})"), "radius_m.enemy_corpses" },
            { On(R"("radius_m":6)"), "radius_m" }, { On(R"("exclude":["0xacb994b8"])"), "exclude" }, { On(R"("exclude":["0x00000000"])"), "exclude" },
            { On(R"("exclude":[2897843384])"), "exclude" }, { On(R"("exclude":{})"), "exclude" }, { On(R"("label":5)"), "label" },
            { std::string(R"("enabled":"yes",)") + kConsent, "enabled" }, { kConsent, "enabled" }, { R"("enabled":true)", "consent" },
            { R"("enabled":true,"consent":true)", "consent" }, { R"("enabled":true,"consent":{"at":"2026-12-24T12:00:00Z"})", "consent.confirmed_by_player" },
            { R"("enabled":true,"consent":{"confirmed_by_player":true})", "consent.at" },
            { R"("enabled":true,"consent":{"confirmed_by_player":true,"at":"yesterday"})", "consent.at" },
            { R"("enabled":true,"consent":{"confirmed_by_player":1,"at":"2026-12-24T12:00:00Z"})", "consent.confirmed_by_player" },
            { std::string(R"("enabled":true,"categories":["chests"],)") + kConsent, "categories" },
            { std::string(R"("enabled":true,"categories":"enemy_corpses",)") + kConsent, "categories" } };
        for (const auto& w : wrongPlayer)
        {
            p = Parse(File(Player(kKeyB, On()) + "," + Player(kKeyA, w.body)));
            CHECK(p.ok && p.a() == nullptr && p.b() != nullptr && Has(p.report, (std::string("player entry 2 invalid: ") + w.field).c_str()) && p.report.notes.size() == 1,
                "only one player is off because of %s: %s", w.field, p.report.notes.empty() ? "" : p.report.notes[0].c_str());
        }
        p = Parse(File("\"" + std::string(kKeyA) + "\":5," + Player(kKeyB, On())));
        CHECK(p.ok && p.a() == nullptr && p.b() != nullptr && Has(p.report, "player entry 1 invalid: entry"), "no object");

        // The list fits or the entry is wrong; it is never cut.
        const auto list = [](int count) {
            std::string ids;
            char id[16];
            for (int i = 1; i <= count; ++i)
            {
                std::snprintf(id, sizeof(id), "%s\"0x%08X\"", i == 1 ? "" : ",", i);
                ids += id;
            }
            return "\"exclude\":[" + ids + "]";
        };
        CHECK(Parse(File(Player(kKeyA, On(list(1024))))).a()->filter.count == 1024, "1024 items");
        CHECK(Parse(File(Player(kKeyA, On(list(1025))))).a() == nullptr, "1025 items");

        // Rule 3: the key.
        for (const char* key : { "81985529216486895", "0x0123456789ABCDEF", "0x0000000000000000", "0123456789abcdef", "0x0123456789abcde", "0x0123456789abcdef0", "0X0123456789abcdef", "" })
        {
            p = Parse(File(Player(key, On()) + "," + Player(kKeyB, On())));
            CHECK(p.ok && p.rules.players.size() == 1 && p.b() != nullptr && Has(p.report, "player entry 1 invalid: key"), "key %s", key);
        }
        std::uint64_t account = 0;
        CHECK(FormatKey(kAccountA) == kKeyA && ParseKey(kKeyA, account) && account == kAccountA, "key both ways");

        // Rule 7: mined drops.
        const char* const all = R"({"categories":["ground_pickables","mined_drops","enemy_corpses","world_chests"],"max_radius_m":8,"events_per_player_pass":2,"events_per_tick":4})";
        p = Parse(File(Player(kKeyA, std::string(R"("enabled":true,"categories":["mined_drops","enemy_corpses"],)") + kConsent), R"("enabled":true,"observe_only":false)", all));
        CHECK(p.ok && p.report.minedDrops && p.a()->rows == LootCore::kEnemyCorpses && p.report.notes.empty(), "mined_drops may be set but does nothing");

        // Unknown keys and a newer version: read what is known.
        std::string newer = File(Player(kKeyA, On(R"("later":{"x":[1]})")), R"("enabled":true,"observe_only":false,"new":[])");
        CHECK(Parse(newer).a() != nullptr && Parse(newer).report.notes.empty(), "unknown keys do not matter");
        newer.replace(newer.find("\"schema\":1"), 10, "\"schema\":2");
        CHECK(Parse(newer).a() != nullptr && Parse(newer).report.notes.size() == 1, "schema 2 is read, with a line");

        // Many players: each finds his own rules.
        std::string many;
        for (std::uint64_t i = 1; i <= 300; ++i)
            many += (many.empty() ? "" : ",") + Player(FormatKey(i * 0x9E3779B97F4A7C15ull), On("\"exclude\":[\"0x" + FormatKey(i).substr(10) + "\"]"));
        for (std::size_t at = 0; (at = many.find("\"exclude\":[\"0x", at)) != std::string::npos; at += 24) // upper case, as the format wants
            for (std::size_t k = at + 14; k < at + 22; ++k)
                many[k] = static_cast<char>(std::toupper(many[k]));
        p = Parse(File(many));
        CHECK(p.ok && p.rules.players.size() == 300, "300 players (%zu)", p.rules.players.size());
        for (std::uint64_t i = 1; i <= 300; ++i)
        {
            const PlayerRules* player = p.rules.Find(i * 0x9E3779B97F4A7C15ull);
            CHECK(player != nullptr && player->filter.count == 1 && player->filter.ids[0] == i, "player %llu", static_cast<unsigned long long>(i));
        }
    }

    // The example files for administrators without the launcher: the reader must take them as they are.
    void TestGuides()
    {
        for (const wchar_t* path : { L"packaging\\server\\ANLEITUNG.txt", L"docs\\server.md" })
        {
            std::string text = ReadAll(path);
            text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
            const std::size_t from = text.find("\n{\n"), to = text.find("\n}\n", from);
            CHECK(from != std::string::npos && to != std::string::npos, "%ls has an example", path);
            if (from == std::string::npos || to == std::string::npos)
                continue;
            const Parsed p = Parse(text.substr(from + 1, to - from + 1));
            CHECK(p.ok && p.report.error.empty() && p.report.notes.empty() && p.report.entries == 1 && p.rules.enabled && !p.rules.observeOnly,
                "%ls: accepted without a note (%s)", path, p.report.error.c_str());
            CHECK(p.a() != nullptr && p.a()->rows == (LootCore::kGround | LootCore::kEnemyCorpses) && p.a()->radius[2] == 6.0f, "%ls: the player is on", path);
        }
    }

    // The files of the contract: the good one is accepted, of the bad ones never the bad part.
    void TestExamples(const std::wstring& folder)
    {
        const Parsed good = Parse(ReadAll(folder + L"\\loot_server_settings.json"));
        CHECK(good.ok && good.a() != nullptr && good.a()->rows == (LootCore::kGround | LootCore::kEnemyCorpses) && good.a()->radius[2] == 6.0f && good.a()->filter.Contains(0xACB994B8),
            "contract example");
        const struct { const wchar_t* name; bool fileOk; } bad[] = { { L"server-no-consent", true }, { L"server-number-key", true }, { L"server-radius", false } };
        for (const auto& b : bad)
        {
            Json::Value whole;
            std::string error;
            CHECK(Json::Parse(ReadAll(folder + L"\\invalid\\" + b.name + L".json"), whole, error) && whole.Find("document") != nullptr, "bad example is there");
            const Parsed p = Parse(Json::Write(*whole.Find("document")));
            CHECK(p.ok == b.fileOk && p.rules.players.empty(), "bad example %ls switches nobody on", b.name);
        }
    }

    // ---- the lookup of a player ----

    struct Infos
    {
        std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(64 * 0xA0, 0);
        void Set(int player, std::uint64_t account, std::uint32_t generation = 1, std::uint8_t rights = 0x3F)
        {
            Raw(player, static_cast<std::uint32_t>(player), generation << 6 | static_cast<std::uint32_t>(player - 1), account, rights);
        }
        void Raw(int player, std::uint32_t id, std::uint32_t handle, std::uint64_t account, std::uint8_t rights = 0x3F)
        {
            std::uint8_t* entry = bytes.data() + (player - 1) * 0xA0;
            std::memset(entry, 0xCC, 0xA0); // everything the lookup must not depend on
            std::memcpy(entry, &id, 4);
            std::memcpy(entry + 4, &handle, 4);
            std::memcpy(entry + 8, &account, 8);
            entry[0x9D] = rights;
        }
    };

    LootCore::MagnetCall Call(const Infos& infos, std::uint32_t player, std::uint32_t nowMs = 1000)
    {
        LootCore::MagnetCall call;
        call.basicPlayerInfos = infos.bytes.data();
        call.playerId = player;
        call.world = 1;
        call.nowMs = nowMs;
        call.autoCollect = true;
        return call;
    }

    void TestLookup()
    {
        const Parsed p = Parse(File(Player(kKeyA, On(R"("exclude":["0x00000007"])")) + "," + Player(kKeyB, std::string(R"("enabled":false,)") + kConsent)));
        LootCore::PlayerPolicy out;
        Infos infos;
        infos.Set(3, kAccountA);
        PublishRules(nullptr);
        CHECK(ServerPolicy(Call(infos, 3), out) == LootCore::kVanilla, "no rules yet: everybody is off");
        PublishRules(&p.rules);
        CHECK(ServerPolicy(Call(infos, 3), out) == LootCore::kCollect && out.sessionKey != 0 && out.rows == p.a()->rows && out.radius[2] == 6.0f && out.filter == &p.a()->filter &&
                out.eventsPerPass == 2 && out.extraCorpseDelayMs == 0,
            "A is on");
        const std::uint64_t first = out.sessionKey;
        const auto decide = [&](std::uint32_t player) { return ServerPolicy(Call(infos, player), out); };

        infos.Set(4, kAccountB);
        infos.Set(5, kAccountC);
        CHECK(decide(4) == LootCore::kVanilla && decide(5) == LootCore::kVanilla, "B is known but off, C is unknown");
        CHECK(decide(0) == LootCore::kVanilla && decide(65) == LootCore::kVanilla && decide(0xFFFFFFFF) == LootCore::kVanilla && decide(6) == LootCore::kVanilla,
            "ids that are no slot, and an empty slot");
        LootCore::MagnetCall call = Call(infos, 3);
        call.basicPlayerInfos = nullptr;
        CHECK(ServerPolicy(call, out) == LootCore::kVanilla, "no table");

        infos.Raw(3, 4, 1 << 6 | 2, kAccountA);
        CHECK(decide(3) == LootCore::kVanilla, "the entry says another id");
        infos.Raw(3, 3, 0, kAccountA);
        CHECK(decide(3) == LootCore::kVanilla, "dead handle");
        infos.Raw(3, 3, 1 << 6 | 3, kAccountA);
        CHECK(decide(3) == LootCore::kVanilla, "the handle belongs to another slot");
        infos.Raw(3, 3, 1 << 6 | 2, 0);
        CHECK(decide(3) == LootCore::kVanilla, "no account");
        infos.Set(3, kAccountA);
        CHECK(decide(3) == LootCore::kCollect && out.sessionKey == first, "the same session again: the same key");

        // The slot goes to somebody else, and A comes back, here and in another slot.
        infos.Set(3, kAccountC, 2);
        CHECK(decide(3) == LootCore::kVanilla, "the slot was reused by an unknown account: he gets nothing of A");
        infos.Set(3, kAccountA, 3);
        CHECK(decide(3) == LootCore::kCollect && out.sessionKey != first, "A is back: allowed, as a new session");
        infos.Set(9, kAccountA, 1);
        const std::uint64_t third = out.sessionKey;
        CHECK(decide(9) == LootCore::kCollect && out.sessionKey != first && out.sessionKey != third, "another slot");
        call = Call(infos, 3);
        call.world = 2;
        CHECK(ServerPolicy(call, out) == LootCore::kCollect && out.sessionKey != third, "another world is another session");

        // Rule 8, and the rights, which the engine itself checks for every event.
        call = Call(infos, 3);
        call.autoCollect = false;
        CHECK(ServerPolicy(call, out) == LootCore::kCollect && out.rows == (LootCore::kEnemyCorpses | LootCore::kWorldChests), "auto-collect off: no loose items");
        const Parsed ground = Parse(File(Player(kKeyA, std::string(R"("enabled":true,"categories":["ground_pickables"],)") + kConsent)));
        PublishRules(&ground.rules);
        CHECK(ServerPolicy(call, out) == LootCore::kFilterOnly && out.rows == 0 && out.filter != nullptr, "then nothing is left: only the own list holds");
        const Parsed off = Parse(File(Player(kKeyA, On()), R"("enabled":false,"observe_only":false)"));
        PublishRules(&off.rules);
        CHECK(ServerPolicy(Call(infos, 3), out) == LootCore::kVanilla, "main switch off");
        PublishRules(&p.rules);
        Sighting seen;
        infos.Set(3, kAccountA, 3, 0x01);
        CHECK(decide(3) == LootCore::kCollect && ReadSighting(3, seen) && seen.rights == 0x01 && seen.account == kAccountA, "rights changed: seen");
        CHECK(!ReadSighting(64, seen), "nobody in slot 64 yet");

        // 16 players with ids up to 64, every second one released; one entry is damaged.
        std::string players;
        Infos full;
        for (int i = 0; i < 16; ++i)
        {
            const int id = 4 * (i + 1);
            const std::uint64_t account = 0xA000 + static_cast<std::uint64_t>(id);
            full.Set(id, account);
            if (i % 2 == 0)
                players += (players.empty() ? "" : ",") + Player(FormatKey(account), On());
        }
        const Parsed half = Parse(File(players));
        PublishRules(&half.rules);
        const auto count = [&] {
            int on = 0;
            for (int i = 0; i < 16; ++i)
            {
                const bool may = ServerPolicy(Call(full, 4u * (i + 1)), out) == LootCore::kCollect;
                CHECK(!may || i % 2 == 0, "player %d", i);
                on += may ? 1 : 0;
            }
            return on;
        };
        CHECK(count() == 8, "half of 16 players");
        full.Raw(20, 0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEFDEADBEEFull);
        CHECK(count() == 7, "one damaged entry: the others go on");
        CHECK(PolicyFaults() == 0, "no fault so far");

        // While the rules change under four hook threads, every answer is one whole snapshot.
        const Parsed small = Parse(File(Player(kKeyA, On(R"("radius_m":{"enemy_corpses":2.0},"exclude":["0x00000001"])"))));
        const Parsed large = Parse(File(Player(kKeyA, On(R"("radius_m":{"enemy_corpses":8.0},"exclude":["0x00000008","0x00000009"])"))));
        std::atomic<bool> stop{ false };
        std::atomic<int> mixed{ 0 }, asked{ 0 };
        PublishRules(&small.rules);
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t)
            threads.emplace_back([&] {
                LootCore::PlayerPolicy policy;
                while (!stop.load())
                {
                    if (ServerPolicy(Call(infos, 3), policy) != LootCore::kCollect || policy.filter->count != (policy.radius[2] == 2.0f ? 1 : 2))
                        ++mixed;
                    ++asked;
                }
            });
        for (int i = 0; i < 2000 || asked < 20000; ++i)
        {
            PublishRules(i % 2 == 0 ? &large.rules : &small.rules);
            Sighting now;
            if (ReadSighting(3, now) && now.account != kAccountA)
                ++mixed;
            SwitchToThread();
        }
        stop = true;
        for (std::thread& t : threads)
            t.join();
        CHECK(mixed == 0, "%d questions, %d mixed answers", asked.load(), mixed.load());
        PublishRules(nullptr);
    }

    // Last: the counter stays.
    void TestLookupFaults()
    {
        const Parsed p = Parse(File(Player(kKeyA, On())));
        PublishRules(&p.rules);
        Infos infos;
        infos.Set(3, kAccountA);
        LootCore::PlayerPolicy out;
        LootCore::MagnetCall broken = Call(infos, 3);
        broken.basicPlayerInfos = reinterpret_cast<const void*>(0x10);
        for (std::uint32_t i = 1; i < kMaxPolicyFaults; ++i)
            CHECK(ServerPolicy(broken, out) == LootCore::kVanilla && PolicyFaults() == i, "a table that cannot be read: vanilla");
        CHECK(ServerPolicy(Call(infos, 3), out) == LootCore::kCollect, "the others go on");
        CHECK(ServerPolicy(broken, out) == LootCore::kVanilla && ServerPolicy(broken, out) == LootCore::kVanilla && PolicyFaults() == kMaxPolicyFaults, "it is not tried for ever");
        CHECK(ServerPolicy(Call(infos, 3), out) == LootCore::kVanilla, "then everybody is off");
        PublishRules(nullptr);
    }

    // ---- the files ----

    void TestSettingsFile()
    {
        const std::wstring path = g_folder + L"\\loot_server_settings.json";
        const auto poll = [&](SettingsFile& file, std::uint32_t now) {
            std::vector<std::string> lines;
            file.Poll(now, lines);
            TakeLog(lines);
        };
        Infos infos;
        infos.Set(3, kAccountA);
        const auto isOn = [&] {
            LootCore::PlayerPolicy out;
            return ServerPolicy(Call(infos, 3), out) == LootCore::kCollect;
        };
        {
            SettingsFile file(path);
            CHECK(file.State() == SettingsState::kUnread, "nothing read yet");
            poll(file, 1000);
            poll(file, 2000);
            CHECK(file.State() == SettingsState::kMissing && !isOn() && LogCount("everybody is off") == 1, "no file: off, one line");
            WriteAll(path, File(Player(kKeyA, On(R"("label":"Geheimname")"))));
            poll(file, 3000);
            CHECK(file.State() == SettingsState::kValid && isOn() && LogCount("accepted: revision 3, 1 of 1 players on") == 1, "accepted with the next look");
            poll(file, 4000);
            CHECK(LogCount("accepted: revision 3") == 1, "an unchanged file is not read again");

            const ServerRules* before = file.Rules();
            WriteAll(path, "{ \"schema\": 1, \"revision\": 4, ");
            poll(file, 5000);
            CHECK(file.State() == SettingsState::kDamaged && file.Rules() == before && isOn() && LogCount("NOT accepted: line 1") == 1, "damaged while running: the last valid rules stay");
            poll(file, 6000);
            CHECK(LogCount("NOT accepted") == 1, "one line only");
            WriteAll(path, "\xEF\xBB\xBF" + File(Player(kKeyA, std::string(R"("enabled":false,)") + kConsent)));
            poll(file, 7000);
            CHECK(file.State() == SettingsState::kValid && !isOn(), "repaired, with a byte order mark: switched off");
            CHECK(before->players.size() == 1, "a hook may still read the old rules");
            CHECK(ReadAll(path).size() > 10 && !Exists(path + L".tmp") && !Exists(path + L".bad"), "the mod never writes this file");

            WriteAll(path, File(Player(kKeyA, On())));
            poll(file, 30000);
            CHECK(isOn(), "on again");
            // Another program holds the file.
            WriteAll(path, File(Player(kKeyA, On(R"("label":"Zweitname")"))));
            const HANDLE holder = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            poll(file, 31000);
            poll(file, 32000);
            CHECK(isOn() && LogCount("cannot be read now") == 1, "held by somebody: the rules stay, one line");
            CloseHandle(holder);
            poll(file, 33000);
            CHECK(isOn() && LogCount("1 of 1 players on") == 3, "read when it is free");
            DeleteFileW(path.c_str());
            poll(file, 34000);
            CHECK(file.State() == SettingsState::kMissing && !isOn() && file.Rules() == nullptr, "deleted: everybody is off");
        }
        {
            // Damaged at the start: everybody is off. One wrong player in a good file: only he is.
            WriteAll(path, "not json");
            SettingsFile file(path);
            poll(file, 1000);
            CHECK(file.State() == SettingsState::kDamaged && file.Rules() == nullptr && !isOn() && LogCount("not a value | everybody is off") == 1, "damaged at the start");
            infos.Set(4, kAccountB);
            WriteAll(path, File(Player(kKeyA, On(R"("radius_m":{"enemy_corpses":50})")) + "," + Player(kKeyB, On())));
            poll(file, 2000);
            LootCore::PlayerPolicy out;
            CHECK(!isOn() && ServerPolicy(Call(infos, 4), out) == LootCore::kCollect && LogCount("player entry 1 invalid: radius_m.enemy_corpses") >= 1, "one player with a wrong radius");
            const std::string drops = R"({"categories":["mined_drops"],"max_radius_m":8,"events_per_player_pass":2,"events_per_tick":4})";
            for (int i = 0; i < 3; ++i)
            {
                WriteAll(path, File("", R"("enabled":true,"observe_only":false)", drops) + std::string(i, ' '));
                poll(file, 3000 + 1000 * i);
            }
            CHECK(LogCount("mined_drops is ignored") == 1, "said once, however often the file changes");
        }
        {
            // One file for several servers: here is only a link to it.
            const std::wstring shared = g_folder + L"\\shared.json";
            DeleteFileW(path.c_str());
            WriteAll(shared, File(Player(kKeyA, On())));
            if (CreateSymbolicLinkW(path.c_str(), shared.c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE))
            {
                const int accepted = LogCount("1 of 1 players on");
                SettingsFile file(path);
                for (std::uint32_t now = 1000; now <= 20000; now += 1000)
                    poll(file, now);
                CHECK(isOn() && LogCount("1 of 1 players on") == accepted + 1, "a link is read once, not with every look (%d times)", LogCount("1 of 1 players on") - accepted);
                WriteAll(shared, File(Player(kKeyA, std::string(R"("enabled":false,)") + kConsent)));
                poll(file, 21000);
                CHECK(!isOn(), "a change of the file behind the link counts");
                DeleteFileW(shared.c_str());
                poll(file, 22000);
                CHECK(file.State() == SettingsState::kMissing, "a link to nothing is no file");
            }
            else
                std::printf("symbolic links cannot be made here (error %lu): not checked\n", GetLastError());
        }
        LootCore::PlayerPolicy out;
        CHECK(ServerPolicy(Call(infos, 4), out) == LootCore::kVanilla, "without the watcher nobody is on");
    }

    void TestSeenPlayers()
    {
        const std::wstring path = g_folder + L"\\seen_players.json";
        PublishRules(nullptr);
        std::uint32_t now = 0xFFFFF000u; // the tick counter starts again on the way
        const auto see = [&](std::uint32_t player, std::uint64_t account, std::uint8_t rights = 0x3F) {
            Infos infos;
            infos.Set(static_cast<int>(player), account, 1, rights);
            LootCore::PlayerPolicy out;
            CHECK(ServerPolicy(Call(infos, player, now), out) == LootCore::kVanilla, "nobody is on");
        };
        const auto update = [&](SeenPlayers& seen, const char* time) {
            std::vector<std::string> lines;
            seen.Update(now, time, lines);
            TakeLog(lines);
        };
        const auto read = [&] {
            Json::Value root;
            std::string error;
            CHECK(Json::Parse(ReadAll(path), root, error) && root.Find("schema")->text == "1", "seen_players.json is valid");
            return root;
        };
        const auto field = [](const Json::Value& root, std::size_t i, const char* name) {
            const Json::Value& v = *root.Find("players")->items.at(i).Find(name);
            return v.type == Json::kBool ? std::string(v.flag ? "true" : "false") : v.text;
        };
        {
            SeenPlayers seen(path);
            update(seen, "2026-12-24T12:00:00Z");
            CHECK(!Exists(path), "nobody seen: no file");
            see(3, kAccountA);
            see(4, kAccountC, 0x01);
            update(seen, "2026-12-24T12:00:01Z");
            Json::Value root = read();
            CHECK(root.Find("players")->items.size() == 2 && field(root, 0, "key") == kKeyA && field(root, 0, "slot") == "3" && field(root, 0, "rights") == "63" &&
                    field(root, 0, "first") == "2026-12-24T12:00:01Z" && field(root, 0, "online") == "true" && field(root, 1, "rights") == "1",
                "also players who are not released are listed: %s", ReadAll(path).c_str());
            CHECK(root.Find("players")->items[0].members.size() == 6, "key, slot, rights, first, last, online and nothing else");
            CHECK(LogCount("player#3 is on the server for the first time") == 1, "the log names only the slot");

            now += 5000;
            see(3, kAccountA);
            see(4, kAccountC, 0x01);
            update(seen, "2026-12-24T12:00:06Z");
            CHECK(field(read(), 0, "last") == "2026-12-24T12:00:01Z", "a later time alone is not written every second");
            now += 5000;
            see(3, kAccountA, 0x0F);
            see(4, kAccountC, 0x01);
            update(seen, "2026-12-24T12:00:11Z");
            CHECK(field(read(), 0, "rights") == "15" && field(read(), 0, "last") == "2026-12-24T12:00:11Z", "changed rights are");
            now += 10000;
            see(9, kAccountA); // reconnected into another slot; C is gone
            update(seen, "2026-12-24T12:00:21Z");
            root = read();
            CHECK(root.Find("players")->items.size() == 2 && field(root, 0, "slot") == "9" && field(root, 0, "online") == "true" && field(root, 1, "online") == "false" &&
                    field(root, 1, "last") == "2026-12-24T12:00:11Z" && LogCount("player#4 has left") == 1,
                "the same account keeps its entry");
        }
        {
            // The next start: what another version wrote stays, and nobody is online.
            std::string text = ReadAll(path);
            text.insert(text.find("\"schema\""), "\"later\": \"kept\",\n  ");
            text.insert(text.find("\"key\""), "\"note\": 5, ");
            WriteAll(path, "\xEF\xBB\xBF" + text);
            now += 100000;
            SeenPlayers seen(path);
            update(seen, "2026-12-25T12:00:00Z");
            const Json::Value root = read();
            CHECK(root.Find("later") != nullptr && root.Find("players")->items[0].Find("note")->text == "5" && field(root, 0, "online") == "false" &&
                    field(root, 0, "last") == "2026-12-24T12:00:21Z",
                "unknown keys are kept, online is not");
            // 64 at most: who has been away longest makes room.
            for (int i = 0; i < 63; ++i)
            {
                see(1 + i, 0x5000 + static_cast<std::uint64_t>(i));
                update(seen, "2026-12-25T12:00:01Z");
            }
            const Json::Value full = read();
            bool hasA = false, hasC = false;
            for (const Json::Value& player : full.Find("players")->items)
            {
                hasA = hasA || player.Find("key")->text == kKeyA;
                hasC = hasC || player.Find("key")->text == FormatKey(kAccountC);
            }
            CHECK(full.Find("players")->items.size() == 64 && hasA && !hasC, "64 entries (%zu)", full.Find("players")->items.size());

            // It cannot be written: the old file stays, one line.
            const std::string before = ReadAll(path);
            const HANDLE holder = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            now += 1000;
            see(64, 0x6000);
            update(seen, "2026-12-25T12:00:02Z");
            now += SeenPlayers::kWriteMs;
            update(seen, "2026-12-25T12:01:02Z");
            CloseHandle(holder);
            CHECK(ReadAll(path) == before && !Exists(path + L".tmp") && LogCount("seen_players.json cannot be written") == 1, "not writable");
            now += SeenPlayers::kWriteMs;
            update(seen, "2026-12-25T12:02:02Z");
            CHECK(ReadAll(path) != before, "written when it is possible again");
        }
        {
            WriteAll(path, "{\"schema\":1,\"players\":[{\"key\":5}]}");
            now += 100000;
            SeenPlayers seen(path);
            see(3, kAccountA);
            update(seen, "2026-12-26T12:00:00Z");
            CHECK(read().Find("players")->items.size() == 1 && ReadAll(path + L".bad") == "{\"schema\":1,\"players\":[{\"key\":5}]}" && LogCount("was damaged") == 1, "damaged: kept as .bad");
        }
        {
            const std::string newer = "{\"schema\":2,\"players\":[]}";
            WriteAll(path, newer);
            SeenPlayers seen(path);
            update(seen, "2026-12-27T12:00:00Z");
            CHECK(ReadAll(path) == newer && LogCount("newer version and is not changed") == 1, "a newer file is never written");
        }
    }
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2)
        return 2;
    g_folder = argv[1];
    TestJson();
    TestRules();
    TestGuides();
    if (argc > 2)
        TestExamples(argv[2]);
    else
        std::printf("the contract examples were not given and are not checked\n");
    TestLookup();
    TestSettingsFile();
    TestSeenPlayers();
    TestLookupFaults();
    CHECK(g_log.size() > 60, "the log was looked through (%zu lines)", g_log.size());
    return Finish("settings_test");
}
