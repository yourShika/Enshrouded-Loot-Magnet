#pragma once
// File access of the server part (CONTRACTS.md 5.1). Worker thread only.

#include <cstdint>
#include <string>

namespace LootServer
{
    struct FileStamp
    {
        std::uint64_t size = 0, time = 0;
        bool operator==(const FileStamp& other) const { return size == other.size && time == other.time; }
    };

    enum class ReadResult { kOk, kMissing, kUnreadable };

    // Size and time as ReadText finds them: of the file itself, also when path is a link to it. Works
    // while another program holds the file.
    ReadResult StampOf(const std::wstring& path, FileStamp& stamp);
    // stamp: as it was before the first byte was read. A file above 4 MB is unreadable.
    ReadResult ReadText(const std::wstring& path, std::string& text, FileStamp& stamp);
    // <path>.tmp, flushed, then moved to path. False: what was there is still there, and so it is always
    // if replace is false and there is a file.
    bool WriteText(const std::wstring& path, const std::string& text, bool replace = true);
    void KeepDamaged(const std::wstring& path); // a copy as <path>.bad

    std::string UtcNow(); // 2026-12-24T12:00:00Z
}
