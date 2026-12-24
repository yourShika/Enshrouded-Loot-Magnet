// Two overlay layers in one chain (contract 7.1), in both orders, on a fake driver:
//
//   game -> loot layer -> other layer -> driver      and      game -> other layer -> loot layer -> driver
//
// The loot layer is src\layer\loot_layer.cpp itself, the mod is the DLL of chain_mod.cpp, the other
// layer behaves like a second overlay: it waits on every semaphore and hands on one of its own. As
// with the real loader, vkGetDeviceProcAddr of vulkan-1.dll leads to the top of the chain, so the
// calls of the overlay run through both layers as well. The fake driver follows every semaphore.
// The checks of tests/layer_test.cpp of Enshrouded Minimap Plus (commit 0c9796b, MIT) are in here too.

#include "../../src/layer/loot_layer.cpp"

#include <algorithm>
#include <thread>

#include "fake_vulkan.h"
#include "test_common.h"

namespace
{
    using Test::Check;
    using Present = LootVk::VkPresentInfoKHR;

    template <typename T>
    PFN_vkVoidFunction Erase(T function) { return reinterpret_cast<PFN_vkVoidFunction>(function); }

    // A dispatchable handle starts with the pointer that instance/device and its children share.
    struct Dispatchable { void* key; };

    // ---------------------------------------------------------------- the driver

    namespace Driver
    {
        Dispatchable* g_instance = nullptr;
        Dispatchable* g_physicalDevice = nullptr;
        Dispatchable* g_device = nullptr;
        Dispatchable* g_queue = nullptr;
        void* g_swapchain = nullptr;
        VkResult g_createResult = 0, g_presentResult = 0;
        int g_presents = 0;
        int g_destroyedDevices = 0, g_destroyedSwapchains = 0;
        std::size_t g_objectsAtDestroy = 0;                 // of both overlays, when the device goes
        Present g_last;

        // A new instance and device with new addresses, as after a restart of the renderer.
        void Renew()
        {
            g_instance = new Dispatchable{ new int };
            g_physicalDevice = new Dispatchable{ g_instance->key };
            g_device = new Dispatchable{ new int };
            g_queue = new Dispatchable{ g_device->key };
        }

        VkResult CreateInstance(const void*, const void*, void** instance) { *instance = g_instance; return 0; }
        VkResult CreateDevice(void*, const void*, const void*, void** device) { *device = g_device; return 0; }
        void GetMemoryProperties(void* physicalDevice, void* out)
        {
            if (physicalDevice != g_physicalDevice)
                FakeVk::g_device.Violation("memory properties of an unknown physical device");
            auto* const memory = static_cast<MemoryProperties*>(out);
            *memory = MemoryProperties{};
            memory->memoryTypeCount = memory->memoryHeapCount = 1;
            memory->memoryTypes[0].propertyFlags = 7;
        }
        void GetDeviceQueue(void*, std::uint32_t, std::uint32_t, void** queue) { *queue = g_queue; }
        void GetDeviceQueue2(void*, const void*, void** queue) { *queue = g_queue; }
        VkResult CreateSwapchain(void*, const void*, const void*, void** swapchain) { *swapchain = g_swapchain; return g_createResult; }
        VkResult QueuePresent(void* queue, const void* info)
        {
            ++g_presents;
            g_last = *static_cast<const Present*>(info);
            if (queue != g_queue)
                FakeVk::g_device.Violation("present on another queue");
            for (std::uint32_t i = 0; i < g_last.waitSemaphoreCount; ++i)
                FakeVk::g_device.Wait(g_last.pWaitSemaphores[i], "vkQueuePresentKHR");
            return g_presentResult;
        }
        void DestroySwapchain(void*, void* swapchain, const void* allocator)
        {
            ++g_destroyedSwapchains;
            if (swapchain != g_swapchain || allocator != &g_presents)
                FakeVk::g_device.Violation("another swapchain is destroyed");
        }
        void DestroyDevice(void* device, const void* allocator)
        {
            ++g_destroyedDevices;
            g_objectsAtDestroy = FakeVk::g_device.OwnObjects();
            if (device != g_device || allocator != &g_presents)
                FakeVk::g_device.Violation("another device is destroyed");
        }
        PFN_vkVoidFunction GetDeviceProcAddr(void* device, const char* name)
        {
            if (std::strcmp(name, "vkDestroyDevice") == 0) return Erase(&DestroyDevice);
            if (std::strcmp(name, "vkDestroySwapchainKHR") == 0) return Erase(&DestroySwapchain);
            if (std::strcmp(name, "vkGetDeviceQueue") == 0) return Erase(&GetDeviceQueue);
            if (std::strcmp(name, "vkGetDeviceQueue2") == 0) return Erase(&GetDeviceQueue2);
            if (std::strcmp(name, "vkCreateSwapchainKHR") == 0) return Erase(&CreateSwapchain);
            if (std::strcmp(name, "vkQueuePresentKHR") == 0) return Erase(&QueuePresent);
            return reinterpret_cast<PFN_vkVoidFunction>(FakeVk::Resolve(device, name));
        }
        PFN_vkVoidFunction GetInstanceProcAddr(void*, const char* name)
        {
            if (std::strcmp(name, "vkCreateInstance") == 0) return Erase(&CreateInstance);
            if (std::strcmp(name, "vkCreateDevice") == 0) return Erase(&CreateDevice);
            if (std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties") == 0) return Erase(&GetMemoryProperties);
            return nullptr;
        }
    }

    // ---------------------------------------------------------------- the other overlay

    namespace Other
    {
        PFN_vkGetInstanceProcAddr g_nextInstance = nullptr;
        PFN_vkGetDeviceProcAddr g_nextDevice = nullptr;
        bool g_draws = false;
        int g_presents = 0;
        std::vector<void*> g_semaphores;

        PFN_vkVoidFunction GetDeviceProcAddr(void* device, const char* name);
        PFN_vkVoidFunction GetInstanceProcAddr(void* instance, const char* name);

        VkResult CreateInstance(const void* info, const void* allocator, void** instance)
        {
            auto* const link = const_cast<VkLayerInstanceCreateInfo*>(static_cast<const VkLayerInstanceCreateInfo*>(static_cast<const VkBaseHeader*>(info)->pNext));
            g_nextInstance = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
            link->u.pLayerInfo = link->u.pLayerInfo->pNext;
            return reinterpret_cast<PFN_vkCreateInstance>(g_nextInstance(nullptr, "vkCreateInstance"))(info, allocator, instance);
        }
        VkResult CreateDevice(void* physicalDevice, const void* info, const void* allocator, void** device)
        {
            auto* const link = const_cast<VkLayerDeviceCreateInfo*>(static_cast<const VkLayerDeviceCreateInfo*>(static_cast<const VkBaseHeader*>(info)->pNext));
            const PFN_vkGetInstanceProcAddr next = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
            g_nextDevice = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
            link->u.pLayerInfo = link->u.pLayerInfo->pNext;
            g_semaphores.clear();
            return reinterpret_cast<PFN_vkCreateDevice>(next(nullptr, "vkCreateDevice"))(physicalDevice, info, allocator, device);
        }
        VkResult QueuePresent(void* queue, const void* info)
        {
            ++g_presents;
            const auto next = reinterpret_cast<PFN_vkQueuePresentKHR>(g_nextDevice(Driver::g_device, "vkQueuePresentKHR"));
            Present present = *static_cast<const Present*>(info);
            if (!g_draws)
                return next(queue, info);
            while (g_semaphores.size() < 3)
                g_semaphores.push_back(FakeVk::g_device.New(FakeVk::kCreateSemaphore));
            void* const signal = g_semaphores[present.pImageIndices[0]];
            void* const fence = FakeVk::g_device.New(FakeVk::kCreateFence);
            void* const commandBuffer = &present;
            const std::vector<std::uint32_t> stages(present.waitSemaphoreCount, LootVk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
            LootVk::VkSubmitInfo submit{};
            submit.waitSemaphoreCount = present.waitSemaphoreCount;
            submit.pWaitSemaphores = present.pWaitSemaphores;
            submit.pWaitDstStageMask = stages.data();
            submit.commandBufferCount = submit.signalSemaphoreCount = 1;
            submit.pCommandBuffers = &commandBuffer;
            submit.pSignalSemaphores = &signal;
            // Past the call counter: an injected failure is meant for the loot overlay only.
            FakeVk::Behave(FakeVk::Tag<FakeVk::kQueueSubmit>{}, queue, 1u, static_cast<const LootVk::VkSubmitInfo*>(&submit), fence);
            FakeVk::g_device.live.erase(fence);
            present.waitSemaphoreCount = 1;
            present.pWaitSemaphores = &signal;
            return next(queue, &present);
        }
        PFN_vkVoidFunction GetDeviceProcAddr(void* device, const char* name)
        {
            return std::strcmp(name, "vkQueuePresentKHR") == 0 ? Erase(&QueuePresent) : g_nextDevice(device, name);
        }
        PFN_vkVoidFunction GetInstanceProcAddr(void* instance, const char* name)
        {
            if (std::strcmp(name, "vkCreateInstance") == 0) return Erase(&CreateInstance);
            if (std::strcmp(name, "vkCreateDevice") == 0) return Erase(&CreateDevice);
            return g_nextInstance != nullptr ? g_nextInstance(instance, name) : nullptr;
        }
    }

    // ---------------------------------------------------------------- the loader and the game

    struct LayerEntry { PFN_vkGetInstanceProcAddr instance; PFN_vkGetDeviceProcAddr device; };
    PFN_vkGetDeviceProcAddr g_top = nullptr;
    void* TopOfChain(void* device, const char* name) { return reinterpret_cast<void*>(g_top(device, name)); }

    // vkCreateInstance and vkCreateDevice the way the loader does it: `layers` from the game down.
    void CreateChain(const std::vector<LayerEntry>& layers)
    {
        Driver::Renew();
        FakeVk::g_device.~Device();
        new (&FakeVk::g_device) FakeVk::Device();
        std::vector<VkLayerInstanceLink> instanceLinks(layers.size());
        std::vector<VkLayerDeviceLink> deviceLinks(layers.size());
        for (std::size_t i = 0; i < layers.size(); ++i)
        {
            const bool last = i + 1 == layers.size();
            const PFN_vkGetInstanceProcAddr nextInstance = last ? &Driver::GetInstanceProcAddr : layers[i + 1].instance;
            instanceLinks[i] = { last ? nullptr : &instanceLinks[i + 1], nextInstance, nullptr };
            deviceLinks[i] = { last ? nullptr : &deviceLinks[i + 1], nextInstance, last ? &Driver::GetDeviceProcAddr : layers[i + 1].device };
        }
        VkLayerInstanceCreateInfo instanceLink{ VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO, nullptr, VK_LAYER_LINK_INFO, {} };
        instanceLink.u.pLayerInfo = instanceLinks.data();
        VkLayerDeviceCreateInfo deviceLink{ VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, nullptr, VK_LAYER_LINK_INFO, {} };
        deviceLink.u.pLayerInfo = deviceLinks.data();
        const VkBaseHeader instanceInfo{ 1, &instanceLink }, deviceInfo{ 3, &deviceLink };
        void* instance = nullptr;
        void* device = nullptr;
        const PFN_vkGetInstanceProcAddr top = layers[0].instance;
        Check(reinterpret_cast<PFN_vkCreateInstance>(top(nullptr, "vkCreateInstance"))(&instanceInfo, nullptr, &instance) == 0 && instance == Driver::g_instance &&
            reinterpret_cast<PFN_vkCreateDevice>(top(instance, "vkCreateDevice"))(Driver::g_physicalDevice, &deviceInfo, nullptr, &device) == 0 && device == Driver::g_device,
            "instance and device are created through the chain");
        g_top = layers[0].device;
        void* queue = nullptr;
        reinterpret_cast<PFN_vkGetDeviceQueue>(g_top(device, "vkGetDeviceQueue"))(device, 1, 0, &queue);
        Check(queue == Driver::g_queue, "the queue comes through the chain");
    }

    // Fills every byte, so that a field that gets lost on the way is seen.
    SwapchainCreateInfo CreateInfo(std::uint32_t format, std::uint32_t colorSpace, void* oldSwapchain = nullptr)
    {
        SwapchainCreateInfo info;
        for (std::size_t i = 0; i < sizeof(info); ++i)
            reinterpret_cast<unsigned char*>(&info)[i] = static_cast<unsigned char>(i + 1);
        info.imageFormat = format;
        info.imageColorSpace = colorSpace;
        info.width = 1920;
        info.height = 1080;
        info.imageUsage = 0x10;
        info.oldSwapchain = oldSwapchain;
        return info;
    }

    VkResult CreateSwapchain(const SwapchainCreateInfo& info, std::uintptr_t handle)
    {
        Driver::g_swapchain = reinterpret_cast<void*>(handle);
        void* swapchain = nullptr;
        return reinterpret_cast<PFN_vkCreateSwapchainKHR>(g_top(Driver::g_device, "vkCreateSwapchainKHR"))(Driver::g_device, &info, nullptr, &swapchain);
    }

    void DestroySwapchain()
    {
        reinterpret_cast<void (*)(void*, void*, const void*)>(g_top(Driver::g_device, "vkDestroySwapchainKHR"))(Driver::g_device, Driver::g_swapchain, &Driver::g_presents);
    }

    void DestroyDevice()
    {
        reinterpret_cast<void (*)(void*, const void*)>(g_top(Driver::g_device, "vkDestroyDevice"))(Driver::g_device, &Driver::g_presents);
    }

    void AskForImages(int times)
    {
        const auto get = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(g_top(Driver::g_device, "vkGetSwapchainImagesKHR"));
        for (int i = 0; i < times; ++i)
        {
            std::uint32_t count = 0;
            void* images[8] = {};
            get(Driver::g_device, Driver::g_swapchain, &count, nullptr);
            get(Driver::g_device, Driver::g_swapchain, &count, images);
        }
    }

    // One present of the game. Returns the number of overlays that drew, after checking the chain.
    std::size_t Frame(std::uint32_t semaphores, const std::string& name)
    {
        static std::uint32_t image = 0;
        image = (image + 1) % 3;
        std::vector<void*> waits;
        for (std::uint32_t i = 0; i < semaphores; ++i)
            waits.push_back(FakeVk::g_device.GameSemaphore());
        VkResult perSwapchain = 0;
        Present info{};
        info.pNext = &waits;
        info.waitSemaphoreCount = semaphores;
        info.pWaitSemaphores = waits.data();
        info.swapchainCount = 1;
        info.pSwapchains = &Driver::g_swapchain;
        info.pImageIndices = &image;
        info.pResults = &perSwapchain;
        const int driver = Driver::g_presents, other = Other::g_presents;
        const std::size_t submits = FakeVk::g_device.submits.size();
        Driver::g_presentResult = 1000001003;
        const VkResult result = reinterpret_cast<PFN_vkQueuePresentKHR>(g_top(Driver::g_device, "vkQueuePresentKHR"))(Driver::g_queue, &info);
        const std::size_t drawn = FakeVk::g_device.submits.size() - submits;
        Check(result == Driver::g_presentResult, name + ": the driver's result reaches the game");
        Check(Driver::g_presents == driver + 1 && Other::g_presents == other + 1, name + ": every member of the chain is called exactly once");
        Check(Driver::g_last.waitSemaphoreCount == (drawn != 0 ? 1 : semaphores) && Driver::g_last.pNext == &waits && Driver::g_last.swapchainCount == 1 &&
            Driver::g_last.pSwapchains == info.pSwapchains && Driver::g_last.pImageIndices == &image && Driver::g_last.pResults == &perSwapchain,
            name + ": one semaphore after a drawn frame, every other field arrives unchanged");
        bool consumed = true;
        for (const auto& entry : FakeVk::g_device.live)
            consumed &= !((entry.second.kind == -1 || entry.second.kind == FakeVk::kCreateSemaphore) && entry.second.signaled);
        Check(consumed, name + ": every signal of the frame was waited on exactly once");
        for (const std::string& violation : FakeVk::g_device.violations)
            Check(false, name + ": " + violation);
        FakeVk::g_device.violations.clear();
        for (void* semaphore : waits)
            FakeVk::g_device.live.erase(semaphore);
        return drawn;
    }

    // ---------------------------------------------------------------- the mod

    struct Mod
    {
        void (*start)() = nullptr;
        bool (*tick)() = nullptr;
        std::size_t (*logCount)(const char*) = nullptr;
        void (*stop)() = nullptr;
    } g_mod;
    HWND g_window = nullptr;

    bool LoadMod()
    {
        wchar_t path[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        *(wcsrchr(path, L'\\') + 1) = 0;
        const HMODULE module = LoadLibraryW((std::wstring(path) + L"loot_mod.dll").c_str());   // full path: never another one
        if (module == nullptr)
            return false;
        g_mod.start = reinterpret_cast<void (*)()>(GetProcAddress(module, "TestStart"));
        g_mod.tick = reinterpret_cast<bool (*)()>(GetProcAddress(module, "TestTick"));
        g_mod.logCount = reinterpret_cast<std::size_t (*)(const char*)>(GetProcAddress(module, "TestLogCount"));
        g_mod.stop = reinterpret_cast<void (*)()>(GetProcAddress(module, "TestStop"));
        return g_mod.start != nullptr && g_mod.tick != nullptr && g_mod.logCount != nullptr && g_mod.stop != nullptr;
    }

    bool PressMenuKey(std::uint32_t vk)
    {
        Test::Press(g_window, vk);
        return g_mod.tick();
    }

    // ---------------------------------------------------------------- tests

    const LayerEntry kLoot{ &LayerGetInstanceProcAddr, &LayerGetDeviceProcAddr };
    const LayerEntry kOther{ &Other::GetInstanceProcAddr, &Other::GetDeviceProcAddr };

    void TestWithoutMod()
    {
        std::printf("without the mod, and in another process\n");
        for (const bool game : { false, true })
        {
            g_isGame = game;
            CreateChain({ kLoot, kOther });
            CreateSwapchain(CreateInfo(44, 0), 0x500);
            AskForImages(1);
            Check(Frame(2, "pass-through") == 0, "nothing drawn");
            Check(g_onPresent == nullptr && FakeVk::g_device.Count(FakeVk::kQueueSubmit) == 0, "the layer only passes everything on");
            DestroySwapchain();
            DestroyDevice();
        }
    }

    void TestOrder(const std::vector<LayerEntry>& layers, const std::string& order, bool lateMod)
    {
        std::printf("%s\n", order.c_str());
        CreateChain(layers);
        CreateSwapchain(CreateInfo(64, 1000104008), 0x600);
        AskForImages(1);
        if (lateMod)
        {
            Frame(1, order + ", mod not loaded yet");
            if (!Check(LoadMod(), "the mod loads after device and swapchain exist"))
                return;
            g_mod.start();
            g_lastModLookupTick = 0;
            Frame(1, order + ", first present with the mod");
            Check(g_modResolved, "the layer found it");
        }
        Other::g_draws = false;
        for (std::uint32_t semaphores : { 1u, 0u, 3u })
            Check(Frame(semaphores, order + ", both idle") == 0, order + ": closed menu, idle neighbour: nothing drawn");
        Other::g_draws = true;
        for (std::uint32_t semaphores : { 1u, 0u, 3u })
            Check(Frame(semaphores, order + ", neighbour draws") == 1, order + ": only the neighbour draws");
        Check(FakeVk::g_device.OwnObjects() == 3, order + ": closed menu: no object but the three of the neighbour");

        Check(PressMenuKey(VK_F9), order + ": the menu opens (the earlier device and swapchain are known)");
        for (std::uint32_t semaphores : { 1u, 0u, 3u, 8u, 1u, 1u, 1u })
            Check(Frame(semaphores, order + ", both draw") == 2, order + ": both draw");
        Other::g_draws = false;
        for (std::uint32_t semaphores : { 1u, 0u, 3u, 8u, 1u, 1u, 1u })
            Check(Frame(semaphores, order + ", loot draws") == 1, order + ": only loot draws");
        Other::g_draws = true;
        // The neighbour turns nine into one when it comes first.
        Check(Frame(9, order + ", nine semaphores") == (layers[0].device == kLoot.device ? 1u : 2u), order + ": nine semaphores");

        const int pipelines = FakeVk::g_device.Count(FakeVk::kCreateGraphicsPipelines);
        for (int i = 0; i < 4; ++i)
        {
            AskForImages(3);
            Check(Frame(1, order + ", repeated image query") == 2, order + ": draws after repeated image queries");
        }
        Check(FakeVk::g_device.Count(FakeVk::kCreateGraphicsPipelines) == pipelines, order + ": repeated notifications rebuild nothing");
        CreateSwapchain(CreateInfo(44, 0, Driver::g_swapchain), 0x700);
        Check(Frame(1, order + ", new swapchain") == 2, order + ": a new swapchain draws, also before the game asks for its images");
        Check(FakeVk::g_device.Count(FakeVk::kCreateGraphicsPipelines) == pipelines + 1, order + ": one new renderer");

        // Contract 7.1 rule 7 inside the chain.
        const std::size_t lines = g_mod.logCount("[Loot] overlay");
        FakeVk::g_device.injectFn = FakeVk::kQueueSubmit;
        FakeVk::g_device.inject = FakeVk::Inject::Error;
        Check(Frame(3, order + ", failing submit") == 1, order + ": the loot submit fails, the neighbour still draws");
        FakeVk::g_device.inject = FakeVk::Inject::None;
        Check(!g_mod.tick() && !PressMenuKey(VK_F9) && g_mod.logCount("[Loot] overlay") == lines + 1, order + ": loot is off, one log line");
        Check(Frame(2, order + ", loot off") == 1, order + ": the neighbour is not affected");
        CreateSwapchain(CreateInfo(44, 0, Driver::g_swapchain), 0x800);
        Check(PressMenuKey(VK_F9) && Frame(1, order + ", next swapchain") == 2, order + ": back on the next swapchain");
        PressMenuKey(VK_ESCAPE);
        DestroySwapchain();
        DestroyDevice();
    }

    // A renderer restart without oldSwapchain: the game destroys everything and starts again.
    void TestDestroyed(const std::vector<LayerEntry>& layers, const std::string& order)
    {
        std::printf("destroyed device, %s\n", order.c_str());
        const auto noRecords = [] { return g_devices.empty() && g_swapchains.empty() && g_queues.empty(); };
        CreateChain(layers);
        CreateSwapchain(CreateInfo(44, 0), 0xA00);
        Other::g_draws = true;
        Check(PressMenuKey(VK_F9) && Frame(1, order + ", both draw") == 2, order + ": both draw");
        int devices = Driver::g_destroyedDevices, swapchains = Driver::g_destroyedSwapchains;
        DestroySwapchain();
        Check(Driver::g_destroyedSwapchains == swapchains + 1 && g_swapchains.empty() && !g_devices.empty(), order + ": the swapchain is destroyed once, its record goes");
        DestroyDevice();
        Check(Driver::g_destroyedDevices == devices + 1 && noRecords(), order + ": the device is destroyed once, no record stays");
        Check(Driver::g_objectsAtDestroy == Other::g_semaphores.size(), order + ": the menu has nothing left on it (" +
            std::to_string(Driver::g_objectsAtDestroy) + " objects, " + std::to_string(Other::g_semaphores.size()) + " are the neighbour's)");
        Check(!g_mod.tick() && !PressMenuKey(VK_F9), order + ": without a device the menu closes and does not open");
        Check(FakeVk::g_device.violations.empty(), order + ": no rule broken");

        // The mod loads only now, after two devices of which one is gone.
        g_modResolved = false;
        g_onPresent = nullptr;
        g_onSwapchain = nullptr;
        g_onSwapchainImages = nullptr;
        g_onDevice = nullptr;
        g_modResolving = true;                              // no lookup before the mod "is there"
        CreateChain(layers);
        CreateSwapchain(CreateInfo(44, 0), 0xB00);
        devices = Driver::g_destroyedDevices;
        DestroyDevice();
        Check(Driver::g_destroyedDevices == devices + 1 && noRecords(), order + ": destroyed before the mod loads, no record stays");
        g_modResolving = false;
        g_lastModLookupTick = 0;
        CreateChain(layers);
        Check(g_modResolved && !PressMenuKey(VK_F9), order + ": the mod loads later: it hears nothing of the dead swapchain");
        CreateSwapchain(CreateInfo(44, 0), 0xC00);
        Check(PressMenuKey(VK_F9) && Frame(1, order + ", after the restart") == 2, order + ": the new swapchain draws");
        PressMenuKey(VK_ESCAPE);
        DestroySwapchain();
        DestroyDevice();
    }

    // The loader writes the device's key into a queue only after the call has come back up to it. A layer in
    // between that asks for a queue of its own may never do it. So the first word of a queue says nothing
    // about its device, and the memory is gone with the device.
    void TestForeignQueue()
    {
        std::printf("a queue without the key of its device\n");
        void* const page = VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        CreateChain({ kLoot, kOther });
        void* const usual = Driver::g_queue;
        Driver::g_queue = new (page) Dispatchable{ reinterpret_cast<void*>(0x01CDC0DE) };
        void* queue = nullptr;
        reinterpret_cast<PFN_vkGetDeviceQueue>(g_top(Driver::g_device, "vkGetDeviceQueue"))(Driver::g_device, 2, 0, &queue);
        VkDeviceQueueInfo2 info{};
        info.queueFamilyIndex = 3;
        void* other = nullptr;
        Driver::g_queue = static_cast<Dispatchable*>(page) + 1;
        Driver::g_queue->key = nullptr;
        reinterpret_cast<PFN_vkGetDeviceQueue2>(g_top(Driver::g_device, "vkGetDeviceQueue2"))(Driver::g_device, &info, &other);
        Check(queue == page && other == Driver::g_queue && g_queues.size() == 3, "three queues are known");
        Driver::g_queue = static_cast<Dispatchable*>(usual);
        DestroyDevice();
        VirtualFree(page, 0, MEM_RELEASE);
        if (!Check(g_queues.empty(), "no queue outlives its device (" + std::to_string(g_queues.size()) + " left)"))
            return;                                         // the next vkDestroyDevice would read the freed page
        CreateChain({ kLoot, kOther });
        DestroyDevice();
        Check(g_queues.empty(), "nor the next device");
    }

    // What the layer hands to the mod, with callbacks of the test in the place of the mod's.
    struct Handed { int calls = 0; void* swapchain = nullptr; SwapchainCreateInfo info{}; bool locked = false; std::uint32_t family = 0; } g_handed;
    void NoteLock()
    {
        std::thread([] {
            const bool free = g_mutex.try_lock();
            if (free)
                g_mutex.unlock();
            g_handed.locked |= !free;
        }).join();
    }
    void HandedSwapchain(void*, const void* info, void* swapchain)
    {
        ++g_handed.calls;
        g_handed.swapchain = swapchain;
        std::memcpy(&g_handed.info, info, sizeof(g_handed.info));
        NoteLock();
    }
    void HandedImages(void*, void*, std::uint32_t*, void*, VkResult) { NoteLock(); }
    void HandedDevice(void*, const void*, std::uint32_t) { NoteLock(); }
    VkResult HandedPresent(void* queue, std::uint32_t family, void*, const void* info, void* next)
    {
        g_handed.family = family;
        NoteLock();
        return reinterpret_cast<PFN_vkQueuePresentKHR>(next)(queue, info);
    }

    void TestHandover()
    {
        std::printf("what the mod is given\n");
        g_onPresent = &HandedPresent;
        g_onSwapchain = &HandedSwapchain;
        g_onSwapchainImages = &HandedImages;
        g_onDevice = &HandedDevice;
        CreateChain({ kLoot, kOther });
        const auto matches = [](const SwapchainCreateInfo& sent) {
            SwapchainCreateInfo expected = sent;
            expected.pNext = nullptr;                    // the two pointers the layer must not keep
            expected.pQueueFamilyIndices = nullptr;
            return std::memcmp(&g_handed.info, &expected, sizeof(expected)) == 0;
        };
        const SwapchainCreateInfo hdr = CreateInfo(64, 1000104008), sdr = CreateInfo(64, 0);
        Check(CreateSwapchain(hdr, 0x900) == 0 && g_handed.calls == 1 && g_handed.swapchain == Driver::g_swapchain && matches(hdr), "the whole create info (format 64, HDR10)");
        Check(CreateSwapchain(sdr, 0x900) == 0 && g_handed.calls == 2 && matches(sdr), "a new creation on the same handle at once (format 64, sRGB)");
        Driver::g_createResult = -1;
        Check(CreateSwapchain(hdr, 0x900) == -1 && g_handed.calls == 2, "a failed creation is not passed on");
        Driver::g_createResult = 0;
        AskForImages(1);
        Other::g_draws = false;
        Frame(1, "handover");
        Check(g_handed.family == 1, "the queue family of vkGetDeviceQueue");
        Driver::g_queue = new Dispatchable{ Driver::g_device->key };
        Frame(1, "queue the layer never saw");
        Check(g_handed.family == ~0u, "an unknown queue is reported as unknown, never as family 0");
        Check(!g_handed.locked, "the mod is never called with the lock of the layer held");
    }
}

int main()
{
    g_window = Test::CreateHiddenGameWindow();
    if (!Check(g_window != nullptr && !IsWindowVisible(g_window), "hidden window") || !Check(FakeVk::InstallLoader(&TopOfChain), "the fake vulkan-1.dll is the only one") ||
        !Check(GetModuleHandleW(L"loot_mod.dll") == nullptr, "the mod is not loaded yet"))
        return Test::Finish("chain_test");
    TestWithoutMod();
    TestOrder({ kLoot, kOther }, "game > loot > other > driver", true);
    TestOrder({ kOther, kLoot }, "game > other > loot > driver", false);
    TestDestroyed({ kLoot, kOther }, "game > loot > other > driver");
    TestDestroyed({ kOther, kLoot }, "game > other > loot > driver");
    TestForeignQueue();
    if (g_mod.stop != nullptr)
        g_mod.stop();
    TestHandover();
    return Test::Finish("chain_test");
}
