#pragma once

// Whole small files. Worker thread only, never the present thread.

#include <cstddef>
#include <cstdint>
#include <string>

namespace LootConfig
{
    enum class ReadResult : std::uint8_t { Ok, Missing, TooLarge, Failed };

    constexpr std::size_t kMaxConfigBytes = 1u << 20;

    ReadResult ReadFileBytes(const std::wstring& path, std::string& bytes, std::size_t maxBytes = kMaxConfigBytes);
    // <path>.tmp, flush, replace. While somebody has the old file open, Windows refuses that, so it is
    // tried for half a second. On failure the old file stays as it was and the .tmp is removed.
    bool WriteFileAtomic(const std::wstring& path, const std::string& bytes);
    // Changes whenever the file is written, replaced or removed. 0 = no such file.
    std::uint64_t FileStamp(const std::wstring& path);

    // The lock between the mod and the launcher for a file that both write: <path>.lock, opened without
    // sharing and deleted on close. If it cannot be opened for whatever reason, it counts as busy.
    class FileLock
    {
    public:
        FileLock(const std::wstring& path, std::uint32_t waitMs);
        ~FileLock();
        FileLock(const FileLock&) = delete;
        FileLock& operator=(const FileLock&) = delete;
        bool Held() const { return m_handle != nullptr; }

    private:
        void* m_handle = nullptr;
    };
}
