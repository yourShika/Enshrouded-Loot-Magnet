#pragma once

// In-game loot menu: state machine, layout and the one instance of loot_mod.dll. It talks to the
// collecting side only through EmbervaleLoot::State() (menu_state.h).
//
// Threads: the worker (Initialize, SetOptions, Tick, Shutdown) opens the menu and watches the window;
// the present thread (Pump, BuildMenuFrame, NoteDrawn, CloseAfterError) runs only while it is open,
// so keys and animations follow every frame. Both take the menu's lock, and so does SetActive, which the
// loader's thread calls. IsOpen is one atomic load.
// All time arguments are GetTickCount() values.
// Origin: src/rework/loot_menu.* of Enshrouded Minimap Plus, commit 0c9796b (MIT).

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <array>
#include <cstdint>
#include <string>

#include "config/menu_config.h"
#include "menu/exclusion_page.h"
#include "menu/game_input.h"
#include "menu/menu_labels.h"
#include "menu/menu_state.h"

namespace LootMenu
{
    using LogSink = void (*)(const char* message);

    // ------------------------------------------------------------------ frame description

    struct MenuViewport
    {
        std::uint32_t width = 0, height = 0;          // swapchain extent (px)
        LootConfig::MenuPosition position = LootConfig::MenuPosition::LeftCenter;
        const MenuLabels::LabelSet* labels = nullptr; // what the MenuRenderer's atlas holds (nullptr = no text)
        std::uint32_t nowMs = 0;                      // animation clock (GetTickCount)
    };

    constexpr std::uint32_t kMaxMenuSprites = 1024;     // the list draws one sprite per character
    enum MenuSpriteMode : std::uint32_t { kModeText = 1, kModeChevron = 7, kModePanel = 8, kModePill = 9 };

    // One sprite of shaders/pergament_sprite.hlsl minus the per-target fields (2/width,
    // 2/height, sRGB), which MenuRenderer fills in.
    struct MenuSprite
    {
        std::uint32_t mode = 0;
        float rect[4] = {};                           // centre x, y, half width, half height (px)
        float uv[4] = {};                             // atlas uv (text) or mode parameters
        float color[4] = {};
        float color2[4] = {};
        float rotation = 0.0f;
        float misc2x = 0.0f, misc2z = 0.0f, misc2w = 0.0f;
        bool text = false;                            // samples the label atlas
    };

    struct MenuFrame
    {
        std::uint32_t count = 0;
        std::array<MenuSprite, kMaxMenuSprites> sprites;
        std::uint32_t labelVersion = 0;               // LabelSet version the text sprites refer to (0 = none)
        float scale = 1.0f;                           // s = height / 1080 (clamped)
        float panelX0 = 0, panelY0 = 0, panelX1 = 0, panelY1 = 0;    // panel incl. border
        float boundsX0 = 0, boundsY0 = 0, boundsX1 = 0, boundsY1 = 0; // everything drawn (shadow included)
        std::uint32_t textSprites = 0;
        bool truncated = false;                       // a sprite did not fit (never expected)
    };

    // ------------------------------------------------------------------ state machine (pure)

    enum class InputKind : std::uint8_t { Subclass = 0, Fallback = 1 };
    enum class Page : std::uint8_t { Switches = 0, Exclusions = 1 };

    struct RowView
    {
        bool locked = true;                           // hard failure: drawn at 45 %, toggles refused (flash)
        bool elsewhere = false;                       // on a server: the switch counts in the player's own world, pill at 45 %
        bool on = false;                              // displayed state (pending press included)
        bool pending = false;                         // press sent, not acknowledged yet
        bool flash = false;                           // refused toggle in the last 300 ms
        float knob = 0.0f;                            // 0 = left (off) .. 1 = right (on), animated
        std::uint16_t stateLabel = MenuLabels::kNoLabel;  // next to the pill: An / Aus / inbegriffen
        std::uint16_t reasonLabel = MenuLabels::kNoLabel; // replaces the subtitle: why locked, or (not locked) why
                                                          // the switch has no effect right now
    };

    class MenuCore
    {
    public:
        static constexpr std::uint32_t kPendingTimeoutMs = 1500;
        static constexpr std::uint32_t kKnobSlideMs = 120;
        static constexpr std::uint32_t kFlashMs = 300;
        static constexpr std::uint32_t kStateReadIntervalMs = 100;

        bool IsOpen() const { return m_open; }
        void Open(std::uint32_t now);                 // page "Schalter", fresh page "Ausschluesse"
        void Close() { m_open = false; }
        Page CurrentPage() const { return m_page; }
        ExclusionPage& Exclusions() { return m_exclusions; }
        const ExclusionPage& Exclusions() const { return m_exclusions; }
        std::uint32_t SkippedSources() const { return static_cast<std::uint32_t>(m_snap.skipped); }
        // Which keys the menu owns right now.
        GameInput::Mode KeyMode(bool canOpen) const
        {
            return !m_open ? (canOpen ? GameInput::Mode::Closed : GameInput::Mode::Blocked) : m_page == Page::Exclusions ? GameInput::Mode::Search : GameInput::Mode::Menu;
        }
        int Selected() const { return m_selected; }
        void SetInputKind(InputKind kind) { m_input = kind; }
        InputKind Input() const { return m_input; }

        // One key press. canOpen = in front, no cursor UI, player known, something can be drawn.
        void HandleKey(std::uint32_t vk, std::uint32_t openVk, std::uint32_t now, bool canOpen, EmbervaleLoot::MenuState& state);
        // Pending timeouts and knob animation targets.
        void Tick(std::uint32_t now);
        // Snapshot of the fields the collecting side writes.
        void ReadState(const EmbervaleLoot::MenuState& state, std::uint32_t now);
        bool NeedsRead(std::uint32_t now) const { return !m_snap.everRead || now - m_snap.readAt >= kStateReadIntervalMs; }
        // One press on `row`: sends a toggle request unless the row is locked.
        bool Toggle(int row, std::uint32_t now, EmbervaleLoot::MenuState& state);
        // Shows "Bitte Minimap Plus aktualisieren" instead of the mode.
        void SetUpdateNotice() { m_updateNotice = true; }
        bool UpdateNotice() const { return m_updateNotice; }

        RowView Row(int row, std::uint32_t now) const;
        std::uint16_t ModeLabel() const;

    private:
        struct Snapshot
        {
            bool everRead = false;
            std::uint32_t readAt = 0;
            LONG enabled = 0, available = 0, reasons = 0, mode = 0, skipped = 0;
            LONG acked[EmbervaleLoot::kRowCount] = {};
        };
        struct Pending { bool active = false; LONG target = 0; bool state = false; std::uint32_t start = 0; };

        bool DisplayedOn(int row, std::uint32_t now) const;
        // A row that cannot run and names no reason counts as starting.
        EmbervaleLoot::Reason RowState(int row) const;
        float KnobAt(int row, std::uint32_t now) const;

        bool m_open = false;
        Page m_page = Page::Switches;
        ExclusionPage m_exclusions;
        bool m_updateNotice = false;
        int m_selected = 0;
        InputKind m_input = InputKind::Subclass;
        Snapshot m_snap;
        Pending m_pending[EmbervaleLoot::kRowCount];
        std::uint32_t m_flashAt[EmbervaleLoot::kRowCount] = {};
        bool m_flashSet[EmbervaleLoot::kRowCount] = {};
        float m_knobFrom[EmbervaleLoot::kRowCount] = {};
        float m_knobTo[EmbervaleLoot::kRowCount] = {};
        std::uint32_t m_knobStart[EmbervaleLoot::kRowCount] = {};
    };

    // Layout: fills `out` for `core` at `vp`. Pure.
    bool BuildFrame(const MenuCore& core, const MenuViewport& vp, MenuFrame& out);
    // Placement and scale of a page's panel for a viewport (panel incl. border, without the shadow).
    void PanelPlacement(const MenuViewport& vp, Page page, float& scale, float& x0, float& y0, float& x1, float& y1);

    // ------------------------------------------------------------------ the instance

    // What the worker sees of the window, every Tick.
    struct Environment
    {
        bool foreground = false;                      // the game's window is in front
        bool cursorVisible = false;                   // world map, inventory or a menu of the game
        bool canDraw = false;                         // the overlay has a swapchain it can draw on
    };

    void Initialize(LogSink log, const LootConfig::MenuConfig& config, std::uint32_t nowMs); // first label bake, window subclass
    void SetOptions(const LootConfig::MenuConfig& config);
    void Tick(std::uint32_t nowMs, const Environment& environment);
    // Worker thread: what the page "Ausschluesse" shows, and what the player wants changed there.
    void SetExclusions(const ExclusionView& view);
    void SetSeenItems(const std::vector<std::uint32_t>& ids);
    std::vector<LootConfig::ListChange> TakeListChanges();
    void SetListResult(LootConfig::ChangeResult result, std::uint32_t nowMs);
    void Shutdown();                                      // closes the menu and restores the window procedure

    // Any thread. false: the menu closes and cannot open, no key is swallowed. Presses that wait are dropped.
    void SetActive(bool active);

    bool IsOpen();                                        // any thread, one atomic load
    // Present thread, once per frame while open: keys, animation, closing. Returns IsOpen().
    bool Pump(std::uint32_t nowMs);
    // Present thread. vp.position is filled in here. False (and no work) while closed.
    bool BuildMenuFrame(MenuViewport vp, MenuFrame& out);
    void NoteDrawn(std::uint32_t nowMs);                  // the frame was submitted
    void CloseAfterError();                               // the overlay cannot draw any more
}
