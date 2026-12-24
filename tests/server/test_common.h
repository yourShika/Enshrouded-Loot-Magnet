#pragma once
// Shared by the tests of the server part: checks, files and the planted personal data.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

inline int g_checks = 0, g_failures = 0;

#define CHECK(condition, ...)                                        \
    do                                                               \
    {                                                                \
        ++g_checks;                                                  \
        if (!(condition))                                            \
        {                                                            \
            ++g_failures;                                            \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__);         \
            std::printf(__VA_ARGS__);                                \
            std::printf(" [%s]\n", #condition);                      \
        }                                                            \
    } while (false)

inline int Finish(const char* name)
{
    std::printf("%s: %d checks, %d failures\n", name, g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

// Made up. None of it may be in a log line.
constexpr std::uint64_t kAccountA = 0x0123456789abcdefull, kAccountB = 0x1122334455667788ull, kAccountC = 0xfedcba9876543210ull;
constexpr const char* kPlanted[] = { "0123456789abcdef", "0123456789ABCDEF", "1122334455667788", "fedcba9876543210", "FEDCBA9876543210",
    "81985529216486895", "1234605616436508552", "18364758544493064720", "Geheimname", "Zweitname", "192.0.2.", "\\Users\\" };

// Every log line of a run goes through this.
inline std::vector<std::string> g_log;
inline void CheckLogIsClean(const std::string& line)
{
    for (const char* planted : kPlanted)
        CHECK(line.find(planted) == std::string::npos, "personal data in the log: '%s' has %s", line.c_str(), planted);
}
inline void TakeLog(const std::string& line)
{
    CheckLogIsClean(line);
    g_log.push_back(line);
}
inline void TakeLog(std::vector<std::string>& lines)
{
    for (const std::string& line : lines)
        TakeLog(line);
    lines.clear();
}
inline int LogCount(const char* part)
{
    int count = 0;
    for (const std::string& line : g_log)
        count += line.find(part) != std::string::npos ? 1 : 0;
    return count;
}

inline std::string ReadAll(const std::wstring& path)
{
    std::ifstream file(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
}

inline void WriteAll(const std::wstring& path, const std::string& text)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    CHECK(file.good(), "test file written");
}

inline bool Exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }
