#pragma once

// A Vulkan device without a GPU. It counts every call, keeps every object, checks the rules the
// overlay depends on (semaphores, fences, command buffers, lifetimes, the layout of a sampled image), and
// can make any function fail, crash or be missing.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include "overlay/device_api.h"

namespace FakeVk
{
    using namespace LootVk;

    enum Fn : int
    {
#define X(member, name) k##name,
        LOOT_DEVICE_FUNCTIONS(X)
#undef X
        kFnCount
    };
    inline const char* const kFnNames[] = {
#define X(member, name) "vk" #name,
        LOOT_DEVICE_FUNCTIONS(X)
#undef X
    };

    enum class Inject { None, Error, Crash, Throw, Missing };

    struct Object
    {
        int kind = 0;                                // the Fn that made it; -1 = an object of the game
        bool signaled = false;                       // semaphores and fences
        bool pending = false;                        // fences and command buffers: the GPU still uses it
        std::vector<char> bytes;                     // memory
        std::vector<void*> held;                     // fences: the command buffers of the submit; views: the image
        std::uint32_t layout = VK_IMAGE_LAYOUT_UNDEFINED;   // images: after everything submitted so far
    };

    // What a command buffer does to images. It counts only when it is submitted.
    struct Recording
    {
        std::vector<VkImageMemoryBarrier> barriers;
        int copies = 0;
        void* set = nullptr;                         // bound descriptor set
        std::vector<void*> sampled;                  // images that a draw reads
    };

    struct Device
    {
        int counts[kFnCount] = {};
        int calls = 0, resolverCalls = 0;
        std::map<void*, Object> live;
        std::uintptr_t nextHandle = 0x10000;
        std::vector<std::string> violations;
        Inject inject = Inject::None;
        int injectFn = -1;
        bool gpuBusy = false;                        // submits do not finish
        std::uint32_t swapchainImages = 3;
        struct Submit { std::vector<void*> waits; void* signal; };
        std::vector<Submit> submits;
        std::uint32_t poolFamily = 0;
        VkAttachmentDescription attachment;
        std::map<void*, Recording> recordings;       // by command buffer
        std::map<void*, void*> setImages;            // descriptor set -> image
        int submittedCopies = 0;
        int hookFn = -1;                             // the next call of this function runs `hook` once
        void (*hook)() = nullptr;

        void Violation(const std::string& text) { violations.push_back(text); }

        void* New(int kind)
        {
            void* const handle = reinterpret_cast<void*>(nextHandle += 16);
            live[handle].kind = kind;
            return handle;
        }
        Object* Get(void* handle, int kind, const char* where)
        {
            const auto found = live.find(handle);
            if (found == live.end() || (found->second.kind != kind && found->second.kind != -1))
            {
                Violation(std::string(where) + ": not a live object of this kind");
                return nullptr;
            }
            return &found->second;
        }
        void Delete(void* handle, int kind)
        {
            const Object* const object = Get(handle, kind, kFnNames[kind + 1]);
            if (object != nullptr && object->pending)
                Violation(std::string(kFnNames[kind + 1]) + ": still in use");
            live.erase(handle);
        }
        void* GameSemaphore()
        {
            void* const handle = New(-1);
            live[handle].signaled = true;
            return handle;
        }
        // A wait operation of a submit or a present.
        void Wait(void* semaphore, const char* where)
        {
            Object* const object = Get(semaphore, kCreateSemaphore, where);
            if (object == nullptr)
                return;
            if (!object->signaled)
                Violation(std::string(where) + ": waits on a semaphore nobody signals");
            object->signaled = false;
        }
        void FinishGpu()
        {
            for (auto& entry : live)
                if (entry.second.pending)
                {
                    entry.second.pending = false;
                    entry.second.signaled = entry.second.kind == kCreateFence;
                }
        }
        std::size_t OwnObjects() const
        {
            std::size_t count = 0;
            for (const auto& entry : live)
                count += entry.second.kind != -1 ? 1 : 0;
            return count;
        }
        int Count(Fn fn) const { return counts[fn]; }
    };
    inline Device g_device;

    // False: the call fails.
    inline bool Enter(int fn)
    {
        ++g_device.counts[fn];
        ++g_device.calls;
        if (g_device.hookFn == fn)
        {
            g_device.hookFn = -1;
            g_device.hook();
        }
        if (g_device.injectFn != fn)
            return true;
        if (g_device.inject == Inject::Crash)
            *reinterpret_cast<volatile int*>(static_cast<std::uintptr_t>(fn)) = 1;   // access violation, as in a driver
        if (g_device.inject == Inject::Throw)
            throw std::runtime_error("driver");
        return g_device.inject != Inject::Error;
    }

    template <int F> struct Tag {};

    // Everything without its own rule: nothing happens.
    template <int F, typename... A>
    std::int32_t Behave(Tag<F>, A...) { return VK_SUCCESS; }
    template <int F, typename Info>
    std::int32_t Behave(Tag<F>, void*, const Info* info, const void*, void** out)
    {
        static_assert(std::is_class_v<Info>, "create function");
        *out = g_device.New(F);
        if constexpr (F == kCreateFence)
            g_device.live[*out].signaled = (info->flags & VK_FENCE_CREATE_SIGNALED_BIT) != 0;
        if constexpr (F == kCreateCommandPool)
            g_device.poolFamily = info->queueFamilyIndex;
        if constexpr (F == kCreateRenderPass)
            g_device.attachment = *info->pAttachments;
        if constexpr (F == kAllocateMemory)
            g_device.live[*out].bytes.resize(static_cast<std::size_t>(info->allocationSize));
        if constexpr (F == kCreateImageView)
            g_device.live[*out].held = { info->image };
        if constexpr (F == kCreateFramebuffer)
            g_device.Get(*info->pAttachments, kCreateImageView, "vkCreateFramebuffer");
        return VK_SUCCESS;
    }
    // Destroy functions stand right behind their create function in LOOT_DEVICE_FUNCTIONS.
    template <int F>
    std::int32_t Behave(Tag<F>, void*, void* handle, const void*)
    {
        g_device.Delete(handle, F - 1);
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kCreateGraphicsPipelines>, void*, void*, std::uint32_t, const VkGraphicsPipelineCreateInfo*, const void*, void** out)
    {
        *out = g_device.New(kCreateGraphicsPipelines);
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kGetBufferMemoryRequirements>, void*, void*, VkMemoryRequirements* out)
    {
        *out = VkMemoryRequirements{ 2048u * 1024u * 4u, 256, 0xFFFFFFFFu };
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kGetImageMemoryRequirements>, void*, void*, VkMemoryRequirements* out)
    {
        *out = VkMemoryRequirements{ 4096, 256, 0xFFFFFFFFu };
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kMapMemory>, void*, void* memory, std::uint64_t, std::uint64_t, std::uint32_t, void** out)
    {
        Object* const object = g_device.Get(memory, kAllocateMemory, "vkMapMemory");
        *out = object != nullptr ? object->bytes.data() : nullptr;
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kAllocateDescriptorSets>, void*, const VkDescriptorSetAllocateInfo*, void** out)
    {
        *out = reinterpret_cast<void*>(g_device.nextHandle += 16);
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kUpdateDescriptorSets>, void*, std::uint32_t count, const VkWriteDescriptorSet* writes, std::uint32_t, const void*)
    {
        for (std::uint32_t i = 0; i < count; ++i)
            if (const Object* const view = g_device.Get(writes[i].pImageInfo->imageView, kCreateImageView, "vkUpdateDescriptorSets"))
                g_device.setImages[writes[i].dstSet] = view->held[0];
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kCmdPipelineBarrier>, void* cmd, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, const void*, std::uint32_t,
        const VkBufferMemoryBarrier*, std::uint32_t count, const VkImageMemoryBarrier* barriers)
    {
        std::vector<VkImageMemoryBarrier>& known = g_device.recordings[cmd].barriers;
        known.insert(known.end(), barriers, barriers + count);
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kCmdCopyBufferToImage>, void* cmd, void*, void*, std::uint32_t, std::uint32_t, const VkBufferImageCopy*)
    {
        ++g_device.recordings[cmd].copies;
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kCmdBindDescriptorSets>, void* cmd, std::uint32_t, void*, std::uint32_t, std::uint32_t, void* const* sets, std::uint32_t, const std::uint32_t*)
    {
        g_device.recordings[cmd].set = sets[0];
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kCmdDraw>, void* cmd, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t)
    {
        Recording& recording = g_device.recordings[cmd];
        recording.sampled.push_back(g_device.setImages[recording.set]);
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kAllocateCommandBuffers>, void*, const VkCommandBufferAllocateInfo* info, void** out)
    {
        for (std::uint32_t i = 0; i < info->commandBufferCount; ++i)
            out[i] = reinterpret_cast<void*>(g_device.nextHandle += 16);
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kBeginCommandBuffer>, void* cmd, const VkCommandBufferBeginInfo*)
    {
        for (const auto& entry : g_device.live)
            if (entry.second.kind == kCreateFence && entry.second.pending)
                for (void* held : entry.second.held)
                    if (held == cmd)
                        g_device.Violation("vkBeginCommandBuffer: the GPU still uses it");
        g_device.recordings[cmd] = Recording{};
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kGetFenceStatus>, void*, void* fence)
    {
        const Object* const object = g_device.Get(fence, kCreateFence, "vkGetFenceStatus");
        return object != nullptr && object->signaled ? VK_SUCCESS : VK_NOT_READY;
    }
    inline std::int32_t Behave(Tag<kResetFences>, void*, std::uint32_t count, void* const* fences)
    {
        for (std::uint32_t i = 0; i < count; ++i)
            if (Object* const object = g_device.Get(fences[i], kCreateFence, "vkResetFences"))
            {
                if (object->pending)
                    g_device.Violation("vkResetFences: still in use");
                object->signaled = false;
            }
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kWaitForFences>, void*, std::uint32_t count, void* const* fences, std::uint32_t, std::uint64_t)
    {
        for (std::uint32_t i = 0; i < count; ++i)
            if (Object* const object = g_device.Get(fences[i], kCreateFence, "vkWaitForFences"))
                if (!object->signaled && !object->pending)
                    g_device.Violation("vkWaitForFences: a fence nobody signals");
        g_device.FinishGpu();
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kQueueWaitIdle>, void*)
    {
        g_device.FinishGpu();
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kQueueSubmit>, void*, std::uint32_t count, const VkSubmitInfo* info, void* fence)
    {
        if (count != 1 || info->commandBufferCount != 1 || info->signalSemaphoreCount != 1)
            g_device.Violation("vkQueueSubmit: one submit, one command buffer and one signal expected");
        std::vector<void*> waits;
        for (std::uint32_t i = 0; i < info->waitSemaphoreCount; ++i)
        {
            if (info->pWaitDstStageMask[i] != VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT)
                g_device.Violation("vkQueueSubmit: wait stage");
            g_device.Wait(info->pWaitSemaphores[i], "vkQueueSubmit");
            waits.push_back(info->pWaitSemaphores[i]);
        }
        void* const signal = const_cast<void*>(info->pSignalSemaphores[0]);
        if (Object* const object = g_device.Get(signal, kCreateSemaphore, "vkQueueSubmit"))
        {
            if (object->signaled)
                g_device.Violation("vkQueueSubmit: signals a semaphore that is still signaled");
            object->signaled = true;
        }
        if (Object* const object = g_device.Get(fence, kCreateFence, "vkQueueSubmit"))
        {
            if (object->signaled || object->pending)
                g_device.Violation("vkQueueSubmit: the fence was not reset");
            object->held = { info->pCommandBuffers[0] };
            object->pending = g_device.gpuBusy;
            object->signaled = !g_device.gpuBusy;
        }
        const Recording& recording = g_device.recordings[info->pCommandBuffers[0]];
        for (const VkImageMemoryBarrier& barrier : recording.barriers)
            if (Object* const image = g_device.Get(barrier.image, kCreateImage, "vkCmdPipelineBarrier"))
            {
                if (barrier.oldLayout != VK_IMAGE_LAYOUT_UNDEFINED && barrier.oldLayout != image->layout)
                    g_device.Violation("vkCmdPipelineBarrier: the image is not in the old layout");
                image->layout = barrier.newLayout;
            }
        for (void* sampled : recording.sampled)
            if (const Object* const image = g_device.Get(sampled, kCreateImage, "vkCmdDraw"); image != nullptr && image->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                g_device.Violation("vkCmdDraw: samples an image that was never written");
                break;
            }
        g_device.submittedCopies += recording.copies;
        g_device.submits.push_back({ waits, signal });
        return VK_SUCCESS;
    }
    inline std::int32_t Behave(Tag<kGetSwapchainImagesKHR>, void*, void*, std::uint32_t* count, void** images)
    {
        for (std::uint32_t i = 0; images != nullptr && i < *count; ++i)
            images[i] = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x9000 + i));
        *count = g_device.swapchainImages;
        return VK_SUCCESS;
    }

    template <int F, typename T> struct Thunk;
    template <int F, typename R, typename... A>
    struct Thunk<F, R (*)(A...)>
    {
        static constexpr bool kCanFail = !std::is_void_v<R>;
        static R Call(A... a)
        {
            const bool ok = Enter(F);
            if constexpr (kCanFail)
                return ok ? Behave(Tag<F>{}, a...) : VK_ERROR_DEVICE_LOST;
            else
                Behave(Tag<F>{}, a...);
        }
    };

    inline bool CanFail(int fn)
    {
        static const bool can[] = {
#define X(member, name) Thunk<k##name, PFN_##name>::kCanFail,
            LOOT_DEVICE_FUNCTIONS(X)
#undef X
        };
        return can[fn];
    }

    // vkGetDeviceProcAddr of the fake device.
    inline void* Resolve(void*, const char* name)
    {
        ++g_device.resolverCalls;
        if (g_device.inject == Inject::Missing && std::strcmp(name, kFnNames[g_device.injectFn]) == 0)
            return nullptr;
#define X(member, fn) if (std::strcmp(name, "vk" #fn) == 0) return reinterpret_cast<void*>(&Thunk<k##fn, PFN_##fn>::Call);
        LOOT_DEVICE_FUNCTIONS(X)
#undef X
        return nullptr;
    }

    // Loads the fake vulkan-1.dll next to the test program. False if another one is in the process.
    inline bool InstallLoader(void* (*resolver)(void*, const char*))
    {
        if (GetModuleHandleW(L"vulkan-1.dll") != nullptr)
            return false;
        wchar_t path[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        *(wcsrchr(path, L'\\') + 1) = 0;
        const HMODULE loader = LoadLibraryW((std::wstring(path) + L"vulkan-1.dll").c_str());
        const auto set = loader != nullptr ? reinterpret_cast<void (*)(void* (*)(void*, const char*))>(GetProcAddress(loader, "TestSetResolver")) : nullptr;
        if (set == nullptr)
            return false;
        set(resolver);
        return true;
    }
}
