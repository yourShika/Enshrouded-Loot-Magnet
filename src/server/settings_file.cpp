#include "server/settings_file.h"

#include "server/server_policy.h"

#include <algorithm>

namespace LootServer
{
    SettingsFile::~SettingsFile() { PublishRules(nullptr); }

    void SettingsFile::Replace(std::unique_ptr<ServerRules> rules, std::uint32_t nowMs)
    {
        PublishRules(rules.get());
        if (m_rules != nullptr)
            m_retired.push_back({ std::move(m_rules), nowMs });
        m_rules = std::move(rules);
    }

    void SettingsFile::Take(const std::string& text, std::uint32_t nowMs, std::vector<std::string>& lines)
    {
        auto rules = std::make_unique<ServerRules>();
        ParseReport report;
        if (!ParseSettings(text, *rules, report))
        {
            m_state = SettingsState::kDamaged;
            lines.push_back("loot_server_settings.json NOT accepted: " + report.error +
                (m_rules != nullptr ? " | the last valid settings stay" : " | everybody is off"));
            return;
        }
        lines.push_back("loot_server_settings.json accepted: revision " + std::to_string(report.revision) + ", everyone " +
            (rules->everyone.on ? "on, " : "off, ") + std::to_string(rules->PlayersOn()) + " of " + std::to_string(report.entries) +
            " players with own settings on" +
            (rules->enabled ? "" : ", but the main switch is off") + (rules->observeOnly ? ", observe only" : ""));
        lines.insert(lines.end(), report.notes.begin(), report.notes.end());
        if (report.minedDrops && !m_minedDropsLogged)
        {
            m_minedDropsLogged = true;
            lines.push_back("mined_drops is ignored on the server: whose they are cannot be proven");
        }
        m_state = SettingsState::kValid;
        Replace(std::move(rules), nowMs);
    }

    void SettingsFile::Poll(std::uint32_t nowMs, std::vector<std::string>& lines)
    {
        m_retired.erase(std::remove_if(m_retired.begin(), m_retired.end(),
            [&](const Retired& old) { return nowMs - old.sinceMs > kKeepMs; }), m_retired.end());

        FileStamp stamp;
        std::string text;
        ReadResult result = StampOf(m_path, stamp);
        if (result == ReadResult::kOk)
        {
            m_gone = false;
            if (m_state != SettingsState::kUnread && m_state != SettingsState::kMissing && stamp == m_stamp)
                return;
            result = ReadText(m_path, text, stamp);
        }
        if (result == ReadResult::kMissing)
        {
            if (m_state == SettingsState::kMissing)
                return;
            // Some programs save by deleting the old file first: one more second for them.
            if (m_state != SettingsState::kUnread && !m_gone)
            {
                m_gone = true;
                return;
            }
            const bool created = WriteText(m_path, kDefaultSettings, false);
            lines.push_back(created ? "no loot_server_settings.json: created, it collects for everybody"
                                    : "no loot_server_settings.json, and it cannot be created: the defaults count, it collects for everybody");
            result = ReadText(m_path, text, stamp); // also what somebody else has put there meanwhile
        }
        m_gone = false;
        if (result == ReadResult::kUnreadable)
        {
            if (!m_busyLogged)
                lines.push_back("loot_server_settings.json cannot be read now, next try in a second");
            m_busyLogged = true;
            return;
        }
        m_busyLogged = false;
        if (result == ReadResult::kOk)
        {
            m_stamp = stamp;
            Take(text, nowMs, lines);
        }
        else
        {
            Take(kDefaultSettings, nowMs, lines);
            m_state = SettingsState::kMissing;
        }
    }
}
