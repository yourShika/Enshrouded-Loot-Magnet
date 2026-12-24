#include "config/file_io.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace LootConfig
{
    namespace
    {
        constexpr DWORD kMaxFileBytes = 1u << 20;

        struct Handle
        {
            HANDLE value;
            ~Handle()
            {
                if (value != INVALID_HANDLE_VALUE)
                    CloseHandle(value);
            }
        };

        bool WriteAndFlush(const std::wstring& path, const std::string& bytes)
        {
            const Handle file{ CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr) };
            DWORD written = 0;
            return file.value != INVALID_HANDLE_VALUE &&
                WriteFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) && written == bytes.size() &&
                FlushFileBuffers(file.value);
        }
    }

    ReadResult ReadFileBytes(const std::wstring& path, std::string& bytes)
    {
        const Handle file{ CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr) };
        if (file.value == INVALID_HANDLE_VALUE)
        {
            const DWORD error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ReadResult::Missing : ReadResult::Failed;
        }
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file.value, &size) || size.QuadPart > kMaxFileBytes)
            return ReadResult::Failed;
        bytes.resize(static_cast<std::size_t>(size.QuadPart));
        DWORD read = 0;
        if (!bytes.empty() && !ReadFile(file.value, &bytes[0], static_cast<DWORD>(bytes.size()), &read, nullptr))
            return ReadResult::Failed;
        bytes.resize(read);
        return ReadResult::Ok;
    }

    bool WriteFileAtomic(const std::wstring& path, const std::string& bytes)
    {
        const std::wstring temporary = path + L".tmp";
        if (WriteAndFlush(temporary, bytes) &&
            MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return true;
        DeleteFileW(temporary.c_str());
        return false;
    }

    std::uint64_t FileStamp(const std::wstring& path)
    {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
            return 0;
        const std::uint64_t time = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
        return time * 31 + data.nFileSizeLow + 1;
    }
}
