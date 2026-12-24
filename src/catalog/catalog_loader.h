#pragma once

// Gets the item names without holding anybody up: an own thread with background priority reads
// item_catalog.json or, when the game files have changed since, the game files, and writes the file anew.

#include <cstdint>
#include <memory>
#include <string>

#include "catalog/item_catalog.h"

namespace LootCatalog
{
    enum class LoadState : std::uint8_t { Loading, Ready, Failed };

    // The worker thread calls all of them. `log` is called from the background thread.
    void StartLoading(const std::wstring& gameDir, const std::wstring& dataDir, void (*log)(const char*));
    LoadState State();
    std::shared_ptr<const ItemCatalog> Catalog();        // nullptr unless Ready
    void StopLoading();                                  // waits for the thread, which gives up at its next read
}
