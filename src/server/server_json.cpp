#include "server/server_json.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace LootServer::Json
{
    const Value* Value::Find(std::string_view name) const
    {
        for (const Member& member : members)
            if (member.name == name)
                return &member.value;
        return nullptr;
    }

    Value& Value::Set(std::string_view name, Value value)
    {
        for (Member& member : members)
            if (member.name == name)
                return member.value = std::move(value);
        members.push_back(Member{ std::string(name), std::move(value) });
        return members.back().value;
    }

    double Value::Number() const { return std::strtod(text.c_str(), nullptr); }

    Value Text(std::string_view text)
    {
        Value value;
        value.type = kString;
        value.text = text;
        return value;
    }

    Value Number(long long number)
    {
        Value value;
        value.type = kNumber;
        value.text = std::to_string(number);
        return value;
    }

    Value Bool(bool flag)
    {
        Value value;
        value.type = kBool;
        value.flag = flag;
        return value;
    }

    namespace
    {
        constexpr int kMaxDepth = 32;

        bool IsDigit(char c) { return c >= '0' && c <= '9'; }

        class Parser
        {
        public:
            explicit Parser(std::string_view text) : m_text(text) {}

            bool Run(Value& out, std::string& error)
            {
                const bool ok = ReadValue(out, 0) && AtEnd();
                if (!ok)
                {
                    const auto line = 1 + std::count(m_text.begin(), m_text.begin() + (std::min)(m_pos, m_text.size()), '\n');
                    error = "line " + std::to_string(line) + ": " + m_error;
                }
                return ok;
            }

        private:
            bool Fail(const char* what)
            {
                m_error = what;
                return false;
            }

            char Peek() const { return m_pos < m_text.size() ? m_text[m_pos] : '\0'; }

            char Next() // the next character that is no white space
            {
                while (Peek() == ' ' || Peek() == '\t' || Peek() == '\r' || Peek() == '\n')
                    ++m_pos;
                return Peek();
            }

            bool AtEnd()
            {
                Next();
                return m_pos == m_text.size() || Fail("text after the end");
            }

            bool Word(std::string_view word)
            {
                if (m_text.substr(m_pos, word.size()) != word)
                    return Fail("not a value");
                m_pos += word.size();
                return true;
            }

            bool ReadValue(Value& out, int depth)
            {
                if (depth > kMaxDepth)
                    return Fail("too many levels");
                switch (Next())
                {
                case '{': out.type = kObject; return ReadObject(out, depth);
                case '[': out.type = kArray; return ReadArray(out, depth);
                case '"': out.type = kString; return ReadString(out.text);
                case 't': out.type = kBool; out.flag = true; return Word("true");
                case 'f': out.type = kBool; return Word("false");
                case 'n': return Word("null");
                default: out.type = kNumber; return ReadNumber(out.text);
                }
            }

            bool ReadObject(Value& out, int depth)
            {
                ++m_pos;
                if (Next() == '}')
                    return ++m_pos, true;
                for (;;)
                {
                    Member member;
                    if (Next() != '"')
                        return Fail("expected a name in quotes");
                    if (!ReadString(member.name))
                        return false;
                    if (out.Find(member.name) != nullptr)
                        return Fail("a name is there twice");
                    if (Next() != ':')
                        return Fail("expected ':'");
                    ++m_pos;
                    if (!ReadValue(member.value, depth + 1))
                        return false;
                    out.members.push_back(std::move(member));
                    const char c = Next();
                    if (c != ',' && c != '}')
                        return Fail("expected ',' or '}'");
                    ++m_pos;
                    if (c == '}')
                        return true;
                }
            }

            bool ReadArray(Value& out, int depth)
            {
                ++m_pos;
                if (Next() == ']')
                    return ++m_pos, true;
                for (;;)
                {
                    out.items.emplace_back();
                    if (!ReadValue(out.items.back(), depth + 1))
                        return false;
                    const char c = Next();
                    if (c != ',' && c != ']')
                        return Fail("expected ',' or ']'");
                    ++m_pos;
                    if (c == ']')
                        return true;
                }
            }

            bool ReadHex(unsigned& unit)
            {
                unit = 0;
                for (int i = 0; i < 4; ++i, ++m_pos)
                {
                    const char c = Peek();
                    const int digit = IsDigit(c) ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                    if (digit < 0)
                        return Fail("a wrong \\u sequence");
                    unit = unit * 16 + static_cast<unsigned>(digit);
                }
                return true;
            }

            static void AppendUtf8(std::string& out, unsigned code)
            {
                if (code < 0x80)
                    out += static_cast<char>(code);
                else if (code < 0x800)
                    out += static_cast<char>(0xC0 | code >> 6);
                else if (code < 0x10000)
                {
                    out += static_cast<char>(0xE0 | code >> 12);
                    out += static_cast<char>(0x80 | (code >> 6 & 0x3F));
                }
                else
                {
                    out += static_cast<char>(0xF0 | code >> 18);
                    out += static_cast<char>(0x80 | (code >> 12 & 0x3F));
                    out += static_cast<char>(0x80 | (code >> 6 & 0x3F));
                }
                if (code >= 0x80)
                    out += static_cast<char>(0x80 | (code & 0x3F));
            }

            bool ReadString(std::string& out)
            {
                ++m_pos;
                for (;;)
                {
                    if (m_pos >= m_text.size() || static_cast<unsigned char>(m_text[m_pos]) < 0x20)
                        return Fail("a text without its closing quote");
                    const char c = m_text[m_pos++];
                    if (c == '"')
                        return true;
                    if (c != '\\')
                    {
                        out += c;
                        continue;
                    }
                    const char escape = Peek();
                    ++m_pos;
                    static constexpr std::string_view from = "\"\\/bfnrt", to = "\"\\/\b\f\n\r\t";
                    const std::size_t known = from.find(escape);
                    if (known != std::string_view::npos)
                    {
                        out += to[known];
                        continue;
                    }
                    unsigned code = 0, low = 0;
                    if (escape != 'u')
                        return Fail("an unknown \\ sequence");
                    if (!ReadHex(code))
                        return false;
                    if (code >= 0xD800 && code < 0xDC00)
                    {
                        if (m_text.substr(m_pos, 2) != "\\u")
                            return Fail("half a character");
                        m_pos += 2;
                        if (!ReadHex(low))
                            return false;
                        if (low < 0xDC00 || low > 0xDFFF)
                            return Fail("half a character");
                        code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                    }
                    else if (code >= 0xDC00 && code < 0xE000)
                        return Fail("half a character");
                    AppendUtf8(out, code);
                }
            }

            bool Digits()
            {
                const std::size_t start = m_pos;
                while (IsDigit(Peek()))
                    ++m_pos;
                return m_pos != start || Fail("not a value");
            }

            bool ReadNumber(std::string& out)
            {
                const std::size_t start = m_pos;
                if (Peek() == '-')
                    ++m_pos;
                if (Peek() == '0')
                    ++m_pos;
                else if (!Digits())
                    return false;
                if (Peek() == '.' && (++m_pos, !Digits()))
                    return false;
                if (Peek() == 'e' || Peek() == 'E')
                {
                    ++m_pos;
                    if (Peek() == '+' || Peek() == '-')
                        ++m_pos;
                    if (!Digits())
                        return false;
                }
                out = m_text.substr(start, m_pos - start);
                return true;
            }

            std::string_view m_text;
            std::size_t m_pos = 0;
            const char* m_error = "";
        };

        void WriteText(std::string& out, const std::string& text)
        {
            out += '"';
            for (const char c : text)
            {
                if (c == '"' || c == '\\')
                    (out += '\\') += c;
                else if (static_cast<unsigned char>(c) < 0x20)
                {
                    char escape[8];
                    std::snprintf(escape, sizeof(escape), "\\u%04x", c);
                    out += escape;
                }
                else
                    out += c;
            }
            out += '"';
        }

        void WriteValue(std::string& out, const Value& value, std::size_t indent)
        {
            const bool object = value.type == kObject;
            const std::size_t count = object ? value.members.size() : value.items.size();
            switch (value.type)
            {
            case kNull: out += "null"; return;
            case kBool: out += value.flag ? "true" : "false"; return;
            case kNumber: out += value.text; return;
            case kString: WriteText(out, value.text); return;
            default: break;
            }
            out += object ? '{' : '[';
            for (std::size_t i = 0; i < count; ++i)
            {
                (out += i == 0 ? "\n" : ",\n").append(indent + 2, ' ');
                if (object)
                {
                    WriteText(out, value.members[i].name);
                    out += ": ";
                }
                WriteValue(out, object ? value.members[i].value : value.items[i], indent + 2);
            }
            if (count != 0)
                (out += '\n').append(indent, ' ');
            out += object ? '}' : ']';
        }
    }

    bool Parse(std::string_view text, Value& out, std::string& error)
    {
        if (text.substr(0, 3) == "\xEF\xBB\xBF")
            text.remove_prefix(3);
        if (text.empty())
        {
            error = "the file is empty";
            return false;
        }
        if (text.size() > 0x7FFFFFFF ||
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0) == 0)
        {
            error = "the text is not UTF-8";
            return false;
        }
        out = Value{};
        return Parser(text).Run(out, error);
    }

    std::string Write(const Value& value)
    {
        std::string out;
        WriteValue(out, value, 0);
        return out += '\n';
    }
}
