#pragma once

// Whole small files. Worker thread only, never the present thread.

#include <cstdint>
#include <string>

namespace LootConfig
{
    enum class ReadResult : std::uint8_t { Ok, Missing, Failed };

    // At most 1 MB; a larger file is Failed.
    ReadResult ReadFileBytes(const std::wstring& path, std::string& bytes);
    // <path>.tmp, flush, replace. On failure the old file stays as it was and the .tmp is removed.
    bool WriteFileAtomic(const std::wstring& path, const std::string& bytes);
    // Changes whenever the file is written, replaced or removed. 0 = no such file.
    std::uint64_t FileStamp(const std::wstring& path);
}
