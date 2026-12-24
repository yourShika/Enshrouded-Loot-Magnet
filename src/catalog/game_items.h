#pragma once

// The item list from the player's own game files: enshrouded.kfc (index), enshrouded.kfc_resources
// (zstd chunks) and enshrouded_NNN.dat (texts). Only reads. All content counts as hostile: sizes and
// offsets are checked against the buffers before use.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace LootCatalog
{
    struct GameItem
    {
        std::uint32_t id = 0;
        std::uint16_t stack = 0;
        std::string de, en;                              // UTF-8, may be empty
        std::string key;                                 // the game's internal name, for example Material_T1_...
    };

    struct SourceFile
    {
        std::string name;
        std::uint64_t size = 0, time = 0;                // time: FILETIME of the last write
        bool operator==(const SourceFile& other) const { return name == other.name && size == other.size && time == other.time; }
    };

    // Where the bytes come from: the game folder, or the memory of a test.
    class FileSource
    {
    public:
        virtual ~FileSource() = default;
        virtual bool Stat(const std::string& name, SourceFile& file) = 0;
        // Exactly `size` bytes from `offset`, or false.
        virtual bool Read(const std::string& name, std::uint64_t offset, std::uint8_t* to, std::size_t size) = 0;
    };

    // The game's own version text in enshrouded.kfc. Reads only the first kilobyte.
    bool ReadBuild(FileSource& source, std::string& build);
    // All items, ascending ids. `files` gets every file that was read. On failure `error` has the reason.
    bool ReadGameItems(FileSource& source, std::vector<GameItem>& items, std::vector<SourceFile>& files, std::string& error);
}
