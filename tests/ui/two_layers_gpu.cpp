// Two real overlay layers in one process on a real GPU, in both orders, with the validation layer
// below them (gate G1 of the analysis). It draws into the swapchain of a window that is never shown
// and reads the images back. It is not part of the automatic tests; start it by hand while no game runs:
//
//   1. ui-tests.ps1 -Only chain,layer,gpu   (builds the test loot_mod.dll, loot_layer.dll and this)
//   2. copy two_layers_gpu.exe to an own folder as enshrouded.exe: the layers act only in a process
//      of that name
//   3. enshrouded.exe <folder of loot_layer.json> <full path of the test loot_mod.dll>
//          <folder of the other layer's json> <name of the other layer> [<full path of its mod DLL>]
//
// The validation layer comes from %VULKAN_SDK%\Bin. Exit code 0 = everything passed.

#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>

#include <algorithm>

#include "test_common.h"

namespace
{
    using Test::Check;

    constexpr std::uint32_t kWidth = 1280, kHeight = 720;
    constexpr const char* kLootLayer = "VK_LAYER_YOURSHIKA_loot_overlay";

#define VK_FUNCTIONS(X) \
    X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties) X(GetPhysicalDeviceMemoryProperties) \
    X(GetPhysicalDeviceQueueFamilyProperties) X(GetPhysicalDeviceSurfaceSupportKHR) X(CreateWin32SurfaceKHR) X(DestroySurfaceKHR) \
    X(GetPhysicalDeviceSurfaceCapabilitiesKHR) X(CreateDebugUtilsMessengerEXT) X(CreateDevice) \
    X(GetDeviceQueue) X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) X(QueuePresentKHR) \
    X(CreateSemaphore) X(DestroySemaphore) X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) X(CreateCommandPool) \
    X(DestroyCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(QueueSubmit) X(DeviceWaitIdle) \
    X(CmdPipelineBarrier) X(CmdClearColorImage) X(CmdCopyImageToBuffer) X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) \
    X(AllocateMemory) X(FreeMemory) X(BindBufferMemory) X(MapMemory)
#define X(name) PFN_vk##name name = nullptr;
    struct Functions { VK_FUNCTIONS(X) } vk;
#undef X
    PFN_vkGetInstanceProcAddr g_getInstanceProcAddr = nullptr;

    void Need(VkResult result, const char* what)
    {
        if (result != VK_SUCCESS)
        {
            std::printf("  [FAIL] %s returned %d\n", what, result);
            std::exit(3);
        }
    }

    int g_validationErrors = 0;
    VkBool32 VKAPI_CALL OnMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void*)
    {
        if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0)
        {
            ++g_validationErrors;
            std::printf("  validation: %s\n", data->pMessage);
        }
        return VK_FALSE;
    }

    // The game: one device, one queue, one swapchain, one frame in flight.
    struct Game
    {
        VkInstance instance = VK_NULL_HANDLE;
        VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        VkQueue queue = VK_NULL_HANDLE;
        std::uint32_t family = 0;
        VkSwapchainKHR swapchain = VK_NULL_HANDLE;
        std::vector<VkImage> images;
        std::vector<VkSemaphore> rendered;           // per image
        VkSemaphore acquired[2] = {};
        VkFence fences[2] = {};
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer commands[2] = {};
        std::uint32_t frame = 0;
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        const std::uint32_t* pixels = nullptr;
    };

    void CreateSwapchain(Game& g)
    {
        VkSurfaceCapabilitiesKHR capabilities{};
        Need(vk.GetPhysicalDeviceSurfaceCapabilitiesKHR(g.physicalDevice, g.surface, &capabilities), "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
        VkSwapchainCreateInfoKHR info{ VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
        info.surface = g.surface;
        info.minImageCount = (std::max)(3u, capabilities.minImageCount);
        info.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
        info.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        info.imageExtent = capabilities.currentExtent;
        info.imageArrayLayers = 1;
        info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        info.preTransform = capabilities.currentTransform;
        info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        info.clipped = VK_FALSE;                     // a hidden window must still be rendered
        info.oldSwapchain = g.swapchain;
        if (info.imageExtent.width != kWidth || info.imageExtent.height != kHeight)
            Need(VK_ERROR_INITIALIZATION_FAILED, "window size");
        VkSwapchainKHR created = VK_NULL_HANDLE;
        Need(vk.CreateSwapchainKHR(g.device, &info, nullptr, &created), "vkCreateSwapchainKHR");
        if (g.swapchain != VK_NULL_HANDLE)
        {
            Need(vk.DeviceWaitIdle(g.device), "vkDeviceWaitIdle");
            vk.DestroySwapchainKHR(g.device, g.swapchain, nullptr);
        }
        g.swapchain = created;
        std::uint32_t count = 0;
        Need(vk.GetSwapchainImagesKHR(g.device, g.swapchain, &count, nullptr), "vkGetSwapchainImagesKHR");
        g.images.resize(count);
        Need(vk.GetSwapchainImagesKHR(g.device, g.swapchain, &count, g.images.data()), "vkGetSwapchainImagesKHR");
        const VkSemaphoreCreateInfo semaphore{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        while (g.rendered.size() < count)
        {
            g.rendered.push_back(VK_NULL_HANDLE);
            Need(vk.CreateSemaphore(g.device, &semaphore, nullptr, &g.rendered.back()), "vkCreateSemaphore");
        }
    }

    void Create(Game& g, HWND window, const std::vector<const char*>& layers)
    {
        VkDebugUtilsMessengerCreateInfoEXT messenger{ VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT };
        messenger.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        messenger.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        messenger.pfnUserCallback = &OnMessage;
        VkApplicationInfo application{ VK_STRUCTURE_TYPE_APPLICATION_INFO };
        application.apiVersion = VK_API_VERSION_1_3;
        const char* const instanceExtensions[] = { "VK_KHR_surface", "VK_KHR_win32_surface", "VK_EXT_debug_utils" };
        VkInstanceCreateInfo instance{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
        instance.pNext = &messenger;
        instance.pApplicationInfo = &application;
        instance.enabledLayerCount = static_cast<std::uint32_t>(layers.size());
        instance.ppEnabledLayerNames = layers.data();
        instance.enabledExtensionCount = 3;
        instance.ppEnabledExtensionNames = instanceExtensions;
        const auto createInstance = reinterpret_cast<PFN_vkCreateInstance>(g_getInstanceProcAddr(nullptr, "vkCreateInstance"));
        Need(createInstance(&instance, nullptr, &g.instance), "vkCreateInstance (-6: a layer was not found)");
#define X(name) if ((vk.name = reinterpret_cast<PFN_vk##name>(g_getInstanceProcAddr(g.instance, "vk" #name))) == nullptr) Need(VK_ERROR_INCOMPATIBLE_DRIVER, "vk" #name);
        VK_FUNCTIONS(X)
#undef X
        Need(vk.CreateDebugUtilsMessengerEXT(g.instance, &messenger, nullptr, &g.messenger), "vkCreateDebugUtilsMessengerEXT");
        VkWin32SurfaceCreateInfoKHR surface{ VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
        surface.hinstance = GetModuleHandleW(nullptr);
        surface.hwnd = window;
        Need(vk.CreateWin32SurfaceKHR(g.instance, &surface, nullptr, &g.surface), "vkCreateWin32SurfaceKHR");

        std::uint32_t count = 0;
        vk.EnumeratePhysicalDevices(g.instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        vk.EnumeratePhysicalDevices(g.instance, &count, devices.data());
        for (VkPhysicalDevice candidate : devices)
        {
            std::uint32_t families = 0;
            vk.GetPhysicalDeviceQueueFamilyProperties(candidate, &families, nullptr);
            std::vector<VkQueueFamilyProperties> properties(families);
            vk.GetPhysicalDeviceQueueFamilyProperties(candidate, &families, properties.data());
            for (std::uint32_t i = 0; i < families && g.physicalDevice == VK_NULL_HANDLE; ++i)
            {
                VkBool32 presents = VK_FALSE;
                vk.GetPhysicalDeviceSurfaceSupportKHR(candidate, i, g.surface, &presents);
                if (presents == VK_TRUE && (properties[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0)
                {
                    g.physicalDevice = candidate;
                    g.family = i;
                }
            }
        }
        if (g.physicalDevice == VK_NULL_HANDLE)
            Need(VK_ERROR_INCOMPATIBLE_DRIVER, "a GPU that can present");
        VkPhysicalDeviceProperties properties{};
        vk.GetPhysicalDeviceProperties(g.physicalDevice, &properties);
        std::printf("  GPU: %s\n", properties.deviceName);

        const float priority = 1.0f;
        VkDeviceQueueCreateInfo queue{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
        queue.queueFamilyIndex = g.family;
        queue.queueCount = 1;
        queue.pQueuePriorities = &priority;
        const char* const deviceExtension = "VK_KHR_swapchain";
        VkDeviceCreateInfo device{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
        device.queueCreateInfoCount = device.enabledExtensionCount = 1;
        device.pQueueCreateInfos = &queue;
        device.ppEnabledExtensionNames = &deviceExtension;
        Need(vk.CreateDevice(g.physicalDevice, &device, nullptr, &g.device), "vkCreateDevice");
        vk.GetDeviceQueue(g.device, g.family, 0, &g.queue);
        CreateSwapchain(g);

        VkCommandPoolCreateInfo pool{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool.queueFamilyIndex = g.family;
        Need(vk.CreateCommandPool(g.device, &pool, nullptr, &g.pool), "vkCreateCommandPool");
        VkCommandBufferAllocateInfo commands{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        commands.commandPool = g.pool;
        commands.commandBufferCount = 2;
        Need(vk.AllocateCommandBuffers(g.device, &commands, g.commands), "vkAllocateCommandBuffers");
        const VkSemaphoreCreateInfo semaphore{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        VkFenceCreateInfo fence{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        for (int i = 0; i < 2; ++i)
        {
            Need(vk.CreateSemaphore(g.device, &semaphore, nullptr, &g.acquired[i]), "vkCreateSemaphore");
            Need(vk.CreateFence(g.device, &fence, nullptr, &g.fences[i]), "vkCreateFence");
        }

        VkBufferCreateInfo buffer{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        buffer.size = kWidth * kHeight * 4;
        buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        Need(vk.CreateBuffer(g.device, &buffer, nullptr, &g.buffer), "vkCreateBuffer");
        VkMemoryRequirements requirements{};
        vk.GetBufferMemoryRequirements(g.device, g.buffer, &requirements);
        VkPhysicalDeviceMemoryProperties memory{};
        vk.GetPhysicalDeviceMemoryProperties(g.physicalDevice, &memory);
        constexpr VkMemoryPropertyFlags kHost = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        VkMemoryAllocateInfo allocation{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        allocation.allocationSize = requirements.size;
        while (allocation.memoryTypeIndex < memory.memoryTypeCount && ((requirements.memoryTypeBits >> allocation.memoryTypeIndex & 1) == 0 ||
            (memory.memoryTypes[allocation.memoryTypeIndex].propertyFlags & kHost) != kHost))
            ++allocation.memoryTypeIndex;
        Need(vk.AllocateMemory(g.device, &allocation, nullptr, &g.memory), "vkAllocateMemory");
        Need(vk.BindBufferMemory(g.device, g.buffer, g.memory, 0), "vkBindBufferMemory");
        void* mapped = nullptr;
        Need(vk.MapMemory(g.device, g.memory, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
        g.pixels = static_cast<const std::uint32_t*>(mapped);
    }

    void Destroy(Game& g)
    {
        Need(vk.DeviceWaitIdle(g.device), "vkDeviceWaitIdle");
        vk.FreeMemory(g.device, g.memory, nullptr);
        vk.DestroyBuffer(g.device, g.buffer, nullptr);
        vk.DestroyCommandPool(g.device, g.pool, nullptr);
        for (int i = 0; i < 2; ++i)
        {
            vk.DestroyFence(g.device, g.fences[i], nullptr);
            vk.DestroySemaphore(g.device, g.acquired[i], nullptr);
        }
        vk.DestroySwapchainKHR(g.device, g.swapchain, nullptr);
        for (VkSemaphore semaphore : g.rendered)
            vk.DestroySemaphore(g.device, semaphore, nullptr);
        // The overlay keeps its objects until the next swapchain, so the device goes with the process.
        vk.DestroySurfaceKHR(g.instance, g.surface, nullptr);
    }

    // One frame: clears the image, or copies what is still in it from an earlier present.
    void Frame(Game& g, bool readBack)
    {
        const std::uint32_t slot = g.frame++ % 2;
        Need(vk.WaitForFences(g.device, 1, &g.fences[slot], VK_TRUE, 5'000'000'000ull), "vkWaitForFences");
        Need(vk.ResetFences(g.device, 1, &g.fences[slot]), "vkResetFences");
        std::uint32_t image = 0;
        Need(vk.AcquireNextImageKHR(g.device, g.swapchain, 5'000'000'000ull, g.acquired[slot], VK_NULL_HANDLE, &image), "vkAcquireNextImageKHR");
        const VkCommandBuffer commands = g.commands[slot];
        VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        Need(vk.BeginCommandBuffer(commands, &begin), "vkBeginCommandBuffer");
        VkImageMemoryBarrier barrier{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
        barrier.dstAccessMask = readBack ? VK_ACCESS_TRANSFER_READ_BIT : VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.oldLayout = readBack ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = readBack ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = g.images[image];
        barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vk.CmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        if (readBack)
        {
            VkBufferImageCopy copy{};
            copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            copy.imageExtent = { kWidth, kHeight, 1 };
            vk.CmdCopyImageToBuffer(commands, g.images[image], barrier.newLayout, g.buffer, 1, &copy);
        }
        else
        {
            const VkClearColorValue black{};
            vk.CmdClearColorImage(commands, g.images[image], barrier.newLayout, &black, 1, &barrier.subresourceRange);
        }
        barrier.srcAccessMask = barrier.dstAccessMask;
        barrier.dstAccessMask = 0;
        barrier.oldLayout = barrier.newLayout;
        barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vk.CmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        Need(vk.EndCommandBuffer(commands), "vkEndCommandBuffer");
        const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
        submit.waitSemaphoreCount = submit.commandBufferCount = submit.signalSemaphoreCount = 1;
        submit.pWaitSemaphores = &g.acquired[slot];
        submit.pWaitDstStageMask = &stage;
        submit.pCommandBuffers = &commands;
        submit.pSignalSemaphores = &g.rendered[image];
        Need(vk.QueueSubmit(g.queue, 1, &submit, g.fences[slot]), "vkQueueSubmit");
        VkPresentInfoKHR present{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
        present.waitSemaphoreCount = present.swapchainCount = 1;
        present.pWaitSemaphores = &g.rendered[image];
        present.pSwapchains = &g.swapchain;
        present.pImageIndices = &image;
        Need(vk.QueuePresentKHR(g.queue, &present), "vkQueuePresentKHR");
    }

    // Presents until every image has the current look, then counts the pixels that are not black.
    std::size_t DrawnPixels(Game& g)
    {
        for (std::size_t i = 0; i < g.images.size() * 4; ++i)
            Frame(g, false);
        Frame(g, true);
        Need(vk.DeviceWaitIdle(g.device), "vkDeviceWaitIdle");
        return static_cast<std::size_t>(std::count_if(g.pixels, g.pixels + kWidth * kHeight, [](std::uint32_t pixel) { return (pixel & 0xFFFFFF) != 0; }));
    }

    void (*g_startMod)() = nullptr;
    bool (*g_tickMod)() = nullptr;
    std::size_t (*g_logCount)(const char*) = nullptr;

    void RunOrder(HWND window, const std::vector<const char*>& layers)
    {
        std::printf("game > %s > %s > %s > driver\n", layers[0], layers[1], layers[2]);
        Game game;
        Create(game, window, layers);
        const std::size_t closed = DrawnPixels(game);
        Test::Press(window, VK_F9);
        Check(g_tickMod(), "the menu opens");
        const std::size_t open = DrawnPixels(game);
        CreateSwapchain(game);
        const std::size_t again = DrawnPixels(game);
        Test::Press(window, VK_ESCAPE);
        Check(!g_tickMod(), "the menu closes");
        const std::size_t after = DrawnPixels(game);
        std::printf("  pixels: closed %zu, open %zu, next swapchain %zu, closed again %zu\n", closed, open, again, after);
        // The panel is 373 x 220 pixels at 720p.
        Check(open > closed + 60000 && again > closed + 60000, "the menu is in the presented images");
        Check(after == closed, "and gone after closing");
        Check(g_logCount("[Loot] overlay") == 0, "the overlay reported no error");
        Check(g_validationErrors == 0, "no validation error");
        Destroy(game);
    }
}

int wmain(int argc, wchar_t** argv)
{
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (argc < 5 || argc > 6 || _wcsicmp(wcsrchr(self, L'\\') + 1, L"enshrouded.exe") != 0)
    {
        std::printf("See the head of tests/ui/two_layers_gpu.cpp.\n");
        return 2;
    }
    wchar_t sdk[MAX_PATH] = {};
    GetEnvironmentVariableW(L"VULKAN_SDK", sdk, MAX_PATH);
    // Only the three layers below; for this process alone, nothing is registered.
    SetEnvironmentVariableW(L"VK_LAYER_PATH", (std::wstring(argv[1]) + L";" + argv[3] + L";" + sdk + L"\\Bin").c_str());
    SetEnvironmentVariableW(L"VK_LOADER_LAYERS_DISABLE", L"~implicit~");
    std::string other;
    for (const wchar_t* c = argv[4]; *c != 0; ++c)
        other.push_back(static_cast<char>(*c));

    const HMODULE loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const HMODULE mod = LoadLibraryW(argv[2]);
    if (loader == nullptr || mod == nullptr || (argc == 6 && LoadLibraryW(argv[5]) == nullptr))
    {
        std::printf("A DLL did not load.\n");
        return 2;
    }
    g_getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(loader, "vkGetInstanceProcAddr"));
    g_startMod = reinterpret_cast<void (*)()>(GetProcAddress(mod, "TestStart"));
    g_tickMod = reinterpret_cast<bool (*)()>(GetProcAddress(mod, "TestTick"));
    g_logCount = reinterpret_cast<std::size_t (*)(const char*)>(GetProcAddress(mod, "TestLogCount"));
    if (g_getInstanceProcAddr == nullptr || g_startMod == nullptr || g_tickMod == nullptr || g_logCount == nullptr)
    {
        std::printf("Not the loot_mod.dll of the chain test.\n");
        return 2;
    }
    const HWND window = Test::CreateHiddenGameWindow();
    SetWindowPos(window, nullptr, 0, 0, kWidth, kHeight, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE);
    g_startMod();
    RunOrder(window, { kLootLayer, other.c_str(), "VK_LAYER_KHRONOS_validation" });
    RunOrder(window, { other.c_str(), kLootLayer, "VK_LAYER_KHRONOS_validation" });
    return Test::Finish("two_layers_gpu");
}
