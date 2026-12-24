#pragma once

// A small zstd decoder (RFC 8878), written from the specification for the chunks of
// enshrouded.kfc_resources. The input counts as hostile: every length, table and offset is checked,
// nothing is read or written outside the two buffers. No dictionaries.

#include <cstddef>
#include <cstdint>

namespace LootCatalog
{
    // Decodes one frame that fills `in` completely and gives exactly `outSize` bytes. False for anything
    // else; `out` then holds rubbish. A content checksum is skipped, not checked (the game writes none).
    bool DecodeZstd(const std::uint8_t* in, std::size_t inSize, std::uint8_t* out, std::size_t outSize);
}
