#pragma once
// Is the code that the hooks rely on still the code they were written for? The plan finds most
// functions by the places that call them, so a function that does something else now would still
// count as found. Only reads; no engine state, so the tests run it on a file copy as well.

#include "loot/loot_plan.h"

#include <vector>

namespace LootServer
{
    struct CodePlace
    {
        const char* name;
        std::uint64_t rva;   // 0 = not found
    };

    // The magnet, every function the engine calls or patches, and what lies behind the two that are
    // only a jump. The same order as the table of known code. The gate helper, the rights helper and
    // the pickup resolver are missing: the plan compares them whole.
    std::vector<CodePlace> PlacesOf(const MinimapImage::ImageView& image, const LootPlan::Plan& plan);

    // Name of the first function whose code is not the known one, nullptr = all are known. Addresses
    // of other code and data do not count, so a build in which this code only moved still fits.
    // What these functions call in turn is not looked at.
    const char* FirstUnknownCode(const MinimapImage::ImageView& image, const LootPlan::Plan& plan);

    // Bytes of place i that hold such an address, as offsets of 4-byte fields. For the tests.
    std::vector<std::uint16_t> AddressFieldsOf(std::size_t place);
    std::size_t LengthOf(std::size_t place);
}
