#include "loot/loot_settings.h"

#include "embervale_loot_shared.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace LootSettings
{
    const char* const kRowKeys[kRows] = { "ground_pickables", "mined_drops", "enemy_corpses", "world_chests" };

    std::uint32_t Values::EnabledMask() const
    {
        std::uint32_t mask = 0;
        for (int r = 0; r < kRows; ++r)
            if (rows[r])
                mask |= 1u << r;
        return mask;
    }

    void Values::SetEnabledMask(std::uint32_t mask)
    {
        for (int r = 0; r < kRows; ++r)
            rows[r] = (mask & (1u << r)) != 0;
    }

    bool Values::operator==(const Values& o) const
    {
        for (int r = 0; r < kRows; ++r)
            if (rows[r] != o.rows[r])
                return false;
        return version == o.version && groundRadius == o.groundRadius && dropsRadius == o.dropsRadius &&
            corpseRadius == o.corpseRadius && chestRadius == o.chestRadius && corpseDelay == o.corpseDelay &&
            hidePrompt == o.hidePrompt && debug == o.debug;
    }

    namespace
    {
        void AddNote(ParseResult* result, const char* text)
        {
            if (result == nullptr || result->noteCount >= kMaxNotes)
                return;
            std::snprintf(result->notes[result->noteCount++], kNoteSize, "%s", text);
        }

        // Locale-independent "%.2f" with trailing zeros trimmed (at least one decimal).
        void FormatFixed(float value, char* out, std::size_t size)
        {
            const bool negative = value < 0.0f;
            long long hundredths = static_cast<long long>(std::fabs(static_cast<double>(value)) * 100.0 + 0.5);
            const long long whole = hundredths / 100;
            const int fraction = static_cast<int>(hundredths % 100);
            if (fraction % 10 == 0)
                std::snprintf(out, size, "%s%lld.%d", negative ? "-" : "", whole, fraction / 10);
            else
                std::snprintf(out, size, "%s%lld.%02d", negative ? "-" : "", whole, fraction);
        }

        void ClampOne(float& value, float low, float high, const char* key, ParseResult* result)
        {
            float clamped = value;
            if (!(value >= low)) // also catches NaN
                clamped = low;
            else if (value > high)
                clamped = high;
            if (clamped != value)
            {
                char from[32], to[32], text[kNoteSize];
                if (value != value)
                    std::snprintf(from, sizeof(from), "nan");
                else
                    FormatFixed(value, from, sizeof(from));
                FormatFixed(clamped, to, sizeof(to));
                // "40.0" -> "40" for whole numbers typed as integers is not needed; keep it simple.
                std::snprintf(text, sizeof(text), "%s %s clamped to %s", key, from, to);
                AddNote(result, text);
                value = clamped;
            }
        }

        struct Cursor
        {
            const char* p;
            const char* end;
            bool Done() const { return p >= end; }
            void SkipSpace()
            {
                while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
                    ++p;
            }
        };

        bool ParseString(Cursor& c, char* out, std::size_t outSize)
        {
            if (c.Done() || *c.p != '"')
                return false;
            ++c.p;
            std::size_t used = 0;
            while (!c.Done() && *c.p != '"')
            {
                char ch = *c.p++;
                if (ch == '\\')
                {
                    if (c.Done())
                        return false;
                    ch = *c.p++;
                    if (ch == 'u')
                    {
                        for (int i = 0; i < 4; ++i)
                        {
                            if (c.Done())
                                return false;
                            ++c.p;
                        }
                        ch = '?';
                    }
                }
                else if (static_cast<unsigned char>(ch) < 0x20)
                    return false;
                if (used + 1 < outSize)
                    out[used++] = ch;
            }
            if (c.Done())
                return false;
            ++c.p;
            if (outSize != 0)
                out[used < outSize ? used : outSize - 1] = 0;
            return true;
        }

        bool ParseNumber(Cursor& c, double& value)
        {
            const char* start = c.p;
            bool negative = false;
            if (!c.Done() && (*c.p == '-' || *c.p == '+'))
                negative = *c.p++ == '-';
            double mantissa = 0.0;
            int digits = 0;
            while (!c.Done() && *c.p >= '0' && *c.p <= '9')
            {
                mantissa = mantissa * 10.0 + (*c.p++ - '0');
                ++digits;
            }
            if (!c.Done() && *c.p == '.')
            {
                ++c.p;
                double scale = 0.1;
                while (!c.Done() && *c.p >= '0' && *c.p <= '9')
                {
                    mantissa += (*c.p++ - '0') * scale;
                    scale *= 0.1;
                    ++digits;
                }
            }
            if (digits == 0)
            {
                c.p = start;
                return false;
            }
            if (!c.Done() && (*c.p == 'e' || *c.p == 'E'))
            {
                ++c.p;
                bool expNegative = false;
                if (!c.Done() && (*c.p == '-' || *c.p == '+'))
                    expNegative = *c.p++ == '-';
                int exponent = 0, expDigits = 0;
                while (!c.Done() && *c.p >= '0' && *c.p <= '9' && exponent < 400)
                {
                    exponent = exponent * 10 + (*c.p++ - '0');
                    ++expDigits;
                }
                if (expDigits == 0)
                    return false;
                mantissa *= std::pow(10.0, expNegative ? -exponent : exponent);
            }
            value = negative ? -mantissa : mantissa;
            return true;
        }

        bool MatchWord(Cursor& c, const char* word)
        {
            const std::size_t n = std::strlen(word);
            if (static_cast<std::size_t>(c.end - c.p) < n || std::memcmp(c.p, word, n) != 0)
                return false;
            c.p += n;
            return true;
        }

        enum ValueType { kValueNone, kValueBool, kValueNumber, kValueString, kValueNull };
    }

    void Clamp(Values& v, ParseResult* result)
    {
        ClampOne(v.groundRadius, 2.0f, 15.0f, "ground_radius_m", result);
        ClampOne(v.dropsRadius, 2.0f, 15.0f, "drops_radius_m", result);
        ClampOne(v.corpseRadius, 2.0f, 12.0f, "corpse_radius_m", result);
        ClampOne(v.chestRadius, 2.0f, 8.0f, "chest_radius_m", result);
        ClampOne(v.corpseDelay, 0.0f, 5.0f, "corpse_delay_s", result);
        if (v.version != 1)
            v.version = 1;
    }

    ParseResult Parse(const char* text, std::size_t length, Values& inout)
    {
        ParseResult result;
        Values v = inout;
        Cursor c{ text, text + (text != nullptr ? length : 0) };
        // UTF-8 BOM (Notepad).
        if (c.end - c.p >= 3 && static_cast<unsigned char>(c.p[0]) == 0xEF && static_cast<unsigned char>(c.p[1]) == 0xBB &&
            static_cast<unsigned char>(c.p[2]) == 0xBF)
            c.p += 3;
        c.SkipSpace();
        if (c.Done() || *c.p != '{')
        {
            result.malformed = true;
            return result;
        }
        ++c.p;
        bool expectMember = true;
        bool closed = false;
        bool first = true;
        while (true)
        {
            c.SkipSpace();
            if (c.Done())
                break;
            if (*c.p == '}')
            {
                if (!first && expectMember)
                    break; // trailing comma: malformed
                ++c.p;
                closed = true;
                break;
            }
            if (!expectMember)
                break;
            char key[64];
            if (!ParseString(c, key, sizeof(key)))
                break;
            c.SkipSpace();
            if (c.Done() || *c.p != ':')
                break;
            ++c.p;
            c.SkipSpace();
            ValueType type = kValueNone;
            bool boolValue = false;
            double number = 0.0;
            char ignored[128];
            if (MatchWord(c, "true"))
            {
                type = kValueBool;
                boolValue = true;
            }
            else if (MatchWord(c, "false"))
                type = kValueBool;
            else if (MatchWord(c, "null"))
                type = kValueNull;
            else if (!c.Done() && *c.p == '"')
            {
                if (!ParseString(c, ignored, sizeof(ignored)))
                    break;
                type = kValueString;
            }
            else if (ParseNumber(c, number))
                type = kValueNumber;
            else
                break; // nested objects/arrays or junk: not a flat settings file

            bool known = false;
            bool typeOk = true;
            for (int r = 0; r < kRows; ++r)
            {
                if (std::strcmp(key, kRowKeys[r]) == 0)
                {
                    known = true;
                    typeOk = type == kValueBool;
                    if (typeOk)
                        v.rows[r] = boolValue;
                }
            }
            struct FloatKey { const char* name; float* field; };
            const FloatKey floats[] = {
                { "ground_radius_m", &v.groundRadius }, { "drops_radius_m", &v.dropsRadius },
                { "corpse_radius_m", &v.corpseRadius }, { "chest_radius_m", &v.chestRadius },
                { "corpse_delay_s", &v.corpseDelay } };
            for (const FloatKey& f : floats)
            {
                if (std::strcmp(key, f.name) == 0)
                {
                    known = true;
                    typeOk = type == kValueNumber;
                    if (typeOk)
                        *f.field = static_cast<float>(number);
                }
            }
            if (std::strcmp(key, "hide_hold_e_prompt") == 0)
            {
                known = true;
                typeOk = type == kValueBool;
                if (typeOk)
                    v.hidePrompt = boolValue;
            }
            if (std::strcmp(key, "debug_logging") == 0)
            {
                known = true;
                typeOk = type == kValueBool;
                if (typeOk)
                    v.debug = boolValue;
            }
            if (std::strcmp(key, "version") == 0)
            {
                known = true;
                typeOk = type == kValueNumber;
            }
            if (known)
            {
                ++result.knownKeys;
                if (!typeOk)
                {
                    char note[kNoteSize];
                    std::snprintf(note, sizeof(note), "%s has the wrong type - ignored", key);
                    AddNote(&result, note);
                }
            }
            else
                ++result.unknownKeys;
            first = false;
            c.SkipSpace();
            if (!c.Done() && *c.p == ',')
            {
                ++c.p;
                expectMember = true;
            }
            else
                expectMember = false;
        }
        if (!closed)
        {
            result.malformed = true;
            result.noteCount = 0;
            return result;
        }
        c.SkipSpace();
        if (!c.Done())
        {
            result.malformed = true; // trailing junk
            result.noteCount = 0;
            return result;
        }
        Clamp(v, &result);
        inout = v;
        return result;
    }

    std::size_t Serialize(const Values& v, char* out, std::size_t outSize)
    {
        if (out == nullptr || outSize == 0)
            return 0;
        char g[24], d[24], c[24], ch[24], delay[24];
        FormatFixed(v.groundRadius, g, sizeof(g));
        FormatFixed(v.dropsRadius, d, sizeof(d));
        FormatFixed(v.corpseRadius, c, sizeof(c));
        FormatFixed(v.chestRadius, ch, sizeof(ch));
        FormatFixed(v.corpseDelay, delay, sizeof(delay));
        const int n = std::snprintf(out, outSize,
            "{\n"
            "  \"version\": 1,\n"
            "  \"ground_pickables\": %s,\n"
            "  \"mined_drops\": %s,\n"
            "  \"enemy_corpses\": %s,\n"
            "  \"world_chests\": %s,\n"
            "  \"ground_radius_m\": %s,\n"
            "  \"drops_radius_m\": %s,\n"
            "  \"corpse_radius_m\": %s,\n"
            "  \"chest_radius_m\": %s,\n"
            "  \"corpse_delay_s\": %s,\n"
            "  \"hide_hold_e_prompt\": %s,\n"
            "  \"debug_logging\": %s\n"
            "}\n",
            v.rows[0] ? "true" : "false", v.rows[1] ? "true" : "false", v.rows[2] ? "true" : "false",
            v.rows[3] ? "true" : "false", g, d, c, ch, delay, v.hidePrompt ? "true" : "false", v.debug ? "true" : "false");
        return n > 0 && static_cast<std::size_t>(n) < outSize ? static_cast<std::size_t>(n) : 0;
    }

    std::uint32_t EditableMask(LONG reasons)
    {
        std::uint32_t mask = 0;
        for (int r = 0; r < kRows; ++r)
            if (EmbervaleLoot::ReasonAllowsEdit(EmbervaleLoot::RowReason(reasons, r)))
                mask |= 1u << r;
        return mask;
    }

    ToggleOutcome ApplyToggleRequests(std::uint32_t enabled, std::uint32_t editable, const LONG* requests, LONG* acked)
    {
        ToggleOutcome outcome;
        outcome.enabled = enabled & EmbervaleLoot::kRowMask;
        for (int r = 0; r < kRows; ++r)
        {
            const LONG request = requests[r];
            const std::uint32_t delta = static_cast<std::uint32_t>(request) - static_cast<std::uint32_t>(acked[r]);
            if (delta == 0)
                continue;
            if (delta > 16)
                outcome.garbage |= 1u << r;
            else if ((editable & (1u << r)) == 0)
                outcome.ignored |= 1u << r;
            else if ((delta & 1u) != 0)
            {
                outcome.enabled ^= 1u << r;
                outcome.flipped ^= 1u << r;
            }
            acked[r] = request;
            outcome.anyAck = true;
        }
        return outcome;
    }

    RowState ComputeRows(const RowInputs& in)
    {
        RowState state;
        for (int r = 0; r < kRows; ++r)
        {
            EmbervaleLoot::Reason reason = EmbervaleLoot::kReasonOk;
            if (in.conflict)
                reason = EmbervaleLoot::kReasonConflict;
            else if (in.dedicatedServer)
                reason = EmbervaleLoot::kReasonUnsafe;
            else if (in.inactive)
                reason = EmbervaleLoot::kReasonStarting; // the menu shows "Beute-Mod nicht geladen" (no heartbeat)
            else if (in.armFailed)
                reason = EmbervaleLoot::kReasonSiteFailed;
            else if (!in.armed)
                reason = in.needsRestart ? EmbervaleLoot::kReasonRestart : EmbervaleLoot::kReasonStarting;
            else
            {
                switch (r)
                {
                case EmbervaleLoot::kRowGround:
                    if (!in.looseOk && !(in.passOk && in.plantsAllowed))
                        reason = (!in.looseOk && in.passOk && !in.plantsAllowed) ? EmbervaleLoot::kReasonUnsafe : EmbervaleLoot::kReasonSiteFailed;
                    break;
                case EmbervaleLoot::kRowMinedDrops:
                    if (!in.looseOk)
                        reason = EmbervaleLoot::kReasonSiteFailed;
                    break;
                case EmbervaleLoot::kRowEnemyCorpses:
                    if (!in.passOk || !in.bodyOk)
                        reason = EmbervaleLoot::kReasonSiteFailed;
                    break;
                case EmbervaleLoot::kRowWorldChests:
                    if (!in.chestsAllowed)
                        reason = EmbervaleLoot::kReasonUnsafe;
                    else if (!in.passOk || !in.lockOk || !in.rollOk)
                        reason = EmbervaleLoot::kReasonSiteFailed;
                    break;
                default:
                    break;
                }
                if (reason == EmbervaleLoot::kReasonOk && in.client)
                    reason = EmbervaleLoot::kReasonClient;
                else if (reason == EmbervaleLoot::kReasonOk && in.localUnidentified)
                    reason = EmbervaleLoot::kReasonNoLocalPlayer;
            }
            if (reason == EmbervaleLoot::kReasonOk)
            {
                state.available |= 1u << r;
                if (in.waiting)
                    reason = EmbervaleLoot::kReasonWaiting;
            }
            state.reasons |= static_cast<LONG>(reason) << (4 * r);
        }
        return state;
    }

    bool PublishState(EmbervaleLoot::LootShared* shared, const PublishedState& state, const LONG* acks)
    {
        if (shared == nullptr)
            return false;
        bool changed = false;
        changed |= InterlockedExchange(&shared->enabledMask, state.enabled) != state.enabled;
        changed |= InterlockedExchange(&shared->availableMask, state.available) != state.available;
        changed |= InterlockedExchange(&shared->effectiveMask, state.effective) != state.effective;
        changed |= InterlockedExchange(&shared->reasons, state.reasons) != state.reasons;
        changed |= InterlockedExchange(&shared->mode, state.mode) != state.mode;
        // Acks last: once the menu sees an ack, the enabled bit it reads after it is the new one.
        if (acks != nullptr)
            for (int r = 0; r < kRows; ++r)
                changed |= InterlockedExchange(&shared->ackedRequests[r], acks[r]) != acks[r];
        if (changed)
            InterlockedIncrement(&shared->stateSeq);
        return changed;
    }

    ArmGate ArmGateFor(bool minimapFresh, bool worldSeen, std::uint32_t processAgeMs)
    {
        if (worldSeen)
            return kArmWaitWorld;
        if (minimapFresh)
            return kArmNow;
        return processAgeMs < kBlindArmWindowMs ? kArmNow : kArmWaitNoSource;
    }

    // ---- SettingsFile ----

    void SettingsFile::SetPath(const wchar_t* path)
    {
        wcsncpy_s(m_path, path != nullptr ? path : L"", _TRUNCATE);
        m_haveMtime = false;
    }

    bool SettingsFile::Exists() const
    {
        return m_path[0] != 0 && GetFileAttributesW(m_path) != INVALID_FILE_ATTRIBUTES;
    }

    bool SettingsFile::ReadMtime(FILETIME& out) const
    {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (m_path[0] == 0 || !GetFileAttributesExW(m_path, GetFileExInfoStandard, &data))
            return false;
        out = data.ftLastWriteTime;
        return true;
    }

    bool SettingsFile::Load(Values& values, ParseResult& result)
    {
        result = ParseResult{};
        HANDLE file = CreateFileW(m_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        char buffer[8192];
        DWORD read = 0;
        const BOOL ok = ReadFile(file, buffer, sizeof(buffer) - 1, &read, nullptr);
        FILETIME mtime{};
        const bool haveMtime = GetFileTime(file, nullptr, nullptr, &mtime) != 0;
        CloseHandle(file);
        if (!ok)
            return false;
        if (haveMtime)
        {
            m_lastMtime = mtime;
            m_haveMtime = true;
        }
        result = Parse(buffer, read, values);
        return true;
    }

    bool SettingsFile::Save(const Values& values)
    {
        char text[1024];
        const std::size_t length = Serialize(values, text, sizeof(text));
        if (length == 0 || m_path[0] == 0)
            return false;
        wchar_t temp[MAX_PATH + 8];
        if (swprintf_s(temp, L"%s.tmp", m_path) < 0)
            return false;
        HANDLE file = CreateFileW(temp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        DWORD written = 0;
        const BOOL ok = WriteFile(file, text, static_cast<DWORD>(length), &written, nullptr) && written == length &&
            FlushFileBuffers(file);
        CloseHandle(file);
        if (!ok || !MoveFileExW(temp, m_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            DeleteFileW(temp);
            return false;
        }
        FILETIME mtime{};
        if (ReadMtime(mtime))
        {
            m_lastMtime = mtime; // our own write is not a reload trigger
            m_haveMtime = true;
        }
        return true;
    }

    bool SettingsFile::ChangedOnDisk()
    {
        FILETIME mtime{};
        if (!ReadMtime(mtime))
            return false;
        if (!m_haveMtime)
            return true;
        return CompareFileTime(&mtime, &m_lastMtime) != 0;
    }
}
