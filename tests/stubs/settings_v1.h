#pragma once

// The settings parser of loot_mod.dll 1.0.0 (commit 43ce8e3), frozen: the tests read the files of
// this version with it. Do not change it. Only the namespace is new.

#include <windows.h>

#include <cstddef>
#include <cstdint>

namespace LootSettingsV1
{
    constexpr int kRows = 4;
    extern const char* const kRowKeys[kRows]; // ground_pickables, mined_drops, enemy_corpses, world_chests

    struct Values
    {
        int version = 1;
        bool rows[kRows] = { false, true, true, false };
        float groundRadius = 8.0f;
        float dropsRadius = 8.0f;
        float corpseRadius = 6.0f;
        float chestRadius = 4.0f;
        float corpseDelay = 1.0f;
        bool hidePrompt = true;
        bool debug = false;

        std::uint32_t EnabledMask() const;
        void SetEnabledMask(std::uint32_t mask);
        bool operator==(const Values& other) const;
        bool operator!=(const Values& other) const { return !(*this == other); }
    };

    constexpr std::size_t kMaxNotes = 8;
    constexpr std::size_t kNoteSize = 120;

    struct ParseResult
    {
        bool malformed = false;
        int knownKeys = 0;
        int unknownKeys = 0;
        std::size_t noteCount = 0;               // clamp / type notes ("corpse_radius_m 40 clamped to 12")
        char notes[kMaxNotes][kNoteSize] = {};
    };

    // Tolerant flat parser: applies the known keys found in text on top of `inout` (which holds the
    // last good values). On a syntax error `inout` is left unchanged and malformed = true.
    // Values are clamped; every clamp is reported as a note.
    ParseResult Parse(const char* text, std::size_t length, Values& inout);

    void Clamp(Values& values, ParseResult* result);
}
