// The built loot_layer.dll and its manifest: exports, loader negotiation, version resource, no build
// path in the file, and the names of contract 7.1. The DLL is only loaded and asked, no Vulkan runs.
//
//   layer_dll_test.exe <folder with loot_layer.dll and loot_layer.json>

#include <algorithm>
#include <cstring>

#include "test_common.h"

namespace
{
    using Test::Check;

    std::string ReadFile(const std::wstring& path)
    {
        const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        std::string bytes(file != INVALID_HANDLE_VALUE ? GetFileSize(file, nullptr) : 0, 0);
        DWORD read = 0;
        if (file != INVALID_HANDLE_VALUE)
        {
            ::ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr);
            CloseHandle(file);
        }
        return bytes;
    }

    bool Contains(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

    // "X:\", as ASCII and as UTF-16.
    bool HasDrivePath(const std::string& bytes)
    {
        for (std::size_t i = 0; i + 6 < bytes.size(); ++i)
            if (isalpha(static_cast<unsigned char>(bytes[i])) != 0 && ((bytes[i + 1] == ':' && bytes[i + 2] == '\\' && isalnum(static_cast<unsigned char>(bytes[i + 3])) != 0) ||
                (bytes[i + 1] == 0 && bytes[i + 2] == ':' && bytes[i + 3] == 0 && bytes[i + 4] == '\\' && bytes[i + 5] == 0)))
                return true;
        return false;
    }

    struct Negotiate
    {
        std::int32_t sType;
        void* pNext;
        std::uint32_t version;
        void* (*getInstanceProcAddr)(void*, const char*);
        void* (*getDeviceProcAddr)(void*, const char*);
        void* getPhysicalDeviceProcAddr;
    };
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2)
        return 2;
    const std::wstring dll = std::wstring(argv[1]) + L"\\loot_layer.dll";
    const std::string manifest = ReadFile(std::wstring(argv[1]) + L"\\loot_layer.json"), bytes = ReadFile(dll);
    Check(Contains(manifest, "\"name\": \"VK_LAYER_YOURSHIKA_loot_overlay\"") && Contains(manifest, "\"DISABLE_YOURSHIKA_LOOT_OVERLAY_LAYER\": \"1\"") &&
        Contains(manifest, "\"library_path\": \".\\\\loot_layer.dll\""), "manifest: layer name, disable variable, DLL next to it");
    Check(!bytes.empty() && !HasDrivePath(bytes), "no drive path in the DLL");
    Check(Contains(bytes, "loot_layer.pdb"), "only the name of the PDB");
    std::vector<char> version(GetFileVersionInfoSizeW(dll.c_str(), nullptr));
    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT size = 0;
    Check(!version.empty() && GetFileVersionInfoW(dll.c_str(), 0, static_cast<DWORD>(version.size()), version.data()) &&
        VerQueryValueW(version.data(), L"\\", reinterpret_cast<void**>(&fixed), &size) && fixed->dwFileVersionMS == 0x00020000, "version resource 2.0");

    const HMODULE module = LoadLibraryW(dll.c_str());
    const auto negotiate = module != nullptr ? reinterpret_cast<std::int32_t (*)(Negotiate*)>(GetProcAddress(module, "vkNegotiateLoaderLayerInterfaceVersion")) : nullptr;
    if (Check(negotiate != nullptr && GetProcAddress(module, "vkGetInstanceProcAddr") != nullptr && GetProcAddress(module, "vkGetDeviceProcAddr") != nullptr, "loads, all exports"))
    {
        Negotiate info{ 1, nullptr, 2, nullptr, nullptr, nullptr };
        Check(negotiate(&info) == 0 && info.version == 2 && info.getInstanceProcAddr != nullptr && info.getDeviceProcAddr != nullptr && info.getPhysicalDeviceProcAddr == nullptr,
            "negotiates interface version 2");
        Check(info.getInstanceProcAddr(nullptr, "vkCreateInstance") != nullptr && info.getInstanceProcAddr(nullptr, "vkCreateDevice") != nullptr &&
            info.getInstanceProcAddr(nullptr, "vkUnknown") == nullptr && info.getDeviceProcAddr(nullptr, "vkQueuePresentKHR") != nullptr &&
            info.getDeviceProcAddr(nullptr, "vkDestroyDevice") != nullptr && info.getDeviceProcAddr(nullptr, "vkDestroySwapchainKHR") != nullptr, "hooks what it needs, nothing else");
        info.version = 1;
        Check(negotiate(&info) != 0, "an older loader interface is refused");
    }
    return Test::Finish("layer_dll_test");
}
