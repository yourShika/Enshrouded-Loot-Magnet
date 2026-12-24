#pragma once

// A small JSON reader and writer for the config files (at most 64 levels). It keeps
// the order of the keys, unknown keys and the exact text of numbers, so that a file can be written
// back without losing anything a newer version put there.

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace LootConfig
{
    struct Json
    {
        enum class Type : std::uint8_t { Null, Bool, Number, String, Array, Object };

        Type type = Type::Null;
        bool boolean = false;
        std::string text;                                // String: UTF-8; Number: as written in the file
        std::vector<Json> items;                         // Array
        std::vector<std::pair<std::string, Json>> members; // Object

        static Json String(std::string value);
        static Json Number(std::int64_t value);
        static Json Object();

        const Json* Find(const char* key) const;         // nullptr when this is no object or has no such key
        void Set(const char* key, Json value);           // replaces or appends
        bool IsString() const { return type == Type::String; }
        bool ReadInteger(std::int64_t& value) const;     // false for anything but a whole number
    };

    // UTF-8, with or without BOM. False (out unchanged) for anything that is not one complete JSON text.
    // Of a key that occurs twice the last one counts.
    bool ParseJson(const std::string& bytes, Json& out, std::size_t maxBytes = std::size_t{ 1 } << 20);
    // Two spaces per level, LF, one line break at the end.
    std::string WriteJson(const Json& value);
}
