#include "server/seen_players.h"

#include "server/server_files.h"

#include <algorithm>
#include <utility>

namespace LootServer
{
    namespace
    {
        using Json::Value;

        bool Is(const Value& object, const char* name, Json::Type type)
        {
            const Value* value = object.Find(name);
            return value != nullptr && value->type == type;
        }

        bool IsPlayer(const Value& player)
        {
            std::uint64_t account = 0;
            return Is(player, "key", Json::kString) && ParseKey(player.Find("key")->text, account) && Is(player, "slot", Json::kNumber) &&
                Is(player, "rights", Json::kNumber) && Is(player, "first", Json::kString) && Is(player, "last", Json::kString) &&
                Is(player, "online", Json::kBool);
        }

        bool IsSeenFile(const Value& root)
        {
            return Is(root, "schema", Json::kNumber) && Is(root, "players", Json::kArray) &&
                std::all_of(root.Find("players")->items.begin(), root.Find("players")->items.end(), IsPlayer);
        }

        std::string SlotName(int slot) { return "player#" + std::to_string(slot); }
    }

    SeenPlayers::SeenPlayers(std::wstring path) : m_path(std::move(path))
    {
        Sighting sighting;
        for (int number = 1; number <= kSlots; ++number)
            if (ReadSighting(number, sighting))
                m_slots[number - 1].calls = sighting.calls;
    }

    // Everybody with a call in the last kOnlineMs, each account once, with the newest slot.
    std::vector<SeenPlayers::Online> SeenPlayers::ReadOnline(std::uint32_t nowMs)
    {
        std::vector<Online> online;
        for (int number = 1; number <= kSlots; ++number)
        {
            Slot& slot = m_slots[number - 1];
            Sighting sighting;
            if (ReadSighting(number, sighting) && sighting.calls != slot.calls)
                slot = { sighting.account, sighting.calls, nowMs, sighting.rights, true };
            slot.online = slot.online && nowMs - slot.changedMs < kOnlineMs;
            if (!slot.online)
                continue;
            const auto same = std::find_if(online.begin(), online.end(), [&](const Online& other) { return other.slot->account == slot.account; });
            if (same == online.end())
                online.push_back({ FormatKey(slot.account), number, &slot });
            else if (nowMs - slot.changedMs < nowMs - same->slot->changedMs)
                *same = { same->key, number, &slot };
        }
        return online;
    }

    bool SeenPlayers::Load(std::vector<std::string>& lines)
    {
        std::string text, error;
        FileStamp stamp;
        const ReadResult result = ReadText(m_path, text, stamp);
        if (result == ReadResult::kUnreadable)
            return false;
        if (result == ReadResult::kOk && (!Json::Parse(text, m_root, error) || !IsSeenFile(m_root)))
        {
            KeepDamaged(m_path);
            m_root = Value{};
            lines.push_back("seen_players.json was damaged: a new list starts, the old file is kept as seen_players.json.bad");
        }
        if (!IsSeenFile(m_root))
        {
            m_root.type = Json::kObject;
            m_root.Set("schema", Json::Number(1));
            m_root.Set("players", Value{}).type = Json::kArray;
        }
        m_readOnly = m_root.Find("schema")->Number() > 1;
        if (m_readOnly)
            lines.push_back("seen_players.json comes from a newer version and is not changed");
        // Left over from a server that was ended while they played.
        for (Value& player : m_root.Find("players")->items)
        {
            m_dirty = m_dirty || player.Find("online")->flag;
            player.Set("online", Json::Bool(false));
        }
        return true;
    }

    // True: something changed that is worth writing at once.
    bool SeenPlayers::Merge(std::uint32_t nowMs, const std::string& now, std::vector<std::string>& lines)
    {
        bool changed = false;
        std::vector<Online> online = ReadOnline(nowMs);
        Value& list = *m_root.Find("players");
        for (Value& player : list.items)
        {
            const auto found = std::find_if(online.begin(), online.end(), [&](const Online& o) { return o.key == player.Find("key")->text; });
            const bool was = player.Find("online")->flag;
            const bool is = found != online.end();
            const int oldSlot = static_cast<int>(player.Find("slot")->Number());
            if (is != was)
            {
                player.Set("online", Json::Bool(is));
                lines.push_back(SlotName(is ? found->number : oldSlot) + (is ? " is on the server" : " has left"));
                changed = true;
            }
            if (!is)
                continue;
            const int rights = found->slot->rights & 0x3F;
            changed = changed || oldSlot != found->number || static_cast<int>(player.Find("rights")->Number()) != rights;
            player.Set("slot", Json::Number(found->number));
            player.Set("rights", Json::Number(rights));
            m_dirty = m_dirty || player.Find("last")->text != now;
            player.Set("last", Json::Text(now));
            online.erase(found);
        }
        for (const Online& fresh : online)
        {
            if (list.items.size() >= kMaxPlayers)
            {
                // Whoever has been away longest makes room. ISO times sort like text.
                const auto oldest = std::min_element(list.items.begin(), list.items.end(), [](const Value& a, const Value& b)
                    { return std::make_pair(a.Find("online")->flag, a.Find("last")->text) < std::make_pair(b.Find("online")->flag, b.Find("last")->text); });
                list.items.erase(oldest);
            }
            Value player;
            player.type = Json::kObject;
            player.Set("key", Json::Text(fresh.key));
            player.Set("slot", Json::Number(fresh.number));
            player.Set("rights", Json::Number(fresh.slot->rights & 0x3F));
            player.Set("first", Json::Text(now));
            player.Set("last", Json::Text(now));
            player.Set("online", Json::Bool(true));
            list.items.push_back(std::move(player));
            lines.push_back(SlotName(fresh.number) + " is on the server for the first time");
            changed = true;
        }
        return changed;
    }

    void SeenPlayers::Update(std::uint32_t nowMs, const std::string& now, std::vector<std::string>& lines)
    {
        if (!m_loaded && !(m_loaded = Load(lines)))
            return;
        if (Merge(nowMs, now, lines))
        {
            m_dirty = true;
            m_lastWrite = nowMs - kWriteMs;
        }
        if (!m_dirty || m_readOnly || nowMs - m_lastWrite < kWriteMs)
            return;
        m_lastWrite = nowMs;
        const bool written = WriteText(m_path, Json::Write(m_root));
        if (!written && !m_writeFailed)
            lines.push_back("seen_players.json cannot be written: new players do not appear in the launcher");
        m_writeFailed = !written;
        m_dirty = !written;
    }
}
