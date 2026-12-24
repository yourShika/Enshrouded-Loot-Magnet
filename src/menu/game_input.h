#pragma once

// Keys of the loot menu. A window-procedure subclass on the game window ("localWindowClass" of this
// process) sees every key the game sees, only while the game has focus, and swallows the menu's own
// keys while the menu is open (analysis contract 7.3). The game registers raw keyboard input without
// RIDEV_NOLEGACY, so it gets WM_KEYDOWN/WM_CHAR and WM_INPUT for every key: both are filtered. Key
// presses go into a small ring in the order they were typed. Without the subclass the worker polls
// GetAsyncKeyState (KeyPoller), which swallows nothing.
// Origin: src/rework/game_input.* of Enshrouded Minimap Plus, commit 0c9796b (MIT).

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>

namespace GameInput
{
    enum class Mode : std::uint8_t
    {
        Blocked,                                     // closed and not able to open: nothing is swallowed
        Closed,                                      // only the menu key is swallowed
        Menu,
        Search,                                      // the search field takes letters and digits too
    };
    constexpr bool IsOpen(Mode mode) { return mode >= Mode::Menu; }

    // The keys the menu owns in `mode`.
    bool IsMenuKey(std::uint32_t vk, std::uint32_t openVk, Mode mode);
    // Letters, digits and space: the only keys that become search text.
    bool IsTextKey(std::uint32_t vk);
    // Keys that can be the menu key but have a job of their own on the page "Ausschluesse". There they do
    // that job, and Esc closes the menu.
    bool IsPageKey(std::uint32_t vk);
    // Auto-repeat (lParam bit 30) counts as a new press only for these keys.
    bool IsRepeatKey(std::uint32_t vk);

    struct FilterResult
    {
        bool swallow = false;
        std::uint32_t pressVk = 0;                   // 0 = no press for the menu
    };

    // Swallow policy. Owned by the window thread (the subclass); pure and testable.
    class KeyFilter
    {
    public:
        void SetOpenKey(std::uint32_t vk) { m_openVk.store(vk); }
        std::uint32_t OpenKey() const { return m_openVk.load(); }

        // WM_KEYDOWN / WM_SYSKEYDOWN. A key that went down while the game still got it (held
        // before the menu opened) keeps going to the game, repeats included, so it cannot stick. The
        // menu key gives a press in every mode, so that the log can say why the menu did not open.
        FilterResult OnKeyDown(std::uint32_t vk, LPARAM lParam, Mode mode);
        // WM_KEYUP / WM_SYSKEYUP: swallowed exactly when its key-down was swallowed.
        bool OnKeyUp(std::uint32_t vk, LPARAM lParam);
        // WM_CHAR: swallowed when it comes from a swallowed key-down (same scan code).
        bool OnChar(LPARAM lParam);
        // WM_INPUT keyboard record (RAWKEYBOARD.VKey, RI_KEY_BREAK): same policy as legacy keys,
        // tracked separately. Never a press (the legacy message is).
        bool OnRawKey(std::uint32_t vk, bool keyUp, Mode mode);
        // True while a swallowed raw key-down still waits for its key-up.
        bool RawHeldAny() const;
        // Focus lost: forget held keys (no key-up will be swallowed afterwards).
        void Clear();

    private:
        static bool Test(const std::uint64_t (&set)[4], std::uint32_t vk) { return (set[(vk >> 6) & 3] >> (vk & 63)) & 1u; }
        static void Set(std::uint64_t (&set)[4], std::uint32_t vk, bool on)
        {
            const std::uint64_t bit = 1ull << (vk & 63);
            set[(vk >> 6) & 3] = on ? (set[(vk >> 6) & 3] | bit) : (set[(vk >> 6) & 3] & ~bit);
        }

        std::atomic<std::uint32_t> m_openVk{ VK_F9 };
        std::uint64_t m_held[4] = {};                // legacy key-downs swallowed, by VK
        std::uint64_t m_rawHeld[4] = {};             // raw key-downs swallowed, by VK
        std::uint64_t m_passed[4] = {};              // legacy key-downs the game received and still holds
        std::uint64_t m_heldScan[4] = {};            // scan codes (+0x80 extended) of swallowed key-downs
        std::uint32_t m_lastSwallowedScan = 0xFFFFFFFFu;
    };

    // Fallback without the subclass: GetAsyncKeyState edges. A poll while the game is not in front
    // reads nothing, and the first poll after that only drops the "pressed since the last call" bits.
    class KeyPoller
    {
    public:
        using StateFn = SHORT(WINAPI*)(int vk);
        // Calls press(vk) for every key that went down since the last poll.
        template <typename Press>
        void Poll(const std::uint32_t* keys, std::size_t count, bool foreground, StateFn state, Press press)
        {
            if (!foreground)
            {
                m_away = true;
                return;
            }
            for (std::size_t i = 0; i < count; ++i)
            {
                const std::uint32_t vk = keys[i] & 0xFF;
                const SHORT value = state(static_cast<int>(vk));
                const bool down = (value & 0x8000) != 0;
                if (!m_away && !m_down[vk] && (down || (value & 1) != 0))
                    press(vk);
                m_down[vk] = down;
            }
            m_away = false;
        }

    private:
        bool m_away = true;
        bool m_down[256] = {};
    };

    enum class InstallResult { Installed, NoWindow, Failed };

    // Worker thread. Finds the game window of this process and subclasses it (retry at 1 Hz
    // while Installed() is false: no window yet, or the game destroyed it). Pins this module first, so the procedure outlives FreeLibrary.
    InstallResult TryInstall(std::uint32_t openVk);
    bool Installed();
    // Restores the original procedure only if ours is still installed.
    void Uninstall();
    void SetOpenKey(std::uint32_t vk);

    void SetMode(Mode mode);
    // One producer: the window thread, or the worker's poll while no subclass is installed. A press
    // that finds the ring full is dropped.
    void PushPress(std::uint32_t vk);
    // One consumer at a time (the menu's lock). False when no press is waiting.
    bool PopPress(std::uint32_t& vk);
    // The game lost focus since the last call (WM_KILLFOCUS / WM_ACTIVATEAPP).
    bool ConsumeFocusLost();
}
