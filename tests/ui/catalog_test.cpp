// The item names: zstd decoder, reader of the game files, item_catalog.json, search, background thread.
//
//   catalog_test.exe <folder with sampleNN.zst/.raw> [<game folder> [<names.txt>]]
//
// Without a game folder everything runs on made-up data. With it the real files are read (never written):
// the chunks are compared with the ones node unpacked into <folder>\chunks, the names with names.txt.

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>

#include "catalog/catalog_loader.h"
#include "catalog/game_items.h"
#include "catalog/item_catalog.h"
#include "catalog/zstd_decoder.h"
#include "config/exclusion_list.h"
#include "config/file_io.h"
#include "test_common.h"

namespace
{
    using namespace LootCatalog;
    using Bytes = std::vector<std::uint8_t>;
    using Test::Check;

    Bytes ReadAll(const std::wstring& path)
    {
        std::string text;
        if (LootConfig::ReadFileBytes(path, text, 64u << 20) != LootConfig::ReadResult::Ok)
            return {};
        return Bytes(text.begin(), text.end());
    }

    std::uint32_t g_random = 0x2545F491;
    std::uint32_t Random(std::size_t below)
    {
        g_random ^= g_random << 13;
        g_random ^= g_random >> 17;
        g_random ^= g_random << 5;
        return static_cast<std::uint32_t>(g_random % below);
    }

    // Memory between two pages without any access. Data ends exactly at the second one (At) or starts
    // exactly behind the first one (Start), so that one byte too far on that side faults.
    class Guarded
    {
    public:
        explicit Guarded(std::size_t capacity) : m_pages((capacity + 4095) / 4096 * 4096 + (capacity == 0 ? 4096 : 0))
        {
            m_base = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, m_pages + 8192, MEM_RESERVE, PAGE_NOACCESS));
            VirtualAlloc(m_base + 4096, m_pages, MEM_COMMIT, PAGE_READWRITE);
        }
        ~Guarded() { VirtualFree(m_base, 0, MEM_RELEASE); }
        Guarded(const Guarded&) = delete;
        Guarded& operator=(const Guarded&) = delete;
        std::uint8_t* At(std::size_t size) const { return m_base + 4096 + m_pages - size; }
        std::uint8_t* Start() const { return m_base + 4096; }

    private:
        std::size_t m_pages;
        std::uint8_t* m_base;
    };

    // 1 = decoded, 0 = refused, -1 = access violation or another fault.
    int Decode(const std::uint8_t* in, std::size_t inSize, std::uint8_t* out, std::size_t outSize)
    {
        __try
        {
            return DecodeZstd(in, inSize, out, outSize) ? 1 : 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    struct Sample { Bytes packed, raw; };

    std::vector<Sample> LoadSamples(const std::wstring& folder)
    {
        std::vector<Sample> samples;
        for (int i = 0; i < 100; ++i)
        {
            const std::wstring name = folder + L"\\sample" + (i < 10 ? L"0" : L"") + std::to_wstring(i);
            Sample sample{ ReadAll(name + L".zst"), ReadAll(name + L".raw") };
            if (sample.packed.empty())
                break;
            samples.push_back(std::move(sample));
        }
        return samples;
    }

    void Damage(Bytes& data)
    {
        const std::uint32_t kind = Random(8);
        if (kind == 0)
            data.resize(Random(data.size()));
        for (std::uint32_t i = 0; i <= kind / 2 && !data.empty(); ++i)
        {
            // Mostly near the start, where headers and tables are.
            const std::size_t at = Random(3) != 0 ? Random((std::min)(data.size(), std::size_t{ 200 })) : Random(data.size());
            data[at] = Random(2) != 0 ? static_cast<std::uint8_t>(Random(256)) : static_cast<std::uint8_t>(data[at] ^ (1u << Random(8)));
        }
    }

    struct Tally { int decoded = 0, refused = 0, faults = 0; };

    void Count(Tally& tally, int result) { ++(result > 0 ? tally.decoded : result == 0 ? tally.refused : tally.faults); }

    void TestDecoder(const std::vector<Sample>& samples)
    {
        std::printf("zstd decoder: %zu samples\n", samples.size());
        Check(samples.size() == 68, "all samples are there");
        int equal = 0, sizes = 0, cut = 0, cuts = 0;
        for (const Sample& s : samples)
        {
            Bytes out(s.raw.size() + 1);
            equal += DecodeZstd(s.packed.data(), s.packed.size(), out.data(), s.raw.size()) && std::equal(s.raw.begin(), s.raw.end(), out.begin()) ? 1 : 0;
            Bytes longer = s.packed;
            longer.push_back(0);
            sizes += !DecodeZstd(s.packed.data(), s.packed.size(), out.data(), s.raw.size() + 1) && !DecodeZstd(longer.data(), longer.size(), out.data(), s.raw.size()) &&
                (s.raw.empty() || !DecodeZstd(s.packed.data(), s.packed.size(), out.data(), s.raw.size() - 1)) ? 1 : 0;
            for (std::size_t length = 0; length < (std::min)(s.packed.size(), std::size_t{ 600 }); ++length, ++cuts)
                cut += DecodeZstd(s.packed.data(), length, out.data(), s.raw.size()) ? 0 : 1;
        }
        Check(equal == static_cast<int>(samples.size()), "equal to node's input: " + std::to_string(equal));
        Check(sizes == static_cast<int>(samples.size()), "a wrong output size or a byte behind the frame is refused");
        Check(cut == cuts, "every cut-off frame is refused: " + std::to_string(cut) + " of " + std::to_string(cuts));
        const std::uint8_t dictionary[] = { 0x28, 0xB5, 0x2F, 0xFD, 0x21, 0x05, 0x01, 0x09, 0x00, 0x00, 'x' };
        std::uint8_t byte = 0;
        Check(!DecodeZstd(dictionary, sizeof(dictionary), &byte, 1), "a frame with a dictionary is refused");
    }

    void TestDamagedInput(const std::vector<Sample>& samples)
    {
        std::vector<const Sample*> small;
        std::size_t largestIn = 0, largestOut = 0;
        for (const Sample& s : samples)
            if (s.raw.size() <= 65536 && s.packed.size() > 0)
            {
                small.push_back(&s);
                largestIn = (std::max)(largestIn, s.packed.size());
                largestOut = (std::max)(largestOut, s.raw.size());
            }
        const Guarded in(largestIn), out(largestOut);
        Tally tally;
        constexpr int kInputs = 100000;
        const std::uint32_t start = GetTickCount();
        for (int i = 0; i < kInputs; ++i)
        {
            const Sample& s = *small[i % small.size()];
            Bytes data = s.packed;
            Damage(data);
            const bool front = Random(2) != 0;           // guard the start or the end of both buffers
            std::uint8_t* const at = front ? in.Start() : in.At(data.size());
            if (!data.empty())
                std::memcpy(at, data.data(), data.size());
            Count(tally, Decode(at, data.size(), front ? out.Start() : out.At(s.raw.size()), s.raw.size()));
        }
        std::printf("damaged input: %d inputs, %d refused, %d decoded to something, %d faults, %lu ms\n", kInputs, tally.refused, tally.decoded, tally.faults, GetTickCount() - start);
        Check(tally.faults == 0 && tally.refused > kInputs / 2, "100000 damaged inputs: no fault, no access outside the buffers");
        // The harness itself: one byte too far must be seen.
        Check(Decode(in.At(0), 5, out.At(1), 1) == -1 && Decode(in.Start() - 5, 5, out.At(1), 1) == -1, "the guard pages work");
    }

    // ------------------------------------------------------------------ a made-up game folder

    void Put(Bytes& data, std::size_t at, const void* value, std::size_t size)
    {
        if (data.size() < at + size)
            data.resize(at + size);
        std::memcpy(&data[at], value, size);
    }
    template <typename T>
    void Put(Bytes& data, std::size_t at, T value) { Put(data, at, &value, sizeof(value)); }
    // {distance, count} at `at` for a table at `target`.
    void PutTable(Bytes& data, std::size_t at, std::size_t target, std::size_t count)
    {
        Put(data, at, static_cast<std::int32_t>(target - at));
        Put(data, at + 4, static_cast<std::uint32_t>(count));
    }

    std::uint32_t Fnv(const std::uint8_t* data, std::size_t size)
    {
        std::uint32_t hash = 0x811C9DC5;
        for (std::size_t i = 0; i < size; ++i)
            hash = (hash ^ data[i]) * 0x01000193;
        return hash;
    }
    Bytes Guid(std::uint8_t first) { Bytes guid(16, first); guid[1] = 0x5A; return guid; }
    std::uint32_t IdOf(std::uint8_t first) { return Fnv(Guid(first).data(), 16); }

    // Stored blocks only: enough for the format around them.
    Bytes Frame(const Bytes& raw)
    {
        Bytes frame = { 0x28, 0xB5, 0x2F, 0xFD, 0x00, 0x60 };
        for (std::size_t at = 0; at < raw.size() || at == 0;)
        {
            const std::size_t size = (std::min)(raw.size() - at, std::size_t{ 100000 });
            const std::uint32_t header = static_cast<std::uint32_t>(size << 3) | (at + size == raw.size() ? 1 : 0);
            Put(frame, frame.size(), &header, 3);
            frame.insert(frame.end(), raw.begin() + at, raw.begin() + at + size);
            at += size;
        }
        return frame;
    }

    struct FakeItem { std::uint8_t guid; const char *de, *en, *key; std::uint16_t stack; bool wrongId; };

    // enshrouded.kfc, enshrouded.kfc_resources and one enshrouded_007.dat with the layout of build 27410447.
    std::map<std::string, Bytes> FakeGame(const std::vector<FakeItem>& items)
    {
        std::map<std::string, Bytes> files;
        Bytes& texts = files["enshrouded_007.dat"];
        texts.assign(100, 0xEE);
        std::vector<Bytes> hashes;
        std::vector<std::uint32_t> places;
        for (const bool german : { false, true })
        {
            Bytes block;
            PutTable(block, 0, 16, items.size());
            Put(block, 16 + 0x18 * items.size(), std::uint8_t{ 0 });
            for (std::size_t i = 0; i < items.size(); ++i)
            {
                const char* const text = german ? items[i].de : items[i].en;
                const Bytes name = Guid(static_cast<std::uint8_t>(items[i].guid + 100));
                const std::size_t at = 16 + 0x18 * i, end = block.size();
                // An item without a text gets a tag that nobody asks for.
                Put(block, at, text != nullptr ? Fnv(name.data(), 16) : static_cast<std::uint32_t>(i));
                PutTable(block, at + 4, end, text != nullptr ? std::strlen(text) : 0);
                if (text != nullptr)
                    Put(block, end, text, std::strlen(text));
            }
            Bytes hash(16, german ? std::uint8_t{ 0xD3 } : std::uint8_t{ 0xE1 });
            Put(hash, 0, static_cast<std::uint32_t>(block.size()));
            hashes.push_back(hash);
            places.push_back(static_cast<std::uint32_t>(texts.size()));
            texts.insert(texts.end(), block.begin(), block.end());
        }

        struct Resource { std::uint32_t type, offset, size; };
        std::vector<Resource> resources;
        Bytes unpacked(50, 0);
        const auto add = [&](std::uint32_t type, const Bytes& blob) {
            resources.push_back({ type, static_cast<std::uint32_t>(unpacked.size()), static_cast<std::uint32_t>(blob.size()) });
            unpacked.insert(unpacked.end(), blob.begin(), blob.end());
        };
        Bytes collection(0x30 + 3 * 0x28, 0);
        PutTable(collection, 0x20, 0x30, 3);
        const std::uint32_t languages[3] = { 6, 1, 3 };
        for (std::size_t i = 0; i < 3; ++i)
        {
            Put(collection, 0x30 + 0x28 * i, languages[i]);
            Put(collection, 0x30 + 0x28 * i + 8, i == 0 ? Bytes(16, 9).data() : hashes[i - 1].data(), 16);
        }
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            Bytes info(0x828, 0);
            const Bytes object = Guid(items[i].guid), name = Guid(static_cast<std::uint8_t>(items[i].guid + 100));
            Put(info, 0, Fnv(object.data(), 16) + (items[i].wrongId ? 1 : 0));
            Put(info, 4, object.data(), 16);
            Put(info, 0x14, items[i].stack);
            Put(info, 0x48, name.data(), 16);
            PutTable(info, 0x820, 0x828, std::strlen(items[i].key));
            Put(info, 0x828, items[i].key, std::strlen(items[i].key));
            add(0xB5CE8765, info);
            if (i == 1)
                add(0x3F13FF35, collection);
            add(0x12345678, Bytes(17, 1));
        }

        // Two chunks; the border goes through the middle of an item.
        const std::size_t border = resources[0].offset + 1000;
        const Bytes first = Frame(Bytes(unpacked.begin(), unpacked.begin() + border)), second = Frame(Bytes(unpacked.begin() + border, unpacked.end()));
        Bytes& packed = files["enshrouded.kfc_resources"];
        packed = first;
        packed.resize(first.size() + 13);
        const std::uint32_t secondAt = static_cast<std::uint32_t>(packed.size());
        packed.insert(packed.end(), second.begin(), second.end());

        Bytes& index = files["enshrouded.kfc"];
        index.resize(0x90);
        Put(index, 0, "KFC4", 4);
        const char build[] = "4711|test";
        PutTable(index, 0x10, 0x90, sizeof(build) - 1);
        Put(index, 0x90, build, sizeof(build) - 1);
        const auto table = [&](std::size_t field, std::size_t count, std::size_t stride) {
            const std::size_t at = (index.size() + 15) / 16 * 16;
            index.resize(at + count * stride);
            PutTable(index, field, at, count);
            return at;
        };
        std::size_t at = table(0x48, 3, 16);
        for (std::size_t i = 0; i < 2; ++i)
            Put(index, at + 16 * (i + 1), hashes[i].data(), 16);
        at = table(0x50, 3, 16);
        for (std::size_t i = 0; i < 2; ++i)
        {
            Put(index, at + 16 * (i + 1), places[i]);
            Put(index, at + 16 * (i + 1) + 6, std::uint16_t{ 7 });
        }
        at = table(0x60, resources.size(), 32);
        for (std::size_t i = 0; i < resources.size(); ++i)
            Put(index, at + 32 * i + 16, resources[i].type);
        at = table(0x68, resources.size(), 8);
        for (std::size_t i = 0; i < resources.size(); ++i)
            Put(index, at + 8 * i, &resources[i].offset, 8);
        const std::uint32_t chunks[2][5] = {
            { 0, 0, static_cast<std::uint32_t>(first.size()), 0, static_cast<std::uint32_t>(border) },
            { secondAt, 0, static_cast<std::uint32_t>(second.size()), static_cast<std::uint32_t>(border), static_cast<std::uint32_t>(unpacked.size() - border) } };
        at = table(0x88, 2, 20);
        Put(index, at, chunks, sizeof(chunks));
        return files;
    }

    class MemorySource : public FileSource
    {
    public:
        explicit MemorySource(const std::map<std::string, Bytes>& files) : m_files(files) {}
        bool Stat(const std::string& name, SourceFile& file) override
        {
            const auto found = m_files.find(name);
            if (found != m_files.end())
                file = SourceFile{ name, found->second.size(), 1 };
            return found != m_files.end();
        }
        bool Read(const std::string& name, std::uint64_t offset, std::uint8_t* to, std::size_t size) override
        {
            const Bytes& data = m_files.at(name);
            if (offset > data.size() || size > data.size() - offset)
                return false;
            if (size != 0)
                std::memcpy(to, data.data() + offset, size);
            return true;
        }

    private:
        const std::map<std::string, Bytes>& m_files;
    };

    const std::vector<FakeItem> kFakeItems = {
        { 1, "Gr\xC3\xBCner <tag>Stab</tag>", "Green Rod", "Weapon_T1_GreenRod", 1, false },
        { 2, "Gro\xC3\x9F" "er\nTopf", "Big Pot", "Prop_Pot_big", 50, false },
        { 3, "Buch", "Book A", "Collection_Book_A", 10, false },
        { 4, "Buch", "Book B", "Collection_Book_B", 10, false },
        { 5, nullptr, "Only English", "Material_X", 99, false },
        { 6, nullptr, nullptr, "Dev_NoName", 5, false },
        { 7, "Falsch", "Wrong", "Wrong_Id", 5, true },
        { 8, "\xFF\xFE", "Broken UTF-8", "Material_Broken", 5, false },
    };

    int ReadGuarded(FileSource& source, std::vector<GameItem>& items, std::vector<SourceFile>& files, std::string& error)
    {
        __try
        {
            return ReadGameItems(source, items, files, error) ? 1 : 0;
        }
        __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
        {
            return -1;
        }
    }

    void TestGameFiles()
    {
        std::printf("game files (made up)\n");
        const std::map<std::string, Bytes> game = FakeGame(kFakeItems);
        MemorySource source(game);
        std::vector<GameItem> items;
        std::vector<SourceFile> files;
        std::string error, build;
        Check(ReadBuild(source, build) && build == "4711|test", "build text");
        if (!Check(ReadGameItems(source, items, files, error), "read: " + error))
            return;
        std::map<std::uint32_t, GameItem> byId;
        for (const GameItem& item : items)
            byId[item.id] = item;
        Check(items.size() == 7 && byId.count(IdOf(7)) == 0 && std::is_sorted(items.begin(), items.end(), [](const GameItem& a, const GameItem& b) { return a.id < b.id; }),
            "seven items, ascending; the one whose id is no hash of its object id is left out");
        Check(byId[IdOf(1)].de == "Gr\xC3\xBCner Stab" && byId[IdOf(2)].de == "Gro\xC3\x9F" "er Topf" && byId[IdOf(1)].key == "Weapon_T1_GreenRod" && byId[IdOf(2)].stack == 50,
            "markup is gone, a line break is a space");
        Check(byId[IdOf(5)].de.empty() && byId[IdOf(5)].en == "Only English" && byId[IdOf(6)].de.empty() && byId[IdOf(6)].en.empty() && byId[IdOf(8)].de.empty(),
            "missing names and names in broken UTF-8 are empty");
        Check(files.size() == 3 && files[2].name == "enshrouded_007.dat", "the files that were read");

        Tally tally;
        constexpr int kInputs = 20000;
        for (int i = 0; i < kInputs; ++i)
        {
            std::map<std::string, Bytes> copy = game;
            Bytes& victim = copy[i % 4 == 0 ? "enshrouded_007.dat" : i % 4 == 1 ? "enshrouded.kfc_resources" : "enshrouded.kfc"];
            Damage(victim);
            for (int more = 0; more < 3 && !victim.empty(); ++more)   // the tables are not only at the start
                victim[Random(victim.size())] = static_cast<std::uint8_t>(Random(256));
            MemorySource damaged(copy);
            Count(tally, ReadGuarded(damaged, items, files, error));
        }
        std::printf("  damaged game files: %d inputs, %d refused, %d read, %d faults\n", kInputs, tally.refused, tally.decoded, tally.faults);
        Check(tally.faults == 0 && tally.refused != 0 && tally.decoded != 0, "damaged game files never cause a fault");
    }

    // ------------------------------------------------------------------ catalogue

    void TestCatalog(const std::wstring& folder)
    {
        std::printf("catalogue and search\n");
        Check(FoldForSearch(L"Gr\u00FCne B\u00FCcher-Gro\u00DF 'x' T1_Old", false) == "grune bucher gross x t1 old", "umlauts as one letter");
        Check(FoldForSearch(L"\u00C4\u00D6\u00DC\u00E9", true) == "aeoeuee", "umlauts as two letters");
        Check(MatchesAllWords("alte bucher", "buch al") && !MatchesAllWords("alte bucher", "buch neu") && MatchesAllWords("alte", " ") && MatchesAllWords("alte", "alte "),
            "every word must be there, in any order");

        const std::map<std::string, Bytes> game = FakeGame(kFakeItems);
        MemorySource source(game);
        CatalogFile file, back;
        std::string error;
        ReadBuild(source, file.build);
        ReadGameItems(source, file.items, file.files, error);
        const ItemCatalog catalog(file.items);
        const CatalogEntry* const book = catalog.Find(IdOf(3));
        Check(catalog.Entries().size() == 7 && book != nullptr && book->title == L"Buch" && book->sameName == 2 && book->key == L"Collection_Book_A" && catalog.Find(1) == nullptr, "lookup by id");
        const std::vector<std::uint32_t> same = catalog.IdsWithTitleOf(*book);
        Check(same.size() == 2 && std::count(same.begin(), same.end(), IdOf(3)) == 1 && std::count(same.begin(), same.end(), IdOf(4)) == 1, "all items with one name");
        Check(catalog.Find(IdOf(5))->title == L"Only English" && catalog.Find(IdOf(6))->title == L"Dev_NoName", "no German name: English, else the internal one");
        Check(catalog.Entries().front().title == L"Broken UTF-8" && catalog.Entries()[1].title == L"Buch" && catalog.Entries().back().title == L"Only English", "sorted by title");
        const auto finds = [&](std::uint8_t guid, const char* query) { return MatchesAllWords(catalog.Find(IdOf(guid))->search, query); };
        Check(finds(1, "gruner") && finds(1, "gruener stab") && finds(1, "green") && finds(1, "t1") && finds(2, "grosser") && !finds(2, "gruner"),
            "found by German (both spellings), English and internal name");
        std::string number = LootConfig::FormatItemId(IdOf(1));
        std::transform(number.begin(), number.end(), number.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
        Check(finds(1, number.c_str()) && finds(1, number.substr(2).c_str()), "and by number");

        const std::wstring path = folder + L"\\item_catalog.json";
        Check(WriteCatalogFile(path, file) && ReadCatalogFile(path, back), "item_catalog.json written and read");
        bool equal = back.build == file.build && back.files == file.files && back.items.size() == file.items.size();
        for (std::size_t i = 0; equal && i < file.items.size(); ++i)
            equal = back.items[i].id == file.items[i].id && back.items[i].de == file.items[i].de && back.items[i].en == file.items[i].en &&
                back.items[i].key == file.items[i].key && back.items[i].stack == file.items[i].stack;
        Check(equal, "nothing is lost");
        const std::string good = [&] { std::string text; LootConfig::ReadFileBytes(path, text); return text; }();
        for (const std::pair<const char*, const char*>& damage : { std::make_pair("\"schema\": 1", "\"schema\": 2"), std::make_pair("\"id\": \"0x", "\"id\": \"0y"),
                 std::make_pair("\"stack\": ", "\"stack\": -"), std::make_pair("\"build\": \"", "\"build\": 1, \"x\": \""), std::make_pair("]\n}", "") })
        {
            std::string text = good;
            text.replace(text.rfind(damage.first), std::strlen(damage.first), damage.second);
            LootConfig::WriteFileAtomic(path, text);
            Check(!ReadCatalogFile(path, back), std::string("damaged file refused: ") + damage.second);
        }
        DeleteFileW(path.c_str());
    }

    LoadState WaitForNames()
    {
        for (int i = 0; i < 6000 && State() == LoadState::Loading; ++i)
            Sleep(10);
        return State();
    }

    void TestLoader(const std::wstring& folder)
    {
        std::printf("background thread and cache\n");
        const std::wstring game = folder + L"\\game", data = folder + L"\\data", cache = data + L"\\item_catalog.json";
        CreateDirectoryW(game.c_str(), nullptr);
        CreateDirectoryW(data.c_str(), nullptr);
        DeleteFileW(cache.c_str());
        const auto write = [&](const std::map<std::string, Bytes>& files) {
            for (const auto& file : files)
                LootConfig::WriteFileAtomic(game + L"\\" + Widen(file.first), std::string(file.second.begin(), file.second.end()));
        };
        const auto run = [&] {
            Test::g_log.clear();
            StartLoading(game, data, &Test::Log);
            return WaitForNames();
        };
        Check(State() == LoadState::Failed && Catalog() == nullptr, "nothing before the start");
        write(FakeGame(kFakeItems));
        Check(run() == LoadState::Ready && Catalog()->Entries().size() == 7 && Test::LogCount("7 items from the game files") == 1, "first start: from the game files");
        const std::uint64_t stamp = LootConfig::FileStamp(cache);
        Check(stamp != 0 && run() == LoadState::Ready && Test::LogCount("7 items from item_catalog.json") == 1 && LootConfig::FileStamp(cache) == stamp, "second start: from the file");

        std::vector<FakeItem> other = kFakeItems;        // the game was updated
        other[2].de = "Schriftrolle";
        write(FakeGame(other));
        Check(run() == LoadState::Ready && Test::LogCount("from the game files") == 1 && Catalog()->Find(IdOf(3))->title == L"Schriftrolle", "game files changed: read again");
        LootConfig::WriteFileAtomic(cache, "{ damaged");
        Check(run() == LoadState::Ready && Test::LogCount("from the game files") == 1, "damaged cache: read again");
        LootConfig::WriteFileAtomic(game + L"\\enshrouded.kfc_resources", "something else");
        Check(run() == LoadState::Ready && Test::LogCount("older game version") == 1 && Catalog()->Find(IdOf(3)) != nullptr, "unreadable game files: the names of before");
        DeleteFileW(cache.c_str());
        Check(run() == LoadState::Failed && Catalog() == nullptr && Test::LogCount("shown by number") == 1 && LootConfig::FileStamp(cache) == 0, "and without a cache: no names, one line");
        write(FakeGame(kFakeItems));
        SetFileAttributesW(data.c_str(), FILE_ATTRIBUTE_NORMAL);
        CreateDirectoryW((cache + L".tmp").c_str(), nullptr);
        Check(run() == LoadState::Ready && Test::LogCount("could not be written") == 1, "cache not writable: names all the same, one line");
        RemoveDirectoryW((cache + L".tmp").c_str());
        for (int i = 0; i < 20; ++i)
        {
            StartLoading(game, data, &Test::Log);
            Sleep(static_cast<DWORD>(i % 4));
            StopLoading();
        }
        Check(State() == LoadState::Failed && Catalog() == nullptr, "stopping in the middle, 20 times");
    }

    // ------------------------------------------------------------------ the real game files

    void TestRealChunks(const std::wstring& folder, const std::wstring& game)
    {
        std::printf("real chunks\n");
        const Bytes index = ReadAll(game + L"\\enshrouded.kfc");
        if (!Check(index.size() > 0x90, "enshrouded.kfc"))
            return;
        std::int32_t table = 0;
        std::memcpy(&table, &index[0x88], 4);
        const HANDLE file = CreateFileW((game + L"\\enshrouded.kfc_resources").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        for (const int number : { 15, 18, 19 })
        {
            std::uint32_t chunk[5];
            std::memcpy(chunk, &index[0x88 + table + 20 * number], sizeof(chunk));
            Bytes packed(chunk[2]);
            DWORD read = 0;
            SetFilePointer(file, static_cast<LONG>(chunk[0]), nullptr, FILE_BEGIN);
            Check(ReadFile(file, packed.data(), chunk[2], &read, nullptr) && read == chunk[2], "chunk read");
            const Bytes reference = ReadAll(folder + L"\\chunks\\chunk" + std::to_wstring(number) + L".bin");
            const Guarded in(packed.size()), out(chunk[4]);
            std::memcpy(in.At(packed.size()), packed.data(), packed.size());
            const std::uint32_t start = GetTickCount();
            const int result = Decode(in.At(packed.size()), packed.size(), out.At(chunk[4]), chunk[4]);
            const std::uint32_t took = GetTickCount() - start;
            Check(result == 1 && reference.size() == chunk[4] && std::memcmp(reference.data(), out.At(chunk[4]), chunk[4]) == 0,
                "chunk " + std::to_string(number) + ": the same bytes as node's zstdDecompressSync");
            Tally tally;
            for (int i = 0; i < 300; ++i)
            {
                Bytes data = packed;
                Damage(data);
                if (!data.empty())
                    std::memcpy(in.At(data.size()), data.data(), data.size());
                Count(tally, Decode(in.At(data.size()), data.size(), out.At(chunk[4]), chunk[4]));
            }
            std::printf("  chunk %d: %u -> %u bytes in %u ms; 300 damaged copies: %d refused, %d decoded, %d faults\n", number, chunk[2], chunk[4], took, tally.refused, tally.decoded, tally.faults);
            Check(tally.faults == 0, "damaged copies: no fault");
        }
        CloseHandle(file);
    }

    std::string Shape(const std::string& text)           // for messages: no game text in any output
    {
        return std::to_string(text.size()) + " bytes, hash " + LootConfig::FormatItemId(Fnv(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
    }

    void TestRealNames(const std::wstring& folder, const std::wstring& game, const std::wstring& namesFile)
    {
        std::printf("real names\n");
        const std::wstring data = folder + L"\\real";
        CreateDirectoryW(data.c_str(), nullptr);
        DeleteFileW((data + L"\\item_catalog.json").c_str());
        for (const char* from : { "from the game files", "from item_catalog.json" })
        {
            Test::g_log.clear();
            StartLoading(game, data, &Test::Log);
            Check(WaitForNames() == LoadState::Ready && Test::LogCount(from) == 1, std::string("read ") + from);
            for (const std::string& line : Test::g_log)
                std::printf("  %s\n", line.c_str());
        }
        StopLoading();
        CatalogFile file;
        if (!Check(ReadCatalogFile(data + L"\\item_catalog.json", file), "item_catalog.json") || namesFile.empty())
            return;
        std::map<std::uint32_t, const GameItem*> byId;
        for (const GameItem& item : file.items)
            byId[item.id] = &item;
        const Bytes text = ReadAll(namesFile);
        int lines = 0, equal = 0, both = 0, examples = 0;
        for (auto at = text.begin(); at != text.end();)
        {
            const auto end = std::find(at, text.end(), '\n');
            std::vector<std::string> fields(1);
            for (; at != end; ++at)
                if (*at == '\t')
                    fields.emplace_back();
                else
                    fields.back().push_back(static_cast<char>(*at));
            if (at != text.end())
                ++at;
            ++lines;
            const std::uint32_t id = static_cast<std::uint32_t>(std::strtoul(fields[0].c_str(), nullptr, 16));
            const auto found = byId.find(id);
            const bool same = fields.size() == 5 && found != byId.end() && found->second->stack == std::atoi(fields[1].c_str()) && found->second->de == fields[2] &&
                found->second->en == fields[3] && found->second->key == fields[4];
            equal += same ? 1 : 0;
            both += same && !fields[2].empty() && !fields[3].empty() ? 1 : 0;
            if (!same && lines - equal < 5)
                std::printf("  %s differs: %s / %s\n", fields[0].c_str(), found != byId.end() ? Shape(found->second->de).c_str() : "missing", Shape(fields[2]).c_str());
            examples += same && !fields[2].empty() && (id == 0xACB994B8 || id == 0x9B99EAFE || id == 0x693DC809 || id == 0xD4480073) ? 1 : 0;
        }
        std::printf("  %zu items, reference %d, equal %d, with both names %d\n", file.items.size(), lines, equal, both);
        Check(lines > 4000 && equal == lines && file.items.size() == static_cast<std::size_t>(lines), "every id, German, English and internal name equals the reference");
        Check(examples == 4, "the four example ids of the analysis are there with their names");
        const ItemCatalog catalog(file.items);
        const std::uint32_t start = GetTickCount();
        std::size_t hits = 0;
        for (int i = 0; i < 100; ++i)
            for (const CatalogEntry& entry : catalog.Entries())
                hits += MatchesAllWords(entry.search, "zz holz") ? 1 : 0;
        std::printf("  one search through all names: %.2f ms (%zu hits)\n", (GetTickCount() - start) / 100.0, hits / 100);
    }
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2 || argc > 4)
        return 2;
    const std::wstring folder = argv[1];
    const std::vector<Sample> samples = LoadSamples(folder);
    TestDecoder(samples);
    TestDamagedInput(samples);
    TestGameFiles();
    TestCatalog(folder);
    TestLoader(folder);
    if (argc > 2)
    {
        TestRealChunks(folder, argv[2]);
        TestRealNames(folder, argv[2], argc > 3 ? argv[3] : L"");
    }
    return Test::Finish("catalog_test");
}
