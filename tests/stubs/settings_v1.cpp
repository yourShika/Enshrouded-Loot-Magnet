#include "settings_v1.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace LootSettingsV1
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
}
