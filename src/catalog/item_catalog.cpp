#include "catalog/item_catalog.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <map>

#include "config/exclusion_list.h"
#include "config/file_io.h"
#include "config/json.h"

namespace LootCatalog
{
    using LootConfig::Json;

    namespace
    {
        constexpr std::size_t kMaxFileBytes = 16u << 20;     // about 1 MB today

        // Lower case Latin letters without accents; 0 for anything that is no letter.
        const char* BaseLetters(wchar_t c, bool twoLetters)
        {
            switch (c)
            {
            case 0xE4: return twoLetters ? "ae" : "a";
            case 0xF6: return twoLetters ? "oe" : "o";
            case 0xFC: return twoLetters ? "ue" : "u";
            case 0xDF: return "ss";
            case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE5: return "a";
            case 0xE7: return "c";
            case 0xE8: case 0xE9: case 0xEA: case 0xEB: return "e";
            case 0xEC: case 0xED: case 0xEE: case 0xEF: return "i";
            case 0xF1: return "n";
            case 0xF2: case 0xF3: case 0xF4: case 0xF5: return "o";
            case 0xF9: case 0xFA: case 0xFB: return "u";
            default: return nullptr;
            }
        }

        bool ReadText(const Json& item, const char* key, std::string& text)
        {
            const Json* const value = item.Find(key);
            if (value == nullptr)
                return true;
            text = value->text;
            return value->IsString();
        }
    }

    std::wstring Widen(const std::string& utf8)
    {
        const int size = static_cast<int>(utf8.size());
        std::wstring text(static_cast<std::size_t>(size == 0 ? 0 : MultiByteToWideChar(CP_UTF8, 0, utf8.data(), size, nullptr, 0)), L'\0');
        if (!text.empty())
            MultiByteToWideChar(CP_UTF8, 0, utf8.data(), size, &text[0], static_cast<int>(text.size()));
        return text;
    }

    std::string FoldForSearch(const std::wstring& text, bool twoLetters)
    {
        std::string folded;
        for (const wchar_t c : text)
        {
            const wchar_t low = (c >= L'A' && c <= L'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) ? static_cast<wchar_t>(c + 32) : c;
            if ((low >= L'a' && low <= L'z') || (low >= L'0' && low <= L'9'))
                folded.push_back(static_cast<char>(low));
            else if (low == L' ' || low == L'-' || low == L'_')
                folded.push_back(' ');
            else if (const char* const letters = BaseLetters(low, twoLetters))
                folded += letters;
        }
        return folded;
    }

    bool MatchesAllWords(const std::string& folded, const std::string& query)
    {
        for (std::size_t at = 0; at < query.size();)
        {
            const std::size_t end = (std::min)(query.find(' ', at), query.size());
            if (end > at && folded.find(query.data() + at, 0, end - at) == std::string::npos)
                return false;
            at = end + 1;
        }
        return true;
    }

    ItemCatalog::ItemCatalog(const std::vector<GameItem>& items)
    {
        std::map<std::wstring, std::uint32_t> titles;
        for (const GameItem& item : items)
        {
            CatalogEntry entry;
            entry.id = item.id;
            entry.title = Widen(!item.de.empty() ? item.de : !item.en.empty() ? item.en : item.key);
            entry.key = Widen(item.key);
            if (entry.title.empty())
                continue;                                // shown by its number, like an unknown one
            const std::wstring german = Widen(item.de);
            entry.search = FoldForSearch(german, false) + '\n' + FoldForSearch(german, true) + '\n' + FoldForSearch(Widen(item.en), false) + '\n' +
                FoldForSearch(entry.key, false) + '\n' + FoldForSearch(Widen(LootConfig::FormatItemId(item.id)), false);
            ++titles[entry.title];
            m_entries.push_back(std::move(entry));
        }
        std::vector<std::pair<std::string, std::size_t>> order;
        for (CatalogEntry& entry : m_entries)
        {
            entry.sameName = titles[entry.title];
            order.emplace_back(FoldForSearch(entry.title, false), order.size());
        }
        std::sort(order.begin(), order.end());           // the items came with ascending ids
        std::vector<CatalogEntry> sorted;
        for (const auto& place : order)
            sorted.push_back(std::move(m_entries[place.second]));
        m_entries = std::move(sorted);
        for (std::uint32_t i = 0; i < m_entries.size(); ++i)
            m_byId.push_back(i);
        std::sort(m_byId.begin(), m_byId.end(), [&](std::uint32_t a, std::uint32_t b) { return m_entries[a].id < m_entries[b].id; });
    }

    const CatalogEntry* ItemCatalog::Find(std::uint32_t id) const
    {
        const auto found = std::lower_bound(m_byId.begin(), m_byId.end(), id, [&](std::uint32_t index, std::uint32_t wanted) { return m_entries[index].id < wanted; });
        return found != m_byId.end() && m_entries[*found].id == id ? &m_entries[*found] : nullptr;
    }

    std::vector<std::uint32_t> ItemCatalog::IdsWithTitleOf(const CatalogEntry& entry) const
    {
        std::vector<std::uint32_t> ids;
        for (const CatalogEntry& other : m_entries)
            if (other.title == entry.title)
                ids.push_back(other.id);
        return ids;
    }

    bool ReadCatalogFile(const std::wstring& path, CatalogFile& catalog)
    {
        std::string bytes;
        Json root;
        std::int64_t number = 0;
        if (LootConfig::ReadFileBytes(path, bytes, kMaxFileBytes) != LootConfig::ReadResult::Ok || !LootConfig::ParseJson(bytes, root, kMaxFileBytes))
            return false;
        const Json *const schema = root.Find("schema"), *const source = root.Find("source"), *const items = root.Find("items");
        const Json *const build = source != nullptr ? source->Find("build") : nullptr, *const files = source != nullptr ? source->Find("files") : nullptr;
        if (schema == nullptr || !schema->ReadInteger(number) || number != 1 || build == nullptr || !build->IsString() || files == nullptr || items == nullptr)
            return false;
        catalog = CatalogFile{};
        catalog.build = build->text;
        for (const Json& entry : files->items)
        {
            SourceFile file;
            std::string time;
            const Json* const size = entry.Find("size");
            if (!ReadText(entry, "name", file.name) || !ReadText(entry, "mtime", time) || size == nullptr || !size->ReadInteger(number) || number < 0)
                return false;
            file.size = static_cast<std::uint64_t>(number);
            file.time = std::strtoull(time.c_str(), nullptr, 10);
            catalog.files.push_back(std::move(file));
        }
        for (const Json& entry : items->items)
        {
            GameItem item;
            std::string id;
            const Json* const stack = entry.Find("stack");
            if (!ReadText(entry, "id", id) || !ReadText(entry, "de", item.de) || !ReadText(entry, "en", item.en) || !ReadText(entry, "key", item.key) ||
                (stack != nullptr && (!stack->ReadInteger(number) || number < 0 || number > UINT16_MAX)))
                return false;
            item.id = LootConfig::ParseItemId(id);
            item.stack = static_cast<std::uint16_t>(stack != nullptr ? number : 0);
            if (item.id == 0 || (!catalog.items.empty() && item.id <= catalog.items.back().id))
                return false;
            catalog.items.push_back(std::move(item));
        }
        return !catalog.items.empty();
    }

    bool WriteCatalogFile(const std::wstring& path, const CatalogFile& catalog)
    {
        Json root = Json::Object(), source = Json::Object(), files, items;
        files.type = items.type = Json::Type::Array;
        for (const SourceFile& file : catalog.files)
        {
            Json entry = Json::Object();
            entry.Set("name", Json::String(file.name));
            entry.Set("size", Json::Number(static_cast<std::int64_t>(file.size)));
            entry.Set("mtime", Json::String(std::to_string(file.time)));
            files.items.push_back(std::move(entry));
        }
        for (const GameItem& item : catalog.items)
        {
            Json entry = Json::Object();
            entry.Set("id", Json::String(LootConfig::FormatItemId(item.id)));
            if (!item.de.empty())
                entry.Set("de", Json::String(item.de));
            if (!item.en.empty())
                entry.Set("en", Json::String(item.en));
            if (!item.key.empty())
                entry.Set("key", Json::String(item.key));
            entry.Set("stack", Json::Number(item.stack));
            items.items.push_back(std::move(entry));
        }
        source.Set("build", Json::String(catalog.build));
        source.Set("files", std::move(files));
        root.Set("schema", Json::Number(1));
        root.Set("source", std::move(source));
        root.Set("items", std::move(items));
        return LootConfig::WriteFileAtomic(path, LootConfig::WriteJson(root));
    }
}
