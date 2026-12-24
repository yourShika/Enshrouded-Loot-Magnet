#pragma once

// Enshrouded Minimap Plus 1.0.0 draws its own loot menu and shares a memory block with the old loot
// mod. This check is the only trace of that protocol (analysis contract 7.4). Remove it in 3.0.0.

#include <cstdint>

namespace LegacyMinimap
{
    // True while such a minimap runs in this process: its block exists and it wrote a heartbeat less
    // than 3 s ago. Only opens and reads, never creates or writes. nowMs = GetTickCount().
    bool IsRunning(std::uint32_t nowMs);
}
