// loot_menu.json: the import cases of the analysis (architecture.md 4.4: 1 to 7 and 10 to 12), the
// JSON reader and the key names. Works only below the folder given as the first argument.
//
//   config_test.exe <empty or missing folder>

#include <functional>

#include "config/file_io.h"
#include "config/json.h"
#include "config/key_names.h"
#include "config/menu_config.h"
#include "test_common.h"

namespace
{
    using namespace LootConfig;
    using Test::Check;

    std::wstring g_dir, g_menu, g_legacy, g_trail;

    std::string Read(const std::wstring& path)
    {
        std::string bytes;
        return ReadFileBytes(path, bytes) == ReadResult::Ok ? bytes : "<none>";
    }

    void Remove(const std::wstring& path)
    {
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(path.c_str());
    }

    // shroudtopia.json with other people's settings around ours, CRLF and an odd number.
    std::string Legacy(const std::string& minimap)
    {
        return "{\r\n  \"active\": true,\r\n  \"mods\": {\r\n    \"other\": { \"loot_menu_key\": \"F5\", \"n\": 1.50e+1 },\r\n"
               "    \"minimap_mod\": { \"hdr_white_nits\": 250" + (minimap.empty() ? "" : ", " + minimap) + " }\r\n  }\r\n}\r\n";
    }

    // Runs `body` and checks that shroudtopia.json and the cave trail are byte for byte the same (cases 11 and 12).
    void Case(const char* name, const std::string& legacy, const std::function<void()>& body)
    {
        Remove(g_menu);
        Remove(g_legacy);
        const std::string trail("\x01\x00\xFF trail", 9);
        Check(WriteFileAtomic(g_trail, trail) && (legacy.empty() || WriteFileAtomic(g_legacy, legacy)), std::string(name) + ": setup");
        const std::string before = Read(g_legacy);
        Test::g_log.clear();
        body();
        Check(Read(g_legacy) == before, std::string(name) + ": shroudtopia.json unchanged (case 11)");
        Check(Read(g_trail) == trail, std::string(name) + ": cave_trails unchanged (case 12)");
        Check(FileStamp(g_menu + L".tmp") == 0, std::string(name) + ": no .tmp left behind");
    }

    MenuConfig Load() { return LoadMenuConfig(g_menu, g_legacy, &Test::Log); }

    std::string Field(const char* key)
    {
        Json root;
        const Json* const value = ParseJson(Read(g_menu), root) ? root.Find(key) : nullptr;
        return value != nullptr ? value->text : "<none>";
    }

    void TestMigration()
    {
        std::printf("import\n");
        Case("case 1", Legacy(""), [] {
            Check(Load().menuVk == VK_F9 && Field("menu_key") == "F9" && Field("migrated_from") == "default" && Field("schema") == "1" &&
                Field("position") == "left-center", "case 1: no old key, no new file: F9, file written");
        });
        Case("case 1b", "", [] {
            Check(Load().menuVk == VK_F9 && Field("menu_key") == "F9", "case 1: no shroudtopia.json at all: F9, file written");
        });
        Case("cases 2, 3 and 5", Legacy("\"loot_menu_key\": \"F8\""), [] {
            Check(Load().menuVk == VK_F8 && Field("menu_key") == "F8" && Field("migrated_from") == "minimap_mod", "case 2: old key F8 imported");
            const std::string first = Read(g_menu);
            const std::uint64_t stamp = FileStamp(g_menu);
            Sleep(20);
            Check(Load().menuVk == VK_F8 && Read(g_menu) == first && FileStamp(g_menu) == stamp, "case 3: a second run writes nothing");
            Remove(g_menu);
            Check(Load().menuVk == VK_F8 && Read(g_menu) == first, "case 5: file deleted: imported again, same bytes");
        });
        Case("case 4", Legacy("\"loot_menu_key\": \"F8\""), [] {
            const std::string own = "{ \"menu_key\": \"F6\", \"schema\": 1, \"future\": [1, 2] }";
            WriteFileAtomic(g_menu, own);
            Check(Load().menuVk == VK_F6 && Read(g_menu) == own, "case 4: the new key F6 stays, the file is not touched");
        });
        for (const char* old : { "\"loot_menu_key\": \"F12\"", "\"loot_menu_key\": \"abc\"", "\"loot_menu_key\": 120", "\"loot_menu_key\": \"F1\"",
                 "\"loot_menu_key\": \"NumpadMultiply\"", "\"loot_menu_key\": \"F10\", \"toggle_key\": \"F10\"" })
            Case(old, Legacy(old), [old] {
                Check(Load().menuVk == VK_F9 && Field("migrated_from") == "default", std::string("case 6: ") + old + " gives F9");
            });
        for (const char* old : { "\"toggle_key\": \"F9\"", "\"toggle_key\": \"F9\", \"loot_menu_key\": \"F9\"", "\"toggle_key\": \"F9\", \"loot_menu_key\": \"xyz\"" })
            Case(old, Legacy(old), [old] {
                Check(Load().menuVk == VK_F8 && Field("menu_key") == "F8", std::string("case 7: ") + old + " gives F8, as the old menu did");
            });
        Case("broken shroudtopia.json", "{ \"mods\": ", [] {
            Check(Load().menuVk == VK_F9 && Field("menu_key") == "F9", "a damaged shroudtopia.json counts as no old key");
        });
        Case("case 10, new file", Legacy("\"loot_menu_key\": \"F8\""), [] {
            // The folder does not exist, so the write fails as on a full or read-only disk.
            const MenuConfig config = LoadMenuConfig(g_dir + L"\\missing\\loot_menu.json", g_legacy, &Test::Log);
            Check(config.menuVk == VK_F8 && Test::g_log.size() == 1 && Test::LogCount("could not be written") == 1,
                "case 10: write failed: the value counts in memory, one log line");
        });
    }

    void TestAtomicWrite()
    {
        std::printf("atomic write\n");
        Remove(g_menu);
        Check(WriteFileAtomic(g_menu, "old") && Read(g_menu) == "old", "write");
        SetFileAttributesW(g_menu.c_str(), FILE_ATTRIBUTE_READONLY);
        Check(!WriteFileAtomic(g_menu, "new") && Read(g_menu) == "old" && FileStamp(g_menu + L".tmp") == 0, "case 10: read-only: old file intact, no .tmp");
        SetFileAttributesW(g_menu.c_str(), FILE_ATTRIBUTE_NORMAL);
        const HANDLE lock = CreateFileW(g_menu.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        Check(!WriteFileAtomic(g_menu, "new") && Read(g_menu) == "old", "case 10: replace refused: old file intact");
        CloseHandle(lock);
        Check(WriteFileAtomic(g_menu, "new") && Read(g_menu) == "new", "afterwards the write works");
    }

    void TestDamagedAndReload()
    {
        std::printf("damaged file, positions, reload\n");
        for (const char* bad : { "", "{", "[]", "{\"schema\":1}", "{\"menu_key\":\"F8\"}", "{\"schema\":1,\"menu_key\":\"F12\"}", "{\"schema\":1,\"menu_key\":7}",
                 "{\"schema\":\"1\",\"menu_key\":\"F8\"}", "{\"schema\":1,\"menu_key\":\"F8\"} x" })
            Case(bad, Legacy("\"loot_menu_key\": \"F8\""), [bad] {
                WriteFileAtomic(g_menu, bad);
                Check(Load().menuVk == VK_F9 && Read(g_menu) == bad && Test::LogCount("using F9") == 1,
                    std::string("damaged file '") + bad + "': F9 for this run, one line, not overwritten");
            });
        Case("reload", "", [] {
            const struct { const char* name; MenuPosition position; } positions[] = { { "left-top", MenuPosition::LeftTop }, { "left-bottom", MenuPosition::LeftBottom },
                { "center", MenuPosition::Center }, { "right-center", MenuPosition::RightCenter }, { "left-center", MenuPosition::LeftCenter } };
            MenuConfig config = Load();
            for (const auto& p : positions)
            {
                WriteFileAtomic(g_menu, std::string("\xEF\xBB\xBF{\"schema\":2,\"menu_key\":\"PageUp\",\"position\":\"") + p.name + "\"}");
                Check(ReloadMenuConfig(g_menu, config, &Test::Log) && config.menuVk == VK_PRIOR && config.position == p.position,
                    std::string("position ") + p.name + " (with BOM and a newer schema)");
            }
            WriteFileAtomic(g_menu, "{\"schema\":1,\"menu_key\":\"F5\",\"position\":\"top\"}");
            Check(ReloadMenuConfig(g_menu, config, &Test::Log) && config.menuVk == VK_F5 && config.position == MenuPosition::LeftCenter &&
                Test::LogCount("unknown position") == 1, "unknown position: left-center, one line");
            WriteFileAtomic(g_menu, "{\"schema\":1,");
            Check(!ReloadMenuConfig(g_menu, config, &Test::Log) && config.menuVk == VK_F5, "a half-written file changes nothing");
            Remove(g_menu);
            Check(!ReloadMenuConfig(g_menu, config, &Test::Log) && config.menuVk == VK_F5 && FileStamp(g_menu) == 0, "a deleted file changes nothing while running");
            for (const char* key : { "F7", "F10" })
            {
                Test::g_log.clear();
                WriteFileAtomic(g_menu, std::string("{\"schema\":1,\"menu_key\":\"") + key + "\"}");
                Check(Load().menuVk == ParseKeyName(key) && Test::LogCount("also a key of Enshrouded Minimap Plus") == 1, std::string(key) + ": allowed, with a warning");
            }
        });
    }

    void TestJson()
    {
        std::printf("json\n");
        Json v;
        const std::string text = "{\n  \"a\": -1.50e+3,\n  \"b\": [\n    true,\n    null,\n    {}\n  ],\n  \"c\": \"x\\\"\\\\\\n\xC3\xA4\"\n}\n";
        Check(ParseJson(text, v) && WriteJson(v) == text, "round trip keeps order, number text and UTF-8");
        Check(ParseJson("\"\\u00e4\\ud83d\\ude00\\/\"", v) && v.text == "\xC3\xA4\xF0\x9F\x98\x80/", "\\u escapes with a surrogate pair");
        Check(ParseJson("{\"a\":1,\"a\":2}", v) && v.members.size() == 1 && v.members[0].second.text == "2", "a key twice: the last one counts");
        for (const char* bad : { "{\"a\":1,}", "[1,]", "01", "1.", "-", "\"\\ud83d\"", "\"\\udc00\"", "\"\\x\"", "\"a", "tru", "{a:1}", "{\"a\" 1}", "\"\n\"", "\"\xFF\"", "1 2" })
            Check(!ParseJson(bad, v), std::string("refused: ") + bad);
        Check(ParseJson(std::string(64, '[') + std::string(64, ']'), v) && !ParseJson(std::string(100000, '['), v), "depth limit");
        Check(!ParseJson(std::string(1 << 21, ' ') + "1", v), "size limit");

        // The time must not grow with the square of the number of keys. Processor cycles of this thread, so
        // that other programs do not count.
        const auto spent = [] {
            ULONG64 cycles = 0;
            QueryThreadCycleTime(GetCurrentThread(), &cycles);
            return cycles / 1000000;
        };
        std::string many = "{\"k0\":0";
        std::size_t count = 1;
        for (; many.size() < 1000000; ++count)
            many += ",\"k" + std::to_string(count) + "\":0";
        many += ",\"k0\":7}";
        const std::uint64_t before = spent();
        const bool read = ParseJson(many, v);
        const std::uint64_t cycles = spent() - before;
        Check(read && v.members.size() == count && v.members[0].second.text == "7" && v.members[1].first == "k1", "many keys: all there, in order, the last value of a double one");
        Check(cycles < 3000, "1 MB of different keys: " + std::to_string(cycles) + " million cycles");
        std::printf("  %zu keys in %llu million cycles\n", count, static_cast<unsigned long long>(cycles));

        std::int64_t n = 0;
        Check(ParseJson("9223372036854775807", v) && v.ReadInteger(n) && n == INT64_MAX && ParseJson("9223372036854775808", v) && !v.ReadInteger(n) &&
            ParseJson("1.0", v) && !v.ReadInteger(n), "integers");
    }

    // From TestKeyNames of the old menu test; the minimap key is an import matter now (cases 6 and 7).
    void TestKeyNames()
    {
        std::printf("key names\n");
        Check(ParseKeyName("F9") == VK_F9 && ParseKeyName("f9") == VK_F9 && ParseKeyName(" F 9 ") == VK_F9, "F9 in any case/spacing");
        Check(ParseKeyName("F24") == VK_F24 && ParseKeyName("F25") == 0 && ParseKeyName("F0") == 0, "F1-F24 only");
        Check(ParseKeyName("Insert") == VK_INSERT && ParseKeyName("PgDn") == VK_NEXT && ParseKeyName("numpad_multiply") == VK_MULTIPLY, "named keys");
        Check(ParseKeyName("banana") == 0 && ParseKeyName("") == 0, "unknown names");
        for (std::uint32_t vk : { VK_F1, VK_F12, VK_MULTIPLY, 0, static_cast<int>('A'), VK_RETURN })
            Check(!IsAllowedMenuKey(vk), "rejected as menu key: " + std::to_string(vk));
        for (std::uint32_t vk = 1; vk < 256; ++vk)
            if (IsAllowedMenuKey(vk))
                Check(ParseKeyName(KeyConfigName(vk)) == vk, "name and key fit: " + KeyConfigName(vk));
        Check(IsAllowedMenuKey(VK_F9) && IsAllowedMenuKey(VK_F7) && IsAllowedMenuKey(VK_F10) && IsAllowedMenuKey(VK_BACK), "allowed keys");
    }
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2)
        return 2;
    g_dir = argv[1];
    g_menu = g_dir + L"\\loot_menu.json";
    g_legacy = g_dir + L"\\shroudtopia.json";
    g_trail = g_dir + L"\\cave_trails.bin";
    CreateDirectoryW(g_dir.c_str(), nullptr);
    TestJson();
    TestKeyNames();
    TestAtomicWrite();
    TestMigration();
    TestDamagedAndReload();
    return Test::Finish("config_test");
}
