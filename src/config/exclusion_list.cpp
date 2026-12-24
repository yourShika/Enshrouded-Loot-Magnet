#include "config/exclusion_list.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cstdio>

#include "config/file_io.h"

namespace LootConfig
{
    namespace
    {
        constexpr std::uint32_t kSaveAgainMs = 10000;

        bool IsUtcTime(const std::string& text)
        {
            static constexpr char kForm[] = "0000-00-00T00:00:00Z";
            if (text.size() != sizeof(kForm) - 1)
                return false;
            for (std::size_t i = 0; i < text.size(); ++i)
                if (kForm[i] == '0' ? text[i] < '0' || text[i] > '9' : text[i] != kForm[i])
                    return false;
            return true;
        }

        std::string UtcNow()
        {
            SYSTEMTIME t{};
            GetSystemTime(&t);
            char text[32];
            std::snprintf(text, sizeof(text), "%04u-%02u-%02uT%02u:%02u:%02uZ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
            return text;
        }

        std::uint32_t IdOf(const Json& item)
        {
            const Json* const id = item.Find("id");
            return id != nullptr && id->IsString() ? ParseItemId(id->text) : 0;
        }

        // The rules of loot_exclusions.schema.json, apart from the value of "schema".
        bool IsList(const Json& root)
        {
            std::int64_t revision = 0;
            const Json* const number = root.Find("revision");
            const Json* const items = root.Find("items");
            if (number == nullptr || !number->ReadInteger(revision) || revision < 0 || items == nullptr || items->type != Json::Type::Array ||
                items->items.size() > LootFilter::kMaxIds)
                return false;
            return std::all_of(items->items.begin(), items->items.end(), [](const Json& item) {
                const Json* const name = item.Find("name");
                const Json* const added = item.Find("added");
                return IdOf(item) != 0 && (name == nullptr || name->IsString()) && (added == nullptr || (added->IsString() && IsUtcTime(added->text)));
            });
        }

        enum class FileState : std::uint8_t { Missing, Unreadable, Damaged, Newer, Valid };

        FileState ReadList(const std::wstring& path, std::string& bytes, Json& root)
        {
            ReadResult result = ReadFileBytes(path, bytes);
            for (int attempt = 0; result == ReadResult::Failed && attempt < 10; ++attempt)
            {
                Sleep(5);                                // somebody is replacing the file right now
                result = ReadFileBytes(path, bytes);
            }
            if (result != ReadResult::Ok)
                return result == ReadResult::Missing ? FileState::Missing : result == ReadResult::TooLarge ? FileState::Damaged : FileState::Unreadable;
            std::int64_t schema = 0;
            if (!ParseJson(bytes, root) || root.type != Json::Type::Object)
                return FileState::Damaged;
            const Json* const value = root.Find("schema");
            if (value == nullptr || !value->ReadInteger(schema) || schema < 1)
                return FileState::Damaged;
            return schema > 1 ? FileState::Newer : IsList(root) ? FileState::Valid : FileState::Damaged;
        }

        Json& ItemsOf(Json& root)
        {
            return std::find_if(root.members.begin(), root.members.end(), [](const auto& member) { return member.first == "items"; })->second;
        }

        Json NewList()
        {
            Json root = Json::Object(), items;
            items.type = Json::Type::Array;
            root.Set("schema", Json::Number(1));
            root.Set("revision", Json::Number(0));
            root.Set("items", items);
            return root;
        }

        // Returns whether anything changed. More than the allowed number of items: `tooMany`, root is then of no use.
        bool ApplyTo(Json& root, const ListChange& change, bool& tooMany)
        {
            std::vector<Json>& items = ItemsOf(root).items;
            const std::size_t before = items.size();
            const auto has = [](const auto& list, std::uint32_t id, auto idOf) {
                return std::any_of(list.begin(), list.end(), [&](const auto& entry) { return idOf(entry) == id; });
            };
            switch (change.kind)
            {
            case ListChange::Kind::Reset:
                items.clear();
                tooMany = false;
                return true;
            case ListChange::Kind::Remove:
                items.erase(std::remove_if(items.begin(), items.end(), [&](const Json& item) {
                    return has(change.items, IdOf(item), [](const Exclusion& e) { return e.id; });
                }), items.end());
                break;
            case ListChange::Kind::Add:
                for (const Exclusion& entry : change.items)
                {
                    if (has(items, entry.id, IdOf))
                        continue;
                    Json item = Json::Object();
                    item.Set("id", Json::String(FormatItemId(entry.id)));
                    item.Set("name", Json::String(entry.name));
                    item.Set("added", Json::String(UtcNow()));
                    items.push_back(std::move(item));
                }
                tooMany = tooMany || items.size() > LootFilter::kMaxIds;
                break;
            }
            return items.size() != before;
        }
    }

    std::uint32_t ParseItemId(const std::string& text)
    {
        if (text.size() != 10 || text[0] != '0' || text[1] != 'x')
            return 0;
        std::uint32_t id = 0;
        for (std::size_t i = 2; i < text.size(); ++i)
        {
            const char c = text[i];
            if (!(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'F'))
                return 0;
            id = id * 16 + static_cast<std::uint32_t>(c <= '9' ? c - '0' : c - 'A' + 10);
        }
        return id;
    }

    std::string FormatItemId(std::uint32_t id)
    {
        char text[16];
        std::snprintf(text, sizeof(text), "0x%08X", id);
        return text;
    }

    void ExclusionList::Log(const char* text) const
    {
        m_log((std::string("[Loot] list | ") + text).c_str());
    }

    ExclusionList::Content ExclusionList::Load() const
    {
        Content content;
        std::string bytes;
        const FileState main = ReadList(m_path, bytes, content.root);
        if (main == FileState::Valid || main == FileState::Newer)
        {
            // Of a newer file only a list in the known form is used.
            content.newer = main == FileState::Newer;
            content.state = main == FileState::Valid ? ListState::Valid : IsList(content.root) ? ListState::ReadOnly : ListState::Paused;
            return content;
        }
        const FileState copy = ReadList(m_path + L".bak", bytes, content.root);
        content.unreadable = main == FileState::Unreadable;
        content.state = copy == FileState::Valid ? ListState::FromBackup :
            main == FileState::Missing && copy == FileState::Missing ? ListState::Empty : ListState::Paused;
        if (content.state != ListState::FromBackup)
            content.root = NewList();
        return content;
    }

    void ExclusionList::Use(const Content& content)
    {
        const ListState before = m_state;
        m_state = content.state;
        m_items.clear();
        if (m_state != ListState::Paused)
            for (const Json& item : content.root.Find("items")->items)
            {
                const Json* const name = item.Find("name");
                m_items.push_back({ IdOf(item), name != nullptr ? name->text : std::string() });
            }
        if (m_state == before)
            return;
        if (m_state == ListState::FromBackup)
            Log("loot_exclusions.json is damaged or gone: using the last good copy (.bak)");
        else if (m_state == ListState::Paused)
            Log("loot_exclusions.json cannot be used and there is no good copy: automatic collecting paused");
        else if (m_state == ListState::ReadOnly)
            Log("loot_exclusions.json comes from a newer version: used, but never changed");
    }

    // Keeps a damaged file once. False when that failed; then nothing may be written over it.
    bool ExclusionList::KeepDamaged() const
    {
        return CopyFileW(m_path.c_str(), (m_path + L".bad").c_str(), TRUE) || GetLastError() == ERROR_FILE_EXISTS || GetLastError() == ERROR_FILE_NOT_FOUND;
    }

    // A valid file that somebody else wrote becomes the copy. Whoever holds the lock does that himself.
    void ExclusionList::KeepCopy() const
    {
        std::string bytes, copy;
        Json root;
        const std::wstring backup = m_path + L".bak";
        if (ReadList(m_path, bytes, root) != FileState::Valid || (ReadFileBytes(backup, copy) == ReadResult::Ok && copy == bytes))
            return;
        const FileLock lock(m_path, 0);
        if (lock.Held() && ReadList(m_path, bytes, root) == FileState::Valid)
            WriteFileAtomic(backup, bytes);
    }

    void ExclusionList::Keep(const Content& content) const
    {
        if (content.state == ListState::Valid)
            KeepCopy();
        else if (content.state != ListState::Empty && !content.newer)
            KeepDamaged();
    }

    void ExclusionList::Open(const std::wstring& path, void (*log)(const char*))
    {
        *this = ExclusionList{};
        m_path = path;
        m_log = log;
        m_stamp = FileStamp(path);
        const Content content = Load();
        Use(content);
        if (content.unreadable)
            m_stamp = 0;                                 // look again in a second
        Keep(content);
    }

    bool ExclusionList::Poll(std::uint32_t nowMs)
    {
        const std::uint64_t stamp = FileStamp(m_path);
        const bool changed = stamp != m_stamp;
        if (!m_unsaved.empty() && (changed || nowMs - m_lastSaveTry >= kSaveAgainMs))
        {
            m_lastSaveTry = nowMs;
            return Change(nullptr, 0) != ChangeResult::Busy;
        }
        if (!changed)
            return false;
        const Content content = Load();
        if (content.unreadable)
            return false;                                // the list of a moment ago stays, next try in a second
        m_stamp = stamp;
        Use(content);
        Keep(content);
        return true;
    }

    ChangeResult ExclusionList::Apply(const ListChange& change, std::uint32_t waitMs)
    {
        return Change(&change, waitMs);
    }

    // Applies what is not saved yet and then `change` (nullptr: nothing more) to the newest content.
    ChangeResult ExclusionList::Change(const ListChange* change, std::uint32_t waitMs)
    {
        const FileLock lock(m_path, waitMs);
        if (!lock.Held())
            return ChangeResult::Busy;
        const std::uint64_t stamp = FileStamp(m_path);
        Content content = Load();
        if (content.unreadable)
            return ChangeResult::Busy;
        const auto isReset = [](const ListChange& known) { return known.kind == ListChange::Kind::Reset; };
        const bool reset = (change != nullptr && isReset(*change)) || std::any_of(m_unsaved.begin(), m_unsaved.end(), isReset);
        if (content.newer || (content.state == ListState::Paused && !reset))
        {
            m_unsaved.clear();
            m_stamp = stamp;
            Use(content);
            return content.newer ? ChangeResult::NewerVersion : ChangeResult::Damaged;
        }
        Content next = content;
        bool changed = false, tooMany = false;
        for (const ListChange& unsaved : m_unsaved)
            changed |= ApplyTo(next.root, unsaved, tooMany);
        if (tooMany)                                     // the other program filled the list in the meantime
        {
            Log("the unsaved changes do not fit into the list any more: dropped");
            m_unsaved.clear();
            next = content;
            changed = tooMany = false;
        }
        if (change != nullptr)
        {
            const Content before = next;
            changed |= ApplyTo(next.root, *change, tooMany);
            if (tooMany)
            {
                Use(before);
                return ChangeResult::TooMany;
            }
        }
        next.state = !changed ? content.state : ListState::Valid;
        const bool damaged = content.state == ListState::FromBackup || content.state == ListState::Paused;
        bool saved = true;
        if (changed)
        {
            std::int64_t revision = 0;
            next.root.Find("revision")->ReadInteger(revision);
            next.root.Set("revision", Json::Number(revision < INT64_MAX ? revision + 1 : revision));
            const std::string bytes = WriteJson(next.root);
            // A larger file would count as damaged at the next reading.
            saved = bytes.size() <= kMaxConfigBytes && (!damaged || KeepDamaged()) && WriteFileAtomic(m_path, bytes);
            if (saved)
                WriteFileAtomic(m_path + L".bak", bytes);
        }
        if (saved)
            m_unsaved.clear();
        else
        {
            if (m_unsaved.empty())
                Log("loot_exclusions.json could not be written: the change counts until the game ends");
            if (change != nullptr)
                m_unsaved.push_back(*change);
        }
        m_stamp = FileStamp(m_path);
        Use(next);
        return saved ? ChangeResult::Done : ChangeResult::NotSaved;
    }

    void ExclusionList::Fill(LootFilter::ItemFilter& filter, std::uint32_t version) const
    {
        std::vector<std::uint32_t> ids;
        for (const Exclusion& item : m_items)
            ids.push_back(item.id);
        filter.version = version;
        // Build refuses more than the hooks can take; that cannot come from a checked file.
        if (m_state == ListState::Paused || !LootFilter::Build(filter, ids.data(), ids.size(), version))
            filter.state = LootFilter::kPaused;
    }
}
