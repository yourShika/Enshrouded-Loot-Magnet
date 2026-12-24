#include "loot/loot_settings.h"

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
            hidePrompt == o.hidePrompt && debug == o.debug && extraCorpseDelay == o.extraCorpseDelay &&
            filterGamePickup == o.filterGamePickup && shelfRays == o.shelfRays && fastSecondPhase == o.fastSecondPhase &&
            protectPartialStacks == o.protectPartialStacks;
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

        enum ValueType { kValueNone, kValueBool, kValueNumber, kValueString, kValueNull, kValueNested };

        // Any value, also an object or array up to `depth` levels. None of our keys has one, but a
        // later version or a tool may add a key that does.
        bool SkipValue(Cursor& c, int depth)
        {
            if (c.Done())
                return false;
            const char open = *c.p;
            if (open == '"')
            {
                char ignored[1];
                return ParseString(c, ignored, sizeof(ignored));
            }
            if (open != '{' && open != '[')
            {
                double number = 0.0;
                return MatchWord(c, "true") || MatchWord(c, "false") || MatchWord(c, "null") || ParseNumber(c, number);
            }
            if (depth == 0)
                return false;
            const char close = open == '{' ? '}' : ']';
            ++c.p;
            c.SkipSpace();
            if (!c.Done() && *c.p == close)
            {
                ++c.p;
                return true;
            }
            for (;;)
            {
                if (open == '{')
                {
                    char ignored[1];
                    if (!ParseString(c, ignored, sizeof(ignored)))
                        return false;
                    c.SkipSpace();
                    if (c.Done() || *c.p != ':')
                        return false;
                    ++c.p;
                    c.SkipSpace();
                }
                if (!SkipValue(c, depth - 1))
                    return false;
                c.SkipSpace();
                if (c.Done() || (*c.p != ',' && *c.p != close))
                    return false;
                if (*c.p++ == close)
                    return true;
                c.SkipSpace();
            }
        }
        constexpr int kMaxNesting = 16;

        // One member of the flat object. value and valueEnd are the bytes of its value in the text.
        struct Member
        {
            char key[64] = {};
            ValueType type = kValueNone;
            bool boolean = false;
            double number = 0.0;
            const char* value = nullptr;
            const char* valueEnd = nullptr;
        };

        // Calls visit for each member. close = the closing brace. False on any syntax error. Our own
        // keys are flat; the value of any other key is skipped, whatever it is.
        template <class Visit>
        bool ScanMembers(const char* text, std::size_t length, const char*& close, Visit visit)
        {
            Cursor c{ text, text + (text != nullptr ? length : 0) };
            // UTF-8 BOM (Notepad).
            if (c.end - c.p >= 3 && std::memcmp(c.p, "\xEF\xBB\xBF", 3) == 0)
                c.p += 3;
            c.SkipSpace();
            if (c.Done() || *c.p != '{')
                return false;
            ++c.p;
            c.SkipSpace();
            for (bool first = true; !c.Done() && (*c.p != '}' || !first); first = false)
            {
                Member m;
                if (!ParseString(c, m.key, sizeof(m.key)))
                    return false;
                c.SkipSpace();
                if (c.Done() || *c.p != ':')
                    return false;
                ++c.p;
                c.SkipSpace();
                m.value = c.p;
                char ignored[128];
                if (MatchWord(c, "true"))
                {
                    m.type = kValueBool;
                    m.boolean = true;
                }
                else if (MatchWord(c, "false"))
                    m.type = kValueBool;
                else if (MatchWord(c, "null"))
                    m.type = kValueNull;
                else if (ParseString(c, ignored, sizeof(ignored)))
                    m.type = kValueString;
                else if (ParseNumber(c, m.number))
                    m.type = kValueNumber;
                else if (!c.Done() && (*c.p == '{' || *c.p == '[') && SkipValue(c, kMaxNesting))
                    m.type = kValueNested;
                else
                    return false;
                m.valueEnd = c.p;
                visit(m);
                c.SkipSpace();
                if (c.Done() || (*c.p != ',' && *c.p != '}'))
                    return false;
                if (*c.p == '}')
                    break;
                ++c.p;
                c.SkipSpace();
                if (c.Done() || *c.p != '"')
                    return false; // trailing comma
            }
            if (c.Done())
                return false;
            close = c.p++;
            c.SkipSpace();
            return c.Done(); // else trailing junk
        }

        // Every key of the file, in the order of Serialize.
        constexpr int kKeyCount = 17;
        struct Key
        {
            const char* name;
            bool* flag;      // one of these two, or none for "version"
            float* number;
        };
        void Keys(Values& v, Key (&keys)[kKeyCount])
        {
            const Key all[kKeyCount] = {
                { "version", nullptr, nullptr },
                { kRowKeys[0], &v.rows[0], nullptr }, { kRowKeys[1], &v.rows[1], nullptr },
                { kRowKeys[2], &v.rows[2], nullptr }, { kRowKeys[3], &v.rows[3], nullptr },
                { "ground_radius_m", nullptr, &v.groundRadius }, { "drops_radius_m", nullptr, &v.dropsRadius },
                { "corpse_radius_m", nullptr, &v.corpseRadius }, { "chest_radius_m", nullptr, &v.chestRadius },
                { "corpse_delay_s", nullptr, &v.corpseDelay }, { "hide_hold_e_prompt", &v.hidePrompt, nullptr },
                { "debug_logging", &v.debug, nullptr }, { "extra_corpse_delay_s", nullptr, &v.extraCorpseDelay },
                { "filter_game_pickup", &v.filterGamePickup, nullptr }, { "shelf_rays", &v.shelfRays, nullptr },
                { "fast_second_phase", &v.fastSecondPhase, nullptr }, { "protect_partial_stacks", &v.protectPartialStacks, nullptr } };
            std::memcpy(keys, all, sizeof(all));
        }

        std::string ValueText(const Key& key)
        {
            if (key.flag != nullptr)
                return *key.flag ? "true" : "false";
            if (key.number == nullptr)
                return "1";
            char text[24];
            FormatFixed(*key.number, text, sizeof(text));
            return text;
        }
    }

    void Clamp(Values& v, ParseResult* result)
    {
        ClampOne(v.groundRadius, 2.0f, 15.0f, "ground_radius_m", result);
        ClampOne(v.dropsRadius, 2.0f, 15.0f, "drops_radius_m", result);
        ClampOne(v.corpseRadius, 2.0f, 12.0f, "corpse_radius_m", result);
        ClampOne(v.chestRadius, 2.0f, 8.0f, "chest_radius_m", result);
        ClampOne(v.corpseDelay, 0.0f, 5.0f, "corpse_delay_s", result);
        ClampOne(v.extraCorpseDelay, 0.0f, 5.0f, "extra_corpse_delay_s", result);
        if (v.version != 1)
            v.version = 1;
    }

    ParseResult Parse(const char* text, std::size_t length, Values& inout)
    {
        ParseResult result;
        Values v = inout;
        Key keys[kKeyCount];
        Keys(v, keys);
        bool haveExtraDelay = false;
        const char* close = nullptr;
        const bool ok = ScanMembers(text, length, close, [&](const Member& m) {
            const Key* key = nullptr;
            for (const Key& k : keys)
                if (std::strcmp(k.name, m.key) == 0)
                    key = &k;
            if (key == nullptr)
            {
                ++result.unknownKeys;
                return;
            }
            ++result.knownKeys;
            if (m.type != (key->flag != nullptr ? kValueBool : kValueNumber))
            {
                char note[kNoteSize];
                std::snprintf(note, sizeof(note), "%s has the wrong type - ignored", m.key);
                AddNote(&result, note);
                return;
            }
            if (key->flag != nullptr)
                *key->flag = m.boolean;
            else if (key->number != nullptr)
                *key->number = static_cast<float>(m.number);
            haveExtraDelay = haveExtraDelay || key->number == &v.extraCorpseDelay;
        });
        if (!ok)
        {
            result.malformed = true;
            result.noteCount = 0;
            return result;
        }
        if (!haveExtraDelay)
            v.extraCorpseDelay = ExtraDelayFrom(v.corpseDelay);
        Clamp(v, &result);
        inout = v;
        return result;
    }

    std::size_t Serialize(const Values& values, char* out, std::size_t outSize)
    {
        if (out == nullptr || outSize == 0)
            return 0;
        Values v = values;
        Key keys[kKeyCount];
        Keys(v, keys);
        std::string text = "{\n";
        for (int i = 0; i < kKeyCount; ++i)
            text += std::string("  \"") + keys[i].name + "\": " + ValueText(keys[i]) + (i + 1 < kKeyCount ? ",\n" : "\n");
        text += "}\n";
        if (text.size() >= outSize)
            return 0;
        std::memcpy(out, text.c_str(), text.size() + 1);
        return text.size();
    }

    std::string Merge(const char* text, std::size_t length, const Values& values)
    {
        Values v = values;
        Key keys[kKeyCount];
        Keys(v, keys);
        bool written[kKeyCount] = {};
        bool empty = true;
        std::string out;
        // Everything before it is in out. A BOM is not written back.
        const char* copied = length >= 3 && std::memcmp(text, "\xEF\xBB\xBF", 3) == 0 ? text + 3 : text;
        const char* lastValue = nullptr;
        const char* close = nullptr;
        const bool ok = ScanMembers(text, length, close, [&](const Member& m) {
            empty = false;
            lastValue = m.valueEnd;
            for (int i = 0; i < kKeyCount; ++i)
            {
                if (std::strcmp(keys[i].name, m.key) != 0)
                    continue;
                out.append(copied, m.value);
                out += ValueText(keys[i]);
                copied = m.valueEnd;
                written[i] = true; // a key that is there twice gets the value twice
            }
        });
        if (!ok)
            return {};
        // Missing keys after the last member.
        const char* const insert = empty ? close : lastValue;
        out.append(copied, insert);
        for (int i = 0; i < kKeyCount; ++i)
        {
            if (written[i])
                continue;
            out += std::string(empty ? "\n  \"" : ",\n  \"") + keys[i].name + "\": " + ValueText(keys[i]);
            empty = false;
        }
        if (insert == close)
            out += '\n';
        out.append(insert, text + length);
        return out;
    }

    std::uint32_t EditableMask(LONG reasons)
    {
        std::uint32_t mask = 0;
        for (int r = 0; r < kRows; ++r)
        {
            const Reason reason = RowReason(reasons, r);
            if (reason != kReasonSiteFailed && reason != kReasonConflict && reason != kReasonUnsafe)
                mask |= 1u << r;
        }
        return mask;
    }

    ToggleOutcome ApplyToggleRequests(std::uint32_t enabled, std::uint32_t editable, const LONG* requests, LONG* acked)
    {
        ToggleOutcome outcome;
        outcome.enabled = enabled & ((1u << kRows) - 1u);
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
            Reason reason = kReasonOk;
            if (in.conflict)
                reason = kReasonConflict;
            else if (in.dedicatedServer)
                reason = kReasonUnsafe;
            else if (in.inactive)
                reason = kReasonStarting;
            else if (in.armFailed)
                reason = kReasonSiteFailed;
            else if (!in.armed)
                reason = in.needsRestart ? kReasonRestart : kReasonStarting;
            else
            {
                switch (r)
                {
                case 0:
                    // Without the key, the list does not hold for the game's own pickup. This row is the
                    // place to say so, so its plants go off as well.
                    if (!in.inputOk)
                        reason = kReasonSiteFailed;
                    else if (!in.looseOk && !(in.passOk && in.plantsAllowed))
                        reason = (!in.looseOk && in.passOk && !in.plantsAllowed) ? kReasonUnsafe : kReasonSiteFailed;
                    break;
                case 1:
                    if (!in.looseOk)
                        reason = kReasonSiteFailed;
                    break;
                case 2:
                    if (!in.passOk || !in.bodyOk)
                        reason = kReasonSiteFailed;
                    break;
                case 3:
                    if (!in.chestsAllowed)
                        reason = kReasonUnsafe;
                    else if (!in.passOk || !in.lockOk || !in.rollOk)
                        reason = kReasonSiteFailed;
                    break;
                default:
                    break;
                }
                if (reason == kReasonOk && in.client)
                    reason = kReasonClient;
                else if (reason == kReasonOk && in.localUnidentified)
                    reason = kReasonNoLocalPlayer;
                else if (reason == kReasonOk && in.listPaused)
                    reason = kReasonListPaused;
            }
            if (reason == kReasonOk)
            {
                state.available |= 1u << r;
                if (in.waiting)
                    reason = kReasonWaiting;
            }
            state.reasons |= static_cast<LONG>(reason) << (4 * r);
        }
        return state;
    }

    ArmGate ArmGateFor(bool identityQuiet, bool worldSeen, std::uint32_t processAgeMs)
    {
        if (worldSeen)
            return kArmWaitWorld;
        if (identityQuiet)
            return kArmNow;
        return processAgeMs < kBlindArmWindowMs ? kArmNow : kArmWaitNoSource;
    }

    // ---- SettingsFile ----

    namespace
    {
        constexpr LONGLONG kMaxFileSize = 64 * 1024;
    }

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

    bool SettingsFile::ReadText(std::string& text, FILETIME* mtime) const
    {
        text.clear();
        HANDLE file = CreateFileW(m_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        LARGE_INTEGER size{};
        DWORD read = 0;
        bool ok = GetFileSizeEx(file, &size) && size.QuadPart <= kMaxFileSize;
        if (ok)
        {
            text.resize(static_cast<std::size_t>(size.QuadPart));
            ok = text.empty() || (ReadFile(file, &text[0], static_cast<DWORD>(text.size()), &read, nullptr) && read == text.size());
        }
        if (mtime != nullptr)
            ok = GetFileTime(file, nullptr, nullptr, mtime) && ok;
        CloseHandle(file);
        return ok;
    }

    bool SettingsFile::Load(Values& values, ParseResult& result)
    {
        result = ParseResult{};
        std::string text;
        FILETIME mtime{};
        if (!ReadText(text, &mtime))
            return false;
        m_lastMtime = mtime;
        m_haveMtime = true;
        result = Parse(text.data(), text.size(), values);
        return true;
    }

    bool SettingsFile::Save(const Values& values)
    {
        if (m_path[0] == 0)
            return false;
        wchar_t temp[MAX_PATH + 8], bad[MAX_PATH + 8];
        if (swprintf_s(temp, L"%s.tmp", m_path) < 0 || swprintf_s(bad, L"%s.bad", m_path) < 0)
            return false;
        std::string text, old;
        if (Exists())
        {
            // Also when it can't be read: it may hold something of the user.
            text = ReadText(old, nullptr) ? Merge(old.data(), old.size(), values) : std::string();
            if (text.empty() && !CopyFileW(m_path, bad, TRUE) && GetLastError() != ERROR_FILE_EXISTS)
                return false;
        }
        if (text.empty())
        {
            char canonical[1024];
            text.assign(canonical, Serialize(values, canonical, sizeof(canonical)));
            if (text.empty())
                return false;
        }
        HANDLE file = CreateFileW(temp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        DWORD written = 0;
        const BOOL ok = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size() &&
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
