#include "server/server_files.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>

namespace LootServer
{
    namespace
    {
        constexpr std::uint64_t kMaxBytes = 4u << 20;

        std::uint64_t Join(DWORD high, DWORD low) { return static_cast<std::uint64_t>(high) << 32 | low; }

        ReadResult LastFailure()
        {
            const DWORD error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ReadResult::kMissing : ReadResult::kUnreadable;
        }

        struct File
        {
            HANDLE handle;
            explicit File(HANDLE opened) : handle(opened) {}
            ~File()
            {
                if (IsOpen())
                    CloseHandle(handle);
            }
            File(const File&) = delete;
            File& operator=(const File&) = delete;
            bool IsOpen() const { return handle != INVALID_HANDLE_VALUE; }
        };
    }

    ReadResult StampOf(const std::wstring& path, FileStamp& stamp)
    {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
            return LastFailure();
        stamp.size = Join(data.nFileSizeHigh, data.nFileSizeLow);
        stamp.time = Join(data.ftLastWriteTime.dwHighDateTime, data.ftLastWriteTime.dwLowDateTime);
        return ReadResult::kOk;
    }

    ReadResult ReadText(const std::wstring& path, std::string& text, FileStamp& stamp)
    {
        const File file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!file.IsOpen())
            return LastFailure();
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(file.handle, &info))
            return ReadResult::kUnreadable;
        stamp.size = Join(info.nFileSizeHigh, info.nFileSizeLow);
        stamp.time = Join(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime);
        if (stamp.size > kMaxBytes)
            return ReadResult::kUnreadable;
        text.resize(static_cast<std::size_t>(stamp.size));
        DWORD read = 0;
        if (!text.empty() && !ReadFile(file.handle, text.data(), static_cast<DWORD>(text.size()), &read, nullptr))
            return ReadResult::kUnreadable;
        text.resize(read);
        return ReadResult::kOk;
    }

    bool WriteText(const std::wstring& path, const std::string& text)
    {
        const std::wstring temporary = path + L".tmp";
        bool written = false;
        {
            const File file(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
            DWORD bytes = 0;
            written = file.IsOpen() && WriteFile(file.handle, text.data(), static_cast<DWORD>(text.size()), &bytes, nullptr) &&
                bytes == text.size() && FlushFileBuffers(file.handle);
        }
        if (written && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return true;
        DeleteFileW(temporary.c_str());
        return false;
    }

    void KeepDamaged(const std::wstring& path) { CopyFileW(path.c_str(), (path + L".bad").c_str(), FALSE); }

    std::string UtcNow()
    {
        SYSTEMTIME now{};
        GetSystemTime(&now);
        char text[32];
        std::snprintf(text, sizeof(text), "%04u-%02u-%02uT%02u:%02u:%02uZ", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
        return text;
    }
}
