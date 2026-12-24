#include "config/json.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <map>

namespace LootConfig
{
    namespace
    {
        constexpr int kMaxDepth = 64;

        bool IsDigit(char c) { return c >= '0' && c <= '9'; }

        void AppendUtf8(std::string& out, std::uint32_t code)
        {
            if (code < 0x80)
                out.push_back(static_cast<char>(code));
            else if (code < 0x800)
            {
                out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            }
            else if (code < 0x10000)
            {
                out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            }
            else
            {
                out.push_back(static_cast<char>(0xF0 | (code >> 18)));
                out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            }
        }

        class Parser
        {
        public:
            Parser(const char* begin, const char* end) : m_p(begin), m_end(end) {}

            bool Document(Json& out)
            {
                SkipSpace();
                if (!Value(out, 0))
                    return false;
                SkipSpace();
                return m_p == m_end;
            }

        private:
            void SkipSpace()
            {
                while (m_p != m_end && (*m_p == ' ' || *m_p == '\t' || *m_p == '\n' || *m_p == '\r'))
                    ++m_p;
            }

            bool Take(char c)
            {
                if (m_p == m_end || *m_p != c)
                    return false;
                ++m_p;
                return true;
            }

            bool Word(const char* word)
            {
                const std::size_t length = std::strlen(word);
                if (static_cast<std::size_t>(m_end - m_p) < length || std::memcmp(m_p, word, length) != 0)
                    return false;
                m_p += length;
                return true;
            }

            bool Value(Json& out, int depth)
            {
                if (m_p == m_end || depth > kMaxDepth)
                    return false;
                switch (*m_p)
                {
                case '{': return Object(out, depth);
                case '[': return Array(out, depth);
                case '"': out.type = Json::Type::String; return String(out.text);
                case 't': out.type = Json::Type::Bool; out.boolean = true; return Word("true");
                case 'f': out.type = Json::Type::Bool; return Word("false");
                case 'n': return Word("null");
                default: out.type = Json::Type::Number; return Number(out.text);
                }
            }

            bool Object(Json& out, int depth)
            {
                out.type = Json::Type::Object;
                ++m_p;
                SkipSpace();
                if (Take('}'))
                    return true;
                std::map<std::string, std::size_t> places;  // Json::Set would compare every key with all before it
                for (;;)
                {
                    std::string key;
                    Json value;
                    SkipSpace();
                    if (m_p == m_end || *m_p != '"' || !String(key))
                        return false;
                    SkipSpace();
                    if (!Take(':'))
                        return false;
                    SkipSpace();
                    if (!Value(value, depth + 1))
                        return false;
                    const auto [place, isNew] = places.emplace(key, out.members.size());
                    if (isNew)
                        out.members.emplace_back(std::move(key), std::move(value));
                    else
                        out.members[place->second].second = std::move(value);
                    SkipSpace();
                    if (Take('}'))
                        return true;
                    if (!Take(','))
                        return false;
                }
            }

            bool Array(Json& out, int depth)
            {
                out.type = Json::Type::Array;
                ++m_p;
                SkipSpace();
                if (Take(']'))
                    return true;
                for (;;)
                {
                    SkipSpace();
                    out.items.emplace_back();
                    if (!Value(out.items.back(), depth + 1))
                        return false;
                    SkipSpace();
                    if (Take(']'))
                        return true;
                    if (!Take(','))
                        return false;
                }
            }

            bool Digits()
            {
                if (m_p == m_end || !IsDigit(*m_p))
                    return false;
                while (m_p != m_end && IsDigit(*m_p))
                    ++m_p;
                return true;
            }

            bool Number(std::string& out)
            {
                const char* const start = m_p;
                Take('-');
                if (!Take('0') && !Digits())
                    return false;
                if (Take('.') && !Digits())
                    return false;
                if (Take('e') || Take('E'))
                {
                    if (!Take('+'))
                        Take('-');
                    if (!Digits())
                        return false;
                }
                out.assign(start, m_p);
                return true;
            }

            bool Hex4(std::uint32_t& out)
            {
                if (m_end - m_p < 4)
                    return false;
                out = 0;
                for (int i = 0; i < 4; ++i, ++m_p)
                {
                    const char c = *m_p;
                    const int digit = IsDigit(c) ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                    if (digit < 0)
                        return false;
                    out = out * 16 + static_cast<std::uint32_t>(digit);
                }
                return true;
            }

            bool Escape(std::string& out)
            {
                if (m_p == m_end)
                    return false;
                switch (*m_p++)
                {
                case '"': out.push_back('"'); return true;
                case '\\': out.push_back('\\'); return true;
                case '/': out.push_back('/'); return true;
                case 'b': out.push_back('\b'); return true;
                case 'f': out.push_back('\f'); return true;
                case 'n': out.push_back('\n'); return true;
                case 'r': out.push_back('\r'); return true;
                case 't': out.push_back('\t'); return true;
                case 'u':
                {
                    std::uint32_t code = 0, low = 0;
                    if (!Hex4(code) || (code >= 0xDC00 && code <= 0xDFFF))
                        return false;
                    if (code >= 0xD800 && code <= 0xDBFF)
                    {
                        if (!Take('\\') || !Take('u') || !Hex4(low) || low < 0xDC00 || low > 0xDFFF)
                            return false;
                        code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                    }
                    AppendUtf8(out, code);
                    return true;
                }
                default: return false;
                }
            }

            bool String(std::string& out)
            {
                ++m_p;
                while (m_p != m_end)
                {
                    const char c = *m_p++;
                    if (c == '"')
                        return true;
                    if (static_cast<unsigned char>(c) < 0x20)
                        return false;
                    if (c != '\\')
                        out.push_back(c);
                    else if (!Escape(out))
                        return false;
                }
                return false;
            }

            const char* m_p;
            const char* m_end;
        };

        void WriteString(std::string& out, const std::string& text)
        {
            static const char kHex[] = "0123456789abcdef";
            out.push_back('"');
            for (const char c : text)
            {
                const unsigned char u = static_cast<unsigned char>(c);
                if (c == '"' || c == '\\')
                {
                    out.push_back('\\');
                    out.push_back(c);
                }
                else if (c == '\n')
                    out += "\\n";
                else if (c == '\t')
                    out += "\\t";
                else if (u < 0x20)
                {
                    out += "\\u00";
                    out.push_back(kHex[u >> 4]);
                    out.push_back(kHex[u & 15]);
                }
                else
                    out.push_back(c);
            }
            out.push_back('"');
        }

        void WriteValue(std::string& out, const Json& value, int depth)
        {
            const std::string indent(static_cast<std::size_t>(depth + 1) * 2, ' ');
            const std::string closing(static_cast<std::size_t>(depth) * 2, ' ');
            switch (value.type)
            {
            case Json::Type::Null: out += "null"; return;
            case Json::Type::Bool: out += value.boolean ? "true" : "false"; return;
            case Json::Type::Number: out += value.text; return;
            case Json::Type::String: WriteString(out, value.text); return;
            case Json::Type::Array:
                out += "[";
                for (std::size_t i = 0; i < value.items.size(); ++i)
                {
                    out += i == 0 ? "\n" : ",\n";
                    out += indent;
                    WriteValue(out, value.items[i], depth + 1);
                }
                out += value.items.empty() ? "]" : "\n" + closing + "]";
                return;
            case Json::Type::Object:
                out += "{";
                for (std::size_t i = 0; i < value.members.size(); ++i)
                {
                    out += i == 0 ? "\n" : ",\n";
                    out += indent;
                    WriteString(out, value.members[i].first);
                    out += ": ";
                    WriteValue(out, value.members[i].second, depth + 1);
                }
                out += value.members.empty() ? "}" : "\n" + closing + "}";
                return;
            }
        }
    }

    Json Json::String(std::string value)
    {
        Json json;
        json.type = Type::String;
        json.text = std::move(value);
        return json;
    }

    Json Json::Number(std::int64_t value)
    {
        Json json;
        json.type = Type::Number;
        json.text = std::to_string(value);
        return json;
    }

    Json Json::Object()
    {
        Json json;
        json.type = Type::Object;
        return json;
    }

    const Json* Json::Find(const char* key) const
    {
        for (const auto& member : members)
            if (member.first == key)
                return &member.second;
        return nullptr;
    }

    void Json::Set(const char* key, Json value)
    {
        for (auto& member : members)
            if (member.first == key)
            {
                member.second = std::move(value);
                return;
            }
        members.emplace_back(key, std::move(value));
    }

    bool Json::ReadInteger(std::int64_t& value) const
    {
        if (type != Type::Number || text.find_first_of(".eE") != std::string::npos)
            return false;
        errno = 0;
        const std::int64_t parsed = std::strtoll(text.c_str(), nullptr, 10);
        if (errno != 0)
            return false;
        value = parsed;
        return true;
    }

    bool ParseJson(const std::string& bytes, Json& out, std::size_t maxBytes)
    {
        if (bytes.empty() || bytes.size() > maxBytes ||
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0) == 0)
            return false;
        const std::size_t bom = bytes.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
        Json parsed;
        if (!Parser(bytes.data() + bom, bytes.data() + bytes.size()).Document(parsed))
            return false;
        out = std::move(parsed);
        return true;
    }

    std::string WriteJson(const Json& value)
    {
        std::string out;
        WriteValue(out, value, 0);
        out.push_back('\n');
        return out;
    }
}
