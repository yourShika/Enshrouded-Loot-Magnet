#pragma once

// Loot menu renderer: sprite pipeline (modes 1, 7, 8, 9 of shaders/pergament_sprite.hlsl), one
// descriptor set and one RGBA8 label atlas (2048 x 1536, coverage in alpha). The host
// (overlay_host.cpp) passes every Vulkan object, calls run under the host's lock, and a failure
// returns false with the reason in Error(). While the menu is closed the host calls nothing here.
// Origin: src/rework/gpu_menu.* of Enshrouded Minimap Plus, commit 0c9796b (MIT).

#include <cstdint>
#include <memory>
#include <string>

#include "menu/loot_menu.h"
#include "menu/menu_labels.h"
#include "overlay/device_api.h"
#include "overlay/output_color.h"

namespace LootGpu
{
    class MenuRenderer
    {
    public:
        MenuRenderer() = default;
        ~MenuRenderer() = default;                         // Destroy() must be called explicitly (needs the device)
        MenuRenderer(const MenuRenderer&) = delete;
        MenuRenderer& operator=(const MenuRenderer&) = delete;

        bool Create(const DeviceApi& api, const TargetInfo& target);
        void Destroy();                                    // caller guarantees the device is idle
        const std::string& Error() const { return m_error; }

        // Outside a render pass. Uploads the newest published label set when it changed and the
        // staging buffer is free (the slot of the previous upload came round again).
        bool RecordUploads(void* commandBuffer, std::uint32_t frameSlot);
        // The command buffer of the last RecordUploads was submitted. Without this call the next
        // RecordUploads starts again from what the atlas really holds.
        void UploadsSubmitted();
        // Inside the render pass. Text sprites are drawn only if frame.labelVersion is the uploaded
        // version (pass UploadedLabels() as MenuViewport::labels when building the frame).
        void RecordDraw(void* commandBuffer, const LootMenu::MenuFrame& frame);

        const MenuLabels::LabelSet* UploadedLabels() const { return m_recorded.labels.get(); }
        std::uint32_t LastSpriteCount() const { return m_lastSpriteCount; }

    private:
        struct AtlasContent
        {
            bool initialized = false;                      // layout SHADER_READ_ONLY after the first copy
            std::shared_ptr<const MenuLabels::LabelSet> labels;
            std::uint32_t version = 0;
        };

        bool Fail(const char* reason);                     // keeps the reason, frees everything, returns false
        bool AllocateMemory(const LootVk::VkMemoryRequirements& requirements, bool hostVisible, void** memory, void** mapped);

        DeviceApi m_api;
        TargetInfo m_target;
        std::string m_error;
        bool m_srgbTarget = false;
        bool m_haveMemoryProperties = false;

        void* m_sampler = nullptr;
        void* m_atlasImage = nullptr;
        void* m_atlasMemory = nullptr;
        void* m_atlasView = nullptr;
        void* m_stagingBuffer = nullptr;
        void* m_stagingMemory = nullptr;
        void* m_stagingMapped = nullptr;
        std::int32_t m_stagingBusySlot = -1;               // frame slot of the copy still in flight
        std::int32_t m_recordedSlot = -1;                  // frame slot of a copy that is only recorded
        void* m_setLayout = nullptr;
        void* m_pipelineLayout = nullptr;
        void* m_descriptorPool = nullptr;
        void* m_set = nullptr;
        void* m_shaderModules[2] = {};
        void* m_pipeline = nullptr;

        AtlasContent m_atlas;                              // after everything submitted so far
        AtlasContent m_recorded;                           // after the command buffer being recorded
        std::uint32_t m_lastSpriteCount = 0;
    };
}
