// A vulkan-1.dll for the tests: it only forwards vkGetDeviceProcAddr to the test program. The overlay
// asks the loader DLL that is already in the process, so the real loader and the GPU stay untouched.

using Resolver = void* (*)(void* device, const char* name);
static Resolver g_resolver = nullptr;

extern "C" __declspec(dllexport) void TestSetResolver(Resolver resolver) { g_resolver = resolver; }
extern "C" __declspec(dllexport) void* vkGetDeviceProcAddr(void* device, const char* name)
{
    return g_resolver != nullptr ? g_resolver(device, name) : nullptr;
}
