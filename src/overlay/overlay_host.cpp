#include "overlay/overlay_host.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "menu/loot_menu.h"
#include "overlay/device_api.h"
#include "overlay/gpu_menu.h"
#include "overlay/output_color.h"

// The structure (swapchain records, frame slots with fences, one semaphore per image) follows
// src/dllmain.cpp of Enshrouded Minimap Plus, commit 0c9796b (MIT).

namespace LootOverlay
{
    namespace
    {
        using namespace LootVk;

        constexpr std::uint32_t kMaxWaitSemaphores = 8;
        constexpr std::uint32_t kMaxImages = 14;            // + 2 = the slot limit of MenuRenderer
        constexpr std::uint32_t kMinFrameSlots = 4;
        constexpr std::uint32_t kUnknownFamily = ~0u;       // the layer never saw this queue
        constexpr std::uint64_t kIdleTimeoutNs = 1000000000ull;

        // ---------------------------------------------------------------- what the layer reported

        struct Swapchain
        {
            void* handle = nullptr;
            void* device = nullptr;
            std::uint32_t generation = 0;                   // new with every creation, also on a reused handle
            LootColor::Output output = LootColor::Output::Off;
            std::uint32_t format = 0, width = 0, height = 0;
            std::vector<void*> images;                      // empty: ask Vulkan
        };

        std::mutex g_recordMutex;                           // the records and the pending log lines
        std::vector<Swapchain> g_swapchains;                // newest last
        std::uint32_t g_generation = 0;
        std::uint32_t g_failedGeneration = 0;               // nothing is drawn while this is the newest one
        struct Device
        {
            void* handle = nullptr;
            std::uint32_t epoch = 0;                        // ++ with every report: a new device can get the handle of a dead one
            VkPhysicalDeviceMemoryProperties memoryProperties;
        };
        std::vector<Device> g_devices;                      // until LootOverlay_OnDeviceDestroyed
        std::vector<std::string> g_pendingLog;

        void RememberSwapchain(void* device, const VkSwapchainCreateInfoKHR& info, void* handle)
        {
            Swapchain record;
            record.handle = handle;
            record.device = device;
            record.output = (info.imageUsage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0
                ? LootColor::Classify(true, info.imageFormat, info.imageColorSpace) : LootColor::Output::Off;
            record.format = info.imageFormat;
            record.width = info.imageExtent.width;
            record.height = info.imageExtent.height;

            std::lock_guard<std::mutex> lock(g_recordMutex);
            record.generation = ++g_generation;
            g_swapchains.erase(std::remove_if(g_swapchains.begin(), g_swapchains.end(), [&](const Swapchain& known) {
                return known.handle == handle || known.handle == info.oldSwapchain;
            }), g_swapchains.end());
            g_swapchains.push_back(std::move(record));
        }

        void RememberImages(void* handle, const std::uint32_t* count, void* const* images)
        {
            if (count == nullptr || images == nullptr || *count == 0 || *count > kMaxImages)
                return;
            std::lock_guard<std::mutex> lock(g_recordMutex);
            for (Swapchain& known : g_swapchains)
                if (known.handle == handle)
                    known.images.assign(images, images + *count);
        }

        bool FindSwapchain(void* handle, Swapchain& out)
        {
            std::lock_guard<std::mutex> lock(g_recordMutex);
            for (const Swapchain& known : g_swapchains)
                if (known.handle == handle)
                {
                    out = known;
                    return true;
                }
            return false;
        }

        void RememberDevice(void* handle, const VkPhysicalDeviceMemoryProperties& memoryProperties)
        {
            std::lock_guard<std::mutex> lock(g_recordMutex);
            auto known = std::find_if(g_devices.begin(), g_devices.end(), [&](const Device& device) { return device.handle == handle; });
            if (known == g_devices.end())
                known = g_devices.insert(known, Device{ handle, 0, {} });
            ++known->epoch;
            known->memoryProperties = memoryProperties;
        }

        // Epoch 0 and no memory properties for a device the layer did not report.
        Device FindDevice(void* handle)
        {
            std::lock_guard<std::mutex> lock(g_recordMutex);
            for (const Device& known : g_devices)
                if (known.handle == handle)
                    return known;
            Device unknown;
            unknown.handle = handle;
            return unknown;
        }

        // ---------------------------------------------------------------- renderer (present thread)

        struct Renderer
        {
            LootGpu::DeviceApi api;
            void* device = nullptr;
            void* swapchain = nullptr;
            void* queue = nullptr;
            std::uint32_t family = 0, generation = 0, deviceEpoch = 0;
            std::vector<void*> images, views, framebuffers, signalSemaphores;    // one per swapchain image
            void* commandPool = nullptr;
            void* renderPass = nullptr;
            struct Slot { void* commandBuffer = nullptr; void* fence = nullptr; bool submitted = false; };
            std::vector<Slot> slots;                        // used strictly in turn: the next one is the oldest
            std::size_t nextSlot = 0;
            LootGpu::MenuRenderer menu;
            LootMenu::MenuFrame frame;
            std::uint32_t width = 0, height = 0;
            bool failed = false;                            // a call on it failed: build a new one
        };

        std::mutex g_renderMutex;
        std::vector<std::unique_ptr<Renderer>> g_renderers; // at most one per device

        // Thrown by Require, caught in DrawCatching together with every other exception.
        struct Failure { const char* what; std::int32_t result; };

        void Require(std::int32_t result, const char* what)
        {
            if (result != VK_SUCCESS)
                throw Failure{ what, result };
        }

        void DestroyObjects(Renderer& r)
        {
            r.menu.Destroy();
            for (const Renderer::Slot& slot : r.slots)
                if (slot.fence != nullptr)
                    r.api.destroyFence(r.device, slot.fence, nullptr);
            for (void* semaphore : r.signalSemaphores)
                r.api.destroySemaphore(r.device, semaphore, nullptr);
            for (void* framebuffer : r.framebuffers)
                r.api.destroyFramebuffer(r.device, framebuffer, nullptr);
            for (void* view : r.views)
                r.api.destroyImageView(r.device, view, nullptr);
            if (r.renderPass != nullptr)
                r.api.destroyRenderPass(r.device, r.renderPass, nullptr);
            if (r.commandPool != nullptr)
                r.api.destroyCommandPool(r.device, r.commandPool, nullptr);
        }

        std::vector<std::unique_ptr<Renderer>>::iterator RendererOf(void* device)
        {
            return std::find_if(g_renderers.begin(), g_renderers.end(), [&](const auto& renderer) { return renderer->device == device; });
        }

        // Frees the renderer of an earlier swapchain of this device. Only our own work is waited for, on
        // the queue the caller of vkQueuePresentKHR owns right now; vkDeviceWaitIdle would need every
        // queue of the game. If the wait fails or the device is gone, the objects are left alone.
        void Retire(void* queue, const Device& device)
        {
            const auto found = RendererOf(device.handle);
            if (found == g_renderers.end())
                return;
            const std::unique_ptr<Renderer> old = std::move(*found);
            g_renderers.erase(found);
            if (old->deviceEpoch != device.epoch)
                return;
            std::vector<void*> fences;
            for (const Renderer::Slot& slot : old->slots)
                if (slot.submitted)
                    fences.push_back(slot.fence);
            if (!fences.empty())
            {
                Require(old->api.waitForFences(old->device, static_cast<std::uint32_t>(fences.size()), fences.data(), 1, kIdleTimeoutNs), "vkWaitForFences");
                Require(old->api.queueWaitIdle(queue), "vkQueueWaitIdle");   // the presents that wait on our semaphores
            }
            DestroyObjects(*old);
        }

        // The game destroys the device right after this. Everything of ours on it goes first, then the
        // records: the driver may give the handles to new objects.
        void ForgetDevice(void* handle)
        {
            {
                std::lock_guard<std::mutex> lock(g_renderMutex);
                const auto found = RendererOf(handle);
                if (found != g_renderers.end())
                {
                    try { Retire((*found)->queue, FindDevice(handle)); }
                    catch (...) {}                          // the objects are left alone
                }
            }
            std::lock_guard<std::mutex> lock(g_recordMutex);
            g_swapchains.erase(std::remove_if(g_swapchains.begin(), g_swapchains.end(),
                [&](const Swapchain& known) { return known.device == handle; }), g_swapchains.end());
            g_devices.erase(std::remove_if(g_devices.begin(), g_devices.end(),
                [&](const Device& known) { return known.handle == handle; }), g_devices.end());
        }

        void* CreateRenderPass(const Renderer& r, std::uint32_t format)
        {
            VkAttachmentDescription color{};                // LOAD, STORE, PRESENT_SRC in and out
            color.format = format;
            VkAttachmentReference reference{};
            VkSubpassDescription subpass{};
            subpass.colorAttachmentCount = 1;
            subpass.pColorAttachments = &reference;
            VkRenderPassCreateInfo info{};
            info.attachmentCount = 1;
            info.pAttachments = &color;
            info.subpassCount = 1;
            info.pSubpasses = &subpass;
            void* renderPass = nullptr;
            Require(r.api.createRenderPass(r.device, &info, nullptr, &renderPass), "vkCreateRenderPass");
            return renderPass;
        }

        void CreateObjects(Renderer& r, const Swapchain& target, const Device& device)
        {
            if (target.images.empty())
            {
                std::uint32_t count = 0;
                Require(r.api.getSwapchainImages(r.device, r.swapchain, &count, nullptr), "vkGetSwapchainImagesKHR");
                if (count == 0 || count > kMaxImages)
                    throw Failure{ "number of swapchain images", static_cast<std::int32_t>(count) };
                r.images.resize(count);
                Require(r.api.getSwapchainImages(r.device, r.swapchain, &count, r.images.data()), "vkGetSwapchainImagesKHR");
            }
            else
                r.images = target.images;

            VkCommandPoolCreateInfo poolInfo{};
            poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            poolInfo.queueFamilyIndex = r.family;
            Require(r.api.createCommandPool(r.device, &poolInfo, nullptr, &r.commandPool), "vkCreateCommandPool");
            r.renderPass = CreateRenderPass(r, target.format);

            for (void* image : r.images)
            {
                VkImageViewCreateInfo viewInfo{};
                viewInfo.image = image;
                viewInfo.format = target.format;
                void* view = nullptr;
                Require(r.api.createImageView(r.device, &viewInfo, nullptr, &view), "vkCreateImageView");
                r.views.push_back(view);

                VkFramebufferCreateInfo framebufferInfo{};
                framebufferInfo.renderPass = r.renderPass;
                framebufferInfo.attachmentCount = 1;
                framebufferInfo.pAttachments = &view;
                framebufferInfo.width = r.width;
                framebufferInfo.height = r.height;
                framebufferInfo.layers = 1;
                void* framebuffer = nullptr;
                Require(r.api.createFramebuffer(r.device, &framebufferInfo, nullptr, &framebuffer), "vkCreateFramebuffer");
                r.framebuffers.push_back(framebuffer);

                // Per image: an image is presented again only after it was acquired again, so the
                // earlier present has consumed this semaphore before it is signaled the next time.
                const VkSemaphoreCreateInfo semaphoreInfo{};
                void* semaphore = nullptr;
                Require(r.api.createSemaphore(r.device, &semaphoreInfo, nullptr, &semaphore), "vkCreateSemaphore");
                r.signalSemaphores.push_back(semaphore);
            }

            // Two more slots than images: at most that many of our submits can wait, then a frame is skipped.
            r.slots.resize((std::max)(kMinFrameSlots, static_cast<std::uint32_t>(r.images.size()) + 2));
            std::vector<void*> commandBuffers(r.slots.size());
            VkCommandBufferAllocateInfo allocateInfo{};
            allocateInfo.commandPool = r.commandPool;
            allocateInfo.commandBufferCount = static_cast<std::uint32_t>(commandBuffers.size());
            Require(r.api.allocateCommandBuffers(r.device, &allocateInfo, commandBuffers.data()), "vkAllocateCommandBuffers");
            for (std::size_t i = 0; i < r.slots.size(); ++i)
            {
                r.slots[i].commandBuffer = commandBuffers[i];
                VkFenceCreateInfo fenceInfo{};
                fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
                Require(r.api.createFence(r.device, &fenceInfo, nullptr, &r.slots[i].fence), "vkCreateFence");
            }

            LootGpu::TargetInfo info;
            info.device = r.device;
            info.renderPass = r.renderPass;
            info.colorFormat = target.format;
            info.hdr10 = target.output == LootColor::Output::Hdr10;
            info.width = r.width;
            info.height = r.height;
            info.frameSlots = static_cast<std::uint32_t>(r.slots.size());
            info.memoryProperties = device.memoryProperties;
            if (!r.menu.Create(r.api, info))
                throw std::string(r.menu.Error());
        }

        Renderer& Build(const Swapchain& target, void* queue, std::uint32_t family)
        {
            const Device device = FindDevice(target.device);
            Retire(queue, device);
            g_renderers.reserve(g_renderers.size() + 1);    // nothing may throw once the objects exist
            // The game presents, so the Vulkan loader is there. Its functions run through every layer.
            const HMODULE loader = GetModuleHandleW(L"vulkan-1.dll");
            const auto getDeviceProcAddr = loader != nullptr
                ? reinterpret_cast<PFN_GetDeviceProcAddr>(GetProcAddress(loader, "vkGetDeviceProcAddr")) : nullptr;
            if (getDeviceProcAddr == nullptr)
                throw Failure{ "vkGetDeviceProcAddr is missing", 0 };

            auto renderer = std::make_unique<Renderer>();
            const char* missing = nullptr;
            if (!LootGpu::LoadDeviceApi(renderer->api, target.device, getDeviceProcAddr, &missing))
                throw Failure{ missing, 0 };
            renderer->device = target.device;
            renderer->swapchain = target.handle;
            renderer->queue = queue;
            renderer->family = family;
            renderer->generation = target.generation;
            renderer->deviceEpoch = device.epoch;
            renderer->width = target.width;
            renderer->height = target.height;
            try { CreateObjects(*renderer, target, device); }
            catch (...)
            {
                DestroyObjects(*renderer);                  // nothing of it reached a queue yet
                throw;
            }
            g_renderers.push_back(std::move(renderer));
            return *g_renderers.back();
        }

        bool Record(Renderer& r, std::size_t slotIndex, std::uint32_t imageIndex, std::uint32_t now)
        {
            void* const cmd = r.slots[slotIndex].commandBuffer;
            VkCommandBufferBeginInfo beginInfo{};
            beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            Require(r.api.beginCommandBuffer(cmd, &beginInfo), "vkBeginCommandBuffer");
            if (!r.menu.RecordUploads(cmd, static_cast<std::uint32_t>(slotIndex)))
                throw std::string(r.menu.Error());

            LootMenu::MenuViewport viewport;
            viewport.width = r.width;
            viewport.height = r.height;
            viewport.labels = r.menu.UploadedLabels();
            viewport.nowMs = now;
            const bool draw = LootMenu::BuildMenuFrame(viewport, r.frame);

            VkRenderPassBeginInfo passInfo{};
            passInfo.renderPass = r.renderPass;
            passInfo.framebuffer = r.framebuffers[imageIndex];
            passInfo.renderArea.extent.width = r.width;
            passInfo.renderArea.extent.height = r.height;
            r.api.cmdBeginRenderPass(cmd, &passInfo, 0);
            if (draw)
                r.menu.RecordDraw(cmd, r.frame);
            r.api.cmdEndRenderPass(cmd);
            Require(r.api.endCommandBuffer(cmd), "vkEndCommandBuffer");
            return draw;
        }

        // True: submitted, and `semaphore` is the one the present has to wait on.
        bool Draw(void* queue, std::uint32_t family, const VkPresentInfoKHR& present, void*& semaphore)
        {
            const std::uint32_t now = GetTickCount();
            if (!LootMenu::Pump(now))
                return false;                               // a key or the window closed the menu
            if (present.waitSemaphoreCount > kMaxWaitSemaphores || present.swapchainCount != 1 || family == kUnknownFamily)
                return false;

            std::lock_guard<std::mutex> lock(g_renderMutex);
            if (!LootMenu::IsOpen())
                return false;                               // closed or switched off while this present waited
            Swapchain target;
            if (!FindSwapchain(present.pSwapchains[0], target) || target.output == LootColor::Output::Off)
                return false;
            const auto fits = [&](const Renderer& r) {
                return !r.failed && r.swapchain == target.handle && r.generation == target.generation && r.queue == queue && r.family == family &&
                    (target.images.empty() || r.images == target.images);
            };
            const auto existing = RendererOf(target.device);
            Renderer& r = existing != g_renderers.end() && fits(**existing) ? **existing : Build(target, queue, family);
            const std::uint32_t imageIndex = present.pImageIndices[0];
            if (imageIndex >= r.images.size())
                throw Failure{ "image index", static_cast<std::int32_t>(imageIndex) };
            Renderer::Slot& slot = r.slots[r.nextSlot];
            const std::int32_t status = r.api.getFenceStatus(r.device, slot.fence);
            if (status == VK_NOT_READY)
                return false;                               // the GPU is behind: skip this frame
            Require(status, "vkGetFenceStatus");
            slot.submitted = false;

            if (!Record(r, r.nextSlot, imageIndex, now))
                return false;                               // closed meanwhile
            Require(r.api.resetFences(r.device, 1, &slot.fence), "vkResetFences");

            std::uint32_t waitStages[kMaxWaitSemaphores];
            std::fill(std::begin(waitStages), std::end(waitStages), VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
            void* const commandBuffer = slot.commandBuffer;
            void* const signal = r.signalSemaphores[imageIndex];
            VkSubmitInfo submit{};
            submit.waitSemaphoreCount = present.waitSemaphoreCount;
            submit.pWaitSemaphores = present.pWaitSemaphores;
            submit.pWaitDstStageMask = waitStages;
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &commandBuffer;
            submit.signalSemaphoreCount = 1;
            submit.pSignalSemaphores = &signal;
            Require(r.api.queueSubmit(queue, 1, &submit, slot.fence), "vkQueueSubmit");
            slot.submitted = true;
            r.menu.UploadsSubmitted();
            r.nextSlot = (r.nextSlot + 1) % r.slots.size();
            LootMenu::NoteDrawn(now);
            semaphore = signal;
            return true;
        }

        void SwitchOff(const std::string& reason)
        {
            LootMenu::CloseAfterError();
            {
                std::lock_guard<std::mutex> lock(g_renderMutex);
                for (const auto& renderer : g_renderers)
                    renderer->failed = true;
            }
            std::lock_guard<std::mutex> lock(g_recordMutex);
            g_failedGeneration = g_generation;
            g_pendingLog.push_back("[Loot] overlay | off until the next swapchain, menu closed: " + reason);
        }

        // Nothing may leave this function: the game's present has to go on. Access violations of a
        // driver land in catch (...) too, because loot_mod.dll is built with /EHa.
        bool DrawCatching(void* queue, std::uint32_t family, const VkPresentInfoKHR& present, void*& semaphore)
        {
            try
            {
                try { return Draw(queue, family, present, semaphore); }
                catch (const Failure& failure) { SwitchOff(std::string(failure.what) + " (" + std::to_string(failure.result) + ")"); }
                catch (const std::string& reason) { SwitchOff(reason); }
                catch (...) { SwitchOff("exception"); }
            }
            catch (...) {}                                  // no memory for the log line
            return false;
        }
    }

    bool CanDraw()
    {
        std::lock_guard<std::mutex> lock(g_recordMutex);
        return !g_swapchains.empty() && g_swapchains.back().output != LootColor::Output::Off && g_failedGeneration != g_generation;
    }

    void FlushLog(void (*log)(const char*))
    {
        std::vector<std::string> lines;
        {
            std::lock_guard<std::mutex> lock(g_recordMutex);
            lines.swap(g_pendingLog);
        }
        for (const std::string& line : lines)
            log(line.c_str());
    }
}

// ==================================================================== exports for loot_layer.dll

extern "C" __declspec(dllexport) std::int32_t LootOverlay_OnPresent(
    void* queue, std::uint32_t family, void* /*device*/, const void* presentInfo, void* nextPresent)
{
    const auto next = reinterpret_cast<LootVk::PFN_QueuePresentKHR>(nextPresent);
    const auto* const present = static_cast<const LootVk::VkPresentInfoKHR*>(presentInfo);
    if (!LootMenu::IsOpen())
        return next(queue, present);

    void* semaphore = nullptr;
    if (present == nullptr || !LootOverlay::DrawCatching(queue, family, *present, semaphore))
        return next(queue, present);
    LootVk::VkPresentInfoKHR adjusted = *present;
    adjusted.waitSemaphoreCount = 1;
    adjusted.pWaitSemaphores = &semaphore;
    return next(queue, &adjusted);
}

extern "C" __declspec(dllexport) void LootOverlay_OnSwapchain(void* device, const void* createInfo, void* swapchain)
{
    if (createInfo == nullptr || swapchain == nullptr)
        return;
    try { LootOverlay::RememberSwapchain(device, *static_cast<const LootVk::VkSwapchainCreateInfoKHR*>(createInfo), swapchain); }
    catch (...) {}
}

extern "C" __declspec(dllexport) void LootOverlay_OnSwapchainImages(
    void* /*device*/, void* swapchain, std::uint32_t* count, void* images, std::int32_t result)
{
    if (result != LootVk::VK_SUCCESS)
        return;
    try { LootOverlay::RememberImages(swapchain, count, static_cast<void* const*>(images)); }
    catch (...) {}
}

extern "C" __declspec(dllexport) void LootOverlay_OnDevice(void* device, const void* memoryProperties, std::uint32_t size)
{
    if (memoryProperties == nullptr || size != sizeof(LootVk::VkPhysicalDeviceMemoryProperties))
        return;
    try { LootOverlay::RememberDevice(device, *static_cast<const LootVk::VkPhysicalDeviceMemoryProperties*>(memoryProperties)); }
    catch (...) {}
}

// Optional (newer loot_layer.dll): right before vkDestroyDevice.
extern "C" __declspec(dllexport) void LootOverlay_OnDeviceDestroyed(void* device)
{
    if (device == nullptr)
        return;
    try { LootOverlay::ForgetDevice(device); }
    catch (...) {}
}
