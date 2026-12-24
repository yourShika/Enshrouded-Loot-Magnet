#pragma once

// Draws the loot menu into the game's swapchain image, right before the present. loot_layer.dll calls
// the four LootOverlay_* exports (overlay_host.cpp). Rules (analysis contract 7.1):
//   - Closed menu: one atomic load, then the next present. No Vulkan object exists before the menu
//     opened for the first time, and the present thread never touches a file.
//   - A drawn frame waits on every semaphore of the present info and hands on exactly one of its own;
//     all other fields stay as they were. A frame that is not drawn goes on with the original info.
//   - Any Vulkan error or exception: the frame goes on unchanged, one log line, the menu closes, and
//     nothing is drawn until the game makes a new swapchain.

namespace LootOverlay
{
    // Worker thread. True when the layer reported a swapchain the menu can be drawn on.
    bool CanDraw();
    // Worker thread: writes the lines the present thread left behind.
    void FlushLog(void (*log)(const char* line));
}
