// The overlay host on a fake device (contract 7.1): what the present thread does while the menu is
// closed, the semaphores and fields of a drawn frame, repeated notifications, and every Vulkan
// function failing, crashing or missing. No GPU, no Vulkan loader, no visible window.

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <thread>

#include "fake_vulkan.h"
#include "menu/loot_menu.h"
#include "overlay/overlay_host.h"
#include "test_common.h"

extern "C" std::int32_t LootOverlay_OnPresent(void* queue, std::uint32_t family, void* device, const void* presentInfo, void* nextPresent);
extern "C" void LootOverlay_OnSwapchain(void* device, const void* createInfo, void* swapchain);
extern "C" void LootOverlay_OnSwapchainImages(void* device, void* swapchain, std::uint32_t* count, void* images, std::int32_t result);
extern "C" void LootOverlay_OnDevice(void* device, const void* memoryProperties, std::uint32_t size);
extern "C" void LootOverlay_OnDeviceDestroyed(void* device);

namespace
{
    using namespace LootVk;
    using FakeVk::g_device;
    using FakeVk::Inject;
    using Test::Check;

    void* const kDevice = reinterpret_cast<void*>(0xD0);
    void* const kQueue = reinterpret_cast<void*>(0xE0);
    void* const kSwapchain = reinterpret_cast<void*>(0x5C);
    constexpr std::uint32_t kFamily = 2;
    HWND g_window = nullptr;
    std::uint32_t g_now = 0;                         // follows GetTickCount, which the present thread uses

    // ---------------------------------------------------------------- the next layer / driver

    int g_nextCalls = 0;
    const void* g_nextInfo = nullptr;
    VkPresentInfoKHR g_nextCopy;
    std::vector<void*> g_nextWaits;
    std::int32_t g_nextResult = VK_SUCCESS;
    std::int32_t __fastcall Next(void* queue, const VkPresentInfoKHR* info)
    {
        ++g_nextCalls;
        g_nextInfo = info;
        g_nextWaits.clear();
        if (queue != kQueue)
            g_device.Violation("present on another queue");
        if (info != nullptr)
        {
            g_nextCopy = *info;
            for (std::uint32_t i = 0; i < info->waitSemaphoreCount; ++i)
            {
                g_nextWaits.push_back(info->pWaitSemaphores[i]);
                g_device.Wait(info->pWaitSemaphores[i], "vkQueuePresentKHR");
            }
        }
        return g_nextResult;
    }

    // ---------------------------------------------------------------- the game

    std::uint32_t g_image = 0;
    void* g_presented = kSwapchain;

    VkSwapchainCreateInfoKHR SwapchainInfo(std::uint32_t format = VK_FORMAT_B8G8R8A8_UNORM, std::uint32_t colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
    {
        VkSwapchainCreateInfoKHR info{};
        info.imageFormat = format;
        info.imageColorSpace = colorSpace;
        info.imageExtent = { 1920, 1080 };
        info.minImageCount = 3;
        info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        return info;
    }

    void NewSwapchain(const VkSwapchainCreateInfoKHR& info = SwapchainInfo())
    {
        LootOverlay_OnSwapchain(kDevice, &info, kSwapchain);
        g_image = 0;
    }

    void ReportImages(std::uintptr_t first = 0x9000)
    {
        std::uint32_t count = 3;
        void* images[3] = { reinterpret_cast<void*>(first), reinterpret_cast<void*>(first + 1), reinterpret_cast<void*>(first + 2) };
        LootOverlay_OnSwapchainImages(kDevice, kSwapchain, &count, nullptr, VK_SUCCESS);
        LootOverlay_OnSwapchainImages(kDevice, kSwapchain, &count, images, VK_SUCCESS);
    }

    struct Frame
    {
        bool drawn = false;
        bool original = false;                       // next got the very same present info
        bool intact = false;                         // the game's struct was not changed
        int nextCalls = 0;
        std::vector<void*> waits;                    // the game's semaphores
    };

    Frame Present(std::uint32_t semaphores = 1, std::uint32_t family = kFamily, std::uint32_t swapchains = 1)
    {
        Frame frame;
        for (std::uint32_t i = 0; i < semaphores; ++i)
            frame.waits.push_back(g_device.GameSemaphore());
        void* const handles[2] = { g_presented, reinterpret_cast<void*>(0x5D) };
        const std::uint32_t images[2] = { g_image, 0 };
        g_image = (g_image + 1) % 3;
        std::int32_t results[2] = {};
        VkPresentInfoKHR info{};
        info.pNext = &frame;
        info.waitSemaphoreCount = semaphores;
        info.pWaitSemaphores = frame.waits.data();
        info.swapchainCount = swapchains;
        info.pSwapchains = handles;
        info.pImageIndices = images;
        info.pResults = results;
        const VkPresentInfoKHR before = info;
        const int nextBefore = g_nextCalls;
        const std::size_t submitsBefore = g_device.submits.size();
        g_nextResult = 1000001003;                   // VK_SUBOPTIMAL_KHR: must come back as it is
        const std::int32_t result = LootOverlay_OnPresent(kQueue, family, kDevice, &info, reinterpret_cast<void*>(&Next));
        Check(result == g_nextResult, "the result of next is returned");
        frame.nextCalls = g_nextCalls - nextBefore;
        frame.original = g_nextInfo == &info;
        frame.intact = std::memcmp(&before, &info, sizeof(info)) == 0;
        frame.drawn = g_device.submits.size() == submitsBefore + 1;
        Check(frame.nextCalls == 1 && frame.intact, "next is called exactly once, the game's present info is not changed");
        if (frame.drawn)
        {
            if (!Check(!frame.original && g_nextWaits.size() == 1 && g_nextWaits[0] == g_device.submits.back().signal,
                    "a drawn frame hands on exactly the semaphore its submit signals"))
                return frame;
            Check(g_nextCopy.waitSemaphoreCount == 1 && g_device.submits.back().waits == frame.waits && std::find(frame.waits.begin(), frame.waits.end(), g_nextWaits[0]) == frame.waits.end(),
                "the submit waits on all semaphores of the game, next gets exactly one of ours");
            Check(g_nextCopy.sType == before.sType && g_nextCopy.pNext == before.pNext && g_nextCopy.swapchainCount == before.swapchainCount &&
                g_nextCopy.pSwapchains == before.pSwapchains && g_nextCopy.pImageIndices == before.pImageIndices && g_nextCopy.pResults == before.pResults,
                "every other field is unchanged");
        }
        else
            Check(frame.original, "not drawn: next gets the original present info");
        return frame;
    }

    void Tick()
    {
        g_now = (std::max)(g_now + 1, static_cast<std::uint32_t>(GetTickCount()));
        LootMenu::Tick(g_now, { true, false, LootOverlay::CanDraw() });
        LootOverlay::FlushLog(&Test::Log);
    }

    bool OpenMenu()
    {
        Test::Press(g_window, VK_F9);
        Tick();
        return LootMenu::IsOpen();
    }

    void CloseMenu()
    {
        Test::Press(g_window, VK_ESCAPE);
        Tick();
    }

    void NoViolations(const char* where)
    {
        for (const std::string& violation : g_device.violations)
            Check(false, std::string(where) + ": " + violation);
        g_device.violations.clear();
    }

    // Every read, write and other I/O operation of this process so far.
    std::uint64_t IoOperations()
    {
        IO_COUNTERS counters{};
        GetProcessIoCounters(GetCurrentProcess(), &counters);
        return counters.ReadOperationCount + counters.WriteOperationCount + counters.OtherOperationCount;
    }

    // ---------------------------------------------------------------- tests

    void TestClosed()
    {
        std::printf("closed menu: nothing but next\n");
        std::uint64_t before = IoOperations();
        const HANDLE file = CreateFileW(L"C:\\Windows\\win.ini", GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        char byte = 0;
        DWORD read = 0;
        ReadFile(file, &byte, 1, &read, nullptr);
        CloseHandle(file);
        Check(IoOperations() > before, "control: one file read moves the I/O counter");

        VkPhysicalDeviceMemoryProperties memory{};
        memory.memoryTypeCount = memory.memoryHeapCount = 1;
        memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        LootOverlay_OnDevice(kDevice, &memory, sizeof(memory));
        NewSwapchain();
        ReportImages();
        Tick();
        VkPresentInfoKHR info{};
        info.swapchainCount = 1;
        g_nextCalls = 0;
        before = IoOperations();
        bool same = true;
        for (int i = 0; i < 100000; ++i)
        {
            LootOverlay_OnPresent(kQueue, kFamily, kDevice, &info, reinterpret_cast<void*>(&Next));
            same &= g_nextInfo == &info;
        }
        const std::uint64_t after = IoOperations();
        Check(g_nextCalls == 100000 && same, "100000 presents: next called 100000 times with the same info");
        Check(g_device.calls == 0 && g_device.resolverCalls == 0 && g_device.live.empty(), "no Vulkan function was called or even looked up, no object exists");
        Check(after == before, "no file access: the I/O counters did not move");
        std::printf("  vulkan calls=%d, lookups=%d, I/O operations=%llu\n", g_device.calls, g_device.resolverCalls, static_cast<unsigned long long>(after - before));
    }

    void TestDrawing()
    {
        std::printf("open menu\n");
        Check(OpenMenu(), "opens");
        Check(g_device.calls == 0, "opening alone calls no Vulkan function");
        std::uint64_t io = IoOperations();
        for (std::uint32_t semaphores : { 1u, 0u, 3u, 8u, 1u, 1u, 1u, 1u })
            Check(Present(semaphores).drawn, "drawn with " + std::to_string(semaphores) + " wait semaphores");
        Check(IoOperations() == io, "the open menu does no file access on the present thread either");
        Check(g_device.attachment.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD && g_device.attachment.storeOp == VK_ATTACHMENT_STORE_OP_STORE &&
            g_device.attachment.initialLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR && g_device.attachment.finalLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            "render pass: load, PRESENT_SRC_KHR in and out");
        Check(g_device.poolFamily == kFamily && g_device.Count(FakeVk::kCreateCommandPool) == 1 && g_device.Count(FakeVk::kCreateGraphicsPipelines) == 1,
            "one renderer, on the queue family the layer reported");
        Check(g_device.Count(FakeVk::kCmdDraw) > 8 * 20, "panel, pills and texts are drawn");
        NoViolations("drawing");

        Check(!Present(9).drawn && LootMenu::IsOpen(), "9 wait semaphores: not drawn");
        Check(!Present(1, ~0u).drawn, "queue of unknown family: not drawn");
        Check(!Present(1, kFamily, 2).drawn, "two swapchains in one present: not drawn");
        Check(Present().drawn, "then drawn again");

        // The GPU falls behind: at most images + 2 submits wait, then frames are skipped, not queued.
        g_device.gpuBusy = true;
        int drawn = 0;
        for (int i = 0; i < 20; ++i)
            drawn += Present().drawn ? 1 : 0;
        Check(drawn == 5, "GPU busy: 5 frame slots, then the frame goes on without the menu");
        g_device.FinishGpu();
        g_device.gpuBusy = false;
        Check(Present().drawn, "GPU ready: drawn again");
        NoViolations("GPU busy");

        CloseMenu();
        const int calls = g_device.calls;
        for (int i = 0; i < 100; ++i)
            Present();
        Check(g_device.calls == calls, "closed again: no Vulkan call");
    }

    void TestNotifications()
    {
        std::printf("repeated notifications\n");
        const std::size_t objects = g_device.OwnObjects();
        const int pipelines = g_device.Count(FakeVk::kCreateGraphicsPipelines);
        Check(OpenMenu(), "opens");
        for (int i = 0; i < 5; ++i)
        {
            ReportImages();
            Check(Present().drawn, "drawn after a repeated image notification");
        }
        std::uint32_t count = 3;
        LootOverlay_OnSwapchainImages(kDevice, kSwapchain, &count, nullptr, VK_SUCCESS);
        LootOverlay_OnSwapchainImages(kDevice, kSwapchain, nullptr, nullptr, VK_SUCCESS);
        LootOverlay_OnSwapchainImages(kDevice, reinterpret_cast<void*>(0x77), &count, nullptr, VK_SUCCESS);
        void* incomplete[3] = {};
        LootOverlay_OnSwapchainImages(kDevice, kSwapchain, &count, incomplete, 5);
        LootOverlay_OnSwapchain(kDevice, nullptr, kSwapchain);
        Check(Present().drawn && g_device.Count(FakeVk::kCreateGraphicsPipelines) == pipelines, "the renderer is kept");
        for (int i = 0; i < 3; ++i)
        {
            NewSwapchain();
            NewSwapchain();
            if (i != 1)
                ReportImages();
            Check(Present().drawn, "drawn after a repeated swapchain notification");
        }
        Check(g_device.Count(FakeVk::kCreateGraphicsPipelines) == pipelines + 3, "one new renderer per creation, however often it was reported");
        Check(g_device.OwnObjects() == objects, "nothing left behind: " + std::to_string(g_device.OwnObjects()) + " objects as before");
        ReportImages(0xA000);
        Check(Present().drawn && g_device.OwnObjects() == objects, "other images on the same swapchain: rebuilt");

        // A new device can get the address of the old one: nothing of the old one may be touched.
        const int destroyed = g_device.Count(FakeVk::kDestroyPipeline);
        VkPhysicalDeviceMemoryProperties memory{};
        LootOverlay_OnDevice(kDevice, &memory, sizeof(memory));
        LootOverlay_OnDevice(kDevice, &memory, 12);
        Check(Present().drawn, "a device notification alone changes nothing");
        NewSwapchain();
        Check(Present().drawn && g_device.Count(FakeVk::kDestroyPipeline) == destroyed, "new device: the old objects are left alone");
        CloseMenu();
        NoViolations("notifications");
    }

    void TestOutputs()
    {
        std::printf("outputs\n");
        const struct { std::uint32_t format, colorSpace; bool draws; const char* name; } outputs[] = {
            { VK_FORMAT_R8G8B8A8_UNORM, 0, true, "RGBA8" }, { VK_FORMAT_B8G8R8A8_SRGB, 0, true, "BGRA8 sRGB" }, { 64, 0, true, "10 bit SDR" },
            { 64, 1000104008, true, "HDR10" }, { 64, 1000104002, false, "scRGB" }, { 44, 1000104008, false, "8 bit HDR10" }, { 97, 0, false, "float" } };
        for (const auto& output : outputs)
        {
            NewSwapchain(SwapchainInfo(output.format, output.colorSpace));
            Check(LootOverlay::CanDraw() == output.draws, std::string(output.name) + ": can draw");
            const bool open = OpenMenu();
            Check(open == output.draws && (!open || Present().drawn), std::string(output.name) + (output.draws ? ": opens and draws" : ": the menu does not open"));
            if (!open)
                Check(!Test::Press(g_window, VK_SPACE), std::string(output.name) + ": the game keeps its keys");
            else
                CloseMenu();
        }
        VkSwapchainCreateInfoKHR info = SwapchainInfo();
        info.imageUsage = 2;
        NewSwapchain(info);
        Check(!LootOverlay::CanDraw(), "images that are no colour attachment: off");
        // The output changes while the menu is open.
        NewSwapchain();
        Check(OpenMenu() && Present().drawn, "supported again");
        NewSwapchain(SwapchainInfo(64, 1000104002));
        Check(!Present().drawn, "unsupported while open: not drawn");
        Tick();
        Check(!LootMenu::IsOpen(), "and the menu closes");
        NoViolations("outputs");
    }

    // The worker closes the menu while the present thread records a frame: that frame is not submitted, so
    // the label atlas it was filling must be filled again.
    void TestDroppedFrame()
    {
        std::printf("menu closed while a frame is recorded\n");
        const auto closeWhile = [](int fn) {
            g_device.hookFn = fn;
            g_device.hook = [] { LootMenu::Tick(++g_now, { true, true, true }); };   // a window of the game with a pointer
        };
        for (const bool first : { true, false })
        {
            const std::string name = first ? "first upload" : "upload of a new label set";
            if (first)
                NewSwapchain();
            else
                MenuLabels::Publish(std::make_shared<MenuLabels::LabelSet>(*MenuLabels::Current()));
            Check(OpenMenu(), name + ": opens");
            const int copies = g_device.submittedCopies;
            closeWhile(FakeVk::kFlushMappedMemoryRanges);
            Check(!Present().drawn && !LootMenu::IsOpen() && g_device.submittedCopies == copies, name + ": the frame is dropped");
            Check(OpenMenu(), name + ": opens again");
            const int draws = g_device.Count(FakeVk::kCmdDraw);
            for (int i = 0; i < 10; ++i)
                Check(Present().drawn, name + ": drawn");
            Check(g_device.submittedCopies == copies + 1, name + ": repeated once, in a submitted frame");
            Check(g_device.Count(FakeVk::kCmdDraw) - draws > 10 * 20, name + ": with texts");
            NoViolations(name.c_str());
            CloseMenu();
        }
    }

    // The game has one device as far as we know. Another one in the process must not disturb it.
    void TestTwoDevices()
    {
        std::printf("a second device\n");
        void* const other = reinterpret_cast<void*>(0xD8);
        void* const otherSwapchain = reinterpret_cast<void*>(0x9C);
        VkPhysicalDeviceMemoryProperties memory{};
        LootOverlay_OnDevice(kDevice, &memory, sizeof(memory));
        NewSwapchain();
        Check(OpenMenu() && Present().drawn, "the first device draws");
        const std::size_t one = g_device.OwnObjects();
        const int pipelines = g_device.Count(FakeVk::kCreateGraphicsPipelines);
        LootOverlay_OnDevice(other, &memory, sizeof(memory));
        NewSwapchain();
        const bool drawn = Present().drawn;
        Check(drawn && g_device.OwnObjects() == one, "resize after it appeared: the old renderer is freed (" + std::to_string(g_device.OwnObjects()) + " of " + std::to_string(one) + " objects)");

        const VkSwapchainCreateInfoKHR info = SwapchainInfo();
        LootOverlay_OnSwapchain(other, &info, otherSwapchain);
        Check(LootOverlay::CanDraw() && Present().drawn, "a swapchain of the second device leaves the first one alone");
        for (int i = 0; i < 4; ++i)
        {
            g_presented = otherSwapchain;
            Check(Present().drawn, "drawn on the second device");
            g_presented = kSwapchain;
            Check(Present().drawn, "and on the first one");
        }
        Check(g_device.Count(FakeVk::kCreateGraphicsPipelines) == pipelines + 2, "one renderer per device, none is built again and again");
        NoViolations("two devices");

        // After a failure every renderer is built anew, also when the next swapchain is one of the other device.
        g_device.injectFn = FakeVk::kQueueSubmit;
        g_device.inject = Inject::Error;
        Check(!Present().drawn && !LootMenu::IsOpen(), "a failed submit");
        g_device.injectFn = -1;
        g_device.inject = Inject::None;
        g_device.violations.clear();                     // the frame that failed had reset its fence
        LootOverlay_OnSwapchain(other, &info, otherSwapchain);
        Check(OpenMenu() && Present().drawn && Present().drawn, "drawn again on the first device");
        NoViolations("two devices, after a failure");
        CloseMenu();
    }

    // The layer says so right before vkDestroyDevice: nothing of ours may stay on the device, and no
    // record of it.
    void TestDeviceDestroyed()
    {
        std::printf("destroyed devices\n");
        void* const other = reinterpret_cast<void*>(0xD8);
        void* const otherSwapchain = reinterpret_cast<void*>(0x9C);
        const VkPhysicalDeviceMemoryProperties memory{};
        const VkSwapchainCreateInfoKHR info = SwapchainInfo();
        const auto report = [&] {
            LootOverlay_OnDevice(kDevice, &memory, sizeof(memory));
            NewSwapchain();
        };
        g_device.~Device();
        new (&g_device) FakeVk::Device();
        LootOverlay_OnDevice(other, &memory, sizeof(memory));   // the objects of the last test belong to dead devices
        LootOverlay_OnSwapchain(other, &info, otherSwapchain);
        report();
        g_presented = otherSwapchain;
        Check(OpenMenu() && Present().drawn, "drawn on the second device");
        const std::size_t one = g_device.OwnObjects();
        g_presented = kSwapchain;
        g_device.gpuBusy = true;
        Check(Present().drawn && Present().drawn && g_device.OwnObjects() == 2 * one, "drawn on the first one, the GPU still works on it");
        const int waits = g_device.Count(FakeVk::kWaitForFences);
        LootOverlay_OnDeviceDestroyed(kDevice);
        g_device.gpuBusy = false;
        Check(g_device.Count(FakeVk::kWaitForFences) == waits + 1 && g_device.OwnObjects() == one,
            "first device: waited for our frames, then all is freed (" + std::to_string(g_device.OwnObjects()) + " of " + std::to_string(one) + " objects left)");
        const int calls = g_device.calls;
        LootOverlay_OnDeviceDestroyed(kDevice);
        LootOverlay_OnDeviceDestroyed(nullptr);
        Check(g_device.calls == calls, "a second notice changes nothing");
        g_presented = otherSwapchain;
        Check(LootOverlay::CanDraw() && Present().drawn, "the second device still draws");
        LootOverlay_OnDeviceDestroyed(other);
        Check(g_device.OwnObjects() == 0 && !LootOverlay::CanDraw(), "second device: nothing is left, and there is nothing to draw on");
        Tick();
        Check(!LootMenu::IsOpen() && !OpenMenu(), "the menu closes and stays closed");
        g_presented = kSwapchain;
        NoViolations("destroyed devices");

        // A wait that fails: the objects may still be in use, so they are left alone. A new device can have the same handle.
        report();
        Check(OpenMenu() && Present().drawn, "a new device draws");
        g_device.injectFn = FakeVk::kWaitForFences;
        g_device.inject = Inject::Error;
        LootOverlay_OnDeviceDestroyed(kDevice);
        g_device.injectFn = -1;
        g_device.inject = Inject::None;
        const int left = g_device.calls;
        Check(g_device.OwnObjects() == one && !LootOverlay::CanDraw(), "failed wait: no object is touched, the records go");
        Tick();
        Check(!LootMenu::IsOpen(), "the menu closes");
        report();
        Check(g_device.calls == left && OpenMenu() && Present().drawn && g_device.OwnObjects() == 2 * one, "the next device with this handle has its own objects");
        CloseMenu();
        NoViolations("destroyed devices, failed wait");
    }

    std::thread g_late;
    std::atomic<int> g_lateNext{ 0 };
    std::int32_t __fastcall LateNext(void*, const VkPresentInfoKHR*)
    {
        ++g_lateNext;
        return VK_SUCCESS;
    }

    // Switched off while a second present already waits for the renderer: it must not build a new one.
    void TestSwitchedOff()
    {
        std::printf("switched off during a present\n");
        NewSwapchain();
        Check(OpenMenu() && Present().drawn, "drawn");
        static VkPresentInfoKHR info;
        static const std::uint32_t image = 0;
        info = VkPresentInfoKHR{};
        info.swapchainCount = 1;
        info.pSwapchains = &g_presented;
        info.pImageIndices = &image;
        const auto present = [] { LootOverlay_OnPresent(kQueue, kFamily, kDevice, &info, reinterpret_cast<void*>(&LateNext)); };
        const int pipelines = g_device.Count(FakeVk::kCreateGraphicsPipelines);
        const std::size_t submits = g_device.submits.size();
        g_device.hookFn = FakeVk::kBeginCommandBuffer;   // the first present has the renderer now
        g_device.hook = [] {
            g_late = std::thread([] { LootOverlay_OnPresent(kQueue, kFamily, kDevice, &info, reinterpret_cast<void*>(&LateNext)); });
            Sleep(200);                                  // it found the menu open and waits for the renderer
            NewSwapchain();
            LootMenu::Shutdown();
        };
        present();
        g_late.join();
        Check(g_lateNext == 2 && !LootMenu::IsOpen(), "both presents went on");
        Check(g_device.Count(FakeVk::kCreateGraphicsPipelines) == pipelines && g_device.submits.size() == submits, "no new renderer, no submit");
        const int calls = g_device.calls;
        present();
        Check(g_device.calls == calls, "and no Vulkan call afterwards");
        LootOverlay_OnDeviceDestroyed(kDevice);
        NoViolations("switched off");
    }

    // One failure in one function. Before it: a renderer with submitted frames. The new swapchain makes
    // the overlay free that one and build another, so every function of the list is reached.
    void FailOnce(int fn, Inject inject)
    {
        static const char* const kNames[] = { "", "error", "crash", "exception", "missing" };
        const std::string name = std::string(FakeVk::kFnNames[fn]) + " " + kNames[static_cast<int>(inject)];
        g_device.~Device();
        new (&g_device) FakeVk::Device();
        VkPhysicalDeviceMemoryProperties memory{};
        LootOverlay_OnDevice(kDevice, &memory, sizeof(memory));   // the objects of the last round belong to a dead device
        NewSwapchain();
        if (!Check(OpenMenu() && Present().drawn && Present().drawn, name + ": setup"))
            return;
        const std::size_t objects = g_device.OwnObjects();
        g_device.violations.clear();
        Test::g_log.clear();

        NewSwapchain();
        const int callsBefore = g_device.counts[fn];
        g_device.injectFn = fn;
        g_device.inject = inject;
        const Frame frame = Present();                            // checks: next once, original info, nothing changed
        Check(!frame.drawn && (inject == Inject::Missing || g_device.counts[fn] > callsBefore), name + ": the frame goes on without the menu");
        Check(!LootMenu::IsOpen() && EmbervaleLoot::State().menuOpen == 0, name + ": the menu is closed");
        Check(!Test::Press(g_window, VK_UP) && !Test::Press(g_window, VK_SPACE), name + ": the game has its keys back");
        const int calls = g_device.calls;
        for (int i = 0; i < 3; ++i)
            Present();
        Check(!OpenMenu() && !Present().drawn && g_device.calls == calls, name + ": off, no further Vulkan call");
        Check(Test::LogCount("[Loot] overlay") == 1, name + ": one log line");

        g_device.inject = Inject::None;
        g_device.injectFn = -1;
        NewSwapchain();
        Check(OpenMenu() && Present().drawn && Present().drawn, name + ": works again on the next swapchain");
        // What a function that crashed or a wait that failed was holding is left alone on purpose.
        if (inject != Inject::Crash && inject != Inject::Throw && fn != FakeVk::kWaitForFences && fn != FakeVk::kQueueWaitIdle)
            Check(g_device.OwnObjects() == objects, name + ": nothing left behind (" + std::to_string(g_device.OwnObjects()) + " of " + std::to_string(objects) + ")");
        NoViolations(name.c_str());
        CloseMenu();
    }

    void TestFailures()
    {
        std::printf("failures\n");
        int errors = 0, crashes = 0, missing = 0;
        for (int fn = 0; fn < FakeVk::kFnCount; ++fn)
        {
            if (FakeVk::CanFail(fn))
            {
                FailOnce(fn, Inject::Error);
                ++errors;
            }
            FailOnce(fn, Inject::Crash);
            ++crashes;
            FailOnce(fn, Inject::Missing);
            ++missing;
        }
        FailOnce(FakeVk::kQueueSubmit, Inject::Throw);
        std::printf("  %d functions: %d returned an error, %d crashed, %d were missing\n", FakeVk::kFnCount, errors, crashes, missing);
    }
}

int main()
{
    g_window = Test::CreateHiddenGameWindow();
    if (!Check(FakeVk::InstallLoader(&FakeVk::Resolve), "the fake vulkan-1.dll is the only one") || !Check(g_window != nullptr && !IsWindowVisible(g_window), "hidden window"))
        return Test::Finish("overlay_test");
    EmbervaleLoot::MenuState& state = EmbervaleLoot::State();
    state.playerKnown = 1;
    state.availableMask = 0xF;
    LootConfig::MenuConfig config;
    config.menuVk = VK_F9;
    LootMenu::Initialize(&Test::Log, config, GetTickCount());
    Check(!LootOverlay::CanDraw() && !OpenMenu(), "no layer: the menu does not open");
    TestClosed();
    TestDrawing();
    TestNotifications();
    TestOutputs();
    TestDroppedFrame();
    TestTwoDevices();
    TestDeviceDestroyed();
    TestFailures();
    TestSwitchedOff();                                   // switches the menu off for good
    return Test::Finish("overlay_test");
}
