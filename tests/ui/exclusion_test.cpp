// loot_exclusions.json (analysis contract, section 9 rules 1 to 4, and 5.1 rules 2 to 5).
//
//   exclusion_test.exe <empty or missing folder> <exclusion_writer.ps1>
//   exclusion_test.exe --write <file> <changes> <writer number>     one of two writers at the same time

#include <algorithm>
#include <functional>
#include <set>
#include <thread>

#include "config/exclusion_list.h"
#include "config/file_io.h"
#include "test_common.h"

namespace
{
    using namespace LootConfig;
    using LootFilter::ItemFilter;
    using Test::Check;
    using Kind = ListChange::Kind;

    std::wstring g_file;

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

    const std::wstring Bak() { return g_file + L".bak"; }
    const std::wstring Bad() { return g_file + L".bad"; }

    // An empty folder, the files of the case, a fresh log.
    void Prepare(const char* main, const char* bak = nullptr)
    {
        for (const wchar_t* ending : { L"", L".bak", L".bad", L".tmp" })
            Remove(g_file + ending);
        if (main != nullptr)
            WriteFileAtomic(g_file, main);
        if (bak != nullptr)
            WriteFileAtomic(Bak(), bak);
        Test::g_log.clear();
    }

    ExclusionList Open()
    {
        ExclusionList list;
        list.Open(g_file, &Test::Log);
        return list;
    }

    ItemFilter FilterOf(const ExclusionList& list)
    {
        ItemFilter filter;
        list.Fill(filter, 1);
        return filter;
    }

    ListChange Add(std::uint32_t id, const char* name = "") { return { Kind::Add, { { id, name } } }; }
    ListChange Drop(std::uint32_t id) { return { Kind::Remove, { { id, "" } } }; }

    std::int64_t Revision()
    {
        Json root;
        std::int64_t revision = -1;
        if (ParseJson(Read(g_file), root) && root.Find("revision") != nullptr)
            root.Find("revision")->ReadInteger(revision);
        return revision;
    }

    std::string Items(std::size_t count)
    {
        std::string text = "{\"schema\":1,\"revision\":3,\"items\":[";
        for (std::size_t i = 0; i < count; ++i)
            text += (i == 0 ? "" : ",") + std::string("{\"id\":\"") + FormatItemId(static_cast<std::uint32_t>(i + 1)) + "\"}";
        return text + "]}";
    }

    constexpr char kTwo[] = "{ \"schema\": 1, \"revision\": 7, \"later\": { \"x\": [1.50] }, \"items\": [\n"
        "  { \"id\": \"0xACB994B8\", \"name\": \"Alpha\", \"added\": \"2026-12-24T12:10:00Z\", \"note\": true },\n"
        "  { \"id\": \"0x9B99EAFE\", \"name\": \"Beta\" } ] }";

    void TestIds()
    {
        std::printf("rule 1: ids\n");
        Check(ParseItemId("0xACB994B8") == 0xACB994B8 && FormatItemId(0xACB994B8) == "0xACB994B8" && FormatItemId(0x1F) == "0x0000001F", "id text");
        for (const char* bad : { "", "0xacb994b8", "ACB994B8", "0xACB994B", "0xACB994B80", "0XACB994B8", "0xACB994G8", "0x00000000", " 0xACB994B8" })
            Check(ParseItemId(bad) == 0, std::string("refused: '") + bad + "'");

        Prepare(kTwo);
        const ExclusionList list = Open();
        const ItemFilter filter = FilterOf(list);
        Check(list.State() == ListState::Valid && filter.state == LootFilter::kReady && filter.count == 2 && filter.ids[0] == 0x9B99EAFE && filter.ids[1] == 0xACB994B8,
            "a valid file: both ids, ascending");
        Check(LootFilter::Check(&filter, true, 0xACB994B8) == LootFilter::kExcluded && LootFilter::Check(&filter, true, 5) == LootFilter::kAllow &&
            LootFilter::Check(&filter, false, 0) == LootFilter::kUnreadable, "verdicts of the hooks");

        for (const char* bad : { "{\"schema\":1,\"revision\":1,\"items\":[{\"id\":\"0xacb994b8\"}]}", "{\"schema\":1,\"revision\":1,\"items\":[{\"id\":\"0x00000000\"}]}",
                 "{\"schema\":1,\"revision\":1,\"items\":[{\"id\":7}]}", "{\"schema\":1,\"revision\":1,\"items\":[{}]}", "{\"schema\":1,\"revision\":1,\"items\":[7]}",
                 "{\"schema\":1,\"revision\":1,\"items\":{}}", "{\"schema\":1,\"revision\":1}", "{\"schema\":1,\"items\":[]}", "{\"schema\":1,\"revision\":-1,\"items\":[]}",
                 "{\"schema\":0,\"revision\":1,\"items\":[]}", "{\"revision\":1,\"items\":[]}", "[]", "", "{\"schema\":1,\"revision\":1,\"items\":[",
                 "{\"schema\":1,\"revision\":1,\"items\":[{\"id\":\"0x00000001\",\"name\":1}]}", "{\"schema\":1,\"revision\":1,\"items\":[{\"id\":\"0x00000001\",\"added\":\"heute\"}]}" })
        {
            Prepare(bad);
            Check(Open().State() == ListState::Paused, std::string("damaged: ") + bad);
        }

        Prepare(Items(1024).c_str());
        ExclusionList full = Open();
        const std::string before = Read(g_file);
        Check(full.State() == ListState::Valid && FilterOf(full).count == 1024, "1024 items fit");
        Check(full.Apply(Add(5000), 0) == ChangeResult::TooMany && Read(g_file) == before && full.Items().size() == 1024, "item 1025 is refused, nothing is cut");
        Check(full.Apply(Add(7), 0) == ChangeResult::Done && Read(g_file) == before, "an item that is there already changes nothing");
        Prepare(Items(1025).c_str());
        Check(Open().State() == ListState::Paused, "a file with 1025 items is refused as a whole");
    }

    void TestNames()
    {
        std::printf("rules 1 and 2: names are a memo, unknown ids and keys stay\n");
        Prepare(kTwo);
        ExclusionList list = Open();
        const ItemFilter german = FilterOf(list);
        Check(list.Apply(Add(0x11, "Gleicher Name"), 0) == ChangeResult::Done && list.Apply(Add(0x22, "Gleicher Name"), 0) == ChangeResult::Done, "same name, two ids");
        Check(list.Apply(Drop(0x11), 0) == ChangeResult::Done && FilterOf(list).Contains(0x22) && !FilterOf(list).Contains(0x11), "removing one leaves the other");
        const std::string text = Read(g_file);
        Check(text.find("\"later\": {\n    \"x\": [\n      1.50\n    ]\n  }") != std::string::npos && text.find("\"note\": true") != std::string::npos &&
            text.find("\"added\": \"2026-12-24T12:10:00Z\"") != std::string::npos, "unknown keys and the time of adding are still there");
        Check(FilterOf(list).Contains(0xACB994B8) && FilterOf(list).Contains(0x9B99EAFE), "ids that nobody knows stay");
        Check(list.Items()[0].id == 0xACB994B8 && list.Items()[0].name == "Alpha", "the order of the file stays");

        std::string other = kTwo;                        // another language: only the memo differs
        other.replace(other.find("Alpha"), 5, "Other");
        Prepare(other.c_str());
        const ItemFilter english = FilterOf(Open());
        Check(std::equal(german.ids, german.ids + german.count, english.ids) && german.count == english.count, "another language: the same filter");
        list = Open();
        Check(list.Apply(Add(0xACB994B8, "Dritter Name"), 0) == ChangeResult::Done && Read(g_file) == other, "adding the same id under another name changes nothing");
    }

    void TestLoading()
    {
        std::printf("rule 3: loading\n");
        Prepare(nullptr);
        Check(Open().State() == ListState::Empty && FilterOf(Open()).state == LootFilter::kReady && FilterOf(Open()).count == 0 && Test::g_log.empty(),
            "neither file: empty list");
        Check(FileStamp(g_file) == 0 && FileStamp(Bak()) == 0, "and nothing is written");
        Prepare(kTwo);
        Open();
        Check(Read(Bak()) == kTwo && Read(g_file) == kTwo, "a valid file is kept as .bak, byte for byte");
        Prepare(kTwo, "{}");
        Open();
        Check(Read(Bak()) == kTwo, "an old copy is replaced");

        Prepare("{ \"schema\": 1, ", kTwo);
        ExclusionList list = Open();
        Check(list.State() == ListState::FromBackup && FilterOf(list).count == 2 && FilterOf(list).state == LootFilter::kReady, "damaged file: the copy counts");
        Check(Read(Bad()) == "{ \"schema\": 1, " && Read(g_file) == "{ \"schema\": 1, " && Test::LogCount("last good copy") == 1, ".bad copy, one warning, the file is not touched");
        Check(list.Apply(Add(9), 0) == ChangeResult::Done && list.State() == ListState::Valid && Read(g_file) == Read(Bak()) && FilterOf(list).count == 3 && Revision() == 8,
            "the next change writes a good file again");
        WriteFileAtomic(g_file, "other damage");
        Check(Open().State() == ListState::FromBackup && Read(Bad()) == "{ \"schema\": 1, ", "the first damaged file stays in .bad");

        Prepare(nullptr, kTwo);
        Check(Open().State() == ListState::FromBackup && FilterOf(Open()).count == 2 && FileStamp(Bad()) == 0, "file gone, copy there: the copy counts");
        for (const char* bak : { static_cast<const char*>(nullptr), "damaged too" })
        {
            Prepare("damaged", bak);
            list = Open();
            const ItemFilter paused = FilterOf(list);
            Check(list.State() == ListState::Paused && LootFilter::Check(&paused, true, 5) == LootFilter::kListPaused && Test::LogCount("paused") == 1,
                bak == nullptr ? "damaged, no copy: paused" : "both damaged: paused");
            Check(list.Apply(Add(9), 0) == ChangeResult::Damaged && Read(g_file) == "damaged" && FilterOf(list).state == LootFilter::kPaused, "a change is refused");
            Check(list.Apply({ Kind::Reset, {} }, 0) == ChangeResult::Done && list.State() == ListState::Valid && FilterOf(list).state == LootFilter::kReady &&
                FilterOf(list).count == 0 && Read(Bad()) == "damaged" && Revision() == 1, "reset is the way out; the damaged file is kept");
        }
        Prepare(nullptr, "damaged");
        Check(Open().State() == ListState::Paused, "file gone and copy damaged: paused");
        const std::string large(kMaxConfigBytes + 1, 'x');
        Prepare(large.c_str());
        list = Open();
        Check(list.State() == ListState::Paused && list.Apply(Add(9), 0) == ChangeResult::Damaged, "above 1 MiB: damaged, not busy");
        Check(list.Apply({ Kind::Reset, {} }, 0) == ChangeResult::Done && list.State() == ListState::Valid && Revision() == 1 && FileStamp(Bad()) != 0, "reset helps there, too");
        Prepare(large.c_str(), kTwo);
        Check(Open().State() == ListState::FromBackup, "above 1 MiB with a good copy: the copy counts");

        const char newer[] = "{\"schema\":2,\"revision\":4,\"items\":[{\"id\":\"0x00000005\",\"why\":1}],\"new\":1}";
        Prepare(newer);
        list = Open();
        Check(list.State() == ListState::ReadOnly && FilterOf(list).Contains(5), "a newer schema in the known form is used");
        Check(list.Apply(Add(9), 0) == ChangeResult::NewerVersion && list.Apply({ Kind::Reset, {} }, 0) == ChangeResult::NewerVersion && Read(g_file) == newer &&
            FileStamp(Bak()) == 0 && FileStamp(Bad()) == 0, "but never written, not even by reset");
        Prepare("{\"schema\":2,\"groups\":[]}");
        list = Open();
        Check(list.State() == ListState::Paused && list.Apply({ Kind::Reset, {} }, 0) == ChangeResult::NewerVersion && Read(g_file) == "{\"schema\":2,\"groups\":[]}",
            "a newer schema in an unknown form: paused, not touched");
    }

    void TestChanges()
    {
        std::printf("rule 4: changes, other programs, busy, no space\n");
        Prepare(nullptr);
        ExclusionList list = Open();
        Check(list.Apply({ Kind::Add, { { 3, "Drei" }, { 1, "Eins" }, { 3, "Drei" } } }, 0) == ChangeResult::Done && list.Items().size() == 2 && Revision() == 1, "add several, a double one once");
        Check(list.Apply({ Kind::Reset, {} }, 0) == ChangeResult::Done && list.Items().empty() && Revision() == 2 && Read(g_file) == Read(Bak()), "reset");
        Check(!list.Poll(0), "nothing new");

        WriteFileAtomic(g_file, kTwo);                   // the launcher
        Check(list.Poll(0) && FilterOf(list).count == 2 && Read(Bak()) == kTwo, "a change of another program is read, and kept as copy");
        WriteFileAtomic(g_file, "{\"schema\":1,\"revision\":9,\"items\":[{\"id\":\"0x00000055\"}]}");
        Check(list.Apply(Add(0x66), 0) == ChangeResult::Done && FilterOf(list).count == 2 && FilterOf(list).Contains(0x55) && FilterOf(list).Contains(0x66) && Revision() == 10,
            "a change goes into the newest content, not into the old list");
        WriteFileAtomic(g_file, "half a fi");
        Check(list.Poll(0) && list.State() == ListState::FromBackup && FilterOf(list).count == 2, "damaged while running: the last good list stays");
        Remove(g_file);
        Remove(Bak());
        Check(list.Poll(0) && list.State() == ListState::Empty, "both files deleted while running: empty");

        // Busy: somebody holds the lock.
        Prepare(kTwo);
        list = Open();
        {
            const FileLock other(g_file, 0);
            const std::uint32_t start = GetTickCount();
            Check(other.Held() && list.Apply(Add(9), 100) == ChangeResult::Busy && GetTickCount() - start >= 90 && Read(g_file) == kTwo && list.Items().size() == 2,
                "locked: refused after the wait, nothing changed");
        }
        Check(FileStamp(g_file + L".lock") == 0, "the lock file disappears");
        const HANDLE exclusive = CreateFileW(g_file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        Check(list.Apply(Add(9), 0) == ChangeResult::Busy && !list.Poll(0) && FilterOf(list).count == 2, "file opened exclusively by somebody: busy, the list stays");
        list = Open();
        Check(list.State() == ListState::FromBackup && FileStamp(Bad()) == 0, "at the start: the copy, and no .bad");
        CloseHandle(exclusive);
        Check(list.Poll(0) && list.State() == ListState::Valid, "a second later the file itself");

        // A reader that takes its time (a virus scanner, or a program that got no processor time).
        Prepare(kTwo);
        list = Open();
        std::thread reader([slow = CreateFileW(g_file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr)] {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);   // so that 250 ms stay 250 ms on a busy PC
            Sleep(250);
            CloseHandle(slow);
        });
        const ChangeResult waited = list.Apply(Add(9), 0);
        reader.join();
        Check(waited == ChangeResult::Done && Revision() == 8, "file open in another program for a quarter of a second: saved");

        // The write fails: once because the file cannot be replaced, once because .tmp cannot be written (full disk).
        for (const bool replace : { true, false })
        {
            Prepare(kTwo);
            list = Open();
            if (replace)
                SetFileAttributesW(g_file.c_str(), FILE_ATTRIBUTE_READONLY);
            else
                CreateDirectoryW((g_file + L".tmp").c_str(), nullptr);
            const char* const how = replace ? " (replace fails)" : " (no space)";
            Check(list.Apply(Add(9), 0) == ChangeResult::NotSaved && list.Apply(Drop(0xACB994B8), 0) == ChangeResult::NotSaved && FilterOf(list).Contains(9) &&
                !FilterOf(list).Contains(0xACB994B8), std::string("both changes count in memory") + how);
            Check(Read(g_file) == kTwo && Read(Bak()) == kTwo && Test::LogCount("could not be written") == 1, std::string("old file whole, one log line") + how);
            Check(!list.Poll(1000) || FilterOf(list).Contains(9), std::string("still in memory after a poll") + how);
            if (replace)
                SetFileAttributesW(g_file.c_str(), FILE_ATTRIBUTE_NORMAL);
            else
                RemoveDirectoryW((g_file + L".tmp").c_str());
            Check(list.Poll(20000) && Read(g_file).find("0x00000009") != std::string::npos && Read(g_file).find("0xACB994B8") == std::string::npos && Read(g_file) == Read(Bak()),
                std::string("saved as soon as it is possible") + how);
        }

        // The same with a damaged list: the reset counts like any other change.
        Prepare("damaged");
        list = Open();
        CreateDirectoryW((g_file + L".tmp").c_str(), nullptr);
        const auto emptyAndReady = [&] { return list.State() == ListState::Valid && FilterOf(list).state == LootFilter::kReady; };
        Check(list.Apply({ Kind::Reset, {} }, 0) == ChangeResult::NotSaved && emptyAndReady(), "damaged list, no space: the reset counts in memory");
        list.Poll(20000);
        Check(emptyAndReady() && Read(g_file) == "damaged", "also after the next try to save it");
        Check(list.Apply(Add(9), 0) == ChangeResult::NotSaved && emptyAndReady() && FilterOf(list).Contains(9), "and items can be added");
        RemoveDirectoryW((g_file + L".tmp").c_str());
        Check(list.Poll(40000) && emptyAndReady() && Read(g_file).find("0x00000009") != std::string::npos && Read(g_file) == Read(Bak()) && Read(Bad()) == "damaged",
            "both are saved as soon as it is possible");

        // Another program fills the list while an addition and a reset wait: after the reset everything fits.
        Prepare(Items(3).c_str());
        list = Open();
        CreateDirectoryW((g_file + L".tmp").c_str(), nullptr);
        Check(list.Apply(Add(5000), 0) == ChangeResult::NotSaved && list.Apply({ Kind::Reset, {} }, 0) == ChangeResult::NotSaved, "an addition and a reset wait");
        RemoveDirectoryW((g_file + L".tmp").c_str());
        WriteFileAtomic(g_file, Items(1024));
        Check(list.Poll(0) && list.Items().empty() && Read(g_file).find("0x") == std::string::npos, "the reset is carried out on the full list");

        // What this code writes it must be able to read again: a compact file grows when it is written.
        std::string wide = "{\"schema\":1,\"revision\":1,\"items\":[],\"later\":[0";
        for (int i = 0; i < 200000; ++i)
            wide += ",0";
        wide += "]}";
        Prepare(wide.c_str());
        list = Open();
        Check(list.State() == ListState::Valid && list.Apply(Add(9), 0) == ChangeResult::NotSaved && FilterOf(list).Contains(9) && Read(g_file) == wide,
            "a file that would become larger than 1 MiB is not written");
    }

    // ------------------------------------------------------------------ two writers

    HANDLE StartHidden(std::wstring command)
    {
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(nullptr, &command[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process))
            return nullptr;
        CloseHandle(process.hThread);
        return process.hProcess;
    }

    int Write(const std::wstring& file, int changes, int writer)
    {
        ExclusionList list;
        list.Open(file, [](const char*) {});
        int busy = 0;
        for (int i = 0; i < changes;)
        {
            const ChangeResult result = list.Apply(Add(static_cast<std::uint32_t>(writer * 0x10000 + i), "C++"), 500);
            if (result == ChangeResult::Done)
                ++i;
            else if (result == ChangeResult::Busy)
                ++busy;                                  // reported, not lost: the player would press the key again
            else
                return 10 + static_cast<int>(result);
        }
        std::printf("  C++ writer: %d changes, %d times busy\n", changes, busy);
        return 0;
    }

    void TestTwoWriters(const std::wstring& program, const std::wstring& script)
    {
        std::printf("two writers at the same time: this code and C#\n");
        constexpr int kChanges = 500;
        Prepare(nullptr);
        ExclusionList reader = Open();
        const std::wstring count = std::to_wstring(kChanges);
        HANDLE writers[2] = { StartHidden(L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"" + script + L"\" -File \"" + g_file + L"\" -Changes " + count + L" -Writer 2"), nullptr };
        while (writers[0] != nullptr && FileStamp(g_file) == 0 && WaitForSingleObject(writers[0], 5) == WAIT_TIMEOUT) {}   // it has begun
        writers[1] = StartHidden(L"\"" + program + L"\" --write \"" + g_file + L"\" " + count + L" 1");
        if (!Check(writers[0] != nullptr && writers[1] != nullptr, "both writers run"))
            return;
        bool good = true;
        std::size_t seen = 0;
        // Nobody can replace a file that this reader has open. At idle priority on a busy PC it could lose
        // the processor just then, for longer than the writers wait.
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        while (WaitForMultipleObjects(2, writers, TRUE, 50) == WAIT_TIMEOUT)
            if (reader.Poll(0))
            {
                good &= reader.State() == ListState::Valid && reader.Items().size() >= seen;
                seen = reader.Items().size();
            }
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
        DWORD codes[2] = { 1, 1 };
        for (int i = 0; i < 2; ++i)
        {
            GetExitCodeProcess(writers[i], &codes[i]);
            CloseHandle(writers[i]);
        }
        Check(codes[0] == 0 && codes[1] == 0, "both ended well: " + std::to_string(codes[0]) + ", " + std::to_string(codes[1]));
        Check(good, "a third reader never saw a damaged or shrinking list");
        const ExclusionList result = Open();
        std::set<std::uint32_t> ids;
        for (const Exclusion& item : result.Items())
            ids.insert(item.id);
        bool all = ids.size() == 2 * kChanges;
        for (std::uint32_t i = 0; i < kChanges; ++i)
            all &= ids.count(0x10000 + i) == 1 && ids.count(0x20000 + i) == 1;
        Check(all && Revision() == 2 * kChanges, "1000 changes, none lost, revision " + std::to_string(Revision()));
        Check(FileStamp(g_file + L".lock") == 0 && FileStamp(g_file + L".tmp") == 0, "no lock and no .tmp left behind");
    }
}

int wmain(int argc, wchar_t** argv)
{
    if (argc == 5 && std::wstring(argv[1]) == L"--write")
        return Write(argv[2], _wtoi(argv[3]), _wtoi(argv[4]));
    if (argc != 3)
        return 2;
    CreateDirectoryW(argv[1], nullptr);
    g_file = std::wstring(argv[1]) + L"\\loot_exclusions.json";
    TestIds();
    TestNames();
    TestLoading();
    TestChanges();
    TestTwoWriters(argv[0], argv[2]);
    return Test::Finish("exclusion_test");
}
