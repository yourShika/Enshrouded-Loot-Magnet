#pragma once

// loot_settings.json (docs/loot-menu.md 1.2), the toggle protocol (1.4) and the row
// availability / reason rules (2.0, 2.5, 2.6). Everything except SettingsFile is pure.
// No menu header here: loot_mod.cpp checks that the numbers below are those of menu_state.h.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace LootSettings
{
    constexpr int kRows = 4;
    extern const char* const kRowKeys[kRows]; // ground_pickables, mined_drops, enemy_corpses, world_chests

    // Why a row is off, 4 bits per row. The same numbers as EmbervaleLoot::Reason.
    enum Reason : LONG
    {
        kReasonOk = 0,
        kReasonClient = 1,
        kReasonSiteFailed = 2,
        kReasonConflict = 3,
        kReasonStarting = 4,
        kReasonUnsafe = 5,
        kReasonNoLocalPlayer = 6,
        kReasonWaiting = 7,
        kReasonRestart = 8,
        kReasonListPaused = 9,
    };
    inline Reason RowReason(LONG reasons, int row) { return static_cast<Reason>((reasons >> (4 * row)) & 0xF); }

    struct Values
    {
        int version = 1;
        bool rows[kRows] = { false, true, true, false };
        float groundRadius = 8.0f;
        float dropsRadius = 8.0f;
        float corpseRadius = 6.0f;
        float chestRadius = 4.0f;
        float corpseDelay = 1.0f;       // only 1.0.0 uses it; kept in the file for it
        bool hidePrompt = true;
        bool debug = false;
        // New in 2.0.0. 1.0.0 ignores these keys.
        float extraCorpseDelay = 0.0f;  // key missing: ExtraDelayFrom(corpseDelay)
        bool filterGamePickup = true;
        bool shelfRays = false;
        bool fastSecondPhase = false;
        bool protectPartialStacks = true;

        std::uint32_t EnabledMask() const;
        void SetEnabledMask(std::uint32_t mask);
        bool operator==(const Values& other) const;
        bool operator!=(const Values& other) const { return !(*this == other); }
    };

    // The wait of a 1.0.0 file: its default (1 s) was no wish for a delay, a longer one was.
    constexpr float ExtraDelayFrom(float corpseDelay) { return corpseDelay <= 1.0f ? 0.0f : corpseDelay; }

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

    // Clamps in place; notes as above.
    void Clamp(Values& values, ParseResult* result);

    // Canonical JSON (the format of docs/loot-menu.md 1.2). Locale-independent. Returns length.
    std::size_t Serialize(const Values& values, char* out, std::size_t outSize);

    // The text of an existing file with the known values replaced and the missing known keys added.
    // Everything else stays as it is: unknown keys, order, spacing. Empty when the text is malformed.
    std::string Merge(const char* text, std::size_t length, const Values& values);

    // ---- toggle protocol (docs/loot-menu.md 1.4) ----
    struct ToggleOutcome
    {
        std::uint32_t enabled = 0;     // new enabled mask
        std::uint32_t flipped = 0;     // rows whose enabled bit changed
        std::uint32_t ignored = 0;     // rows with requests acked without effect (locked)
        std::uint32_t garbage = 0;     // rows with delta > 16
        bool anyAck = false;           // some acked value changed (stateSeq must be bumped)
    };
    // Rows whose saved choice may change: all except hard failures.
    std::uint32_t EditableMask(LONG reasons);
    // requests/acked are the arrays of the menu state (acked is updated in place). editable: EditableMask,
    // not the available mask, so a choice made while a row has no effect is kept.
    ToggleOutcome ApplyToggleRequests(std::uint32_t enabled, std::uint32_t editable, const LONG* requests, LONG* acked);

    // ---- row availability and reasons ----
    struct RowInputs
    {
        bool armed = false;            // patches installed
        bool needsRestart = false;     // not armed, and a world was already loaded: no arming before a game restart
        bool conflict = false;         // AutolootCoop / foreign patches
        bool dedicatedServer = false;
        bool inactive = false;         // the loader deactivated loot_mod ("active": false)
        bool listPaused = false;       // no usable exclusion list: nothing is collected automatically
        bool armFailed = false;        // arming failed for good (site/gate/alloc)
        bool client = false;           // remote client
        bool localUnidentified = false;// server world, local player not proven
        bool waiting = false;          // nothing is simulated right now (hint only)
        bool looseOk = false;          // box + A/B/N installed and fault free
        bool inputOk = true;           // the interact key could always be read
        bool passOk = false;           // queries/events resolved and fault free
        bool lockOk = false;           // InteractionLock offsets resolved
        bool bodyOk = false;           // the checks before every event for a body resolved (row 3)
        bool rollOk = false;           // the RandomLootLock query resolved and fault free (row 4)
        bool plantsAllowed = true;     // kPlantsAllowed
        bool chestsAllowed = true;     // kChestsAllowed
    };
    struct RowState
    {
        std::uint32_t available = 0;
        LONG reasons = 0;              // 4 bits per row (Reason)
    };
    // Hard failures first, so a temporary reason never hides one. kReasonWaiting only labels a row
    // that could run: its available bit stays set.
    RowState ComputeRows(const RowInputs& in);

    // ---- publishing to the menu (docs/loot-menu.md 1.4 and 9.7) ----
    struct PublishedState
    {
        LONG enabled = 0;
        LONG available = 0;
        LONG effective = 0;
        LONG reasons = 0;
        LONG mode = 0;
        LONG playerKnown = 0;
        LONG skippedSources = 0;
    };
    // Writes the masks, reasons and mode first, then the acked request counters (acks may be
    // nullptr), then bumps stateSeq once if anything changed. Every store is an interlocked
    // (full-barrier) exchange, so a reader that loads ackedRequests before the masks never pairs a
    // new ack with the old enabled bit. Returns true when stateSeq moved. State: EmbervaleLoot::MenuState.
    template <class State>
    bool PublishState(State& shared, const PublishedState& state, const LONG* acks)
    {
        bool changed = false;
        changed |= InterlockedExchange(&shared.enabledMask, state.enabled) != state.enabled;
        changed |= InterlockedExchange(&shared.availableMask, state.available) != state.available;
        changed |= InterlockedExchange(&shared.effectiveMask, state.effective) != state.effective;
        changed |= InterlockedExchange(&shared.reasons, state.reasons) != state.reasons;
        changed |= InterlockedExchange(&shared.mode, state.mode) != state.mode;
        changed |= InterlockedExchange(&shared.playerKnown, state.playerKnown) != state.playerKnown;
        changed |= InterlockedExchange(&shared.skippedSources, state.skippedSources) != state.skippedSources;
        // Acks last: once the menu sees an ack, the enabled bit it reads after it is the new one.
        if (acks != nullptr)
            for (int r = 0; r < kRows; ++r)
                changed |= InterlockedExchange(&shared.ackedRequests[r], acks[r]) != acks[r];
        if (changed)
            InterlockedIncrement(&shared.stateSeq);
        return changed;
    }

    // ---- when the code patches may be written (R2-2, docs/loot-menu.md 9.8) ----
    // The multi-byte sites overlap two instructions each. What makes their write safe is
    // LootPatch::ThreadFreeze (every other thread suspended, none inside a site). This gate only
    // keeps the write before the first world of the process, where no magnet runs at all. The
    // identity site (loot_identity.h) runs from the first world on, in every frame. So its first
    // match (worldSeen, latched) means: arming waits for a game restart. While it is installed and
    // silent, there is no world. Without it only the startup window counts (process age).
    enum ArmGate : int
    {
        kArmNow = 0,
        kArmWaitWorld = 1,      // a world was loaded in this process: arm after a restart
        kArmWaitNoSource = 2,   // past the startup window, and the identity site can't tell (yet)
    };
    constexpr std::uint32_t kBlindArmWindowMs = 45000;
    constexpr std::uint32_t kIdentityQuietMs = 3000;
    // identityQuiet: the identity site is installed for kIdentityQuietMs without a match.
    // processAgeMs: time since the game process started.
    ArmGate ArmGateFor(bool identityQuiet, bool worldSeen, std::uint32_t processAgeMs);

    // ---- file (in-process) ----
    class SettingsFile
    {
    public:
        // path: <settings folder>\loot_settings.json
        void SetPath(const wchar_t* path);
        const wchar_t* Path() const { return m_path; }
        bool Exists() const;
        // Reads and parses on top of values. Returns false if the file could not be read.
        bool Load(Values& values, ParseResult& result);
        // Atomic write: <path>.tmp, then MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH). Keeps the
        // unknown keys of the file on disk. A malformed file is copied to <path>.bad first, once.
        bool Save(const Values& values);
        // True when the file's mtime differs from the last load/save (1 Hz hot reload).
        bool ChangedOnDisk();

    private:
        bool ReadMtime(FILETIME& out) const;
        bool ReadText(std::string& text, FILETIME* mtime) const;
        wchar_t m_path[MAX_PATH] = {};
        FILETIME m_lastMtime = {};
        bool m_haveMtime = false;
    };
}
