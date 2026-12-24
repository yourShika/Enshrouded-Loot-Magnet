#include "config/file_io.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace LootConfig
{
    namespace
    {
        constexpr std::uint32_t kReplaceWaitMs = 500;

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

    ReadResult ReadFileBytes(const std::wstring& path, std::string& bytes, std::size_t maxBytes)
    {
        const Handle file{ CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr) };
        if (file.value == INVALID_HANDLE_VALUE)
        {
            const DWORD error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ReadResult::Missing : ReadResult::Failed;
        }
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file.value, &size))
            return ReadResult::Failed;
        if (static_cast<std::uint64_t>(size.QuadPart) > maxBytes)
            return ReadResult::TooLarge;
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
        if (WriteAndFlush(temporary, bytes))
            for (const std::uint32_t start = GetTickCount();; Sleep(10))
            {
                if (MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                    return true;
                const DWORD error = GetLastError();
                if ((error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION) || GetTickCount() - start >= kReplaceWaitMs)
                    break;
            }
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

    FileLock::FileLock(const std::wstring& path, std::uint32_t waitMs)
    {
        const std::wstring name = path + L".lock";
        const std::uint32_t start = GetTickCount();
        for (;;)
        {
            const HANDLE handle = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
            if (handle != INVALID_HANDLE_VALUE)
            {
                m_handle = handle;
                return;
            }
            if (GetTickCount() - start >= waitMs)
                return;
            Sleep(1);
        }
    }

    FileLock::~FileLock()
    {
        if (m_handle != nullptr)
            CloseHandle(m_handle);
    }
}
